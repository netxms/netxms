/*
** NetXMS subagent for AIX
** Copyright (C) 2004-2024 Victor Kirhenshtein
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

#include "aix_subagent.h"
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <netinet/in6_var.h>
#include <sys/kinfo.h>

#define sa2sin(x) ((struct sockaddr_in *)x)
#define ROUNDUP(a) ((a) > 0 ? (1 + (((a) - 1) | (sizeof(long) - 1))) : sizeof(long))

/**
 * Function getkerninfo() has not documented, but used in IBM examples.
 * It also doesn't have prototype in headers, so we declare it here.
 */
#if !HAVE_DECL_GETKERNINFO
extern "C" int getkerninfo(int, void *, void *, void *);
#endif

/**
 * Interface information
 */
struct InterfaceInfo
{
   char name[IFNAMSIZ + 1];
   uint32_t index;
   uint32_t type;
   uint32_t mtu;
   MacAddress macAddr;
   ObjectArray<InetAddress> addrList;

   InterfaceInfo(const char *_name) : macAddr(MacAddress::ZERO), addrList(4, 4, Ownership::True)
   {
      strlcpy(name, _name, sizeof(name));
      index = 0;
      type = 1;   // other
      mtu = 0;
   }
};

/**
 * Interface data
 */
static perfstat_netinterface_t *s_ifaceData = nullptr;
static int s_ifaceDataSize = 0;
static time_t s_ifaceDataTimestamp = 0;
static Mutex s_ifaceDataLock;

/**
 * Clear network data
 */
void ClearNetworkData()
{
   s_ifaceDataLock.lock();
   MemFreeAndNull(s_ifaceData);
   s_ifaceDataSize = 0;
   s_ifaceDataTimestamp = 0;
   s_ifaceDataLock.unlock();
}

/**
 * Get data for all interfaces via libperfstat
 */
static bool GetInterfaceData()
{
   int ifCount = perfstat_netinterface(nullptr, nullptr, sizeof(perfstat_netinterface_t), 0);
   if (ifCount < 1)
      return false;

   if (ifCount != s_ifaceDataSize)
   {
      s_ifaceDataSize = ifCount;
      s_ifaceData = MemReallocArray(s_ifaceData, ifCount);
      if (s_ifaceData == nullptr)
      {
         s_ifaceDataSize = 0;
	 return false;
      }
   }

   perfstat_id_t firstIface;
   strcpy(firstIface.name, FIRST_NETINTERFACE);
   int count = perfstat_netinterface(&firstIface, s_ifaceData, sizeof(perfstat_netinterface_t), ifCount);
   if (count <= 0)
      return false;
   s_ifaceDataSize = count;   // interfaces could be removed between calls
   s_ifaceDataTimestamp = time(nullptr);
   return true;
}

/**
 * Get interface speed in bits per second (0 if unknown)
 */
uint64_t GetInterfaceSpeed(const char *ifName)
{
   LockGuard lockGuard(s_ifaceDataLock);
   if ((time(nullptr) - s_ifaceDataTimestamp > 5) && !GetInterfaceData())
      return 0;
   for(int i = 0; i < s_ifaceDataSize; i++)
   {
      if (!strcmp(s_ifaceData[i].name, ifName))
         return s_ifaceData[i].bitrate;
   }
   return 0;
}

/**
 * Get interface data
 */
