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
** File: net.cpp
**
**/

#include "sunos_subagent.h"
#include <net/if.h>
#include <net/if_dl.h>
#include <sys/sockio.h>
#include <sys/dlpi.h>
#include <stropts.h>
#include <poll.h>
#include <sys/tihdr.h>
#include <inet/mib2.h>
#include <libdlpi.h>
#include <initializer_list>

#ifndef LIFC_ALLZONES
#define LIFC_ALLZONES 0
#endif

/**
 * MAC address length
 */
#ifndef MAC_ADDR_LENGTH
#define MAC_ADDR_LENGTH 6
#endif

/**
 * Timeout for STREAMS MIB2 responses (milliseconds)
 */
#define MIB2_TIMEOUT    5000

/**
 * Get list of logical interfaces for given address family (AF_INET, AF_INET6, or AF_UNSPEC for both).
 * Returns number of entries or -1 on error. Caller must free returned buffer with MemFree.
 */
static int GetLogicalInterfaces(int family, bool allZones, struct lifreq **buffer)
{
   int fd = socket(AF_INET, SOCK_DGRAM, 0);
   if (fd < 0)
      return -1;

   int count = -1;
   struct lifnum ln;
   ln.lifn_family = family;
   ln.lifn_flags = allZones ? LIFC_ALLZONES : 0;
   if (ioctl(fd, SIOCGLIFNUM, &ln) == 0)
   {
      // Allow for interfaces added between two ioctl calls
      int allocated = ln.lifn_count + 8;
      struct lifconf lc;
      lc.lifc_family = family;
      lc.lifc_flags = allZones ? LIFC_ALLZONES : 0;
      lc.lifc_len = sizeof(struct lifreq) * allocated;
      lc.lifc_buf = static_cast<caddr_t>(MemAlloc(lc.lifc_len));
      if (ioctl(fd, SIOCGLIFCONF, &lc) == 0)
      {
         count = lc.lifc_len / sizeof(struct lifreq);
         *buffer = lc.lifc_req;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("GetLogicalInterfaces: SIOCGLIFCONF failed (%s)"), _tcserror(errno));
         MemFree(lc.lifc_buf);
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("GetLogicalInterfaces: SIOCGLIFNUM failed (%s)"), _tcserror(errno));
   }
   close(fd);
   return count;
}

/**
 * Get physical interface name from logical interface name (strip ":N" suffix)
 */
static void GetPhysicalInterfaceName(const char *name, char *physName)
{
   strlcpy(physName, name, LIFNAMSIZ);
   char *p = strchr(physName, ':');
   if (p != nullptr)
      *p = 0;
}

/**
 * Convert DLPI MAC type (as reported in sockaddr_dl.sdl_type) to SNMP interface type
 */
static int InterfaceTypeFromDLPIType(int dlType)
{
   switch(dlType)
   {
      case DL_CSMACD:
      case DL_ETHER:
      case DL_100VG:
      case DL_ETH_CSMA:
      case DL_100BT:
         return 6;   // ethernetCsmacd
      case DL_TPR:
         return 9;   // iso88025TokenRing
      case DL_FDDI:
         return 15;  // fddi
      case DL_ATM:
      case DL_IPATM:
         return 37;  // atm
      case DL_IB:
         return 199; // infiniband
      case DL_LOOP:
         return 24;  // softwareLoopback
      default:
         return 1;   // other
   }
}

/**
 * Get MAC address and interface type for given interface. MAC address is read with SIOCGLIFHWADDR,
 * which does not require additional privileges (unlike DLPI access).
 */
static void GetInterfaceHardwareInfo(int fd, const char *name, uint64_t flags, BYTE *macAddr, int *ifType)
{
   memset(macAddr, 0, MAC_ADDR_LENGTH);

   if (flags & IFF_LOOPBACK)
   {
      *ifType = 24;
      return;
   }

   struct lifreq rq;
   memset(&rq, 0, sizeof(rq));
   GetPhysicalInterfaceName(name, rq.lifr_name);
   if (ioctl(fd, SIOCGLIFHWADDR, &rq) == 0)
   {
      struct sockaddr_dl *sdl = reinterpret_cast<struct sockaddr_dl*>(&rq.lifr_addr);
      if (sdl->sdl_alen == MAC_ADDR_LENGTH)
         memcpy(macAddr, LLADDR(sdl), MAC_ADDR_LENGTH);
      *ifType = InterfaceTypeFromDLPIType(sdl->sdl_type);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("GetInterfaceHardwareInfo: SIOCGLIFHWADDR failed for %hs (%s)"), rq.lifr_name, _tcserror(errno));
      *ifType = (flags & IFF_POINTOPOINT) ? 131 : 1; // tunnel / other
   }
}

/**
 * Resolve interface index to name. Uses if_indextoname if agent runs in global zone and
 * searches logical interfaces of the zone otherwise.
 */
static bool IfIndexToName(int ifIndex, char *ifName)
{
   if (g_flags & SF_GLOBAL_ZONE)
      return if_indextoname(ifIndex, ifName) != nullptr;

   char baseIfName[IF_NAMESIZE];
   if (if_indextoname(ifIndex, baseIfName) == nullptr)
      return false;
   size_t baseIfNameLen = strlen(baseIfName);

   struct lifreq *ifList;
   int count = GetLogicalInterfaces(AF_UNSPEC, false, &ifList);
   if (count < 0)
      return false;

   bool success = false;
   for (int i = 0; i < count; i++)
   {
      if (!strncmp(baseIfName, ifList[i].lifr_name, baseIfNameLen) &&
          ((ifList[i].lifr_name[baseIfNameLen] == ':') || (ifList[i].lifr_name[baseIfNameLen] == 0)))
      {
         strlcpy(ifName, ifList[i].lifr_name, IF_NAMESIZE);
         success = true;
         break;
      }
   }
   MemFree(ifList);
   return success;
}

/**
 * Get interface name from metric argument (interface name or index)
 */
static bool GetInterfaceNameFromArgument(const TCHAR *param, char *ifName)
{
   if (!AgentGetParameterArgA(param, 1, ifName, LIFNAMSIZ) || (ifName[0] == 0))
      return false;

   char *eptr;
   int ifIndex = static_cast<int>(strtol(ifName, &eptr, 10));
   if (*eptr == 0)
   {
      if (!IfIndexToName(ifIndex, ifName))
      {
         nxlog_debug_tag(DEBUG_TAG, 7, _T("GetInterfaceNameFromArgument: cannot resolve interface index %d"), ifIndex);
         return false;
      }
   }
   return true;
}

/**
 * Callback for dlpi_walk
 */
