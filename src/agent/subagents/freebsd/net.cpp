/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2004 Alex Kirhenshtein
** Copyright (C) 2008 Mark Ibell
** Copyright (C) 2016-2026 Raden Solutions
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

#define _WANT_SOCKET
#define _WANT_INPCB
#define _WANT_TCPCB

#include <nms_common.h>
#include <nms_agent.h>

#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/socketvar.h>
#include <sys/sysctl.h>
#include <sys/sockio.h>
#include <net/if.h>
#include <net/if_media.h>
#include <net/if_dl.h>
#include <net/if_types.h>
#include <net/if_var.h>
#include <net/route.h>
#include <netinet/if_ether.h>
#include <netinet/in.h>
#include <netinet/in_pcb.h>
#include <netinet/tcp_var.h>
#include <netinet/tcp_fsm.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <net/ethernet.h>
#include <net/if_lagg.h>
#include <net/if_mib.h>

#include "freebsd_subagent.h"

#define sa2sin(x) ((struct sockaddr_in *)x)
#define ROUNDUP(a) ((a) > 0 ? (1 + (((a) - 1) | (sizeof(long) - 1))) : sizeof(long))

struct IFLIST
{
   char *name;
   BYTE mac[6];         // all zeroes if interface does not have 6 byte link level address
   InetAddress *addr;
   InetAddress *peer;   // point-to-point peer addresses, aligned by index with addr (invalid address when none)
   int addrCount;
   int index;
   int type;
   int mtu;
   int aggregate;   // index of lagg interface this interface is a port of, or 0
};

/**
 * Handler for Net.IP.Forwarding and Net.IP6.Forwarding parameters
 */