LONG H_NetInterfaceInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char ifName[IF_NAMESIZE];
   if (!AgentGetParameterArgA(param, 1, ifName, IF_NAMESIZE))
      return SYSINFO_RC_UNSUPPORTED;

   // Check if we have interface name or index
   char *eptr;
   unsigned int ifIndex = (unsigned int)strtoul(ifName, &eptr, 10);
   if (*eptr == 0)
   {
      // Index passed as argument, convert to name
      if (if_indextoname(ifIndex, ifName) == nullptr)
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 7, _T("Unable to resolve interface index %u"), ifIndex);
         return SYSINFO_RC_NO_SUCH_INSTANCE;
      }
   }

   s_ifaceDataLock.lock();

	LONG nRet = SYSINFO_RC_SUCCESS;
	if (time(nullptr) - s_ifaceDataTimestamp > 5)
	{
		if (!GetInterfaceData())
			nRet = SYSINFO_RC_ERROR;
	}

	if (nRet == SYSINFO_RC_SUCCESS)
	{
		int i;
		for(i = 0; i < s_ifaceDataSize; i++)
		{
			if (!strcmp(s_ifaceData[i].name, ifName))
				break;
		}
		if (i < s_ifaceDataSize)
		{
			switch(CAST_FROM_POINTER(arg, int))
			{
				case IF_INFO_DESCRIPTION:
					ret_mbstring(value, s_ifaceData[i].description);
					break;
				case IF_INFO_MTU:
					ret_int(value, s_ifaceData[i].mtu);
					break;
				case IF_INFO_SPEED:
					ret_uint64(value, s_ifaceData[i].bitrate);
					break;
				case IF_INFO_BYTES_IN:
					ret_uint(value, s_ifaceData[i].ibytes);
					break;
				case IF_INFO_BYTES_OUT:
					ret_uint(value, s_ifaceData[i].obytes);
					break;
				case IF_INFO_PACKETS_IN:
					ret_uint(value, s_ifaceData[i].ipackets);
					break;
				case IF_INFO_PACKETS_OUT:
					ret_uint(value, s_ifaceData[i].opackets);
					break;
				case IF_INFO_IN_ERRORS:
					ret_uint(value, s_ifaceData[i].ierrors);
					break;
				case IF_INFO_OUT_ERRORS:
					ret_uint(value, s_ifaceData[i].oerrors);
					break;
				case IF_INFO_IN_DROPS:
					ret_uint(value, s_ifaceData[i].if_iqdrops);
					break;
				case IF_INFO_OUT_DROPS:
					ret_uint(value, s_ifaceData[i].xmitdrops);
					break;
            case IF_INFO_BYTES_IN_64:
               ret_uint64(value, s_ifaceData[i].ibytes);
               break;
            case IF_INFO_BYTES_OUT_64:
               ret_uint64(value, s_ifaceData[i].obytes);
               break;
            case IF_INFO_PACKETS_IN_64:
               ret_uint64(value, s_ifaceData[i].ipackets);
               break;
            case IF_INFO_PACKETS_OUT_64:
               ret_uint64(value, s_ifaceData[i].opackets);
               break;
            case IF_INFO_IN_ERRORS_64:
               ret_uint64(value, s_ifaceData[i].ierrors);
               break;
            case IF_INFO_OUT_ERRORS_64:
               ret_uint64(value, s_ifaceData[i].oerrors);
               break;
            case IF_INFO_IN_DROPS_64:
               ret_uint64(value, s_ifaceData[i].if_iqdrops);
               break;
            case IF_INFO_OUT_DROPS_64:
               ret_uint64(value, s_ifaceData[i].xmitdrops);
               break;
				default:
					nRet = SYSINFO_RC_UNSUPPORTED;
					break;
			}
		}
		else
		{
			nRet = SYSINFO_RC_NO_SUCH_INSTANCE;
		}
	}

   s_ifaceDataLock.unlock();
   return nRet;
}

/**
 * Get list of interfaces with their addresses. SIOCGIFCONF returns variable length records - link level
 * address (AF_LINK), IPv4 and IPv6 addresses for each interface.
 */