static boolean_t AddDataLinkName(const char *name, void *context)
{
   StringList *list = static_cast<StringList*>(context);
#ifdef UNICODE
   WCHAR wname[DLPI_LINKNAME_MAX];
   mb_to_wchar(name, -1, wname, DLPI_LINKNAME_MAX);
   wname[DLPI_LINKNAME_MAX - 1] = 0;
   if (!list->contains(wname))
      list->add(wname);
#else
   if (!list->contains(name))
      list->add(name);
#endif
   return static_cast<boolean_t>(0);  // continue walk
}

/**
 * Interface names list
 */
LONG H_NetIfNames(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   struct lifreq *ifList;
   int count = GetLogicalInterfaces(AF_UNSPEC, (g_flags & SF_IF_ALL_ZONES) != 0, &ifList);
   if (count < 0)
      return SYSINFO_RC_ERROR;

   for (int i = 0; i < count; i++)
   {
#ifdef UNICODE
      WCHAR name[LIFNAMSIZ];
      mb_to_wchar(ifList[i].lifr_name, -1, name, LIFNAMSIZ);
      name[LIFNAMSIZ - 1] = 0;
#else
      const char *name = ifList[i].lifr_name;
#endif
      if (!value->contains(name))
         value->add(name);
   }
   MemFree(ifList);

   // Add data links without IP interfaces
   if (g_flags & SF_GLOBAL_ZONE)
      dlpi_walk(AddDataLinkName, value, 0);

   return SYSINFO_RC_SUCCESS;
}

/**
 * Get prefix length for logical interface
 */
static int GetPrefixLength(int fd, const char *name, int family)
{
   struct lifreq rq;
   memset(&rq, 0, sizeof(rq));
   strlcpy(rq.lifr_name, name, LIFNAMSIZ);
   if (ioctl(fd, SIOCGLIFNETMASK, &rq) != 0)
      return (family == AF_INET) ? 32 : 128;
   InetAddress mask = InetAddress::createFromSockaddr(reinterpret_cast<struct sockaddr*>(&rq.lifr_addr));
   if (family == AF_INET)
      return BitsInMask(mask.getAddressV4());
   return BitsInMask(mask.getAddressV6(), 16);
}

/**
 * Address of IP interface
 */
struct InterfaceAddress
{
   char name[LIFNAMSIZ];   // logical interface name
   InetAddress address;
   InetAddress peer;
   uint32_t mtu;
};

/**
 * IP interface (all logical interfaces with same index)
 */
struct InterfaceInfo
{
   int index;
   char name[LIFNAMSIZ];   // first logical interface name
   int type;
   uint32_t mtu;
   BYTE macAddr[MAC_ADDR_LENGTH];
   ObjectArray<InterfaceAddress> addresses;

   InterfaceInfo(int _index, const char *_name, int _type, uint32_t _mtu, const BYTE *_macAddr) : addresses(4, 4, Ownership::True)
   {
      index = _index;
      strlcpy(name, _name, LIFNAMSIZ);
      type = _type;
      mtu = _mtu;
      memcpy(macAddr, _macAddr, MAC_ADDR_LENGTH);
   }
};

/**
 * Get list of IP interfaces. Interfaces plumbed without address are included with empty address list.
 */
static ObjectArray<InterfaceInfo> *GetInterfaces(bool includeIPv6)
{
   struct lifreq *ifList;
   int count = GetLogicalInterfaces(AF_UNSPEC, (g_flags & SF_IF_ALL_ZONES) != 0, &ifList);
   if (count < 0)
      return nullptr;

   auto interfaces = new ObjectArray<InterfaceInfo>(16, 16, Ownership::True);
   int fd4 = socket(AF_INET, SOCK_DGRAM, 0);
   int fd6 = socket(AF_INET6, SOCK_DGRAM, 0);
   for (int i = 0; i < count; i++)
   {
      struct lifreq *ifr = &ifList[i];
      int family = ifr->lifr_addr.ss_family;
      if ((family != AF_INET) && ((family != AF_INET6) || !includeIPv6))
         continue;

      int fd = (family == AF_INET) ? fd4 : fd6;
      if (fd < 0)
         continue;

      struct lifreq rq;
      memset(&rq, 0, sizeof(rq));
      strlcpy(rq.lifr_name, ifr->lifr_name, LIFNAMSIZ);
      if (ioctl(fd, SIOCGLIFINDEX, &rq) != 0)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("GetInterfaces: SIOCGLIFINDEX failed for %hs (%s)"), ifr->lifr_name, _tcserror(errno));
         continue;
      }
      int ifIndex = rq.lifr_index;

      uint64_t flags = 0;
      if (ioctl(fd, SIOCGLIFFLAGS, &rq) == 0)
         flags = rq.lifr_flags;

      uint32_t mtu = 0;
      if (ioctl(fd, SIOCGLIFMTU, &rq) == 0)
         mtu = rq.lifr_mtu;

      InterfaceInfo *iface = nullptr;
      for(int j = 0; j < interfaces->size(); j++)
      {
         if (interfaces->get(j)->index == ifIndex)
         {
            iface = interfaces->get(j);
            break;
         }
      }
      if (iface == nullptr)
      {
         BYTE macAddr[MAC_ADDR_LENGTH];
         int ifType;
         GetInterfaceHardwareInfo(fd, ifr->lifr_name, flags, macAddr, &ifType);
         iface = new InterfaceInfo(ifIndex, ifr->lifr_name, ifType, mtu, macAddr);
         interfaces->add(iface);
      }

      // Interfaces plumbed without address have unspecified address
      InetAddress addr = InetAddress::createFromSockaddr(reinterpret_cast<struct sockaddr*>(&ifr->lifr_addr));
      if (!addr.isValid() || addr.isAnyLocal())
         continue;
      addr.setMaskBits(GetPrefixLength(fd, ifr->lifr_name, family));

      auto ia = new InterfaceAddress();
      strlcpy(ia->name, ifr->lifr_name, LIFNAMSIZ);
      ia->address = addr;
      ia->mtu = mtu;
      if ((flags & IFF_POINTOPOINT) && (ioctl(fd, SIOCGLIFDSTADDR, &rq) == 0))
         ia->peer = InetAddress::createFromSockaddr(reinterpret_cast<struct sockaddr*>(&rq.lifr_addr));
      iface->addresses.add(ia);
   }

   if (fd4 >= 0)
      close(fd4);
   if (fd6 >= 0)
      close(fd6);
   MemFree(ifList);
   return interfaces;
}

/**
 * Interface list
 */
