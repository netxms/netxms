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
** File: hardware.cpp
**
**/

#include "sunos_subagent.h"
#include <net/if.h>

// libdevinfo headers include conflicting declaration of struct uuid
// the following define will hide it
#define uuid ___uuid
#include <libdevinfo.h>
#undef uuid

#ifdef __sparc
#include <picl.h>
#include <sys/openpromio.h>
#endif

/**
 * Execute command and return its output (nullptr on failure)
 */
StringList *ExecuteCommand(const TCHAR *command)
{
   LineOutputProcessExecutor executor(command);
   if (!executor.execute())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Cannot execute command %s"), command);
      return nullptr;
   }
   if (!executor.waitForCompletion(30000))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Command %s timed out"), command);
      return nullptr;
   }
   if (executor.getExitCode() != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Command %s failed (exit code %u)"), command, executor.getExitCode());
      return nullptr;
   }
   return new StringList(executor.getData());
}

/**
 * Split line of parseable output of dladm or zoneadm. Fields are separated by colons, colons and
 * backslashes within field values are escaped with backslash.
 */
StringList SplitParseableLine(const TCHAR *line)
{
   StringList fields;
   StringBuffer field;
   for(const TCHAR *p = line; *p != 0; p++)
   {
      if ((*p == _T('\\')) && (*(p + 1) != 0))
      {
         p++;
         field.append(*p);
      }
      else if (*p == _T(':'))
      {
         fields.add(field);
         field.clear();
      }
      else
      {
         field.append(*p);
      }
   }
   fields.add(field);
   return fields;
}

/**
 * Parse link address as reported by dladm (octets without leading zeroes, like 0:10:e0:58:59:44)
 */
static MacAddress ParseLinkAddress(const TCHAR *text)
{
   BYTE bytes[16];
   size_t count = 0;
   const TCHAR *p = text;
   while((*p != 0) && (count < sizeof(bytes)))
   {
      TCHAR *eptr;
      unsigned long b = _tcstoul(p, &eptr, 16);
      if ((eptr == p) || (b > 255) || ((*eptr != 0) && (*eptr != _T(':'))))
         return MacAddress();
      bytes[count++] = static_cast<BYTE>(b);
      p = (*eptr == _T(':')) ? eptr + 1 : eptr;
   }
   return (count > 0) ? MacAddress(bytes, count) : MacAddress();
}

/**
 * Physical data link
 */
struct PhysicalLink
{
   TCHAR name[64];
   TCHAR media[32];
   TCHAR state[32];
   TCHAR device[64];
   TCHAR location[128];
   MacAddress macAddress;
   uint64_t speed;   // Mbps
};

/**
 * Handler for Hardware.NetworkAdapters table (physical data links)
 */