static ObjectArray<InterfaceInfo> *GetInterfaces()
{
   int sock = socket(AF_INET, SOCK_DGRAM, 0);
   if (sock < 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("GetInterfaces: cannot create socket (%s)"), _tcserror(errno));
      return nullptr;
   }

   int size = 0;
   if ((ioctl(sock, SIOCGSIZIFCONF, &size) != 0) || (size <= 0))
      size = 65536;
   size += 4096;  // allow for interfaces added between calls

   struct ifconf ifc;
   ifc.ifc_len = size;
   ifc.ifc_buf = static_cast<caddr_t>(MemAlloc(size));
   if (ioctl(sock, SIOCGIFCONF, &ifc) != 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("GetInterfaces: SIOCGIFCONF failed (%s)"), _tcserror(errno));
      MemFree(ifc.ifc_buf);
      close(sock);
      return nullptr;
   }

   int sock6 = socket(AF_INET6, SOCK_DGRAM, 0);
   auto ifList = new ObjectArray<InterfaceInfo>(16, 16, Ownership::True);
   char *curr = ifc.ifc_buf;
   char *end = curr + ifc.ifc_len;
   while(curr + IFNAMSIZ + sizeof(struct sockaddr) <= end)
   {
      struct ifreq *ifr = reinterpret_cast<struct ifreq*>(curr);
      struct sockaddr *sa = &ifr->ifr_addr;
      curr += IFNAMSIZ + std::max(static_cast<size_t>(sa->sa_len), sizeof(struct sockaddr));

      char name[IFNAMSIZ + 1];
      memcpy(name, ifr->ifr_name, IFNAMSIZ);
      name[IFNAMSIZ] = 0;

      InterfaceInfo *iface = nullptr;
      for(int i = 0; i < ifList->size(); i++)
      {
         if (!strcmp(ifList->get(i)->name, name))
         {
            iface = ifList->get(i);
            break;
         }
      }
      if (iface == nullptr)
      {
         iface = new InterfaceInfo(name);
         ifList->add(iface);

         struct ifreq rq;
         memset(&rq, 0, sizeof(rq));
         strlcpy(rq.ifr_name, name, IFNAMSIZ);
         if (ioctl(sock, SIOCGIFMTU, &rq) == 0)
            iface->mtu = rq.ifr_mtu;
      }

      if (sa->sa_family == AF_LINK)
      {
         struct sockaddr_dl *sdl = reinterpret_cast<struct sockaddr_dl*>(sa);
         iface->index = sdl->sdl_index;
         if (sdl->sdl_type != 0)
            iface->type = sdl->sdl_type;
         if (sdl->sdl_alen > 0)
            iface->macAddr = MacAddress(reinterpret_cast<BYTE*>(LLADDR(sdl)), std::min(static_cast<size_t>(sdl->sdl_alen), static_cast<size_t>(8)));
      }
      else if (sa->sa_family == AF_INET)
      {
         uint32_t addr = ntohl(reinterpret_cast<struct sockaddr_in*>(sa)->sin_addr.s_addr);
         if (addr == 0)
            continue;   // interface without IPv4 address

         uint32_t mask = 0;
         struct ifreq rq;
         memset(&rq, 0, sizeof(rq));
         strlcpy(rq.ifr_name, name, IFNAMSIZ);
         memcpy(&rq.ifr_addr, sa, sizeof(struct sockaddr_in));
         if (ioctl(sock, SIOCGIFNETMASK, &rq) == 0)
            mask = ntohl(reinterpret_cast<struct sockaddr_in*>(&rq.ifr_addr)->sin_addr.s_addr);
         iface->addrList.add(new InetAddress(addr, mask));
      }
      else if (sa->sa_family == AF_INET6)
      {
         struct sockaddr_in6 sa6;
         memcpy(&sa6, sa, sizeof(struct sockaddr_in6));
         int maskBits = 128;
         if (sock6 >= 0)
         {
            struct in6_ifreq rq;
            memset(&rq, 0, sizeof(rq));
            strlcpy(rq.ifr_name, name, IFNAMSIZ);
            memcpy(&rq.ifr_Addr, &sa6, sizeof(struct sockaddr_in6));
            if (ioctl(sock6, SIOCGIFNETMASK6, &rq) == 0)
               maskBits = BitsInMask(reinterpret_cast<BYTE*>(&rq.ifr_Addr.sin6_addr), 16);
         }
         iface->addrList.add(new InetAddress(reinterpret_cast<BYTE*>(&sa6.sin6_addr), maskBits));
      }
   }

   if (sock6 >= 0)
      close(sock6);
   close(sock);
   MemFree(ifc.ifc_buf);

   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      if (iface->index == 0)
         iface->index = if_nametoindex(iface->name);
   }
   return ifList;
}

/**
 * Handler for Net.InterfaceNames enum
 */
LONG H_NetInterfaceNames(const TCHAR *pszParam, const TCHAR *pArg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<InterfaceInfo> *ifList = GetInterfaces();
   if (ifList == nullptr)
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < ifList->size(); i++)
      value->addMBString(ifList->get(i)->name);
   delete ifList;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.InterfaceList enum
 */