LONG H_NetIpForwarding(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int forwarding;
   if (ExecSysctl((CAST_FROM_POINTER(arg, int) == 6) ? "net.inet6.ip6.forwarding" : "net.inet.ip.forwarding", &forwarding, sizeof(forwarding)) != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;
   ret_int(value, (forwarding != 0) ? 1 : 0);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.Interface.AdminStatus parameter
 */
LONG H_NetIfAdminStatus(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
	int nRet = SYSINFO_RC_SUCCESS;
	char szArg[512];

	AgentGetParameterArgA(param, 1, szArg, sizeof(szArg));

	if (szArg[0] != 0)
	{
		if (szArg[0] >= '0' && szArg[0] <= '9')
		{
			// index
			if (if_indextoname(atoi(szArg), szArg) != szArg)
			{
				// not found
				nRet = SYSINFO_RC_ERROR;
			}
		}

		if (nRet == SYSINFO_RC_SUCCESS)
		{
			int nSocket;

			nRet = SYSINFO_RC_ERROR;

			nSocket = socket(AF_INET, SOCK_DGRAM, 0);
			if (nSocket > 0)
			{
				struct ifreq ifr;
				int flags;

				memset(&ifr, 0, sizeof(ifr));
				strncpy(ifr.ifr_name, szArg, sizeof(ifr.ifr_name));
				if (ioctl(nSocket, SIOCGIFFLAGS, (caddr_t)&ifr) >= 0)
				{
					flags = (ifr.ifr_flags & 0xffff) | (ifr.ifr_flagshigh << 16);
					if ((flags & IFF_UP) == IFF_UP)
					{
						// enabled
						ret_int(value, 1);
						nRet = SYSINFO_RC_SUCCESS;
					}
					else
					{
						ret_int(value, 2);
						nRet = SYSINFO_RC_SUCCESS;
					}
				}
				close(nSocket);
			}
		}
	}

	return nRet;
}

/**
 * Handler for Net.Interface.OperStatus parameter
 */
LONG H_NetIfOperStatus(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
	int nRet = SYSINFO_RC_SUCCESS;
	char szArg[512];

	AgentGetParameterArgA(param, 1, szArg, sizeof(szArg));

	if (szArg[0] != 0)
	{
		if (szArg[0] >= '0' && szArg[0] <= '9')
		{
			// index
			if (if_indextoname(atoi(szArg), szArg) != szArg)
			{
				// not found
				nRet = SYSINFO_RC_ERROR;
			}
		}

		if (nRet == SYSINFO_RC_SUCCESS)
		{
			int nSocket;

			nRet = SYSINFO_RC_ERROR;

			nSocket = socket(AF_INET, SOCK_DGRAM, 0);
			if (nSocket > 0)
			{
				struct ifmediareq ifmr;

				memset(&ifmr, 0, sizeof(ifmr));
				strlcpy(ifmr.ifm_name, szArg, sizeof(ifmr.ifm_name));
				if (ioctl(nSocket, SIOCGIFMEDIA, (caddr_t)&ifmr) >= 0)
				{
					if ((ifmr.ifm_status & IFM_AVALID) == IFM_AVALID &&
							(ifmr.ifm_status & IFM_ACTIVE) == IFM_ACTIVE)
					{
						ret_int(value, 1);
						nRet = SYSINFO_RC_SUCCESS;
					}
					else
					{
						ret_int(value, 0);
						nRet = SYSINFO_RC_SUCCESS;
					}
				}
            else if (errno == EINVAL || errno == ENOTTY)
            {
               // ifmedia not supported, assume the status is NORMAL
               ret_int(value, 1);
               nRet = SYSINFO_RC_SUCCESS;
            }
				close(nSocket);
			}
		}
	}

	return nRet;
}

/**
 * IP neighbor (ARP or NDP cache entry)
 */
struct IPNeighbor
{
   InetAddress ipAddress;
   MacAddress macAddress;
   uint32_t ifIndex;
   bool local;    // entry for local interface address
};

/**
 * Read IP neighbors for given address family from kernel link layer address table
 */
static bool ReadIPNeighbors(int family, ObjectArray<IPNeighbor> *neighbors)
{
   int mib[6] = { CTL_NET, PF_ROUTE, 0, family, NET_RT_FLAGS, RTF_LLINFO };
   size_t size;
   if (sysctl(mib, 6, nullptr, &size, nullptr, 0) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadIPNeighbors: call to sysctl() failed (%s)"), _tcserror(errno));
      return false;
   }

   // Leave room for entries added between the sizing call and the actual read
   size += size / 8 + 1024;
   char *buffer = static_cast<char*>(MemAlloc(size));
   if (sysctl(mib, 6, buffer, &size, nullptr, 0) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadIPNeighbors: call to sysctl() failed (%s)"), _tcserror(errno));
      MemFree(buffer);
      return false;
   }

   struct rt_msghdr *rtm;
   for(char *next = buffer, *limit = buffer + size; next < limit; next += rtm->rtm_msglen)
   {
      rtm = reinterpret_cast<struct rt_msghdr*>(next);
      if (rtm->rtm_msglen == 0)
         break;

      auto sa = reinterpret_cast<struct sockaddr*>(rtm + 1);
      auto sdl = reinterpret_cast<struct sockaddr_dl*>(reinterpret_cast<char*>(sa) + ROUNDUP(sa->sa_len));
      if (sdl->sdl_alen != 6)
         continue;   // incomplete entry

      const BYTE *mac = reinterpret_cast<const BYTE*>(LLADDR(sdl));
      if (!memcmp(mac, "\xFF\xFF\xFF\xFF\xFF\xFF", 6))
         continue;   // broadcast

      auto n = new IPNeighbor();
      n->ipAddress = InetAddress::createFromSockaddr(sa);
      n->macAddress = MacAddress(mac, 6);
      n->ifIndex = sdl->sdl_index;
      n->local = ((rtm->rtm_flags & RTF_PINNED) != 0);
      neighbors->add(n);
   }

   MemFree(buffer);
   return true;
}

/**
 * Handler for Net.ArpCache list
 */
LONG H_NetArpCache(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<IPNeighbor> neighbors(64, 64, Ownership::True);
   if (!ReadIPNeighbors(AF_INET, &neighbors))
      return SYSINFO_RC_ERROR;

   TCHAR entry[128], macText[32], ipText[64];
   for(int i = 0; i < neighbors.size(); i++)
   {
      IPNeighbor *n = neighbors.get(i);
      _sntprintf(entry, 128, _T("%s %s %u"), n->macAddress.toString(macText, MacAddressNotation::FLAT_STRING), n->ipAddress.toString(ipText), n->ifIndex);
      value->add(entry);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Read IPv4 and IPv6 neighbors except entries for local addresses
 */
static bool ReadAllIPNeighbors(ObjectArray<IPNeighbor> *neighbors)
{
   if (!ReadIPNeighbors(AF_INET, neighbors))
      return false;
   ReadIPNeighbors(AF_INET6, neighbors);  // IPv6 may be not supported by kernel
   for(int i = neighbors->size() - 1; i >= 0; i--)
   {
      if (neighbors->get(i)->local)
         neighbors->remove(i);
   }
   return true;
}

/**
 * Handler for Net.IP.Neighbors list
 */
LONG H_NetIpNeighborsList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<IPNeighbor> neighbors(64, 64, Ownership::True);
   if (!ReadAllIPNeighbors(&neighbors))
      return SYSINFO_RC_ERROR;

   TCHAR entry[128], macText[32], ipText[64];
   for(int i = 0; i < neighbors.size(); i++)
   {
      IPNeighbor *n = neighbors.get(i);
      _sntprintf(entry, 128, _T("%s %s %u"), n->macAddress.toString(macText, MacAddressNotation::FLAT_STRING), n->ipAddress.toString(ipText), n->ifIndex);
      value->add(entry);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.IP.Neighbors table
 */
LONG H_NetIpNeighborsTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<IPNeighbor> neighbors(64, 64, Ownership::True);
   if (!ReadAllIPNeighbors(&neighbors))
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
 * Handler for Net.IP.RoutingTable list
 */
LONG H_NetRoutingTable(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   int mib[6] = { CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_DUMP, 0 };
   char *rt = nullptr;
   size_t reqSize = 0;
   if (sysctl(mib, 6, nullptr, &reqSize, nullptr, 0) == 0)
   {
      if (reqSize > 0)
      {
         rt = static_cast<char*>(MemAlloc(reqSize));
         if ((rt != nullptr) && (sysctl(mib, 6, rt, &reqSize, nullptr, 0) < 0))
         {
            MemFreeAndNull(rt);
         }
      }
   }

   if (rt == nullptr)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("H_NetRoutingTable: call to sysctl() failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   struct rt_msghdr *rtm;
   for (char *next = rt; next < rt + reqSize; next += rtm->rtm_msglen)
   {
      rtm = (struct rt_msghdr *)next;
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

      if (rti_info[RTAX_DST] != nullptr)
      {
         char route[1024];

         if (sa2sin(rti_info[RTAX_DST])->sin_addr.s_addr == INADDR_ANY)
         {
            strcpy(route, "0.0.0.0/0 ");
         }
         else
         {
            if ((rtm->rtm_flags & RTF_HOST) || (rti_info[RTAX_NETMASK] == nullptr))
            {
               // host
               strcpy(route, inet_ntoa(sa2sin(rti_info[RTAX_DST])->sin_addr));
               strcat(route, "/32 ");
            }
            else
            {
               // net
               int mask = (rti_info[RTAX_NETMASK] != nullptr) ? ntohl(sa2sin(rti_info[RTAX_NETMASK])->sin_addr.s_addr) : 0;
               sprintf(route, "%s/%d ", inet_ntoa(sa2sin(rti_info[RTAX_DST])->sin_addr), (mask != 0) ? 33 - ffs(mask) : 0);
            }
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
         if (rtm->rtm_flags & RTF_STATIC)
            routeType = 3; // netmgmt
         else if (rtm->rtm_flags & RTF_LOCAL)
            routeType = 2; // local
         else if (rtm->rtm_flags & RTF_DYNAMIC)
            routeType = 4; // icmp
         else
            routeType = 1; // other

         char tmp[64];
         snprintf(tmp, sizeof(tmp), "%d %d %d %d", rtm->rtm_index, (rtm->rtm_flags & RTF_GATEWAY) == 0 ? 3 : 4, static_cast<int>(rtm->rtm_rmx.rmx_weight), routeType);
         strcat(route, tmp);

         value->addMBString(route);
      }
   }

   MemFree(rt);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get interface description set by administrator (with ifconfig descr). Returns false if description is not set.
 */
static bool GetInterfaceDescription(int sock, const char *ifName, char *buffer, size_t size)
{
   struct ifreq ifr;
   memset(&ifr, 0, sizeof(ifr));
   strlcpy(ifr.ifr_name, ifName, sizeof(ifr.ifr_name));
   ifr.ifr_buffer.buffer = buffer;
   ifr.ifr_buffer.length = size;
   // Kernel sets buffer pointer to null when interface has no description
   if ((ioctl(sock, SIOCGIFDESCR, &ifr) != 0) || (ifr.ifr_buffer.buffer == nullptr))
      return false;
   buffer[size - 1] = 0;
   return buffer[0] != 0;
}

/**
 * Convert media word to baud rate (0 if unknown)
 */
static uint64_t BaudrateFromMediaWord(int word)
{
   static struct ifmedia_baudrate baudrates[] = IFM_BAUDRATE_DESCRIPTIONS;
   for(struct ifmedia_baudrate *b = baudrates; b->ifmb_word != 0; b++)
   {
      if (b->ifmb_word == (IFM_TYPE(word) | IFM_SUBTYPE(word)))
         return b->ifmb_baudrate;
   }
   return 0;
}

/**
 * Get current and maximum supported interface speed. Speed is taken from active media, or from interface
 * data for interfaces without media information (for example lagg, which reports sum of its ports' speeds).
 */
bool GetInterfaceSpeed(const char *ifName, uint64_t *speed, uint64_t *maxSpeed)
{
   int sock = socket(AF_INET, SOCK_DGRAM, 0);
   if (sock == -1)
      return false;

   *speed = 0;
   *maxSpeed = 0;

   struct ifmediareq ifmr;
   memset(&ifmr, 0, sizeof(ifmr));
   strlcpy(ifmr.ifm_name, ifName, sizeof(ifmr.ifm_name));
   if (ioctl(sock, SIOCGIFMEDIA, &ifmr) == 0)
   {
      *speed = BaudrateFromMediaWord(ifmr.ifm_active);
      if (ifmr.ifm_count > 0)
      {
         int *media = MemAllocArray<int>(ifmr.ifm_count);
         ifmr.ifm_ulist = media;
         if (ioctl(sock, SIOCGIFMEDIA, &ifmr) == 0)
         {
            for(int i = 0; i < ifmr.ifm_count; i++)
            {
               uint64_t s = BaudrateFromMediaWord(media[i]);
               if (s > *maxSpeed)
                  *maxSpeed = s;
            }
         }
         MemFree(media);
      }
   }
   close(sock);

   if (*speed == 0)
   {
      int ifIndex = if_nametoindex(ifName);
      struct ifmibdata ifData;
      size_t len = sizeof(ifData);
      int name[] = { CTL_NET, PF_LINK, NETLINK_GENERIC, IFMIB_IFDATA, ifIndex, IFDATA_GENERAL };
      if ((ifIndex != 0) && (sysctl(name, 6, &ifData, &len, nullptr, 0) == 0))
         *speed = ifData.ifmd_data.ifi_baudrate;
   }
   if (*maxSpeed < *speed)
      *maxSpeed = *speed;
   return (*speed != 0) || (*maxSpeed != 0);
}

/**
 * Resolve link aggregation (lagg) membership. FreeBSD reports lagg ports with type IFT_IEEE8023ADLAG (IFT_INFINIBANDLAG
 * for InfiniBand) and lagg interface itself with type of its ports (IFT_ETHER or IFT_INFINIBAND). This function sets
 * type of lagg interface to IFT_IEEE8023ADLAG, restores original type of its ports, and sets aggregate interface index for ports.
 */
static void ResolveLinkAggregation(IFLIST *ifList, int ifCount)
{
   int s = socket(AF_INET, SOCK_DGRAM, 0);
   if (s == -1)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ResolveLinkAggregation: cannot create socket (%s)"), _tcserror(errno));
      return;
   }

   // Lagg ports are identified first, while lagg interfaces still have their original type
   for(int i = 0; i < ifCount; i++)
   {
      IFLIST *iface = &ifList[i];
      if ((iface->type != IFT_IEEE8023ADLAG) && (iface->type != IFT_INFINIBANDLAG))
         continue;

      struct lagg_reqport rp;
      memset(&rp, 0, sizeof(rp));
      strlcpy(rp.rp_ifname, iface->name, sizeof(rp.rp_ifname));
      strlcpy(rp.rp_portname, iface->name, sizeof(rp.rp_portname));
      if (ioctl(s, SIOCGLAGGPORT, &rp) != 0)
         continue;   // not a lagg port

      for(int j = 0; j < ifCount; j++)
      {
         if (!strcmp(ifList[j].name, rp.rp_ifname))
         {
            iface->aggregate = ifList[j].index;
            iface->type = ifList[j].type;
            break;
         }
      }
   }

   // Lagg interface is identified by successful SIOCGLAGG call (port list is not requested)
   for(int i = 0; i < ifCount; i++)
   {
      struct lagg_reqall ra;
      memset(&ra, 0, sizeof(ra));
      strlcpy(ra.ra_ifname, ifList[i].name, sizeof(ra.ra_ifname));
      if (ioctl(s, SIOCGLAGG, &ra) == 0)
         ifList[i].type = IFT_IEEE8023ADLAG;
   }

   close(s);
}

/**
 * Dump full interface info to string list
 */
static void DumpInterfaceInfo(IFLIST *pList, int nIfCount, StringList *value)
{
   char szOut[1024], macAddr[32], ipAddrText[64];

   for(int i = 0; i < nIfCount; i++)
   {
      if (pList[i].addrCount == 0)
      {
         snprintf(szOut, sizeof(szOut), "%d 0.0.0.0/0 %d(%d) %s %s",
               pList[i].index, pList[i].type, pList[i].mtu,
               BinToStrA(pList[i].mac, 6, macAddr),
               pList[i].name);
         value->addMBString(szOut);
      }
      else
      {
         for(int j = 0; j < pList[i].addrCount; j++)
         {
            snprintf(szOut, sizeof(szOut), "%d %s/%d %d(%d) %s %s",
                  pList[i].index, pList[i].addr[j].toStringA(ipAddrText),
                  pList[i].addr[j].getMaskBits(), pList[i].type, pList[i].mtu,
                  BinToStrA(pList[i].mac, 6, macAddr),
                  pList[i].name);
            value->addMBString(szOut);
         }
      }
   }
}

/**
 * Dump only interface names to string list
 */
static void DumpInterfaceNames(IFLIST *pList, int nIfCount, StringList *value)
{
   for(int i = 0; i < nIfCount; i++)
   {
      value->addMBString(pList[i].name);
   }
}

/**
 * Common handler for Net.InterfaceList and Net.InterfaceNames lists
 */
static LONG GetInterfaceList(StringList *value, bool namesOnly)
{
   struct ifaddrs *pIfAddr;
   if (getifaddrs(&pIfAddr) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("Call to getifaddrs() failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   char *pName = nullptr;
   int nIfCount = 0;
   IFLIST *ifList = nullptr;

   LONG nRet = SYSINFO_RC_SUCCESS;

   for(struct ifaddrs *pNext = pIfAddr; pNext != nullptr; pNext = pNext->ifa_next)
   {
      if (pNext->ifa_addr == nullptr)
         continue;

      if (pName != pNext->ifa_name)
      {
         nIfCount++;
         IFLIST *tmp = MemRealloc(ifList, nIfCount * sizeof(IFLIST));
         if (tmp == nullptr)
         {
            // out of memoty
            nIfCount--;
            nRet = SYSINFO_RC_ERROR;
            break;
         }
         ifList = tmp;

         memset(&ifList[nIfCount - 1], 0, sizeof(IFLIST));
         ifList[nIfCount - 1].name = pNext->ifa_name;
         pName = pNext->ifa_name;
      }

      switch(pNext->ifa_addr->sa_family)
      {
         case AF_INET:
         case AF_INET6:
            ifList[nIfCount - 1].addrCount++;
	    {
               InetAddress *tmp = (InetAddress *)MemRealloc(ifList[nIfCount - 1].addr, ifList[nIfCount - 1].addrCount * sizeof(InetAddress));
               if (tmp == nullptr)
               {
                  ifList[nIfCount-1].addrCount--;
                  nRet = SYSINFO_RC_ERROR;
                  break;
               }
               ifList[nIfCount - 1].addr = tmp;
            }
            if (pNext->ifa_addr->sa_family == AF_INET)
            {
               uint32_t addr = htonl(reinterpret_cast<struct sockaddr_in*>(pNext->ifa_addr)->sin_addr.s_addr);
               uint32_t mask = htonl(reinterpret_cast<struct sockaddr_in*>(pNext->ifa_netmask)->sin_addr.s_addr);
               ifList[nIfCount - 1].addr[ifList[nIfCount - 1].addrCount - 1] = InetAddress(addr, mask);
            }
            else
            {
               ifList[nIfCount - 1].addr[ifList[nIfCount - 1].addrCount - 1] =
                     InetAddress(reinterpret_cast<struct sockaddr_in6*>(pNext->ifa_addr)->sin6_addr.s6_addr,
                           BitsInMask(reinterpret_cast<struct sockaddr_in6*>(pNext->ifa_netmask)->sin6_addr.s6_addr, 16));
            }
            break;
         case AF_LINK:
            struct sockaddr_dl *pSdl = (struct sockaddr_dl *)pNext->ifa_addr;
            if (pSdl->sdl_alen == 6)
               memcpy(ifList[nIfCount - 1].mac, LLADDR(pSdl), 6);
            ifList[nIfCount - 1].index = pSdl->sdl_index;
            ifList[nIfCount - 1].type = static_cast<struct if_data*>(pNext->ifa_data)->ifi_type;
            ifList[nIfCount - 1].mtu = static_cast<struct if_data*>(pNext->ifa_data)->ifi_mtu;
            break;
      }

      if (nRet == SYSINFO_RC_ERROR)
         break;
   }

   if (nRet == SYSINFO_RC_SUCCESS)
   {
      if (namesOnly)
      {
         DumpInterfaceNames(ifList, nIfCount, value);
      }
      else
      {
         ResolveLinkAggregation(ifList, nIfCount);
         DumpInterfaceInfo(ifList, nIfCount, value);
      }
   }

   for (int i = 0; i < nIfCount; i++)
      MemFree(ifList[i].addr);
   MemFree(ifList);
   freeifaddrs(pIfAddr);

   return nRet;
}

/**
 * Handler for Net.InterfaceList list
 */
LONG H_NetIfList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   return GetInterfaceList(value, false);
}

/**
 * Handler for Net.InterfaceNames list
 */
LONG H_NetIfNames(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   return GetInterfaceList(value, true);
}

/**
 * Handler for Net.Interfaces table
 */
LONG H_NetIfTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   struct ifaddrs *ifAddrList;
   if (getifaddrs(&ifAddrList) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("H_NetIfTable: call to getifaddrs() failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   char *name = nullptr;
   int ifCount = 0;
   IFLIST *ifList = nullptr;
   LONG rc = SYSINFO_RC_SUCCESS;

   for(struct ifaddrs *p = ifAddrList; p != nullptr; p = p->ifa_next)
   {
      if (p->ifa_addr == nullptr)
         continue;

      if (name != p->ifa_name)
      {
         ifCount++;
         IFLIST *tmp = MemRealloc(ifList, ifCount * sizeof(IFLIST));
         if (tmp == nullptr)
         {
            ifCount--;
            rc = SYSINFO_RC_ERROR;
            break;
         }
         ifList = tmp;
         memset(&ifList[ifCount - 1], 0, sizeof(IFLIST));
         ifList[ifCount - 1].name = p->ifa_name;
         name = p->ifa_name;
      }

      IFLIST *iface = &ifList[ifCount - 1];
      switch(p->ifa_addr->sa_family)
      {
         case AF_INET:
         case AF_INET6:
            {
               // MemRealloc frees the old block on failure, so reset the pointer to avoid a double free during cleanup
               InetAddress *atmp = MemRealloc(iface->addr, (iface->addrCount + 1) * sizeof(InetAddress));
               if (atmp == nullptr)
               {
                  iface->addr = nullptr;
                  rc = SYSINFO_RC_ERROR;
                  break;
               }
               iface->addr = atmp;
               InetAddress *ptmp = MemRealloc(iface->peer, (iface->addrCount + 1) * sizeof(InetAddress));
               if (ptmp == nullptr)
               {
                  iface->peer = nullptr;
                  rc = SYSINFO_RC_ERROR;
                  break;
               }
               iface->peer = ptmp;
               if (p->ifa_addr->sa_family == AF_INET)
               {
                  uint32_t addr = htonl(reinterpret_cast<struct sockaddr_in*>(p->ifa_addr)->sin_addr.s_addr);
                  uint32_t mask = htonl(reinterpret_cast<struct sockaddr_in*>(p->ifa_netmask)->sin_addr.s_addr);
                  iface->addr[iface->addrCount] = InetAddress(addr, mask);
               }
               else
               {
                  iface->addr[iface->addrCount] =
                        InetAddress(reinterpret_cast<struct sockaddr_in6*>(p->ifa_addr)->sin6_addr.s6_addr,
                              BitsInMask(reinterpret_cast<struct sockaddr_in6*>(p->ifa_netmask)->sin6_addr.s6_addr, 16));
               }
               // For point-to-point interfaces ifa_dstaddr holds the remote (peer) address
               iface->peer[iface->addrCount] = ((p->ifa_flags & IFF_POINTOPOINT) && (p->ifa_dstaddr != nullptr)) ?
                     InetAddress::createFromSockaddr(p->ifa_dstaddr) : InetAddress();
               iface->addrCount++;
            }
            break;
         case AF_LINK:
            {
               struct sockaddr_dl *sdl = reinterpret_cast<struct sockaddr_dl*>(p->ifa_addr);
               if (sdl->sdl_alen == 6)
                  memcpy(iface->mac, LLADDR(sdl), 6);
               iface->index = sdl->sdl_index;
               iface->type = static_cast<struct if_data*>(p->ifa_data)->ifi_type;
               iface->mtu = static_cast<struct if_data*>(p->ifa_data)->ifi_mtu;
            }
            break;
      }
      if (rc == SYSINFO_RC_ERROR)
         break;
   }

   if (rc == SYSINFO_RC_SUCCESS)
   {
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

      ResolveLinkAggregation(ifList, ifCount);

      int sock = socket(AF_INET, SOCK_DGRAM, 0);
      char macAddr[32], ipText[64], description[256];
      for(int i = 0; i < ifCount; i++)
      {
         IFLIST *iface = &ifList[i];
         value->addRow();
         value->set(0, iface->index);
         value->set(1, iface->name);
         if ((sock != -1) && GetInterfaceDescription(sock, iface->name, description, sizeof(description)))
            value->set(2, description);
         value->set(3, iface->type);
         value->set(4, iface->mtu);
         value->set(5, BinToStrA(iface->mac, 6, macAddr));

         char ipList[1024] = "", peerList[1024] = "", tmp[80];
         bool havePeer = false;
         for(int j = 0; j < iface->addrCount; j++)
         {
            if (j > 0)
            {
               strlcat(ipList, ", ", sizeof(ipList));
               strlcat(peerList, ", ", sizeof(peerList));
            }
            snprintf(tmp, sizeof(tmp), "%s/%d", iface->addr[j].toStringA(ipText), iface->addr[j].getMaskBits());
            strlcat(ipList, tmp, sizeof(ipList));
            if (iface->peer[j].isValid())
            {
               strlcat(peerList, iface->peer[j].toStringA(ipText), sizeof(peerList));
               havePeer = true;
            }
            else
            {
               strlcat(peerList, "-", sizeof(peerList));
            }
         }
         value->set(6, ipList);
         if (havePeer)
            value->set(7, peerList);
         uint64_t speed, maxSpeed;
         if (GetInterfaceSpeed(iface->name, &speed, &maxSpeed))
         {
            value->set(8, speed);
            value->set(9, maxSpeed);
         }
         value->set(10, iface->aggregate);
      }
      if (sock != -1)
         close(sock);
   }

   for(int i = 0; i < ifCount; i++)
   {
      MemFree(ifList[i].addr);
      MemFree(ifList[i].peer);
   }
   MemFree(ifList);
   freeifaddrs(ifAddrList);
   return rc;
}

/**
 * Handler for interface statistics parameters
 */
LONG H_NetIfInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char ifName[256];
   if (!AgentGetParameterArgA(param, 1, ifName, sizeof(ifName)))
      return SYSINFO_RC_UNSUPPORTED;

   if (ifName[0] == 0)
      return SYSINFO_RC_UNSUPPORTED;

   int ifIndex;
   if ((ifName[0] >= '0') && (ifName[0] <= '9'))
   {
      ifIndex = atoi(ifName);
   }
   else
   {
      ifIndex = if_nametoindex(ifName);
      if (ifIndex == 0)
      {
         nxlog_debug(7, _T("H_NetIfInfo: cannot find interface index for name %hs"), ifName);
         return SYSINFO_RC_UNSUPPORTED;
      }
   }

   struct ifmibdata ifData;
   size_t len = sizeof(ifData);
   int name[] = { CTL_NET, PF_LINK, NETLINK_GENERIC, IFMIB_IFDATA, ifIndex, IFDATA_GENERAL };
   if (sysctl(name, 6, &ifData, &len, nullptr, 0) != 0)
   {
      nxlog_debug(7, _T("H_NetIfInfo: sysctl error for interface %hs index %d"), ifName, ifIndex);
      return SYSINFO_RC_UNSUPPORTED;
   }

   switch(CAST_FROM_POINTER(arg, int))
   {
      case IF_INFO_BYTES_IN:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_ibytes));
         break;
      case IF_INFO_BYTES_IN_64:
         ret_uint64(value, ifData.ifmd_data.ifi_ibytes);
         break;
      case IF_INFO_BYTES_OUT:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_obytes));
         break;
      case IF_INFO_BYTES_OUT_64:
         ret_uint64(value, ifData.ifmd_data.ifi_obytes);
         break;
      case IF_INFO_IN_ERRORS:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_ierrors));
         break;
      case IF_INFO_IN_ERRORS_64:
         ret_uint64(value, ifData.ifmd_data.ifi_ierrors);
         break;
      case IF_INFO_OUT_ERRORS:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_oerrors));
         break;
      case IF_INFO_OUT_ERRORS_64:
         ret_uint64(value, ifData.ifmd_data.ifi_oerrors);
         break;
      case IF_INFO_PACKETS_IN:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_ipackets));
         break;
      case IF_INFO_PACKETS_IN_64:
         ret_uint64(value, ifData.ifmd_data.ifi_ipackets);
         break;
      case IF_INFO_PACKETS_OUT:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_opackets));
         break;
      case IF_INFO_PACKETS_OUT_64:
         ret_uint64(value, ifData.ifmd_data.ifi_opackets);
         break;
      case IF_INFO_IN_DROPS:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_iqdrops));
         break;
      case IF_INFO_IN_DROPS_64:
         ret_uint64(value, ifData.ifmd_data.ifi_iqdrops);
         break;
      case IF_INFO_OUT_DROPS:
         ret_uint(value, static_cast<uint32_t>(ifData.ifmd_data.ifi_oqdrops));
         break;
      case IF_INFO_OUT_DROPS_64:
         ret_uint64(value, ifData.ifmd_data.ifi_oqdrops);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }

   return SYSINFO_RC_SUCCESS;
}