LONG H_NetIfList(const TCHAR *pszParam, const TCHAR *pArg, StringList *pValue, AbstractCommSession *session)
{
   ObjectArray<InterfaceInfo> *interfaces = GetInterfaces((session == nullptr) || session->isIPv6Aware());
   if (interfaces == nullptr)
      return SYSINFO_RC_ERROR;

   for(int i = 0; i < interfaces->size(); i++)
   {
      InterfaceInfo *iface = interfaces->get(i);
      TCHAR macAddrText[32], line[256];
      BinToStr(iface->macAddr, MAC_ADDR_LENGTH, macAddrText);
      if (iface->addresses.isEmpty())
      {
         _sntprintf(line, 256, _T("%d 0.0.0.0/0 %d(%u) %s %hs"), iface->index, iface->type, iface->mtu, macAddrText, iface->name);
         pValue->add(line);
         continue;
      }
      for(int j = 0; j < iface->addresses.size(); j++)
      {
         InterfaceAddress *ia = iface->addresses.get(j);
         TCHAR ipAddrText[64];
         _sntprintf(line, 256, _T("%d %s/%d %d(%u) %s %hs"), iface->index, ia->address.toString(ipAddrText),
               ia->address.getMaskBits(), iface->type, ia->mtu, macAddrText, ia->name);
         pValue->add(line);
      }
   }
   delete interfaces;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Read kstat for given network interface. Data links on Solaris 11 are exposed as link:0:<name>,
 * other interfaces (loopback, IPMP) as <driver>:<instance>:<name>. Must be called with kstat lock held.
 */
static kstat_t *FindInterfaceKStat(kstat_ctl_t *kc, const char *ifName)
{
   char physName[LIFNAMSIZ];
   GetPhysicalInterfaceName(ifName, physName);

   kstat_t *kp = kstat_lookup(kc, const_cast<char*>("link"), 0, physName);
   if (kp != nullptr)
      return kp;

   // Driver name and instance number from interface name
   char module[LIFNAMSIZ];
   const char *p = physName;
   while((*p != 0) && !isdigit(*p))
      p++;
   if (*p == 0)
      return nullptr;
   memcpy(module, physName, p - physName);
   module[p - physName] = 0;
   return kstat_lookup(kc, module, atoi(p), physName);
}

/**
 * Read named statistic for network interface. Returns SYSINFO_RC_xxx code.
 */
static LONG ReadInterfaceKStat(const char *ifName, const char *stat, kstat_named_t *result)
{
   LONG rc = SYSINFO_RC_ERROR;
   kstat_lock();
   kstat_ctl_t *kc = GetSharedKStatHandle();
   if (kc != nullptr)
   {
      kstat_t *kp = FindInterfaceKStat(kc, ifName);
      if (kp != nullptr)
      {
         if (kstat_read(kc, kp, nullptr) != -1)
         {
            kstat_named_t *kn = static_cast<kstat_named_t*>(kstat_data_lookup(kp, const_cast<char*>(stat)));
            if (kn != nullptr)
            {
               memcpy(result, kn, sizeof(kstat_named_t));
               rc = SYSINFO_RC_SUCCESS;
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 7, _T("ReadInterfaceKStat(%hs): statistic %hs not provided"), ifName, stat);
               rc = SYSINFO_RC_UNSUPPORTED;
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadInterfaceKStat(%hs): kstat_read failed (%s)"), ifName, _tcserror(errno));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 7, _T("ReadInterfaceKStat(%hs): kstat not found"), ifName);
         rc = SYSINFO_RC_NO_SUCH_INSTANCE;
      }
   }
   kstat_unlock();
   return rc;
}

/**
 * Get interface flags using IPv4 or IPv6 socket. Returns false if interface is not plumbed.
 */
static bool GetInterfaceFlags(const char *ifName, uint64_t *flags)
{
   static const int families[] = { AF_INET, AF_INET6 };
   for(int i = 0; i < 2; i++)
   {
      int fd = socket(families[i], SOCK_DGRAM, 0);
      if (fd < 0)
         continue;
      struct lifreq rq;
      memset(&rq, 0, sizeof(rq));
      strlcpy(rq.lifr_name, ifName, LIFNAMSIZ);
      bool success = (ioctl(fd, SIOCGLIFFLAGS, &rq) == 0);
      close(fd);
      if (success)
      {
         *flags = rq.lifr_flags;
         return true;
      }
   }
   return false;
}

/**
 * Get interface description
 */
LONG H_NetIfDescription(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char ifName[LIFNAMSIZ];
   if (!GetInterfaceNameFromArgument(pszParam, ifName))
      return SYSINFO_RC_NO_SUCH_INSTANCE;
   ret_mbstring(pValue, ifName);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get interface administrative status
 */
LONG H_NetIfAdminStatus(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char ifName[LIFNAMSIZ];
   if (!GetInterfaceNameFromArgument(pszParam, ifName))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   uint64_t flags;
   if (GetInterfaceFlags(ifName, &flags))
   {
      ret_int(pValue, (flags & IFF_UP) ? 1 : 2);
      return SYSINFO_RC_SUCCESS;
   }

   // Data link without IP interface is administratively down
   kstat_named_t kn;
   if (ReadInterfaceKStat(ifName, "link_state", &kn) == SYSINFO_RC_SUCCESS)
   {
      ret_int(pValue, 2);
      return SYSINFO_RC_SUCCESS;
   }
   return SYSINFO_RC_NO_SUCH_INSTANCE;
}

/**
 * Get interface operational status
 */
LONG H_NetInterfaceLink(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char ifName[LIFNAMSIZ];
   if (!GetInterfaceNameFromArgument(pszParam, ifName))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   // link_state is 1 for up, 0 for down, and -1 if unknown
   kstat_named_t kn;
   if ((ReadInterfaceKStat(ifName, "link_state", &kn) == SYSINFO_RC_SUCCESS) && (kn.data_type == KSTAT_DATA_UINT32 || kn.data_type == KSTAT_DATA_INT32))
   {
      ret_int(pValue, (kn.value.i32 == 1) ? 1 : 0);
      return SYSINFO_RC_SUCCESS;
   }

   // Interfaces without data link (loopback, IPMP)
   uint64_t flags;
   if (GetInterfaceFlags(ifName, &flags))
   {
      ret_int(pValue, (flags & IFF_RUNNING) ? 1 : 0);
      return SYSINFO_RC_SUCCESS;
   }
   return SYSINFO_RC_NO_SUCH_INSTANCE;
}

/**
 * Get interface statistics
 */
LONG H_NetInterfaceStats(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char ifName[LIFNAMSIZ];
   if (!GetInterfaceNameFromArgument(pszParam, ifName))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   kstat_named_t kn;
   LONG rc = ReadInterfaceKStat(ifName, reinterpret_cast<const char*>(pArg), &kn);
   if (rc != SYSINFO_RC_SUCCESS)
      return rc;

   switch(kn.data_type)
   {
      case KSTAT_DATA_INT32:
         ret_int(pValue, kn.value.i32);
         break;
      case KSTAT_DATA_UINT32:
         ret_uint(pValue, kn.value.ui32);
         break;
      case KSTAT_DATA_INT64:
         ret_int64(pValue, kn.value.i64);
         break;
      case KSTAT_DATA_UINT64:
         ret_uint64(pValue, kn.value.ui64);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Mapping of physical data links to devices (link name -> device name)
 */
static StringMap s_linkDevices;
static time_t s_linkDevicesTimestamp = 0;
static Mutex s_linkDevicesLock(MutexType::FAST);

/**
 * Get device (driver and instance) for physical data link. Mapping is read from "dladm show-phys" (libdladm
 * is a private interface) and cached for one minute.
 */
static bool GetLinkDevice(const char *linkName, char *device, size_t size)
{
   LockGuard lockGuard(s_linkDevicesLock);

   time_t now = time(nullptr);
   if (now - s_linkDevicesTimestamp > 60)
   {
      LineOutputProcessExecutor executor(_T("['/usr/sbin/dladm','show-phys','-p','-o','link,device']"));
      if (executor.execute() && executor.waitForCompletion(10000) && (executor.getExitCode() == 0))
      {
         s_linkDevices.clear();
         const StringList& output = executor.getData();
         for(int i = 0; i < output.size(); i++)
         {
            // Line format: link:device
            const TCHAR *line = output.get(i);
            const TCHAR *separator = _tcschr(line, _T(':'));
            if (separator == nullptr)
               continue;
            s_linkDevices.set(String(line, separator - line), separator + 1);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("GetLinkDevice: cannot execute dladm command"));
      }
      s_linkDevicesTimestamp = now;
   }

#ifdef UNICODE
   WCHAR wname[LIFNAMSIZ];
   mb_to_wchar(linkName, -1, wname, LIFNAMSIZ);
   wname[LIFNAMSIZ - 1] = 0;
   const TCHAR *d = s_linkDevices.get(wname);
   if (d == nullptr)
      return false;
   wchar_to_mb(d, -1, device, size);
   device[size - 1] = 0;
#else
   const TCHAR *d = s_linkDevices.get(linkName);
   if (d == nullptr)
      return false;
   strlcpy(device, d, size);
#endif
   return true;
}

/**
 * Get speed (bits per second) from link capability statistic name (like cap_1000fdx or cap_10gfdx).
 * Returns 0 if name is not a speed capability.
 */
static uint64_t SpeedFromCapabilityName(const char *name)
{
   if (strncmp(name, "cap_", 4) || !isdigit(name[4]))
      return 0;
   char *eptr;
   uint64_t speed = strtoull(&name[4], &eptr, 10);
   if (*eptr == 'g')
   {
      speed *= _ULL(1000000000);
      eptr++;
   }
   else
   {
      speed *= 1000000;
   }
   return (!strcmp(eptr, "fdx") || !strcmp(eptr, "hdx") || !strcmp(eptr, "T4")) ? speed : 0;
}

/**
 * Get maximum speed of network interface from capabilities reported by device driver
 */
static LONG GetInterfaceMaxSpeed(const char *ifName, uint64_t *maxSpeed)
{
   char physName[LIFNAMSIZ], device[LIFNAMSIZ];
   GetPhysicalInterfaceName(ifName, physName);
   if (!GetLinkDevice(physName, device, LIFNAMSIZ))
      return SYSINFO_RC_UNSUPPORTED;   // not a physical link

   // Driver name and instance number from device name
   char *p = device + strlen(device);
   while((p > device) && isdigit(*(p - 1)))
      p--;
   if ((p == device) || (*p == 0))
      return SYSINFO_RC_UNSUPPORTED;
   int instance = atoi(p);
   *p = 0;

   LONG rc = SYSINFO_RC_UNSUPPORTED;
   *maxSpeed = 0;
   kstat_lock();
   kstat_ctl_t *kc = GetSharedKStatHandle();
   if (kc != nullptr)
   {
      for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
      {
         if ((kp->ks_type != KSTAT_TYPE_NAMED) || (kp->ks_instance != instance) || strcmp(kp->ks_module, device))
            continue;
         if (kstat_read(kc, kp, nullptr) == -1)
            continue;
         auto kn = static_cast<kstat_named_t*>(kp->ks_data);
         for(uint_t i = 0; i < kp->ks_ndata; i++, kn++)
         {
            uint64_t speed = SpeedFromCapabilityName(kn->name);
            if (speed == 0)
               continue;
            bool supported;
            switch(kn->data_type)
            {
               case KSTAT_DATA_INT32:
               case KSTAT_DATA_UINT32:
                  supported = (kn->value.ui32 != 0);
                  break;
               case KSTAT_DATA_INT64:
               case KSTAT_DATA_UINT64:
                  supported = (kn->value.ui64 != 0);
                  break;
               default:
                  supported = false;
                  break;
            }
            if (supported && (speed > *maxSpeed))
            {
               *maxSpeed = speed;
               rc = SYSINFO_RC_SUCCESS;
            }
         }
      }
   }
   kstat_unlock();
   return rc;
}

/**
 * Handler for Net.Interface.MaxSpeed(*)
 */
LONG H_NetIfMaxSpeed(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char ifName[LIFNAMSIZ];
   if (!GetInterfaceNameFromArgument(param, ifName))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   uint64_t speed;
   LONG rc = GetInterfaceMaxSpeed(ifName, &speed);
   if (rc == SYSINFO_RC_SUCCESS)
      ret_uint64(value, speed);
   return rc;
}

/**
 * Handler for Net.Interfaces table
 */
LONG H_NetIfTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<InterfaceInfo> *interfaces = GetInterfaces(true);
   if (interfaces == nullptr)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"), true);
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));
   value->addColumn(_T("ALIAS"), DCI_DT_STRING, _T("Alias"));
   value->addColumn(_T("TYPE"), DCI_DT_UINT, _T("Type"));
   value->addColumn(_T("MTU"), DCI_DT_UINT, _T("MTU"));
   value->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC address"));
   value->addColumn(_T("IP_ADDRESSES"), DCI_DT_STRING, _T("IP addresses"));
   value->addColumn(_T("PEER_IP"), DCI_DT_STRING, _T("Peer IP addresses"));
   value->addColumn(_T("SPEED"), DCI_DT_UINT64, _T("Speed"));
   value->addColumn(_T("MAX_SPEED"), DCI_DT_UINT64, _T("Max speed"));
   value->addColumn(_T("AGGREGATE"), DCI_DT_UINT, _T("Aggregate interface index"));

   for(int i = 0; i < interfaces->size(); i++)
   {
      InterfaceInfo *iface = interfaces->get(i);
      value->addRow();
      value->set(0, iface->index);
      char physName[LIFNAMSIZ];
      GetPhysicalInterfaceName(iface->name, physName);
      value->set(1, physName);
      value->set(3, iface->type);
      value->set(4, iface->mtu);
      TCHAR macAddrText[32];
      value->set(5, BinToStr(iface->macAddr, MAC_ADDR_LENGTH, macAddrText));

      StringBuffer addresses, peers;
      bool havePeer = false;
      for(int j = 0; j < iface->addresses.size(); j++)
      {
         if (j > 0)
         {
            addresses.append(_T(", "));
            peers.append(_T(", "));
         }
         InterfaceAddress *ia = iface->addresses.get(j);
         addresses.append(ia->address.toString());
         addresses.append(_T('/'));
         addresses.append(ia->address.getMaskBits());
         if (ia->peer.isValid())
         {
            peers.append(ia->peer.toString());
            havePeer = true;
         }
         else
         {
            peers.append(_T('-'));
         }
      }
      value->set(6, addresses);
      if (havePeer)
         value->set(7, peers);

      kstat_named_t kn;
      if ((ReadInterfaceKStat(physName, "ifspeed", &kn) == SYSINFO_RC_SUCCESS) && (kn.data_type == KSTAT_DATA_UINT64))
         value->set(8, static_cast<uint64_t>(kn.value.ui64));

      uint64_t maxSpeed;
      if (GetInterfaceMaxSpeed(physName, &maxSpeed) == SYSINFO_RC_SUCCESS)
         value->set(9, maxSpeed);

      value->set(10, 0);
   }
   delete interfaces;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Parse TCP state name to MIB-II state code
 */
static int TCPStateFromName(const TCHAR *name)
{
   static struct { const TCHAR *name; int code; } stateMap[] =
   {
      { _T("ESTABLISHED"), MIB2_TCP_established },
      { _T("SYN_SENT"), MIB2_TCP_synSent },
      { _T("SYN_RECV"), MIB2_TCP_synReceived },
      { _T("FIN_WAIT1"), MIB2_TCP_finWait1 },
      { _T("FIN_WAIT2"), MIB2_TCP_finWait2 },
      { _T("TIME_WAIT"), MIB2_TCP_timeWait },
      { _T("CLOSE"), MIB2_TCP_closed },
      { _T("CLOSE_WAIT"), MIB2_TCP_closeWait },
      { _T("LAST_ACK"), MIB2_TCP_lastAck },
      { _T("LISTEN"), MIB2_TCP_listen },
      { _T("CLOSING"), MIB2_TCP_closing },
      { nullptr, 0 }
   };
   for (int i = 0; stateMap[i].name != nullptr; i++)
   {
      if (!_tcsicmp(name, stateMap[i].name))
         return stateMap[i].code;
   }
   return -1;
}

/**
 * Count TCP connections in MIB2 connection table
 */
static int CountTCPConnections(const BYTE *data, size_t dataLen, size_t entrySize, size_t stateOffset, int targetState)
{
   if ((entrySize == 0) || (entrySize < stateOffset + sizeof(int)))
      return 0;

   int count = 0;
   size_t entries = dataLen / entrySize;
   for (size_t i = 0; i < entries; i++)
   {
      int state;
      memcpy(&state, data + i * entrySize + stateOffset, sizeof(int));
      if ((targetState == -1) || (state == targetState))
         count++;
   }
   return count;
}

/**
 * Wait for data on STREAMS device
 */
static bool WaitForStreamData(int fd)
{
   struct pollfd pfd;
   pfd.fd = fd;
   pfd.events = POLLIN | POLLRDNORM | POLLRDBAND | POLLPRI;
   pfd.revents = 0;
   int rc;
   do
   {
      rc = poll(&pfd, 1, MIB2_TIMEOUT);
   } while((rc == -1) && (errno == EINTR));
   if (rc <= 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("WaitForStreamData: %s"), (rc == 0) ? _T("timeout") : _tcserror(errno));
      return false;
   }
   return true;
}

/**
 * MIB2 table
 */
struct MIB2Table
{
   int level;
   int name;
   BYTE *data;
   size_t size;
};

/**
 * Set of MIB2 tables read from STREAMS
 */
class MIB2Tables
{
private:
   StructArray<MIB2Table> m_tables;

public:
   ~MIB2Tables()
   {
      for(int i = 0; i < m_tables.size(); i++)
         MemFree(m_tables.get(i)->data);
   }

   bool read(const char *module, std::initializer_list<int> levels);

   int size() const { return m_tables.size(); }
   const MIB2Table *get(int index) const { return m_tables.get(index); }

   const MIB2Table *find(int level, int name) const
   {
      for(int i = 0; i < m_tables.size(); i++)
      {
         const MIB2Table *t = m_tables.get(i);
         if ((t->level == level) && (t->name == name))
            return t;
      }
      return nullptr;
   }

   /**
    * Copy beginning of table into given structure (missing part is filled with zeroes)
    */
   template<typename T> bool getHeader(int level, int name, T *header) const
   {
      memset(header, 0, sizeof(T));
      const MIB2Table *t = find(level, name);
      if (t == nullptr)
         return false;
      memcpy(header, t->data, std::min(t->size, sizeof(T)));
      return true;
   }
};

/**
 * Read MIB2 tables from STREAMS. IP tables are provided by /dev/arp itself, transport tables
 * require corresponding module to be pushed. Only tables with given levels are kept.
 */
bool MIB2Tables::read(const char *module, std::initializer_list<int> levels)
{
   int sd = open("/dev/arp", O_RDWR);
   if (sd < 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: cannot open /dev/arp (%s)"), _tcserror(errno));
      return false;
   }

   if ((module != nullptr) && (ioctl(sd, I_PUSH, module) < 0))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: cannot push %hs module (%s)"), module, _tcserror(errno));
      close(sd);
      return false;
   }

   // Control buffer (aligned)
   union
   {
      struct T_optmgmt_req req;
      struct T_optmgmt_ack ack;
      struct T_error_ack err;
      long buffer[64];
   } ctlBuffer;
   memset(&ctlBuffer, 0, sizeof(ctlBuffer));

   ctlBuffer.req.PRIM_type = T_SVR4_OPTMGMT_REQ;
   ctlBuffer.req.OPT_offset = sizeof(struct T_optmgmt_req);
   ctlBuffer.req.OPT_length = sizeof(struct opthdr);
   ctlBuffer.req.MGMT_flags = T_CURRENT;
   struct opthdr *reqOpt = reinterpret_cast<struct opthdr*>(reinterpret_cast<BYTE*>(&ctlBuffer) + sizeof(struct T_optmgmt_req));
   reqOpt->level = MIB2_IP;   // any MIB2 level, all modules on stream reply with all their tables
   reqOpt->name = 0;
   reqOpt->len = 1;

   struct strbuf ctl;
   ctl.buf = reinterpret_cast<char*>(&ctlBuffer);
   ctl.len = sizeof(struct T_optmgmt_req) + sizeof(struct opthdr);
   if (putmsg(sd, &ctl, nullptr, 0) < 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: putmsg failed (%s)"), _tcserror(errno));
      close(sd);
      return false;
   }

   bool success = false;
   const struct opthdr *ackOpt = reinterpret_cast<struct opthdr*>(reinterpret_cast<BYTE*>(&ctlBuffer) + sizeof(struct T_optmgmt_ack));
   while(true)
   {
      if (!WaitForStreamData(sd))
         break;

      ctl.maxlen = sizeof(ctlBuffer);
      ctl.len = 0;
      int flags = 0;
      int rc = getmsg(sd, &ctl, nullptr, &flags);
      if (rc == -1)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: getmsg(control) failed (%s)"), _tcserror(errno));
         break;
      }

      // Final acknowledgement has no data
      if ((rc == 0) && (ctl.len >= static_cast<int>(sizeof(struct T_optmgmt_ack) + sizeof(struct opthdr))) &&
          (ctlBuffer.ack.PRIM_type == T_OPTMGMT_ACK) && (ctlBuffer.ack.MGMT_flags == T_SUCCESS) && (ackOpt->len == 0))
      {
         success = true;
         break;
      }

      if ((ctl.len >= static_cast<int>(sizeof(struct T_error_ack))) && (ctlBuffer.err.PRIM_type == T_ERROR_ACK))
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: T_ERROR_ACK received (TLI error %d, UNIX error %d)"),
               static_cast<int>(ctlBuffer.err.TLI_error), static_cast<int>(ctlBuffer.err.UNIX_error));
         break;
      }

      if ((rc != MOREDATA) || (ctl.len < static_cast<int>(sizeof(struct T_optmgmt_ack) + sizeof(struct opthdr))) ||
          (ctlBuffer.ack.PRIM_type != T_OPTMGMT_ACK) || (ctlBuffer.ack.MGMT_flags != T_SUCCESS))
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: unexpected message (rc=%d len=%d)"), rc, ctl.len);
         break;
      }

      MIB2Table table;
      table.level = ackOpt->level;
      table.name = ackOpt->name;
      table.size = ackOpt->len;
      table.data = static_cast<BYTE*>(MemAlloc(table.size));

      struct strbuf data;
      data.buf = reinterpret_cast<char*>(table.data);
      data.maxlen = static_cast<int>(table.size);
      data.len = 0;
      flags = 0;
      if (!WaitForStreamData(sd))
      {
         MemFree(table.data);
         break;
      }
      rc = getmsg(sd, nullptr, &data, &flags);
      if (rc != 0)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadMIB2Tables: getmsg(data) failed (rc=%d, %s)"), rc, _tcserror(errno));
         MemFree(table.data);
         break;
      }
      table.size = (data.len > 0) ? data.len : 0;

      bool keep = false;
      for(int level : levels)
      {
         if (table.level == level)
         {
            keep = true;
            break;
         }
      }
      if (keep)
         m_tables.add(table);
      else
         MemFree(table.data);
   }

   close(sd);
   return success;
}