LONG H_NetInterfaceList(const TCHAR *pszParam, const TCHAR *pArg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<InterfaceInfo> *ifList = GetInterfaces();
   if (ifList == nullptr)
      return SYSINFO_RC_ERROR;

   TCHAR infoString[1024], ipAddr[64], macAddr[32];
   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      bool added = false;
      for(int j = 0; j < iface->addrList.size(); j++)
      {
         const InetAddress *addr = iface->addrList.get(j);
         if ((addr->getFamily() == AF_INET) || (session == nullptr) || session->isIPv6Aware())
         {
            _sntprintf(infoString, 1024, _T("%u %s/%d %u(%u) %s %hs"), iface->index, addr->toString(ipAddr), addr->getMaskBits(),
                  iface->type, iface->mtu, iface->macAddr.toString(macAddr, MacAddressNotation::FLAT_STRING), iface->name);
            value->add(infoString);
            added = true;
         }
      }
      if (!added)
      {
         _sntprintf(infoString, 1024, _T("%u 0.0.0.0/0 %u(%u) %s %hs"), iface->index, iface->type, iface->mtu,
               iface->macAddr.toString(macAddr, MacAddressNotation::FLAT_STRING), iface->name);
         value->add(infoString);
      }
   }

   delete ifList;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.Interfaces table
 */
LONG H_NetInterfaceTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<InterfaceInfo> *ifList = GetInterfaces();
   if (ifList == nullptr)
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

   s_ifaceDataLock.lock();
   bool havePerfData = (time(nullptr) - s_ifaceDataTimestamp <= 5) || GetInterfaceData();

   TCHAR macAddr[32];
   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      value->addRow();
      value->set(0, iface->index);
      value->set(1, iface->name);
      value->set(3, iface->type);
      value->set(4, iface->mtu);
      value->set(5, iface->macAddr.toString(macAddr, MacAddressNotation::FLAT_STRING));

      StringBuffer sb;
      for(int j = 0; j < iface->addrList.size(); j++)
      {
         if (j > 0)
            sb.append(_T(", "));
         InetAddress *addr = iface->addrList.get(j);
         sb.append(addr->toString());
         sb.append(_T('/'));
         sb.append(addr->getMaskBits());
      }
      value->set(6, sb);

      if (havePerfData)
      {
         for(int j = 0; j < s_ifaceDataSize; j++)
         {
            if (!strcmp(s_ifaceData[j].name, iface->name))
            {
               value->set(2, s_ifaceData[j].description);
               value->set(8, static_cast<uint64_t>(s_ifaceData[j].bitrate));
               break;
            }
         }
      }
      value->set(10, 0);
   }
   s_ifaceDataLock.unlock();

   delete ifList;
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.Interface.AdminStatus parameter
 */
LONG H_NetInterfaceStatus(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char ifName[IF_NAMESIZE];
   if (!AgentGetParameterArgA(param, 1, ifName, IF_NAMESIZE))
      return SYSINFO_RC_UNSUPPORTED;

   // Check if we have interface name or index
   char *eptr;
   unsigned int ifIndex = (unsigned int)strtoul(ifName, &eptr, 10);
   if (*eptr == 0)
   {
      // Index passed as argument, convert to name
      if (if_indextoname(ifIndex, ifName) == nullptr)
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 7, _T("Unable to resolve interface index %u"), ifIndex);
         return SYSINFO_RC_NO_SUCH_INSTANCE;
      }
   }

   int requestedFlag = 0;
   switch(CAST_FROM_POINTER(arg, int))
   {
      case IF_INFO_ADMIN_STATUS:
         requestedFlag = IFF_UP;
         break;
      case IF_INFO_OPER_STATUS:
         requestedFlag = IFF_RUNNING;
         break;
      default:
         nxlog_debug_tag(AIX_DEBUG_TAG, 7, _T("Internal error in H_NetIfterfaceStatus (invalid flag requested)"));
         return SYSINFO_RC_UNSUPPORTED;
   }

   int nSocket = socket(AF_INET, SOCK_DGRAM, 0);
   if (nSocket < 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 7, _T("Cannot create socket (%hs)"), strerror(errno));
      return SYSINFO_RC_ERROR;
   }

   int nRet = SYSINFO_RC_ERROR;
   struct ifreq ifr;
   memset(&ifr, 0, sizeof(ifr));
   strlcpy(ifr.ifr_name, ifName, sizeof(ifr.ifr_name));
   if (ioctl(nSocket, SIOCGIFFLAGS, (caddr_t)&ifr) >= 0)
   {
      if ((ifr.ifr_flags & requestedFlag) == requestedFlag)
      {
         // enabled
         ret_int(value, 1);
      }
      else
      {
         ret_int(value, 2);
      }
      nRet = SYSINFO_RC_SUCCESS;
   }

   close(nSocket);
   return nRet;
}