/**
 * Handler for Net.Interface.64BitCounters
 */
LONG H_NetInterface64bitSupport(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   ret_int(value, 1);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get interface name from metric argument (interface name or index)
 */
static bool GetInterfaceNameFromArgument(const TCHAR *param, char *name)
{
   char buffer[256];
   if (!AgentGetParameterArgA(param, 1, buffer, sizeof(buffer)) || (buffer[0] == 0))
      return false;

   char *eptr;
   unsigned long index = strtoul(buffer, &eptr, 10);
   if (*eptr == 0)
      return if_indextoname(static_cast<unsigned int>(index), name) != nullptr;

   strlcpy(name, buffer, IFNAMSIZ);
   return true;
}

/**
 * Handler for Net.Interface.Speed(*) and Net.Interface.MaxSpeed(*) parameters
 */
LONG H_NetIfInfoSpeed(const TCHAR* param, const TCHAR* arg, TCHAR* value, AbstractCommSession* session)
{
   char name[IFNAMSIZ];
   if (!GetInterfaceNameFromArgument(param, name))
      return SYSINFO_RC_UNSUPPORTED;

   uint64_t speed, maxSpeed;
   if (!GetInterfaceSpeed(name, &speed, &maxSpeed))
      return SYSINFO_RC_ERROR;
   ret_uint64(value, (*arg == 'M') ? maxSpeed : speed);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Net.Interface.Description(*) parameter. Returns interface name if description is not set.
 */
LONG H_NetIfDescription(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char name[IFNAMSIZ];
   if (!GetInterfaceNameFromArgument(param, name))
      return SYSINFO_RC_UNSUPPORTED;

   int sock = socket(AF_INET, SOCK_DGRAM, 0);
   if (sock == -1)
      return SYSINFO_RC_ERROR;

   LONG rc = SYSINFO_RC_SUCCESS;
   char description[256];
   if (GetInterfaceDescription(sock, name, description, sizeof(description)))
      ret_mbstring(value, description);
   else if (if_nametoindex(name) != 0)
      ret_mbstring(value, name);
   else
      rc = SYSINFO_RC_NO_SUCH_INSTANCE;
   close(sock);
   return rc;
}

/**
 * Parse TCP state name to BSD tcp_fsm.h state code
 */
static int TCPStateFromName(const TCHAR *name)
{
   static struct { const TCHAR *name; int code; } stateMap[] =
   {
      { _T("ESTABLISHED"), TCPS_ESTABLISHED },
      { _T("SYN_SENT"), TCPS_SYN_SENT },
      { _T("SYN_RECV"), TCPS_SYN_RECEIVED },
      { _T("FIN_WAIT1"), TCPS_FIN_WAIT_1 },
      { _T("FIN_WAIT2"), TCPS_FIN_WAIT_2 },
      { _T("TIME_WAIT"), TCPS_TIME_WAIT },
      { _T("CLOSE"), TCPS_CLOSED },
      { _T("CLOSE_WAIT"), TCPS_CLOSE_WAIT },
      { _T("LAST_ACK"), TCPS_LAST_ACK },
      { _T("LISTEN"), TCPS_LISTEN },
      { _T("CLOSING"), TCPS_CLOSING },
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
 * Handler for Net.IP.Stats.TCPConnections and Net.IP.Stats.TCPConnections(*)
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

   int count = 0;
   size_t len = 0;
   if (sysctlbyname("net.inet.tcp.pcblist", nullptr, &len, nullptr, 0) != 0)
      return SYSINFO_RC_ERROR;

   char *buf = static_cast<char*>(MemAlloc(len));
   if (sysctlbyname("net.inet.tcp.pcblist", buf, &len, nullptr, 0) != 0)
   {
      MemFree(buf);
      return SYSINFO_RC_ERROR;
   }

   struct xinpgen *xig = reinterpret_cast<struct xinpgen*>(buf);
   struct xinpgen *end = reinterpret_cast<struct xinpgen*>(buf + len);

   // Skip the first xinpgen (header)
   xig = reinterpret_cast<struct xinpgen*>(reinterpret_cast<char*>(xig) + xig->xig_len);

   while (xig < end && xig->xig_len > sizeof(struct xinpgen))
   {
      struct xtcpcb *tp = reinterpret_cast<struct xtcpcb*>(xig);
      bool matchState = (targetState == -1 || tp->t_state == targetState);
      bool matchVersion = (ipVersion == 0) ||
                          (ipVersion == 4 && (tp->xt_inp.inp_vflag & INP_IPV4)) ||
                          (ipVersion == 6 && (tp->xt_inp.inp_vflag & INP_IPV6));
      if (matchState && matchVersion)
         count++;
      xig = reinterpret_cast<struct xinpgen*>(reinterpret_cast<char*>(xig) + xig->xig_len);
   }

   MemFree(buf);
   ret_int(value, count);
   return SYSINFO_RC_SUCCESS;
}
