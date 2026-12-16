/*
** NetXMS subagent for AIX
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
** File: hardware.cpp
**
**/

#include "aix_subagent.h"
#include <net/if.h>

/**
 * Device information from lsdev
 */
struct DeviceInfo
{
   TCHAR name[64];
   bool available;
   TCHAR deviceClass[32];
   TCHAR subclass[32];
   TCHAR description[256];
};

/**
 * VPD record from lscfg. Record is either device (with name) or platform specific record (like "Memory DIMM").
 */
struct VPDRecord
{
   TCHAR name[64];
   TCHAR location[128];
   TCHAR description[256];
   StringMap vpd;

   VPDRecord()
   {
      name[0] = 0;
      location[0] = 0;
      description[0] = 0;
   }

   const TCHAR *get(const TCHAR *key) const
   {
      return vpd.get(key);
   }
};

/**
 * Execute command and return its output (nullptr on failure)
 */
static StringList *ExecuteCommand(const TCHAR *command)
{
   LineOutputProcessExecutor executor(command);
   if (!executor.execute())
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("Cannot execute command %s"), command);
      return nullptr;
   }
   if (!executor.waitForCompletion(60000))
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("Command %s timed out"), command);
      return nullptr;
   }
   if (executor.getExitCode() != 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("Command %s failed (exit code %u)"), command, executor.getExitCode());
      return nullptr;
   }
   return new StringList(executor.getData());
}

/**
 * Read customized devices (lsdev -C)
 */
static bool ReadDevices(StructArray<DeviceInfo> *devices)
{
   StringList *output = ExecuteCommand(_T("['/usr/sbin/lsdev','-C','-F','name:status:class:subclass:description']"));
   if (output == nullptr)
      return false;

   for(int i = 0; i < output->size(); i++)
   {
      StringList parts = String(output->get(i)).split(_T(":"));
      if (parts.size() < 5)
         continue;

      DeviceInfo *d = devices->addPlaceholder();
      _tcslcpy(d->name, parts.get(0), 64);
      d->available = !_tcsicmp(parts.get(1), _T("Available"));
      _tcslcpy(d->deviceClass, parts.get(2), 32);
      _tcslcpy(d->subclass, parts.get(3), 32);

      // Description may contain separator characters
      StringBuffer description(parts.get(4));
      for(int j = 5; j < parts.size(); j++)
      {
         description.append(_T(':'));
         description.append(parts.get(j));
      }
      _tcslcpy(d->description, description, 256);
   }
   delete output;
   return true;
}

/**
 * Check if line is VPD key/value line (key followed by dots and value) and parse it
 */
static bool ParseVPDLine(const TCHAR *line, TCHAR *key, size_t keySize, const TCHAR **value)
{
   const TCHAR *dots = _tcsstr(line, _T(".."));
   if (dots == nullptr)
      return false;

   const TCHAR *start = line;
   while(*start == _T(' '))
      start++;
   if (start >= dots)
      return false;

   size_t len = std::min(static_cast<size_t>(dots - start), keySize - 1);
   memcpy(key, start, len * sizeof(TCHAR));
   key[len] = 0;
   Trim(key);

   const TCHAR *v = dots;
   while(*v == _T('.'))
      v++;
   *value = v;
   return true;
}

/**
 * Read VPD records from lscfg output. Device header lines are indented by two spaces and contain device name,
 * optional location code (starting with "U"), and description separated by two or more spaces. Platform specific
 * records (lscfg -vp) start with indented line ending with colon (for example "Memory DIMM:").
 */