/**
 * Handler for Net.IP.RoutingTable list
 */
LONG H_NetRoutingTable(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   int reqSize = getkerninfo(KINFO_RT_DUMP, 0, 0, 0);
   if (reqSize <= 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("H_NetRoutingTable: call to getkerninfo() failed (%hs)"), strerror(errno));
      return SYSINFO_RC_ERROR;
   }

   char *rt = static_cast<char*>(MemAlloc(reqSize));
   if (getkerninfo(KINFO_RT_DUMP, rt, &reqSize, 0) < 0)
   {
      MemFreeAndNull(rt);
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("H_NetRoutingTable: call to getkerninfo() failed (%hs)"), strerror(errno));
      return SYSINFO_RC_ERROR;
   }

   struct rt_msghdr *rtm, *prtm = nullptr;
   for (char *next = rt; next + sizeof(struct rt_msghdr) <= rt + reqSize; next += rtm->rtm_msglen)
   {
      rtm = (struct rt_msghdr *)next;
      if (rtm->rtm_msglen == 0)
         break;
      if ((prtm != nullptr) && (prtm->rtm_msglen == rtm->rtm_msglen) && !memcmp(prtm, rtm, rtm->rtm_msglen))
         continue;

      prtm = rtm;
      auto sa = reinterpret_cast<struct sockaddr*>(rtm + 1);
      if (sa->sa_family != AF_INET)
         continue;

      struct sockaddr *rti_info[RTAX_MAX];
      for (int i = 0; i < RTAX_MAX; i++)
      {
         if (rtm->rtm_addrs & (1 << i))
         {
            rti_info[i] = sa;
            sa = reinterpret_cast<struct sockaddr*>(reinterpret_cast<char*>(sa) + ROUNDUP(sa->sa_len));
         }
         else
         {
            rti_info[i] = nullptr;
         }
      }

      if ((rti_info[RTAX_DST] != nullptr) && !(rtm->rtm_flags & (RTF_CLONED | RTF_REJECT)))
      {
         char route[1024];

         if ((rtm->rtm_flags & RTF_HOST) || (rti_info[RTAX_NETMASK] == nullptr))
         {
            // host
            strcpy(route, inet_ntoa(sa2sin(rti_info[RTAX_DST])->sin_addr));
            strcat(route, "/32 ");
         }
	 else if (sa2sin(rti_info[RTAX_DST])->sin_addr.s_addr == INADDR_ANY)
         {
            strcpy(route, "0.0.0.0/0 ");
         }
         else
         {
            // net
            int mask = (rti_info[RTAX_NETMASK] != nullptr) ? ntohl(sa2sin(rti_info[RTAX_NETMASK])->sin_addr.s_addr) : 0;
            sprintf(route, "%s/%d ", inet_ntoa(sa2sin(rti_info[RTAX_DST])->sin_addr), BitsInMask(mask));
         }

         if ((rti_info[RTAX_GATEWAY] == nullptr) || (rti_info[RTAX_GATEWAY]->sa_family != AF_INET))
         {
            strcat(route, "0.0.0.0 ");
         }
         else
         {
            strcat(route, inet_ntoa(sa2sin(rti_info[RTAX_GATEWAY])->sin_addr));
            strcat(route, " ");
         }

         int routeType;
         if (rtm->rtm_flags & RTF_LOCAL)
            routeType = 2; // local
	 else if (rtm->rtm_flags & RTF_STATIC)
            routeType = 3; // netmgmt
         else if (rtm->rtm_flags & RTF_DYNAMIC)
            routeType = 4; // icmp
         else
            routeType = 1; // other

         char tmp[64];
         snprintf(tmp, sizeof(tmp), "%d %d %u %d", rtm->rtm_index, (rtm->rtm_flags & RTF_GATEWAY) == 0 ? 3 : 4, rtm->rtm_rmx.rmx_hopcount, routeType);
         strcat(route, tmp);

         value->addMBString(route);
      }
   }

   MemFree(rt);
   return SYSINFO_RC_SUCCESS;
}

