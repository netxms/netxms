/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2026 Raden Solutions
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
#include <sys/socket.h>
#include <sys/sockio.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <ifaddrs.h>

/**
 * PCI device information from pciconf
 */
struct PciDeviceInfo
{
   char vendor[128];
   char device[128];
};

/**
 * Read vendor and device names of PCI devices with attached drivers (key is device name, like em0)
 */
static void ReadPciDevices(StringObjectMap<PciDeviceInfo> *devices)
{
   LineOutputProcessExecutor executor(_T("/usr/sbin/pciconf -lv"));
   if (!executor.execute() || !executor.waitForCompletion(10000))
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadPciDevices: cannot execute pciconf"));
      return;
   }

   // Output contains device line ("em0@pci0:2:0:0: class=...") followed by indented attribute lines ("    vendor = 'Intel Corporation'")
   PciDeviceInfo *curr = nullptr;
   const StringList& output = executor.getData();
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *line = output.get(i);
      if ((*line != _T(' ')) && (*line != _T('\t')))
      {
         curr = nullptr;
         const TCHAR *at = _tcschr(line, _T('@'));
         if ((at != nullptr) && _tcsncmp(line, _T("none"), 4))
         {
            curr = new PciDeviceInfo();
            memset(curr, 0, sizeof(PciDeviceInfo));
            devices->set(String(line, at - line), curr);
         }
         continue;
      }
      if (curr == nullptr)
         continue;

      const TCHAR *p = line;
      while((*p == _T(' ')) || (*p == _T('\t')))
         p++;
      char *target;
      if (!_tcsncmp(p, _T("vendor "), 7))
         target = curr->vendor;
      else if (!_tcsncmp(p, _T("device "), 7))
         target = curr->device;
      else
         continue;

      const TCHAR *start = _tcschr(p, _T('\''));
      const TCHAR *end = (start != nullptr) ? _tcsrchr(start + 1, _T('\'')) : nullptr;
      if (end == nullptr)
         continue;
      String value(start + 1, end - start - 1);
      size_t len = tchar_to_utf8(value, -1, target, 127);
      target[len] = 0;
   }
}

/**
 * Get name of device backing network interface (wlanN interfaces are backed by wireless device). Returns false
 * if interface is not backed by device (virtual interface).
 */
static bool GetInterfaceDevice(const char *ifName, char *device, size_t size, bool *wireless)
{
   *wireless = false;
   if (!strncmp(ifName, "wlan", 4) && isdigit(ifName[4]))
   {
      char name[64];
      snprintf(name, sizeof(name), "net.wlan.%s.%%parent", &ifName[4]);
      size_t len = size;
      if (sysctlbyname(name, device, &len, nullptr, 0) != 0)
         return false;
      device[std::min(len, size - 1)] = 0;   // returned string is not guaranteed to be null terminated
      *wireless = true;
      return true;
   }

   // Interface name is driver name followed by unit number, unless interface was renamed
   const char *unit = ifName + strlen(ifName);
   while((unit > ifName) && isdigit(*(unit - 1)))
      unit--;
   if ((unit == ifName) || (*unit == 0))
      return false;

   char name[128], descr[256];
   snprintf(name, sizeof(name), "dev.%.*s.%s.%%desc", static_cast<int>(unit - ifName), ifName, unit);
   size_t len = sizeof(descr);
   if (sysctlbyname(name, descr, &len, nullptr, 0) != 0)
      return false;
   strlcpy(device, ifName, size);
   return true;
}

/**
 * Handler for Hardware.NetworkAdapters table
 */