/**
 * Handler for Net.IP.Stats.TCPConnections and Net.IP.Stats.TCPConnections(*)
 * Uses STREAMS MIB2 interface to enumerate TCP connections
 */
LONG H_NetTCPConnections(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int targetState = -1;
   int ipVersion = 0; // 0 = both, 4 = IPv4 only, 6 = IPv6 only

   if (arg[0] == _T('O'))
   {
      OptionList options(param);
      if (!options.isValid())
         return SYSINFO_RC_UNSUPPORTED;

      const TCHAR *state = options.get(_T("state"));
      if (state != nullptr)
      {
         targetState = TCPStateFromName(state);
         if (targetState == -1)
            return SYSINFO_RC_UNSUPPORTED;
      }

      const TCHAR *version = options.get(_T("version"));
      if (version != nullptr)
      {
         ipVersion = _tcstol(version, nullptr, 10);
         if (ipVersion != 4 && ipVersion != 6)
            return SYSINFO_RC_UNSUPPORTED;
      }
   }

   MIB2Tables tables;
   if (!tables.read("tcp", { MIB2_TCP, MIB2_TCP6 }))
      return SYSINFO_RC_ERROR;

   // Entry sizes are provided by kernel in TCP statistics group and can differ from compile time sizes
   size_t connEntrySize = sizeof(mib2_tcpConnEntry_t);
   size_t conn6EntrySize = sizeof(mib2_tcp6ConnEntry_t);
   const MIB2Table *t = tables.find(MIB2_TCP, 0);
   if (t != nullptr)
   {
      mib2_tcp_t stats;
      tables.getHeader(MIB2_TCP, 0, &stats);
      if ((t->size >= offsetof(mib2_tcp_t, tcpConnTableSize) + sizeof(int)) && (stats.tcpConnTableSize > 0))
         connEntrySize = stats.tcpConnTableSize;
      if ((t->size >= offsetof(mib2_tcp_t, tcp6ConnTableSize) + sizeof(int)) && (stats.tcp6ConnTableSize > 0))
         conn6EntrySize = stats.tcp6ConnTableSize;
   }

   int count = 0;
   for(int i = 0; i < tables.size(); i++)
   {
      t = tables.get(i);
      if ((t->level == MIB2_TCP) && (t->name == MIB2_TCP_CONN) && (ipVersion != 6))
      {
         count += CountTCPConnections(t->data, t->size, connEntrySize, offsetof(mib2_tcpConnEntry_t, tcpConnState), targetState);
      }
      else if ((t->level == MIB2_TCP6) && (t->name == MIB2_TCP6_CONN) && (ipVersion != 4))
      {
         count += CountTCPConnections(t->data, t->size, conn6EntrySize, offsetof(mib2_tcp6ConnEntry_t, tcp6ConnState), targetState);
      }
   }
   ret_int(value, count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Flags of ARP cache entries (from inet/arp.h)
 */
#ifndef ACE_F_RESOLVED
#define ACE_F_RESOLVED     0x0008
#endif
#ifndef ACE_F_MAPPING
#define ACE_F_MAPPING      0x0010
#endif
#ifndef ACE_F_MYADDR
#define ACE_F_MYADDR       0x0020
#endif

/**
 * Types of routing table entries (from inet/ip.h)
 */
#ifndef IRE_BROADCAST
#define IRE_BROADCAST      0x0001
#endif
#ifndef IRE_LOCAL
#define IRE_LOCAL          0x0004
#endif
#ifndef IRE_CACHE
#define IRE_CACHE          0x0020
#endif
#ifndef IRE_IF_CLONE
#define IRE_IF_CLONE       0x0400
#endif
#ifndef IRE_MULTICAST
#define IRE_MULTICAST      0x0800
#endif
#ifndef IRE_NOROUTE
#define IRE_NOROUTE        0x1000
#endif

/**
 * Get interface index from MIB2 device name
 */
static uint32_t DeviceNameToIndex(const DeviceName& name)
{
   if (name.o_length <= 0)
      return 0;
   char ifName[LIFNAMSIZ];
   size_t len = std::min(static_cast<size_t>(name.o_length), static_cast<size_t>(LIFNAMSIZ - 1));
   memcpy(ifName, name.o_bytes, len);
   ifName[len] = 0;
   char *p = strchr(ifName, ':');
   if (p != nullptr)
      *p = 0;
   return if_nametoindex(ifName);
}

/**
 * Get entry size for MIB2 table. Entry sizes are reported by kernel in IP statistics groups
 * and can differ from compile time sizes.
 */
static size_t GetMIB2EntrySize(int reportedSize, size_t compiledSize)
{
   return (reportedSize > 0) ? static_cast<size_t>(reportedSize) : compiledSize;
}

/**
 * Iterate over entries of MIB2 table. Each entry is copied into aligned structure of given type
 * (if entry reported by kernel is shorter, missing part is filled with zeroes).
 */
template<typename T, typename C> static void ForEachMIB2Entry(const MIB2Tables& tables, int level, int name, size_t entrySize, C callback)
{
   if (entrySize == 0)
      return;
   for(int i = 0; i < tables.size(); i++)
   {
      const MIB2Table *t = tables.get(i);
      if ((t->level != level) || (t->name != name))
         continue;
      size_t count = t->size / entrySize;
      for(size_t j = 0; j < count; j++)
      {
         T entry;
         memset(&entry, 0, sizeof(T));
         memcpy(&entry, t->data + j * entrySize, std::min(entrySize, sizeof(T)));
         callback(entry);
      }
   }
}

/**
 * Entry sizes and global settings from IPv4 and IPv6 statistics groups
 */
struct MIB2IPInfo
{
   bool hasIPv4;
   bool hasIPv6;
   int ipForwarding;
   int ipv6Forwarding;
   size_t routeEntrySize;
   size_t mediaEntrySize;
   size_t route6EntrySize;
   size_t media6EntrySize;

   MIB2IPInfo(const MIB2Tables& tables)
   {
      mib2_ip_t ip;
      hasIPv4 = tables.getHeader(MIB2_IP, 0, &ip);
      ipForwarding = ip.ipForwarding;
      routeEntrySize = GetMIB2EntrySize(ip.ipRouteEntrySize, sizeof(mib2_ipRouteEntry_t));
      mediaEntrySize = GetMIB2EntrySize(ip.ipNetToMediaEntrySize, sizeof(mib2_ipNetToMediaEntry_t));

      // IPv6 statistics group contains one entry per interface, global settings are the same in each entry
      mib2_ipv6IfStatsEntry_t ip6;
      hasIPv6 = tables.getHeader(MIB2_IP6, 0, &ip6);
      ipv6Forwarding = ip6.ipv6Forwarding;
      route6EntrySize = GetMIB2EntrySize(ip6.ipv6RouteEntrySize, sizeof(mib2_ipv6RouteEntry_t));
      media6EntrySize = GetMIB2EntrySize(ip6.ipv6NetToMediaEntrySize, sizeof(mib2_ipv6NetToMediaEntry_t));
   }
};

/**
 * Handler for Net.IP.Forwarding and Net.IP6.Forwarding
 */
LONG H_NetIpForwarding(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   MIB2Tables tables;
   if (!tables.read(nullptr, { MIB2_IP, MIB2_IP6 }))
      return SYSINFO_RC_ERROR;

   MIB2IPInfo info(tables);
   if (*arg == _T('6'))
   {
      if (!info.hasIPv6)
         return SYSINFO_RC_UNSUPPORTED;
      ret_int(value, (info.ipv6Forwarding == 1) ? 1 : 0);
   }
   else
   {
      if (!info.hasIPv4)
         return SYSINFO_RC_ERROR;
      ret_int(value, (info.ipForwarding == 1) ? 1 : 0);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * IP neighbor
 */
struct IPNeighbor
{
   InetAddress ipAddress;
   MacAddress macAddress;
   uint32_t ifIndex;

   IPNeighbor(const InetAddress& ip, const MacAddress& mac, uint32_t index) : ipAddress(ip), macAddress(mac)
   {
      ifIndex = index;
   }
};

/**
 * Read IP neighbors (resolved ARP and NDP entries, excluding own addresses)
 */
static bool ReadIPNeighbors(ObjectArray<IPNeighbor> *neighbors, bool includeIPv6)
{
   MIB2Tables tables;
   if (!tables.read(nullptr, { MIB2_IP, MIB2_IP6 }))
      return false;

   MIB2IPInfo info(tables);
   ForEachMIB2Entry<mib2_ipNetToMediaEntry_t>(tables, MIB2_IP, MIB2_IP_MEDIA, info.mediaEntrySize,
      [neighbors] (const mib2_ipNetToMediaEntry_t& e) -> void
      {
         int flags = e.ipNetToMediaInfo.ntm_flags;
         if ((flags & (ACE_F_MYADDR | ACE_F_MAPPING)) || !(flags & ACE_F_RESOLVED) || (e.ipNetToMediaPhysAddress.o_length != MAC_ADDR_LENGTH))
            return;
         MacAddress mac(reinterpret_cast<const BYTE*>(e.ipNetToMediaPhysAddress.o_bytes), MAC_ADDR_LENGTH);
         if (mac.isNull())
            return;
         InetAddress ipAddr(ntohl(e.ipNetToMediaNetAddress));
         if (ipAddr.isMulticast())
            return;  // static multicast mapping
         neighbors->add(new IPNeighbor(ipAddr, mac, DeviceNameToIndex(e.ipNetToMediaIfIndex)));
      });

   if (includeIPv6)
   {
      ForEachMIB2Entry<mib2_ipv6NetToMediaEntry_t>(tables, MIB2_IP6, MIB2_IP6_MEDIA, info.media6EntrySize,
         [neighbors] (const mib2_ipv6NetToMediaEntry_t& e) -> void
         {
            // Type 4 is local address
            if ((e.ipv6NetToMediaType == 4) || (e.ipv6NetToMediaPhysAddress.o_length != MAC_ADDR_LENGTH))
               return;
            MacAddress mac(reinterpret_cast<const BYTE*>(e.ipv6NetToMediaPhysAddress.o_bytes), MAC_ADDR_LENGTH);
            if (mac.isNull())
               return;
            InetAddress ipAddr(e.ipv6NetToMediaNetAddress.s6_addr);
            if (ipAddr.isMulticast())
               return;
            neighbors->add(new IPNeighbor(ipAddr, mac, e.ipv6NetToMediaIfIndex));
         });
   }
   return true;
}

/**
 * Add IP neighbors to list in "MAC IP ifIndex" format
 */
static LONG IPNeighborsToList(StringList *value, bool includeIPv6)
{
   ObjectArray<IPNeighbor> neighbors(64, 64, Ownership::True);
   if (!ReadIPNeighbors(&neighbors, includeIPv6))
      return SYSINFO_RC_ERROR;

   for(int i = 0; i < neighbors.size(); i++)
   {
      IPNeighbor *n = neighbors.get(i);
      StringBuffer sb(n->macAddress.toString(MacAddressNotation::FLAT_STRING));
      sb.append(_T(' '));
      sb.append(n->ipAddress.toString());
      sb.append(_T(' '));
      sb.append(n->ifIndex);
      value->add(sb);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.ArpCache list
 */
LONG H_NetArpCache(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   return IPNeighborsToList(value, false);
}

/**
 * Handler for Net.IP.Neighbors list
 */
LONG H_NetIpNeighborsList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   return IPNeighborsToList(value, true);
}

/**
 * Handler for Net.IP.Neighbors table
 */
LONG H_NetIpNeighborsTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<IPNeighbor> neighbors(64, 64, Ownership::True);
   if (!ReadIPNeighbors(&neighbors, true))
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("IP_ADDRESS"), DCI_DT_STRING, _T("IP Address"), true);
   value->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC Address"));
   value->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
   for(int i = 0; i < neighbors.size(); i++)
   {
      IPNeighbor *n = neighbors.get(i);
      value->addRow();
      value->set(0, n->ipAddress.toString());
      value->set(1, n->macAddress.toString());
      value->set(2, n->ifIndex);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Check if route of given internal type should be reported (only forwarding routes, as in "netstat -rn")
 */
static inline bool IsReportedRoute(int ireType)
{
   return (ireType & (IRE_BROADCAST | IRE_LOCAL | IRE_CACHE | IRE_IF_CLONE | IRE_MULTICAST | IRE_NOROUTE)) == 0;
}

/**
 * Convert IPv6 route protocol (RFC 2465) to IPv4 route protocol (RFC 1213)
 */
static int IPv6RouteProtocolToIPv4(int protocol)
{
   switch(protocol)
   {
      case 2:  // local
         return 2;
      case 3:  // netmgmt
         return 3;
      case 4:  // ndisc
         return 4;   // icmp
      case 5:  // rip
         return 8;
      case 6:  // ospf
         return 13;
      case 7:  // bgp
         return 14;
      case 9:  // igrp
         return 11;
      default:
         return 1;   // other
   }
}

/**
 * Route
 */
struct Route
{
   InetAddress destination;
   InetAddress nextHop;
   uint32_t ifIndex;
   int type;
   int metric;
   int protocol;  // 0 if unknown
};

/**
 * Handler for Net.IP.RoutingTable list. Line format is "destination/bits next_hop ifIndex type metric [protocol]".
 * IPv6 routes are reported only to sessions that support IPv6.
 */
LONG H_NetRoutingTable(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   MIB2Tables tables;
   if (!tables.read(nullptr, { MIB2_IP, MIB2_IP6 }))
      return SYSINFO_RC_ERROR;

   MIB2IPInfo info(tables);
   ObjectArray<Route> routes(64, 64, Ownership::True);
   ForEachMIB2Entry<mib2_ipRouteEntry_t>(tables, MIB2_IP, MIB2_IP_ROUTE, info.routeEntrySize,
      [&routes] (const mib2_ipRouteEntry_t& e) -> void
      {
         if (!IsReportedRoute(e.ipRouteInfo.re_ire_type))
            return;
         auto r = new Route();
         r->destination = InetAddress(ntohl(e.ipRouteDest), ntohl(e.ipRouteMask));
         r->nextHop = InetAddress(ntohl(e.ipRouteNextHop));
         r->ifIndex = DeviceNameToIndex(e.ipRouteIfIndex);
         r->type = e.ipRouteType;
         r->metric = std::max(e.ipRouteMetric1, 0);
         r->protocol = (e.ipRouteProto > 0) ? e.ipRouteProto : 0;   // not provided by Solaris (-1)
         routes.add(r);
      });

   if ((session == nullptr) || session->isIPv6Aware())
   {
      ForEachMIB2Entry<mib2_ipv6RouteEntry_t>(tables, MIB2_IP6, MIB2_IP6_ROUTE, info.route6EntrySize,
         [&routes] (const mib2_ipv6RouteEntry_t& e) -> void
         {
            if (!IsReportedRoute(e.ipv6RouteInfo.re_ire_type))
               return;
            auto r = new Route();
            r->destination = InetAddress(e.ipv6RouteDest.s6_addr, e.ipv6RoutePfxLength);
            r->nextHop = InetAddress(e.ipv6RouteNextHop.s6_addr);
            r->ifIndex = DeviceNameToIndex(e.ipv6RouteIfIndex);
            // IPv6 route types are other(1), discard(2), local(3), remote(5); IPv4 types are other(1), invalid(2), direct(3), indirect(4)
            r->type = (e.ipv6RouteType == 5) ? 4 : e.ipv6RouteType;
            r->metric = static_cast<int>(e.ipv6RouteMetric);
            r->protocol = IPv6RouteProtocolToIPv4(e.ipv6RouteProtocol);
            routes.add(r);
         });
   }

   // Routes via gateway (like default route) have no interface, find it from route to gateway's subnet
   for(int i = 0; i < routes.size(); i++)
   {
      Route *r = routes.get(i);
      if ((r->ifIndex != 0) || !r->nextHop.isValidUnicast())
         continue;
      int bestMatch = -1;
      for(int j = 0; j < routes.size(); j++)
      {
         Route *d = routes.get(j);
         if ((d->ifIndex != 0) && (d->type == 3) && d->destination.contains(r->nextHop) && (d->destination.getMaskBits() > bestMatch))
         {
            r->ifIndex = d->ifIndex;
            bestMatch = d->destination.getMaskBits();
         }
      }
   }

   for(int i = 0; i < routes.size(); i++)
   {
      Route *r = routes.get(i);
      TCHAR dest[64], nextHop[64], line[256];
      if (r->protocol != 0)
         _sntprintf(line, 256, _T("%s/%d %s %u %d %d %d"), r->destination.toString(dest), r->destination.getMaskBits(),
               r->nextHop.toString(nextHop), r->ifIndex, r->type, r->metric, r->protocol);
      else
         _sntprintf(line, 256, _T("%s/%d %s %u %d %d"), r->destination.toString(dest), r->destination.getMaskBits(),
               r->nextHop.toString(nextHop), r->ifIndex, r->type, r->metric);
      value->add(line);
   }
   return SYSINFO_RC_SUCCESS;
}