LONG H_NetworkAdaptersTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StringList *output = ExecuteCommand(_T("['/usr/sbin/dladm','show-phys','-p','-o','link,media,state,speed,device']"));
   if (output == nullptr)
      return SYSINFO_RC_ERROR;

   ObjectArray<PhysicalLink> links(16, 16, Ownership::True);
   for(int i = 0; i < output->size(); i++)
   {
      StringList fields = SplitParseableLine(output->get(i));
      if (fields.size() < 5)
         continue;
      auto link = new PhysicalLink();
      _tcslcpy(link->name, fields.get(0), 64);
      _tcslcpy(link->media, fields.get(1), 32);
      _tcslcpy(link->state, fields.get(2), 32);
      link->speed = _tcstoull(fields.get(3), nullptr, 10);
      _tcslcpy(link->device, fields.get(4), 64);
      links.add(link);
   }
   delete output;

   // Locations and MAC addresses are reported only by separate invocations
   output = ExecuteCommand(_T("['/usr/sbin/dladm','show-phys','-L','-p','-o','link,loc']"));
   if (output != nullptr)
   {
      for(int i = 0; i < output->size(); i++)
      {
         StringList fields = SplitParseableLine(output->get(i));
         if (fields.size() < 2)
            continue;
         for(int j = 0; j < links.size(); j++)
         {
            if (!_tcscmp(links.get(j)->name, fields.get(0)))
            {
               _tcslcpy(links.get(j)->location, fields.get(1), 128);
               break;
            }
         }
      }
      delete output;
   }

   output = ExecuteCommand(_T("['/usr/sbin/dladm','show-phys','-m','-p','-o','link,address']"));
   if (output != nullptr)
   {
      for(int i = 0; i < output->size(); i++)
      {
         StringList fields = SplitParseableLine(output->get(i));
         if (fields.size() < 2)
            continue;
         for(int j = 0; j < links.size(); j++)
         {
            if (!_tcscmp(links.get(j)->name, fields.get(0)))
            {
               links.get(j)->macAddress = ParseLinkAddress(fields.get(1));
               break;
            }
         }
      }
      delete output;
   }

   value->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"), true);
   value->addColumn(_T("PRODUCT"), DCI_DT_STRING, _T("Product"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC address"));
   value->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
   value->addColumn(_T("SPEED"), DCI_DT_UINT64, _T("Speed"));
   value->addColumn(_T("AVAILABILITY"), DCI_DT_UINT, _T("Availability"));

   for(int i = 0; i < links.size(); i++)
   {
      PhysicalLink *link = links.get(i);
      value->addRow();
      value->set(0, i);
      value->set(1, link->device);
      if (link->location[0] != 0)
      {
         TCHAR description[256];
         _sntprintf(description, 256, _T("%s (%s)"), link->name, link->location);
         value->set(3, description);
      }
      else
      {
         value->set(3, link->name);
      }
      value->set(4, !_tcsicmp(link->media, _T("Ethernet")) ? _T("Ethernet 802.3") : link->media);
      if (link->macAddress.isValid())
         value->set(5, link->macAddress.toString());

      char ifName[64];
      tchar_to_utf8(link->name, -1, ifName, sizeof(ifName));
      ifName[sizeof(ifName) - 1] = 0;
      value->set(6, if_nametoindex(ifName));   // 0 if link has no IP interface

      value->set(7, link->speed * 1000000);
      if (!_tcscmp(link->state, _T("up")))
         value->set(8, 3); // Running/Full Power
      else if (!_tcscmp(link->state, _T("down")))
         value->set(8, 19); // Not Ready
      else
         value->set(8, 2); // Unknown
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Storage device information from error statistics kstat (same source as "iostat -En")
 */
struct StorageDevice
{
   char driver[KSTAT_STRLEN];
   int instance;
   char vendor[64];
   char product[64];
   char revision[64];
   char serial[64];
   uint64_t size;
};

/**
 * Get string value of named kstat
 */
static void GetKStatString(kstat_t *kp, const char *name, char *buffer, size_t size)
{
   buffer[0] = 0;
   auto kn = static_cast<kstat_named_t*>(kstat_data_lookup(kp, const_cast<char*>(name)));
   if (kn == nullptr)
      return;
   if (kn->data_type == KSTAT_DATA_STRING)
   {
      if (KSTAT_NAMED_STR_PTR(kn) != nullptr)
         strlcpy(buffer, KSTAT_NAMED_STR_PTR(kn), size);
   }
   else if (kn->data_type == KSTAT_DATA_CHAR)
   {
      size_t len = strnlen(kn->value.c, sizeof(kn->value.c));
      if (len >= size)
         len = size - 1;
      memcpy(buffer, kn->value.c, len);
      buffer[len] = 0;
   }
   TrimA(buffer);
}

/**
 * Get numeric value of named kstat
 */
static uint64_t GetKStatNumber(kstat_t *kp, const char *name)
{
   auto kn = static_cast<kstat_named_t*>(kstat_data_lookup(kp, const_cast<char*>(name)));
   if (kn == nullptr)
      return 0;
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
 * Read storage devices from device error kstats (module "<driver>err", name "<driver><instance>,err")
 */
static void ReadStorageDevices(StructArray<StorageDevice> *devices)
{
   kstat_lock();
   kstat_ctl_t *kc = GetSharedKStatHandle();
   if (kc != nullptr)
   {
      for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
      {
         if ((kp->ks_type != KSTAT_TYPE_NAMED) || strcmp(kp->ks_class, "device_error"))
            continue;

         // Module name is driver name followed by "err"
         size_t len = strlen(kp->ks_module);
         if ((len <= 3) || strcmp(&kp->ks_module[len - 3], "err"))
            continue;

         if (kstat_read(kc, kp, nullptr) == -1)
            continue;

         StorageDevice *d = devices->addPlaceholder();
         memset(d, 0, sizeof(StorageDevice));
         memcpy(d->driver, kp->ks_module, len - 3);
         d->instance = kp->ks_instance;
         GetKStatString(kp, "Vendor", d->vendor, sizeof(d->vendor));
         GetKStatString(kp, "Product", d->product, sizeof(d->product));
         GetKStatString(kp, "Revision", d->revision, sizeof(d->revision));
         GetKStatString(kp, "Serial No", d->serial, sizeof(d->serial));
         d->size = GetKStatNumber(kp, "Size");
      }
   }
   kstat_unlock();
}

/**
 * Find device node by driver name and instance
 */
static di_node_t FindDeviceNode(di_node_t root, const char *driver, int instance)
{
   for(di_node_t node = di_drv_first_node(driver, root); node != DI_NODE_NIL; node = di_drv_next_node(node))
   {
      if (di_instance(node) == instance)
         return node;
   }
   return DI_NODE_NIL;
}

/**
 * Get bus type of storage device from drivers of device and its parent nodes
 */
static const TCHAR *GetStorageBusType(di_node_t node)
{
   const char *driver = di_driver_name(node);
   if ((driver != nullptr) && !strcmp(driver, "vdc"))
      return _T("Virtual");

   for(di_node_t parent = di_parent_node(node); parent != DI_NODE_NIL; parent = di_parent_node(parent))
   {
      driver = di_driver_name(parent);
      if (driver == nullptr)
         continue;
      if (strstr(driver, "usb") != nullptr)
         return _T("USB");
      if (!strcmp(driver, "ahci") || !strcmp(driver, "nv_sata") || !strcmp(driver, "si3124") || !strcmp(driver, "marvell88sx"))
         return _T("SATA");
      if (!strncmp(driver, "mpt_sas", 7) || !strcmp(driver, "pmcs") || !strcmp(driver, "lmrc") || !strcmp(driver, "mr_sas"))
         return _T("SAS");
      if (!strcmp(driver, "fp") || !strcmp(driver, "fcp") || !strcmp(driver, "emlxs") || !strcmp(driver, "qlc"))
         return _T("Fibre Channel");
      if (!strcmp(driver, "iscsi"))
         return _T("iSCSI");
      if (!strcmp(driver, "nvme"))
         return _T("NVMe");
   }
   return _T("SCSI");
}

/**
 * Get description for SCSI peripheral device type
 */
static const TCHAR *GetStorageTypeDescription(int type)
{
   switch(type)
   {
      case 0:
         return _T("Direct-access");
      case 1:
         return _T("Sequential-access");
      case 5:
         return _T("CD/DVD");
      case 7:
         return _T("Optical memory");
      case 8:
         return _T("Medium changer");
      case 0x0C:
         return _T("Storage array controller");
      case 0x0D:
         return _T("Enclosure services");
      default:
         return _T("Unknown");
   }
}

/**
 * Handler for Hardware.StorageDevices table
 */
LONG H_StorageDevicesTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<StorageDevice> devices;
   ReadStorageDevices(&devices);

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

   di_node_t root = di_init("/", DINFOSUBTREE | DINFOPROP);
   if (root == DI_NODE_NIL)
      nxlog_debug_tag(DEBUG_TAG, 5, _T("H_StorageDevicesTable: di_init failed (%s)"), _tcserror(errno));

   for(int i = 0; i < devices.size(); i++)
   {
      StorageDevice *d = devices.get(i);

      int type = 0;
      bool removable = false;
      const TCHAR *busType = _T("SCSI");
      di_node_t node = (root != DI_NODE_NIL) ? FindDeviceNode(root, d->driver, d->instance) : DI_NODE_NIL;
      if (node != DI_NODE_NIL)
      {
         int *ints;
         if (di_prop_lookup_ints(DDI_DEV_T_ANY, node, "inquiry-device-type", &ints) > 0)
            type = ints[0];
         removable = (di_prop_lookup_ints(DDI_DEV_T_ANY, node, "removable-media", &ints) >= 0);
         busType = GetStorageBusType(node);
      }

      value->addRow();
      value->set(0, i);
      value->set(1, type);
      value->set(2, GetStorageTypeDescription(type));
      value->set(3, busType);
      value->set(4, removable ? 1 : 0);
      value->set(5, d->size);
      value->set(6, d->vendor);
      value->set(7, d->product);
      value->set(8, d->revision);
      value->set(9, d->serial);
   }

   if (root != DI_NODE_NIL)
      di_fini(root);
   return SYSINFO_RC_SUCCESS;
}

#ifdef __sparc

/**
 * Physical processor (chip)
 */
struct ProcessorInfo
{
   int chipId;
   char brand[64];
   IntegerArray<int> cores;
   uint32_t threads;
   uint64_t maxSpeed;   // MHz
   uint64_t currSpeed;  // MHz

   ProcessorInfo(int _chipId, const char *_brand) : cores(16, 16)
   {
      chipId = _chipId;
      strlcpy(brand, _brand, sizeof(brand));
      threads = 0;
      maxSpeed = 0;
      currSpeed = 0;
   }
};

/**
 * Read physical processors from cpu_info kstats
 */
static void ReadProcessors(ObjectArray<ProcessorInfo> *processors)
{
   kstat_lock();
   kstat_ctl_t *kc = GetSharedKStatHandle();
   if (kc != nullptr)
   {
      for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
      {
         if ((kp->ks_type != KSTAT_TYPE_NAMED) || strcmp(kp->ks_module, "cpu_info"))
            continue;
         if (kstat_read(kc, kp, nullptr) == -1)
            continue;

         int chipId = static_cast<int>(GetKStatNumber(kp, "chip_id"));
         ProcessorInfo *p = nullptr;
         for(int i = 0; i < processors->size(); i++)
         {
            if (processors->get(i)->chipId == chipId)
            {
               p = processors->get(i);
               break;
            }
         }
         if (p == nullptr)
         {
            char brand[64];
            GetKStatString(kp, "brand", brand, sizeof(brand));
            p = new ProcessorInfo(chipId, brand);
            processors->add(p);
         }

         p->threads++;
         int coreId = static_cast<int>(GetKStatNumber(kp, "core_id"));
         if (!p->cores.contains(coreId))
            p->cores.add(coreId);
         uint64_t speed = GetKStatNumber(kp, "clock_MHz");
         if (speed > p->maxSpeed)
            p->maxSpeed = speed;
         speed = GetKStatNumber(kp, "current_clock_Hz") / 1000000;
         if (speed > p->currSpeed)
            p->currSpeed = speed;
      }
   }
   kstat_unlock();
}

/**
 * Get processor manufacturer from brand
 */
static const TCHAR *GetProcessorManufacturer(const char *brand)
{
   if (!strncmp(brand, "SPARC64", 7))
      return _T("Fujitsu");
   if (!strncmp(brand, "UltraSPARC", 10))
      return _T("Sun Microsystems");
   return _T("Oracle");
}

/**
 * Handler for Hardware.Processors list
 */
LONG H_ProcessorsList(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<ProcessorInfo> processors(4, 4, Ownership::True);
   ReadProcessors(&processors);
   for(int i = 0; i < processors.size(); i++)
      value->add(processors.get(i)->chipId);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.Processors table
 */
LONG H_ProcessorsTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<ProcessorInfo> processors(4, 4, Ownership::True);
   ReadProcessors(&processors);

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
      ProcessorInfo *p = processors.get(i);
      value->addRow();
      value->set(0, p->chipId);
      value->set(1, _T("Central Processor"));
      value->set(2, _T("SPARC"));
      value->set(3, p->brand);
      value->set(5, static_cast<uint32_t>(p->cores.size()));
      value->set(6, p->threads);
      value->set(7, p->maxSpeed);
      value->set(8, p->currSpeed);
      value->set(9, GetProcessorManufacturer(p->brand));
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Memory module
 */
struct MemoryModule
{
   char location[256];
   int bank;
   uint64_t size;
};

/**
 * PICL access lock (client library keeps connection to daemon in global state)
 */
static Mutex s_piclLock(MutexType::FAST);

/**
 * Read integer property of PICL node
 */
static bool ReadPICLInteger(picl_nodehdl_t node, const char *name, uint64_t *value)
{
   picl_propinfo_t info;
   picl_prophdl_t prop;
   if (picl_get_propinfo_by_name(node, name, &info, &prop) != PICL_SUCCESS)
      return false;
   if (((info.type != PICL_PTYPE_UNSIGNED_INT) && (info.type != PICL_PTYPE_INT)) || (info.size > sizeof(uint64_t)))
      return false;

   union
   {
      uint8_t u8;
      uint16_t u16;
      uint32_t u32;
      uint64_t u64;
   } v;
   if (picl_get_propval(prop, &v, info.size) != PICL_SUCCESS)
      return false;
   switch(info.size)
   {
      case 1:
         *value = v.u8;
         return true;
      case 2:
         *value = v.u16;
         return true;
      case 4:
         *value = v.u32;
         return true;
      case 8:
         *value = v.u64;
         return true;
      default:
         return false;
   }
}

/**
 * Callback for memory bank walk. Size of each module in bank is bank size divided by number of modules.
 */
static int MemoryBankCallback(picl_nodehdl_t bank, void *context)
{
   auto modules = static_cast<StructArray<MemoryModule>*>(context);

   uint64_t bankSize = 0, bankId = 0;
   ReadPICLInteger(bank, "Size", &bankSize);
   ReadPICLInteger(bank, "ID", &bankId);

   int first = modules->size();
   picl_nodehdl_t node;
   int rc = picl_get_propval_by_name(bank, PICL_PROP_CHILD, &node, sizeof(node));
   while(rc == PICL_SUCCESS)
   {
      char className[PICL_CLASSNAMELEN_MAX];
      if ((picl_get_propval_by_name(node, PICL_PROP_CLASSNAME, className, sizeof(className)) == PICL_SUCCESS) && !strcmp(className, "memory-module"))
      {
         MemoryModule *m = modules->addPlaceholder();
         memset(m, 0, sizeof(MemoryModule));
         if (picl_get_propval_by_name(node, "nac", m->location, sizeof(m->location)) != PICL_SUCCESS)
            picl_get_propval_by_name(node, "Label", m->location, sizeof(m->location));
         m->bank = static_cast<int>(bankId);
      }
      rc = picl_get_propval_by_name(node, PICL_PROP_PEER, &node, sizeof(node));
   }

   int count = modules->size() - first;
   for(int i = first; i < modules->size(); i++)
      modules->get(i)->size = bankSize / count;
   return PICL_WALK_CONTINUE;
}

/**
 * Walk all PICL nodes of given class
 */
static bool WalkPICLTree(const char *className, void *context, int (*callback)(picl_nodehdl_t, void*))
{
   LockGuard lockGuard(s_piclLock);
   int rc = picl_initialize();
   if (rc != PICL_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("WalkPICLTree(%hs): picl_initialize failed (%hs)"), className, picl_strerror(rc));
      return false;
   }

   picl_nodehdl_t root;
   rc = picl_get_root(&root);
   if (rc == PICL_SUCCESS)
      rc = picl_walk_tree_by_class(root, const_cast<char*>(className), context, callback);
   if (rc != PICL_SUCCESS)
      nxlog_debug_tag(DEBUG_TAG, 5, _T("WalkPICLTree(%hs): PICL tree walk failed (%hs)"), className, picl_strerror(rc));

   picl_shutdown();
   return rc == PICL_SUCCESS;
}

/**
 * Read memory modules from PICL
 */
static bool ReadMemoryModules(StructArray<MemoryModule> *modules)
{
   return WalkPICLTree("memory-bank", modules, MemoryBankCallback);
}

/**
 * CPU cache size query
 */
struct CpuCacheSizeQuery
{
   uint64_t cpuId;
   uint64_t size;
   bool found;
};

/**
 * Callback for CPU walk. Size of last level cache is reported (same as "cache size" in /proc/cpuinfo on Linux).
 */
static int CpuCacheSizeCallback(picl_nodehdl_t node, void *context)
{
   auto query = static_cast<CpuCacheSizeQuery*>(context);
   uint64_t id;
   if (!ReadPICLInteger(node, "ID", &id) || (id != query->cpuId))
      return PICL_WALK_CONTINUE;

   query->found = true;
   static const char *properties[] = { "l3-cache-size", "l2-cache-size", "l1-dcache-size" };
   for(const char *p : properties)
      if (ReadPICLInteger(node, p, &query->size))
         break;
   return PICL_WALK_TERMINATE;
}

/**
 * Handler for System.CPU.CacheSize(*) (in kilobytes)
 */
LONG H_CpuCacheSize(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[32] = "";
   AgentGetParameterArgA(param, 1, buffer, sizeof(buffer));
   char *eptr;
   long instance = strtol(buffer, &eptr, 10);
   if ((buffer[0] == 0) || (*eptr != 0) || (instance < 0))
      return SYSINFO_RC_UNSUPPORTED;

   CpuCacheSizeQuery query;
   query.cpuId = static_cast<uint64_t>(instance);
   query.size = 0;
   query.found = false;
   if (!WalkPICLTree("cpu", &query, CpuCacheSizeCallback))
      return SYSINFO_RC_ERROR;
   if (!query.found)
      return SYSINFO_RC_NO_SUCH_INSTANCE;
   if (query.size == 0)
      return SYSINFO_RC_UNSUPPORTED;
   ret_uint(value, static_cast<uint32_t>(query.size / 1024));
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.MemoryDevices list
 */
LONG H_MemoryDevicesList(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<MemoryModule> modules;
   if (!ReadMemoryModules(&modules))
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < modules.size(); i++)
      value->add(i);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.MemoryDevices table
 */
LONG H_MemoryDevicesTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<MemoryModule> modules;
   if (!ReadMemoryModules(&modules))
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

   for(int i = 0; i < modules.size(); i++)
   {
      MemoryModule *m = modules.get(i);
      value->addRow();
      value->set(0, i);
      value->set(1, m->location);
      TCHAR bank[32];
      _sntprintf(bank, 32, _T("Bank %d"), m->bank);
      value->set(2, bank);
      value->set(3, _T("DIMM"));
      value->set(5, m->size);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.BIOS.* parameters (OpenBoot PROM version, for example "OBP 4.38.16 2018/11/28 07:24")
 */
LONG H_BIOSInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int fd = open("/dev/openprom", O_RDONLY);
   if (fd == -1)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("H_BIOSInfo: cannot open /dev/openprom (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   union
   {
      struct openpromio opp;
      char buffer[sizeof(uint_t) + 256];
   } data;
   memset(&data, 0, sizeof(data));
   data.opp.oprom_size = 255;
   int rc = ioctl(fd, OPROMGETVERSION, &data);
   close(fd);
   if (rc != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("H_BIOSInfo: OPROMGETVERSION failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   // Version string is "<name> <version> <date> <time>"
   char *version = data.opp.oprom_array;
   char *date = strchr(version, ' ');
   if (date != nullptr)
      date = strchr(date + 1, ' ');
   if (date != nullptr)
      *date++ = 0;

   if (*arg == 'V')
   {
      ret_mbstring(value, version);
      return SYSINFO_RC_SUCCESS;
   }

   // Date is reported in the same format as in SMBIOS (MM/DD/YYYY)
   int year, month, day;
   if ((date == nullptr) || (sscanf(date, "%d/%d/%d", &year, &month, &day) != 3))
      return SYSINFO_RC_UNSUPPORTED;
   _sntprintf(value, MAX_RESULT_LENGTH, _T("%02d/%02d/%04d"), month, day, year);
   return SYSINFO_RC_SUCCESS;
}

#endif