LONG H_NetworkAdaptersTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   struct ifaddrs *ifAddrList;
   if (getifaddrs(&ifAddrList) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("H_NetworkAdaptersTable: call to getifaddrs() failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   StringObjectMap<PciDeviceInfo> pciDevices(Ownership::True);
   ReadPciDevices(&pciDevices);

   value->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"), true);
   value->addColumn(_T("PRODUCT"), DCI_DT_STRING, _T("Product"));
   value->addColumn(_T("MANUFACTURER"), DCI_DT_STRING, _T("Manufacturer"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC address"));
   value->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
   value->addColumn(_T("SPEED"), DCI_DT_UINT64, _T("Speed"));
   value->addColumn(_T("AVAILABILITY"), DCI_DT_UINT, _T("Availability"));

   int sock = socket(AF_INET, SOCK_DGRAM, 0);
   uint32_t index = 0;
   for(struct ifaddrs *p = ifAddrList; p != nullptr; p = p->ifa_next)
   {
      if ((p->ifa_addr == nullptr) || (p->ifa_addr->sa_family != AF_LINK))
         continue;

      auto sdl = reinterpret_cast<struct sockaddr_dl*>(p->ifa_addr);
      if ((sdl->sdl_type != IFT_ETHER) || (sdl->sdl_alen != 6))
         continue;

      char device[64];
      bool wireless;
      if (!GetInterfaceDevice(p->ifa_name, device, sizeof(device), &wireless))
         continue;   // virtual interface

      value->addRow();
      value->set(0, index++);

      char name[128], descr[256];
      const char *unit = device + strlen(device);
      while((unit > device) && isdigit(*(unit - 1)))
         unit--;
      snprintf(name, sizeof(name), "dev.%.*s.%s.%%desc", static_cast<int>(unit - device), device, unit);
      size_t len = sizeof(descr);
      bool haveDescription = (sysctlbyname(name, descr, &len, nullptr, 0) == 0);
      if (haveDescription)
      {
         descr[std::min(len, sizeof(descr) - 1)] = 0;   // returned string is not guaranteed to be null terminated
         value->set(3, descr);
      }

      // Product and manufacturer names are taken from PCI ID database, driver provided description is used for non-PCI devices
      PciDeviceInfo *pci = pciDevices.get(String(device, -1, "UTF-8"));
      if (pci != nullptr)
      {
         value->set(1, pci->device);
         value->set(2, pci->vendor);
      }
      else if (haveDescription)
      {
         value->set(1, descr);
      }

      value->set(4, wireless ? _T("Wireless") : _T("Ethernet 802.3"));
      value->set(5, MacAddress(reinterpret_cast<BYTE*>(LLADDR(sdl)), 6).toString());
      value->set(6, static_cast<uint32_t>(sdl->sdl_index));

      uint64_t speed, maxSpeed;
      if (GetInterfaceSpeed(p->ifa_name, &speed, &maxSpeed))
         value->set(7, maxSpeed);

      // Availability codes as defined by CIM_LogicalDevice
      uint32_t availability = 2; // Unknown
      if ((p->ifa_flags & IFF_UP) == 0)
      {
         availability = 8; // Off Line
      }
      else if (sock != -1)
      {
         struct ifmediareq ifmr;
         memset(&ifmr, 0, sizeof(ifmr));
         strlcpy(ifmr.ifm_name, p->ifa_name, sizeof(ifmr.ifm_name));
         if ((ioctl(sock, SIOCGIFMEDIA, &ifmr) == 0) && (ifmr.ifm_status & IFM_AVALID))
            availability = (ifmr.ifm_status & IFM_ACTIVE) ? 3 : 19; // Running/Full Power or Not Ready
      }
      value->set(8, availability);
   }

   if (sock != -1)
      close(sock);
   freeifaddrs(ifAddrList);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get bus type from disk driver name
 */
static const TCHAR *BusTypeFromDriver(const char *driver)
{
   if (!strcmp(driver, "ada"))
      return _T("SATA");
   if (!strcmp(driver, "da") || !strcmp(driver, "cd"))
      return _T("SCSI");
   if (!strcmp(driver, "nvd") || !strcmp(driver, "nda"))
      return _T("NVMe");
   return _T("Unknown");
}

/**
 * Add storage device to table
 */
static void AddStorageDevice(Table *value, uint32_t number, const char *name, uint64_t size, const char *descr, const char *ident)
{
   char driver[32];
   const char *unit = name + strlen(name);
   while((unit > name) && isdigit(*(unit - 1)))
      unit--;
   strlcpy(driver, name, std::min(sizeof(driver), static_cast<size_t>(unit - name + 1)));

   bool cdrom = !strcmp(driver, "cd");
   value->addRow();
   value->set(0, number);
   value->set(1, cdrom ? 5 : 0);   // SCSI peripheral device type
   value->set(2, cdrom ? _T("CD-ROM") : _T("Direct-access"));
   value->set(3, BusTypeFromDriver(driver));
   value->set(4, cdrom ? 1 : 0);
   value->set(5, size);

   // SCSI devices report vendor and product separated by space, ATA and NVMe devices report model only
   if (!strcmp(driver, "da") || cdrom)
   {
      const char *space = strchr(descr, ' ');
      if (space != nullptr)
      {
         char vendor[64];
         strlcpy(vendor, descr, std::min(sizeof(vendor), static_cast<size_t>(space - descr + 1)));
         value->set(6, vendor);
         value->set(7, space + 1);
      }
      else
      {
         value->set(7, descr);
      }
   }
   else
   {
      value->set(7, descr);
   }

   if ((ident[0] != 0) && strcmp(ident, "(null)"))
      value->set(9, ident);
}

/**
 * Handler for Hardware.StorageDevices table
 */
LONG H_StorageDeviceTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   LineOutputProcessExecutor executor(_T("/sbin/geom disk list"));
   if (!executor.execute() || !executor.waitForCompletion(10000))
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("H_StorageDeviceTable: cannot execute geom"));
      return SYSINFO_RC_ERROR;
   }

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

   // Output consists of blocks starting with "Geom name: <name>" line followed by "<attribute>: <value>" lines
   char name[64] = "", descr[256] = "", ident[256] = "";
   uint64_t size = 0;
   uint32_t number = 0;
   const StringList& output = executor.getData();
   for(int i = 0; i <= output.size(); i++)
   {
      char line[512];
      if (i < output.size())
      {
         size_t len = tchar_to_utf8(output.get(i), -1, line, sizeof(line) - 1);
         line[len] = 0;
      }
      else
      {
         strcpy(line, "Geom name: ");  // flush last block
      }

      const char *p = line;
      while(*p == ' ')
         p++;

      if (!strncmp(p, "Geom name: ", 11))
      {
         if (name[0] != 0)
            AddStorageDevice(value, number++, name, size, descr, ident);
         strlcpy(name, p + 11, sizeof(name));
         TrimA(name);
         descr[0] = 0;
         ident[0] = 0;
         size = 0;
      }
      else if (!strncmp(p, "Mediasize: ", 11))
      {
         size = strtoull(p + 11, nullptr, 10);
      }
      else if (!strncmp(p, "descr: ", 7))
      {
         strlcpy(descr, p + 7, sizeof(descr));
         TrimA(descr);
      }
      else if (!strncmp(p, "ident: ", 7))
      {
         strlcpy(ident, p + 7, sizeof(ident));
         TrimA(ident);
      }
   }
   return SYSINFO_RC_SUCCESS;
}