static ObjectArray<VPDRecord> *ReadVPD(bool platformSpecific)
{
   StringList *output = ExecuteCommand(platformSpecific ? _T("['/usr/sbin/lscfg','-vp']") : _T("['/usr/sbin/lscfg','-v']"));
   if (output == nullptr)
      return nullptr;

   auto records = new ObjectArray<VPDRecord>(64, 64, Ownership::True);
   VPDRecord *curr = nullptr;
   bool deviceSection = false;
   for(int i = 0; i < output->size(); i++)
   {
      const TCHAR *line = output->get(i);
      if (line[0] == 0)
         continue;

      if (!_tcsncmp(line, _T("  "), 2) && (line[2] != _T(' ')) && (_tcsstr(line, _T("..")) == nullptr) && (_tcschr(line, _T(':')) == nullptr))
      {
         // Device header line - fields are separated by two or more spaces
         StringList parts;
         const TCHAR *p = line;
         while(*p != 0)
         {
            while(*p == _T(' '))
               p++;
            if (*p == 0)
               break;
            const TCHAR *e = p;
            while((*e != 0) && !((e[0] == _T(' ')) && (e[1] == _T(' '))))
               e++;
            parts.add(String(p, e - p));
            p = e;
         }
         if (parts.size() == 0)
            continue;
         curr = new VPDRecord();
         records->add(curr);
         deviceSection = true;
         _tcslcpy(curr->name, parts.get(0), 64);
         int next = 1;
         if ((parts.size() > 2) && (parts.get(1)[0] == _T('U')) && (_tcschr(parts.get(1), _T('.')) != nullptr))
         {
            _tcslcpy(curr->location, parts.get(1), 128);
            next = 2;
         }
         if (next < parts.size())
            _tcslcpy(curr->description, parts.get(next), 256);
         continue;
      }

      TCHAR key[128];
      const TCHAR *value;
      if (ParseVPDLine(line, key, 128, &value))
      {
         if (curr != nullptr)
         {
            TCHAR v[256];
            _tcslcpy(v, value, 256);
            curr->vpd.set(key, Trim(v));
         }
         continue;
      }

      // Indented line ending with colon starts platform specific record ("Memory DIMM:")
      size_t len = _tcslen(line);
      if (platformSpecific && (len > 1) && (line[len - 1] == _T(':')) && (line[0] == _T(' ')))
      {
         curr = new VPDRecord();
         records->add(curr);
         _tcslcpy(curr->description, line, 256);
         Trim(curr->description);
         size_t dlen = _tcslen(curr->description);
         if ((dlen > 0) && (curr->description[dlen - 1] == _T(':')))
            curr->description[dlen - 1] = 0;
         Trim(curr->description);
         continue;
      }

      // Heading within device section (adapter name like "PCIe2 4-port 1GbE Adapter:") - keep current record
      if (!deviceSection)
         curr = nullptr;
   }
   delete output;
   return records;
}

/**
 * Find VPD record for device
 */
static const VPDRecord *FindVPD(const ObjectArray<VPDRecord> *records, const TCHAR *name)
{
   if (records == nullptr)
      return nullptr;
   for(int i = 0; i < records->size(); i++)
   {
      const VPDRecord *r = records->get(i);
      if (!_tcscmp(r->name, name))
         return r;
   }
   return nullptr;
}

/**
 * Get numeric suffix of device name (proc4 -> 4)
 */
static uint32_t DeviceNumber(const TCHAR *name)
{
   const TCHAR *p = name;
   while((*p != 0) && !_istdigit(*p))
      p++;
   return _tcstoul(p, nullptr, 10);
}

/**
 * Processor information
 */
struct ProcessorInfo
{
   uint32_t handle;
   TCHAR model[64];
   TCHAR socket[128];
   uint32_t threads;
   uint64_t speed;   // MHz
};

/**
 * Read processors (each processor device in logical partition is a virtual processor or physical core)
 */
static bool ReadProcessors(StructArray<ProcessorInfo> *processors)
{
   StructArray<DeviceInfo> devices;
   if (!ReadDevices(&devices))
      return false;

   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) != 1)
      return false;

   perfstat_partition_total_t lparstats;
   uint32_t threads = 1;
   if (perfstat_partition_total(nullptr, &lparstats, sizeof(perfstat_partition_total_t), 1) == 1)
      threads = std::max(lparstats.smt_thrds, 1u);

   ObjectArray<VPDRecord> *vpd = ReadVPD(false);
   for(int i = 0; i < devices.size(); i++)
   {
      const DeviceInfo *d = devices.get(i);
      if (_tcscmp(d->deviceClass, _T("processor")) || !d->available)
         continue;

      ProcessorInfo *p = processors->addPlaceholder();
      p->handle = DeviceNumber(d->name);
      size_t len = utf8_to_tchar(cpuTotals.description, -1, p->model, 63);
      p->model[len] = 0;
      const VPDRecord *r = FindVPD(vpd, d->name);
      _tcslcpy(p->socket, ((r != nullptr) && (r->location[0] != 0)) ? r->location : d->name, 128);
      p->threads = threads;
      p->speed = cpuTotals.processorHZ / 1000000;
   }
   delete vpd;
   return true;
}

/**
 * Memory device information
 */
struct MemoryDeviceInfo
{
   uint32_t handle;
   TCHAR location[128];
   uint64_t size;
   TCHAR partNumber[64];
   TCHAR serialNumber[64];
};

/**
 * Read memory devices (DIMM records from platform specific VPD)
 */
