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
 * Interface list
 */
LONG H_NetIfList(const TCHAR *pszParam, const TCHAR *pArg, StringList *pValue, AbstractCommSession *session)
{
   struct lifreq *ifList;
   int count = GetLogicalInterfaces(AF_UNSPEC, (g_flags & SF_IF_ALL_ZONES) != 0, &ifList);
   if (count < 0)
      return SYSINFO_RC_ERROR;

   int fd4 = socket(AF_INET, SOCK_DGRAM, 0);
   int fd6 = socket(AF_INET6, SOCK_DGRAM, 0);
   bool includeIPv6 = (session == nullptr) || session->isIPv6Aware();
   IntegerArray<int> reportedIndexes;
   StringList unnumberedInterfaces;   // interfaces without address, reported if they have no other entries
   IntegerArray<int> unnumberedIndexes;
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
         nxlog_debug_tag(DEBUG_TAG, 6, _T("H_NetIfList: SIOCGLIFINDEX failed for %hs (%s)"), ifr->lifr_name, _tcserror(errno));
         continue;
      }
      int ifIndex = rq.lifr_index;

      uint64_t flags = 0;
      if (ioctl(fd, SIOCGLIFFLAGS, &rq) == 0)
         flags = rq.lifr_flags;

      uint32_t mtu = 0;
      if (ioctl(fd, SIOCGLIFMTU, &rq) == 0)
         mtu = rq.lifr_mtu;

      BYTE macAddr[MAC_ADDR_LENGTH];
      int ifType;
      GetInterfaceHardwareInfo(fd, ifr->lifr_name, flags, macAddr, &ifType);

      TCHAR macAddrText[32], line[256];
      BinToStr(macAddr, MAC_ADDR_LENGTH, macAddrText);

      // Interfaces plumbed without address have unspecified address
      InetAddress addr = InetAddress::createFromSockaddr(reinterpret_cast<struct sockaddr*>(&ifr->lifr_addr));
      if (!addr.isValid() || addr.isAnyLocal())
      {
         if (!unnumberedIndexes.contains(ifIndex))
         {
            _sntprintf(line, 256, _T("%d 0.0.0.0/0 %d(%u) %s %hs"), ifIndex, ifType, mtu, macAddrText, ifr->lifr_name);
            unnumberedInterfaces.add(line);
            unnumberedIndexes.add(ifIndex);
         }
         continue;
      }

      TCHAR ipAddrText[64];
      _sntprintf(line, 256, _T("%d %s/%d %d(%u) %s %hs"), ifIndex, addr.toString(ipAddrText),
            GetPrefixLength(fd, ifr->lifr_name, family), ifType, mtu, macAddrText, ifr->lifr_name);
      pValue->add(line);
      reportedIndexes.add(ifIndex);
   }

   for(int i = 0; i < unnumberedIndexes.size(); i++)
   {
      if (!reportedIndexes.contains(unnumberedIndexes.get(i)))
         pValue->add(unnumberedInterfaces.get(i));
   }

   if (fd4 >= 0)
      close(fd4);
   if (fd6 >= 0)
      close(fd6);
   MemFree(ifList);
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
 * Read TCP MIB2 tables from STREAMS. On success returns true and fills list of tables with
 * levels MIB2_TCP and MIB2_TCP6 (caller must free data of each table).
 */
static bool ReadTCPMIB2Tables(StructArray<MIB2Table> *tables)
{
   int sd = open("/dev/arp", O_RDWR);
   if (sd < 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: cannot open /dev/arp (%s)"), _tcserror(errno));
      return false;
   }

   if (ioctl(sd, I_PUSH, "tcp") < 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: cannot push tcp module (%s)"), _tcserror(errno));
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
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: putmsg failed (%s)"), _tcserror(errno));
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
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: getmsg(control) failed (%s)"), _tcserror(errno));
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
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: T_ERROR_ACK received (TLI error %d, UNIX error %d)"),
               static_cast<int>(ctlBuffer.err.TLI_error), static_cast<int>(ctlBuffer.err.UNIX_error));
         break;
      }

      if ((rc != MOREDATA) || (ctl.len < static_cast<int>(sizeof(struct T_optmgmt_ack) + sizeof(struct opthdr))) ||
          (ctlBuffer.ack.PRIM_type != T_OPTMGMT_ACK) || (ctlBuffer.ack.MGMT_flags != T_SUCCESS))
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: unexpected message (rc=%d len=%d)"), rc, ctl.len);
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
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadTCPMIB2Tables: getmsg(data) failed (rc=%d, %s)"), rc, _tcserror(errno));
         MemFree(table.data);
         break;
      }
      table.size = (data.len > 0) ? data.len : 0;

      if ((table.level == MIB2_TCP) || (table.level == MIB2_TCP6))
         tables->add(table);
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

   StructArray<MIB2Table> tables;
   bool success = ReadTCPMIB2Tables(&tables);

   if (success)
   {
      // Entry sizes are provided by kernel in TCP statistics group and can differ from compile time sizes
      size_t connEntrySize = sizeof(mib2_tcpConnEntry_t);
      size_t conn6EntrySize = sizeof(mib2_tcp6ConnEntry_t);
      for(int i = 0; i < tables.size(); i++)
      {
         MIB2Table *t = tables.get(i);
         if ((t->level == MIB2_TCP) && (t->name == 0))
         {
            mib2_tcp_t stats;
            memset(&stats, 0, sizeof(stats));
            memcpy(&stats, t->data, std::min(t->size, sizeof(stats)));
            if ((t->size >= offsetof(mib2_tcp_t, tcpConnTableSize) + sizeof(int)) && (stats.tcpConnTableSize > 0))
               connEntrySize = stats.tcpConnTableSize;
            if ((t->size >= offsetof(mib2_tcp_t, tcp6ConnTableSize) + sizeof(int)) && (stats.tcp6ConnTableSize > 0))
               conn6EntrySize = stats.tcp6ConnTableSize;
         }
      }

      int count = 0;
      for(int i = 0; i < tables.size(); i++)
      {
         MIB2Table *t = tables.get(i);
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
   }

   for(int i = 0; i < tables.size(); i++)
      MemFree(tables.get(i)->data);

   return success ? SYSINFO_RC_SUCCESS : SYSINFO_RC_ERROR;
}