/**
 * TCP connection state codes (MIB-II / RFC 2012)
 */
enum
{
   TCP_STATE_CLOSED = 1,
   TCP_STATE_LISTEN = 2,
   TCP_STATE_SYN_SENT = 3,
   TCP_STATE_SYN_RECEIVED = 4,
   TCP_STATE_ESTABLISHED = 5,
   TCP_STATE_FIN_WAIT1 = 6,
   TCP_STATE_FIN_WAIT2 = 7,
   TCP_STATE_CLOSE_WAIT = 8,
   TCP_STATE_LAST_ACK = 9,
   TCP_STATE_CLOSING = 10,
   TCP_STATE_TIME_WAIT = 11
};

/**
 * TCP state names (option values and netstat output)
 */
static struct
{
   const char *name;
   int code;
} s_tcpStateNames[] =
{
   { "ESTABLISHED", TCP_STATE_ESTABLISHED },
   { "SYN_SENT", TCP_STATE_SYN_SENT },
   { "SYN_RECV", TCP_STATE_SYN_RECEIVED },
   { "SYN_RCVD", TCP_STATE_SYN_RECEIVED },
   { "FIN_WAIT1", TCP_STATE_FIN_WAIT1 },
   { "FIN_WAIT_1", TCP_STATE_FIN_WAIT1 },
   { "FIN_WAIT2", TCP_STATE_FIN_WAIT2 },
   { "FIN_WAIT_2", TCP_STATE_FIN_WAIT2 },
   { "TIME_WAIT", TCP_STATE_TIME_WAIT },
   { "CLOSE", TCP_STATE_CLOSED },
   { "CLOSED", TCP_STATE_CLOSED },
   { "CLOSE_WAIT", TCP_STATE_CLOSE_WAIT },
   { "LAST_ACK", TCP_STATE_LAST_ACK },
   { "LISTEN", TCP_STATE_LISTEN },
   { "CLOSING", TCP_STATE_CLOSING },
   { nullptr, 0 }
};

/**
 * Get MIB-II TCP state code from state name
 */
static int TCPStateFromName(const char *name)
{
   for (int i = 0; s_tcpStateNames[i].name != nullptr; i++)
   {
      if (!stricmp(name, s_tcpStateNames[i].name))
         return s_tcpStateNames[i].code;
   }
   return -1;
}

/**
 * Handler for Net.IP.Stats.TCPConnections and Net.IP.Stats.TCPConnections(*).
 * Counts TCP sockets listed by "netstat -an". Protocol column is "tcp" or "tcp4"
 * for IPv4 sockets and "tcp6" for IPv6 sockets.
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
         char stateA[32];
         size_t bytes = tchar_to_utf8(state, -1, stateA, sizeof(stateA) - 1);
         stateA[bytes] = 0;
         targetState = TCPStateFromName(stateA);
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

   FILE *pipe = popen("/usr/bin/netstat -an 2>/dev/null", "r");
   if (pipe == nullptr)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("H_NetTCPConnections: cannot execute netstat (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   int count = 0;
   bool tcpSectionSeen = false;
   char line[512];
   while (fgets(line, sizeof(line), pipe) != nullptr)
   {
      char proto[16], state[32];
      if (sscanf(line, "%15s %*s %*s %*s %*s %31s", proto, state) != 2)
         continue;
      if (strncmp(proto, "tcp", 3))
         continue;

      int version;
      if (proto[3] == 0 || !strcmp(&proto[3], "4"))
         version = 4;
      else if (!strcmp(&proto[3], "6"))
         version = 6;
      else
         continue;
      tcpSectionSeen = true;

      if ((ipVersion != 0) && (version != ipVersion))
         continue;

      int lineState = TCPStateFromName(state);
      if ((lineState != -1) && ((targetState == -1) || (lineState == targetState)))
         count++;
   }
   int exitCode = pclose(pipe);
   if (!tcpSectionSeen && (exitCode != 0))
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("H_NetTCPConnections: netstat failed (exit code %d)"), exitCode);
      return SYSINFO_RC_ERROR;
   }

   ret_int(value, count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.IP.Forwarding and Net.IP6.Forwarding parameters
 */