static bool ReadMemoryDevices(StructArray<MemoryDeviceInfo> *devices)
{
   ObjectArray<VPDRecord> *vpd = ReadVPD(true);
   if (vpd == nullptr)
      return false;

   for(int i = 0; i < vpd->size(); i++)
   {
      const VPDRecord *r = vpd->get(i);
      if (_tcsstr(r->description, _T("Memory DIMM")) == nullptr)
         continue;

      MemoryDeviceInfo *m = devices->addPlaceholder();
      m->handle = static_cast<uint32_t>(devices->size() - 1);
      const TCHAR *v = r->get(_T("Hardware Location Code"));
      _tcslcpy(m->location, CHECK_NULL_EX(v), 128);
      v = r->get(_T("Size"));
      m->size = (v != nullptr) ? _tcstoull(v, nullptr, 10) * _ULL(1048576) : 0;  // size is in megabytes
      v = r->get(_T("Part Number"));
      _tcslcpy(m->partNumber, CHECK_NULL_EX(v), 64);
      v = r->get(_T("Serial Number"));
      _tcslcpy(m->serialNumber, CHECK_NULL_EX(v), 64);
   }
   delete vpd;
   return true;
}

/**
 * Handler for Hardware.Processors list
 */
LONG H_HardwareProcessorList(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<ProcessorInfo> processors;
   if (!ReadProcessors(&processors))
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < processors.size(); i++)
      value->add(processors.get(i)->handle);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.Processors table
 */
LONG H_HardwareProcessorTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<ProcessorInfo> processors;
   if (!ReadProcessors(&processors))
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("HANDLE"), DCI_DT_INT, _T("Handle"), true);
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("FAMILY"), DCI_DT_STRING, _T("Family"));
   value->addColumn(_T("VERSION"), DCI_DT_STRING, _T("Version"));
   value->addColumn(_T("SOCKET"), DCI_DT_STRING, _T("Socket"));
   value->addColumn(_T("CORES"), DCI_DT_UINT, _T("Cores"));
   value->addColumn(_T("THREADS"), DCI_DT_UINT, _T("Threads"));
   value->addColumn(_T("MAX_SPEED"), DCI_DT_UINT64, _T("Max Speed"));
   value->addColumn(_T("CURR_SPEED"), DCI_DT_UINT64, _T("Current Speed"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("PART_NUMBER"), DCI_DT_STRING, _T("Part Number"));
   value->addColumn(_T("SERIAL_NUMBER"), DCI_DT_STRING, _T("Serial Number"));

   for(int i = 0; i < processors.size(); i++)
   {
      const ProcessorInfo *p = processors.get(i);
      value->addRow();
      value->set(0, p->handle);
      value->set(1, _T("Central Processor"));
      value->set(2, _T("Power"));
      value->set(3, p->model);
      value->set(4, p->socket);
      value->set(5, 1);
      value->set(6, p->threads);
      value->set(7, p->speed);
      value->set(8, p->speed);
      value->set(9, _T("IBM"));
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.MemoryDevices list
 */
LONG H_HardwareMemoryDeviceList(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<MemoryDeviceInfo> devices;
   if (!ReadMemoryDevices(&devices))
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < devices.size(); i++)
      value->add(devices.get(i)->handle);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.MemoryDevices table
 */
LONG H_HardwareMemoryDeviceTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<MemoryDeviceInfo> devices;
   if (!ReadMemoryDevices(&devices))
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("HANDLE"), DCI_DT_INT, _T("Handle"), true);
   value->addColumn(_T("LOCATION"), DCI_DT_STRING, _T("Location"));
   value->addColumn(_T("BANK"), DCI_DT_STRING, _T("Bank"));
   value->addColumn(_T("FORM_FACTOR"), DCI_DT_STRING, _T("Form factor"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("SIZE"), DCI_DT_UINT64, _T("Size"));
   value->addColumn(_T("MAX_SPEED"), DCI_DT_UINT64, _T("Max Speed"));
   value->addColumn(_T("CONF_SPEED"), DCI_DT_UINT64, _T("Configured Speed"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("PART_NUMBER"), DCI_DT_STRING, _T("Part Number"));
   value->addColumn(_T("SERIAL_NUMBER"), DCI_DT_STRING, _T("Serial Number"));

   for(int i = 0; i < devices.size(); i++)
   {
      const MemoryDeviceInfo *m = devices.get(i);
      value->addRow();
      value->set(0, m->handle);
      value->set(1, m->location);
      value->set(3, _T("DIMM"));
      value->set(5, m->size);
      value->set(9, m->partNumber);
      value->set(10, m->serialNumber);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.NetworkAdapters table
 */
LONG H_HardwareNetworkAdapters(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<DeviceInfo> devices;
   if (!ReadDevices(&devices))
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"), true);
   value->addColumn(_T("PRODUCT"), DCI_DT_STRING, _T("Product"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC address"));
   value->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
   value->addColumn(_T("SPEED"), DCI_DT_UINT64, _T("Speed"));
   value->addColumn(_T("AVAILABILITY"), DCI_DT_UINT, _T("Availability"));

   ObjectArray<VPDRecord> *vpd = ReadVPD(false);
   for(int i = 0; i < devices.size(); i++)
   {
      const DeviceInfo *d = devices.get(i);
      if (_tcscmp(d->deviceClass, _T("adapter")) || _tcsncmp(d->name, _T("ent"), 3))
         continue;

      uint32_t number = DeviceNumber(d->name);
      value->addRow();
      value->set(0, number);
      value->set(1, d->description);
      value->set(3, d->description);
      value->set(4, _T("Ethernet 802.3"));

      const VPDRecord *r = FindVPD(vpd, d->name);
      if (r != nullptr)
      {
         const TCHAR *v = r->get(_T("Manufacturer"));
         if (v != nullptr)
            value->set(2, v);
         v = r->get(_T("Network Address"));
         if (v != nullptr)
            value->set(5, v);
      }

      // Network interface for adapter entN is enN (or etN for IEEE 802.3 encapsulation)
      char ifName[IFNAMSIZ];
      snprintf(ifName, IFNAMSIZ, "en%u", number);
      uint32_t ifIndex = if_nametoindex(ifName);
      if (ifIndex == 0)
      {
         snprintf(ifName, IFNAMSIZ, "et%u", number);
         ifIndex = if_nametoindex(ifName);
      }
      if (ifIndex != 0)
      {
         value->set(6, ifIndex);
         value->set(7, GetInterfaceSpeed(ifName));
      }

      value->set(8, d->available ? 3 : 8);   // Running/Full Power or Off Line
   }
   delete vpd;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.StorageDevices table
 */
LONG H_HardwareStorageDevices(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<DeviceInfo> devices;
   if (!ReadDevices(&devices))
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("NUMBER"), DCI_DT_UINT, _T("Number"), true);
   value->addColumn(_T("TYPE"), DCI_DT_UINT, _T("Type"));
   value->addColumn(_T("TYPE_DESCRIPTION"), DCI_DT_STRING, _T("Type description"));
   value->addColumn(_T("BUS_TYPE"), DCI_DT_STRING, _T("Bus type"));
   value->addColumn(_T("REMOVABLE"), DCI_DT_INT, _T("Removable"));
   value->addColumn(_T("SIZE"), DCI_DT_UINT64, _T("Size"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("PRODUCT"), DCI_DT_STRING, _T("Product"));
   value->addColumn(_T("REVISION"), DCI_DT_STRING, _T("Revision"));
   value->addColumn(_T("SERIAL"), DCI_DT_STRING, _T("Serial number"));

   ObjectArray<VPDRecord> *vpd = ReadVPD(false);
   int number = 0;
   for(int i = 0; i < devices.size(); i++)
   {
      const DeviceInfo *d = devices.get(i);
      if (!d->available)
         continue;

      int type;
      const TCHAR *typeDescription;
      bool removable;
      if (!_tcscmp(d->deviceClass, _T("disk")))
      {
         type = 0;
         typeDescription = _T("Direct-access");
         removable = false;
      }
      else if (!_tcscmp(d->deviceClass, _T("cdrom")))
      {
         type = 5;
         typeDescription = _T("CD/DVD");
         removable = true;
      }
      else if (!_tcscmp(d->deviceClass, _T("tape")))
      {
         type = 1;
         typeDescription = _T("Sequential-access");
         removable = true;
      }
      else
      {
         continue;
      }

      value->addRow();
      value->set(0, number++);
      value->set(1, type);
      value->set(2, typeDescription);
      TCHAR busType[32];
      _tcslcpy(busType, d->subclass, 32);
      _tcsupr(busType);
      value->set(3, busType);
      value->set(4, removable ? 1 : 0);

      if (type == 0)
      {
         perfstat_id_t id;
         tchar_to_utf8(d->name, -1, id.name, IDENTIFIER_LENGTH - 1);
         id.name[IDENTIFIER_LENGTH - 1] = 0;
         perfstat_disk_t disk;
         if (perfstat_disk(&id, &disk, sizeof(perfstat_disk_t), 1) == 1)
            value->set(5, static_cast<uint64_t>(disk.size) * _ULL(1048576));   // size is in megabytes
      }

      const VPDRecord *r = FindVPD(vpd, d->name);
      const TCHAR *v;
      if ((r != nullptr) && ((v = r->get(_T("Manufacturer"))) != nullptr))
         value->set(6, v);
      if ((r != nullptr) && ((v = r->get(_T("Machine Type and Model"))) != nullptr))
         value->set(7, v);
      else
         value->set(7, d->description);
      if ((r != nullptr) && ((v = r->get(_T("ROS Level and ID"))) != nullptr))
         value->set(8, v);
      if ((r != nullptr) && ((v = r->get(_T("Serial Number"))) != nullptr))
         value->set(9, v);
   }
   delete vpd;
   return SYSINFO_RC_SUCCESS;
}