LONG H_NetIpForwarding(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   LineOutputProcessExecutor executor((*arg == _T('6')) ? _T("['/usr/sbin/no','-o','ip6forwarding']") : _T("['/usr/sbin/no','-o','ipforwarding']"));
   if (!executor.execute() || !executor.waitForCompletion(10000) || (executor.getExitCode() != 0))
      return SYSINFO_RC_ERROR;

   // Output format: ipforwarding = 0
   const TCHAR *line = executor.getData().get(0);
   const TCHAR *p = (line != nullptr) ? _tcschr(line, _T('=')) : nullptr;
   if (p == nullptr)
      return SYSINFO_RC_ERROR;
   ret_boolean(value, _tcstol(p + 1, nullptr, 10) != 0);
   return SYSINFO_RC_SUCCESS;
}

/**
 * IP neighbor (ARP cache entry)
 */
struct IPNeighbor
{
   InetAddress ipAddress;
   MacAddress macAddress;
   uint32_t ifIndex;
};

/**
 * Read IPv4 neighbors from "arp -an" output. Output does not contain interface name, so interface is found by
 * matching neighbor address against interface subnets.
 */
static bool ReadIPNeighbors(StructArray<IPNeighbor> *neighbors)
{
   LineOutputProcessExecutor executor(_T("['/usr/sbin/arp','-an']"));
   if (!executor.execute() || !executor.waitForCompletion(10000))
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("ReadIPNeighbors: cannot execute arp command"));
      return false;
   }

   ObjectArray<InterfaceInfo> *ifList = GetInterfaces();

   // Line format: ? (10.5.5.111) at 0:50:56:a5:93:ad [ethernet] stored in bucket 27
   const StringList& output = executor.getData();
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *line = output.get(i);
      const TCHAR *ipStart = _tcschr(line, _T('('));
      const TCHAR *ipEnd = (ipStart != nullptr) ? _tcschr(ipStart, _T(')')) : nullptr;
      if (ipEnd == nullptr)
         continue;
      const TCHAR *macStart = _tcsstr(ipEnd, _T(" at "));
      if (macStart == nullptr)
         continue;
      macStart += 4;

      TCHAR ipText[64];
      size_t len = std::min(static_cast<size_t>(ipEnd - ipStart - 1), static_cast<size_t>(63));
      memcpy(ipText, ipStart + 1, len * sizeof(TCHAR));
      ipText[len] = 0;
      InetAddress ipAddr = InetAddress::parse(ipText);
      if (!ipAddr.isValid())
         continue;

      unsigned int b[6];
      if (_stscanf(macStart, _T("%x:%x:%x:%x:%x:%x"), &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6)
         continue;   // incomplete entry
      BYTE mac[6];
      for(int j = 0; j < 6; j++)
         mac[j] = static_cast<BYTE>(b[j]);

      IPNeighbor n;
      n.ipAddress = ipAddr;
      n.macAddress = MacAddress(mac, 6);
      n.ifIndex = 0;
      if (ifList != nullptr)
      {
         for(int j = 0; (j < ifList->size()) && (n.ifIndex == 0); j++)
         {
            InterfaceInfo *iface = ifList->get(j);
            for(int k = 0; k < iface->addrList.size(); k++)
            {
               if (iface->addrList.get(k)->sameSubnet(ipAddr))
               {
                  n.ifIndex = iface->index;
                  break;
               }
            }
         }
      }
      neighbors->add(n);
   }
   delete ifList;
   return true;
}

/**
 * Handler for Net.ArpCache and Net.IP.Neighbors lists
 */
LONG H_NetArpCache(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<IPNeighbor> neighbors;
   if (!ReadIPNeighbors(&neighbors))
      return SYSINFO_RC_ERROR;

   for(int i = 0; i < neighbors.size(); i++)
   {
      IPNeighbor *n = neighbors.get(i);
      StringBuffer sb;
      sb.append(n->macAddress.toString(MacAddressNotation::FLAT_STRING));
      sb.append(_T(' '));
      sb.append(n->ipAddress.toString());
      sb.append(_T(' '));
      sb.append(n->ifIndex);
      value->add(sb);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.IP.Neighbors table
 */
LONG H_NetIpNeighborsTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<IPNeighbor> neighbors;
   if (!ReadIPNeighbors(&neighbors))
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
