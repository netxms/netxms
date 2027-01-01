/*
** NetXMS - Network Management System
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
** File: dhcp.cpp
**
**/

#include "nxcore.h"
#include <algorithm>
#include <map>

#define DEBUG_TAG L"dhcp"

/**
 * Time to live for cached DHCP scope list used by internal metrics (seconds)
 */
#define DHCP_SCOPE_CACHE_TTL   30

/**
 * Parse network address in "address/bits" notation
 */
static InetAddress ParseNetworkAddress(const wchar_t *text)
{
   if (text == nullptr)
      return InetAddress();

   const wchar_t *slash = wcschr(text, L'/');
   if (slash == nullptr)
      return InetAddress::parse(text);

   wchar_t address[64];
   wcslcpy(address, text, std::min(static_cast<size_t>(slash - text + 1), sizeof(address) / sizeof(wchar_t)));
   InetAddress a = InetAddress::parse(address);
   if (a.isValid())
      a.setMaskBits(wcstol(slash + 1, nullptr, 10));
   return a;
}

/**
 * Parse agent's DHCP.Scopes table
 */
static bool ParseScopeTable(const Table& table, ObjectArray<DhcpScopeInfo> *scopes)
{
   int cId = table.getColumnIndex(L"ID");
   int cNetwork = table.getColumnIndex(L"NETWORK");
   int cName = table.getColumnIndex(L"NAME");
   int cRanges = table.getColumnIndex(L"RANGES");
   int cEnabled = table.getColumnIndex(L"ENABLED");
   int cTotal = table.getColumnIndex(L"TOTAL");
   int cUsed = table.getColumnIndex(L"USED");
   int cDeclined = table.getColumnIndex(L"DECLINED");
   int cFree = table.getColumnIndex(L"FREE");
   if (cId == -1)
      return false;

   for(int i = 0; i < table.getNumRows(); i++)
   {
      auto scope = new DhcpScopeInfo();
      scope->id = table.getAsString(i, cId, L"");
      scope->network = ParseNetworkAddress(table.getAsString(i, cNetwork));
      scope->name = table.getAsString(i, cName, L"");
      scope->ranges = table.getAsString(i, cRanges, L"");
      scope->enabled = (cEnabled == -1) || (table.getAsInt(i, cEnabled) != 0);
      scope->totalAddresses = table.getAsUInt64(i, cTotal);
      scope->usedAddresses = table.getAsUInt64(i, cUsed);
      // Empty DECLINED cell means that DHCP server does not report declined addresses
      const wchar_t *declined = (cDeclined != -1) ? table.getAsString(i, cDeclined) : nullptr;
      if ((declined != nullptr) && (*declined != 0))
      {
         scope->declinedAddresses = table.getAsUInt64(i, cDeclined);
         scope->declinedAddressesKnown = true;
      }
      if (cFree != -1)
      {
         scope->freeAddresses = table.getAsUInt64(i, cFree);
      }
      else if (scope->totalAddresses > scope->usedAddresses + scope->declinedAddresses)
      {
         scope->freeAddresses = scope->totalAddresses - scope->usedAddresses - scope->declinedAddresses;
      }
      scopes->add(scope);
   }
   return true;
}

/**
 * Parse agent's DHCP.Leases table
 */
static bool ParseLeaseTable(const Table& table, ObjectArray<DhcpLeaseInfo> *leases)
{
   int cIpAddress = table.getColumnIndex(L"IP_ADDRESS");
   int cPrefixLength = table.getColumnIndex(L"PREFIX_LENGTH");
   int cScopeId = table.getColumnIndex(L"SCOPE_ID");
   int cMacAddress = table.getColumnIndex(L"MAC_ADDRESS");
   int cClientId = table.getColumnIndex(L"CLIENT_ID");
   int cHostname = table.getColumnIndex(L"HOSTNAME");
   int cType = table.getColumnIndex(L"TYPE");
   int cState = table.getColumnIndex(L"STATE");
   int cLastTransaction = table.getColumnIndex(L"LAST_TRANSACTION");
   int cExpiration = table.getColumnIndex(L"EXPIRATION");
   if (cIpAddress == -1)
      return false;

   for(int i = 0; i < table.getNumRows(); i++)
   {
      InetAddress ipAddress = InetAddress::parse(table.getAsString(i, cIpAddress));
      if (!ipAddress.isValid())
         continue;

      if (cPrefixLength != -1)
      {
         int prefixLength = table.getAsInt(i, cPrefixLength);
         if (prefixLength > 0)
            ipAddress.setMaskBits(prefixLength);
      }

      auto lease = new DhcpLeaseInfo();
      lease->ipAddress = ipAddress;
      lease->scopeId = table.getAsString(i, cScopeId, L"");
      const wchar_t *mac = table.getAsString(i, cMacAddress);
      if ((mac != nullptr) && (*mac != 0))
         lease->macAddress = MacAddress::parse(mac);
      lease->clientId = table.getAsString(i, cClientId, L"");
      lease->hostname = table.getAsString(i, cHostname, L"");
      lease->type = static_cast<int16_t>(table.getAsInt(i, cType));
      lease->state = static_cast<int16_t>(table.getAsInt(i, cState));
      lease->lastTransaction = static_cast<time_t>(table.getAsInt64(i, cLastTransaction));
      lease->expiration = static_cast<time_t>(table.getAsInt64(i, cExpiration));
      leases->add(lease);
   }
   return true;
}

/**
 * Get DHCP scopes from node. Information is read from agent's DHCP.Scopes table if node has agent that
 * provides it, otherwise from network device driver.
 */
DataCollectionError Node::getDhcpScopes(ObjectArray<DhcpScopeInfo> *scopes)
{
   DataCollectionError rc = DCE_NOT_SUPPORTED;
   if ((m_capabilities & NC_IS_NATIVE_AGENT) && !(m_flags & NF_DISABLE_NXCP))
   {
      shared_ptr<Table> table;
      rc = getTableFromAgent(L"DHCP.Scopes", &table);
      if (rc == DCE_SUCCESS)
      {
         if (ParseScopeTable(*table, scopes))
            return DCE_SUCCESS;
         nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpScopes(%s [%u]): invalid DHCP.Scopes table format", m_name, m_id);
         return DCE_INVALID_DATA;
      }
      nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpScopes(%s [%u]): cannot read DHCP.Scopes table from agent (%hs)", m_name, m_id, DataCollectionErrorName(rc));
      if (rc != DCE_NOT_SUPPORTED)
         return rc;
   }

   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return isDHCPServer() ? DCE_COMM_ERROR : rc;

   rc = driver.first->getDhcpScopes(&context, this, driver.second.get(), scopes);
   nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpScopes(%s [%u]): DHCP scopes read from device driver %s (%hs, %d scopes)",
         m_name, m_id, driver.first->getName(), DataCollectionErrorName(rc), scopes->size());
   return rc;
}

/**
 * Get DHCP leases from node. If scope ID is nullptr, leases from all scopes are returned.
 * Information is read from agent's DHCP.Leases table if node has agent that provides it, otherwise
 * from network device driver. Empty scope ID or scope ID containing double quote cannot be passed
 * as metric argument and is reported as non-existing scope.
 */
DataCollectionError Node::getDhcpLeases(const wchar_t *scopeId, ObjectArray<DhcpLeaseInfo> *leases)
{
   if ((scopeId != nullptr) && ((*scopeId == 0) || (wcschr(scopeId, L'"') != nullptr)))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpLeases(%s [%u]): invalid scope ID \"%s\"", m_name, m_id, scopeId);
      return DCE_NO_SUCH_INSTANCE;
   }

   DataCollectionError rc = DCE_NOT_SUPPORTED;
   if ((m_capabilities & NC_IS_NATIVE_AGENT) && !(m_flags & NF_DISABLE_NXCP))
   {
      StringBuffer metric(L"DHCP.Leases");
      if (scopeId != nullptr)
      {
         metric.append(L"(\"");
         metric.append(scopeId);
         metric.append(L"\")");
      }

      shared_ptr<Table> table;
      rc = getTableFromAgent(metric, &table);
      if (rc == DCE_SUCCESS)
      {
         if (ParseLeaseTable(*table, leases))
            return DCE_SUCCESS;
         nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpLeases(%s [%u]): invalid DHCP.Leases table format", m_name, m_id);
         return DCE_INVALID_DATA;
      }
      nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpLeases(%s [%u]): cannot read %s table from agent (%hs)", m_name, m_id, metric.cstr(), DataCollectionErrorName(rc));
      if (rc != DCE_NOT_SUPPORTED)
         return rc;
   }

   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return isDHCPServer() ? DCE_COMM_ERROR : rc;

   int start = leases->size();
   rc = driver.first->getDhcpLeases(&context, this, driver.second.get(), leases);
   if ((rc == DCE_SUCCESS) && (scopeId != nullptr))
   {
      // Scope IDs are matched case insensitively, same as agents do
      for(int i = leases->size() - 1; i >= start; i--)
      {
         if (wcsicmp(leases->get(i)->scopeId, scopeId))
            leases->remove(i);
      }

      // Agents report unknown scope as non-existing instance, so do the same for device driver. Scope without
      // leases is told apart from unknown scope by scope list.
      if (leases->size() == start)
      {
         shared_ptr<ObjectArray<DhcpScopeInfo>> scopes;
         if (getCachedDhcpScopes(&scopes) == DCE_SUCCESS)
         {
            bool found = false;
            for(int i = 0; (i < scopes->size()) && !found; i++)
               found = !wcsicmp(scopes->get(i)->id, scopeId);
            if (!found)
               rc = DCE_NO_SUCH_INSTANCE;
         }
      }
   }
   nxlog_debug_tag(DEBUG_TAG, 5, L"Node::getDhcpLeases(%s [%u]): DHCP leases read from device driver %s (%hs, %d leases)",
         m_name, m_id, driver.first->getName(), DataCollectionErrorName(rc), leases->size() - start);
   return rc;
}

/**
 * Get DHCP scopes from short-lived cache, so DCIs for individual scopes collected at the same time
 * do not cause separate requests to agent or device. Errors are cached as well.
 */
DataCollectionError Node::getCachedDhcpScopes(shared_ptr<ObjectArray<DhcpScopeInfo>> *scopes)
{
   LockGuard lockGuard(m_dhcpScopeCacheLock);
   time_t now = time(nullptr);
   if ((now >= m_dhcpScopeCacheTimestamp + DHCP_SCOPE_CACHE_TTL) || (now < m_dhcpScopeCacheTimestamp))
   {
      auto list = make_shared<ObjectArray<DhcpScopeInfo>>(0, 16, Ownership::True);
      m_dhcpScopeCacheError = getDhcpScopes(list.get());
      if (m_dhcpScopeCacheError == DCE_SUCCESS)
         m_dhcpScopeCache = list;
      else
         m_dhcpScopeCache.reset();
      m_dhcpScopeCacheTimestamp = now;
   }
   *scopes = m_dhcpScopeCache;
   return m_dhcpScopeCacheError;
}

/**
 * Get internal table DHCP.Scopes (same structure as agent's DHCP.Scopes table, but works for any DHCP server
 * source - agent or network device driver)
 */
DataCollectionError Node::getDhcpScopeTable(shared_ptr<Table> *result)
{
   shared_ptr<ObjectArray<DhcpScopeInfo>> scopes;
   DataCollectionError rc = getCachedDhcpScopes(&scopes);
   if (rc != DCE_SUCCESS)
      return rc;

   auto table = make_shared<Table>();
   table->addColumn(L"ID", DCI_DT_STRING, L"ID", true);
   table->addColumn(L"IP_VERSION", DCI_DT_INT, L"IP version");
   table->addColumn(L"NETWORK", DCI_DT_STRING, L"Network");
   table->addColumn(L"NAME", DCI_DT_STRING, L"Name");
   table->addColumn(L"RANGES", DCI_DT_STRING, L"Ranges");
   table->addColumn(L"ENABLED", DCI_DT_INT, L"Enabled");
   table->addColumn(L"TOTAL", DCI_DT_UINT64, L"Total addresses");
   table->addColumn(L"USED", DCI_DT_UINT64, L"Used addresses");
   table->addColumn(L"DECLINED", DCI_DT_UINT64, L"Declined addresses");
   table->addColumn(L"FREE", DCI_DT_UINT64, L"Free addresses");
   table->addColumn(L"UTILIZATION", DCI_DT_FLOAT, L"Utilization");

   for(int i = 0; i < scopes->size(); i++)
   {
      DhcpScopeInfo *scope = scopes->get(i);
      table->addRow();
      table->set(0, scope->id);
      table->set(1, (scope->network.getFamily() == AF_INET6) ? 6 : 4);
      if (scope->network.isValid())
      {
         wchar_t text[64];
         StringBuffer network(scope->network.toString(text));
         network.append(L'/');
         network.append(scope->network.getMaskBits());
         table->set(2, network);
      }
      table->set(3, scope->name);
      table->set(4, scope->ranges);
      table->set(5, scope->enabled ? 1 : 0);
      table->set(6, scope->totalAddresses);
      table->set(7, scope->usedAddresses);
      if (scope->declinedAddressesKnown)
         table->set(8, scope->declinedAddresses);
      table->set(9, scope->freeAddresses);
      table->set(10, (scope->totalAddresses > 0) ? static_cast<double>(scope->usedAddresses) * 100.0 / static_cast<double>(scope->totalAddresses) : 0.0, 2);
   }
   *result = table;
   return DCE_SUCCESS;
}

/**
 * Get internal metric for individual DHCP scope (DHCP.Scope.Total(*), DHCP.Scope.Used(*), DHCP.Scope.Free(*),
 * DHCP.Scope.Declined(*), DHCP.Scope.Utilization(*)). Metric argument is scope ID.
 */
DataCollectionError Node::getDhcpScopeMetric(const wchar_t *name, wchar_t *buffer, size_t size)
{
   static const wchar_t *metrics[] = { L"DHCP.Scope.Total(", L"DHCP.Scope.Used(", L"DHCP.Scope.Free(", L"DHCP.Scope.Declined(", L"DHCP.Scope.Utilization(" };
   int metric = -1;
   for(int i = 0; i < static_cast<int>(sizeof(metrics) / sizeof(metrics[0])); i++)
   {
      if (!wcsnicmp(name, metrics[i], wcslen(metrics[i])))
      {
         metric = i;
         break;
      }
   }
   if (metric == -1)
      return DCE_NOT_SUPPORTED;

   wchar_t scopeId[256];
   if (!AgentGetParameterArgW(name, 1, scopeId, 256) || (scopeId[0] == 0))
      return DCE_NOT_SUPPORTED;

   shared_ptr<ObjectArray<DhcpScopeInfo>> scopes;
   DataCollectionError rc = getCachedDhcpScopes(&scopes);
   if (rc != DCE_SUCCESS)
      return rc;

   DhcpScopeInfo *scope = nullptr;
   for(int i = 0; i < scopes->size(); i++)
   {
      if (!wcsicmp(scopes->get(i)->id, scopeId))
      {
         scope = scopes->get(i);
         break;
      }
   }
   if (scope == nullptr)
      return DCE_NO_SUCH_INSTANCE;

   switch(metric)
   {
      case 0:
         IntegerToString(scope->totalAddresses, buffer);
         break;
      case 1:
         IntegerToString(scope->usedAddresses, buffer);
         break;
      case 2:
         IntegerToString(scope->freeAddresses, buffer);
         break;
      case 3:
         if (!scope->declinedAddressesKnown)
            return DCE_NOT_SUPPORTED;
         IntegerToString(scope->declinedAddresses, buffer);
         break;
      case 4:
         nx_swprintf(buffer, size, L"%.2f", (scope->totalAddresses > 0) ? static_cast<double>(scope->usedAddresses) * 100.0 / static_cast<double>(scope->totalAddresses) : 0.0);
         break;
   }
   return DCE_SUCCESS;
}

/**
 * Check if node is a DHCP server (configuration poll). DHCP information is checked via agent first and then
 * via network device driver. Capability is cleared only when every source gives definite negative answer
 * (DCE_NOT_SUPPORTED) and all transports normally available for the node were usable in this poll. Any other
 * error (communication error, device rejecting command, etc.) keeps capability unchanged.
 */
bool Node::confPollDhcpServer(NodeDeviceContext *deviceContext)
{
   const wchar_t *source = nullptr;
   bool unknown = false;

   if ((m_capabilities & NC_IS_NATIVE_AGENT) && !(m_flags & NF_DISABLE_NXCP))
   {
      shared_ptr<Table> table;
      DataCollectionError rc = getTableFromAgent(L"DHCP.Scopes", &table);
      if (rc == DCE_SUCCESS)
         source = L"agent";
      else if (rc != DCE_NOT_SUPPORTED)
         unknown = true;
   }

   if (source == nullptr)
   {
      DataCollectionError rc = DCE_NOT_SUPPORTED;
      auto driver = getUsableDriverWithData(deviceContext);
      if (driver.first != nullptr)
      {
         ObjectArray<DhcpScopeInfo> scopes(0, 16, Ownership::True);
         rc = driver.first->getDhcpScopes(deviceContext, this, driver.second.get(), &scopes);
         if (rc == DCE_SUCCESS)
            source = driver.first->getName();
      }
      if (rc == DCE_NOT_SUPPORTED)
      {
         // Transport that failed in this poll (for example SSH timeout) is not in configuration poll's
         // device context, so driver may report "not supported" only because it cannot reach the device
         NodeDeviceContext fullContext(self());
         if (deviceContext->getAvailableTransports() != fullContext.getAvailableTransports())
            unknown = true;
      }
      else if (rc != DCE_SUCCESS)
      {
         unknown = true;
      }
   }

   bool hasChanges = false;
   lockProperties();
   if (source != nullptr)
   {
      if (!(m_capabilities & NC_IS_DHCP_SERVER))
         hasChanges = true;
      m_capabilities |= NC_IS_DHCP_SERVER;
      unlockProperties();
      sendPollerMsg(L"   DHCP server information is available from %s", source);
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): DHCP server information is available from %s", m_name, source);
   }
   else if (!unknown)
   {
      if (m_capabilities & NC_IS_DHCP_SERVER)
         hasChanges = true;
      m_capabilities &= ~NC_IS_DHCP_SERVER;
      unlockProperties();
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): DHCP server information is not available", m_name);
   }
   else
   {
      unlockProperties();
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): cannot check if node is a DHCP server, capability unchanged", m_name);
   }
   return hasChanges;
}

/**
 * Maximum age of lease snapshot (in seconds) for using leases without expiration time. Such leases cannot expire by
 * themselves, so they would be used forever if DHCP server is not accessible anymore.
 */
#define MAX_AGE_FOR_LEASES_WITHOUT_EXPIRATION   86400

/**
 * Order of MAC addresses in lease snapshot (all addresses there are 6 bytes long)
 */
static inline int CompareMacAddresses(const MacAddress& a1, const MacAddress& a2)
{
   return memcmp(a1.value(), a2.value(), MAC_ADDR_LENGTH);
}

/**
 * Get copy of IP address with mask set to full address length, so that only address itself is compared by InetAddress::compareTo()
 */
static inline InetAddress HostAddress(const InetAddress& a)
{
   InetAddress h(a);
   h.setMaskBits((a.getFamily() == AF_INET) ? 32 : 128);
   return h;
}

/**
 * Check if first lease is a better match than second one for the same IP or MAC address. IPv4 leases are preferred because client
 * can have leases for both protocols. Then more recently renewed lease is preferred. Not all DHCP servers provide time of last
 * transaction, in that case one that expires later is selected.
 */
static bool IsBetterMatch(const DhcpLeaseRecord& l1, const DhcpLeaseRecord& l2)
{
   if (l1.ipAddress.getFamily() != l2.ipAddress.getFamily())
      return l1.ipAddress.getFamily() == AF_INET;
   if ((l1.lastTransaction != 0) && (l2.lastTransaction != 0))
      return l1.lastTransaction > l2.lastTransaction;
   return l1.expiration > l2.expiration;
}

/**
 * Create snapshot from list of leases reported by DHCP server
 */
DhcpLeaseSnapshot::DhcpLeaseSnapshot(int32_t zoneUIN, const ObjectArray<DhcpLeaseInfo>& leases, time_t timestamp)
{
   m_zoneUIN = zoneUIN;
   m_timestamp = timestamp;

   m_leases.reserve(leases.size());
   for(int i = 0; i < leases.size(); i++)
   {
      const DhcpLeaseInfo *lease = leases.get(i);
      if ((lease->state != DHCP_LEASE_STATE_ACTIVE) || !lease->ipAddress.isValidUnicast())
         continue;
      if ((lease->ipAddress.getFamily() == AF_INET6) && (lease->ipAddress.getHostBits() > 0))
         continue;   // Delegated prefix
      if (!lease->macAddress.isValid() || (lease->macAddress.length() != MAC_ADDR_LENGTH) || lease->macAddress.isBroadcast() || lease->macAddress.isMulticast())
         continue;

      DhcpLeaseRecord r;
      r.ipAddress = HostAddress(lease->ipAddress);
      r.macAddress = lease->macAddress;
      if (!lease->hostname.isEmpty())
      {
         char *hostname = UTF8StringFromWideString(lease->hostname);
         r.hostname = hostname;
         MemFree(hostname);
      }
      r.lastTransaction = lease->lastTransaction;
      r.expiration = lease->expiration;
      m_leases.push_back(std::move(r));
   }
   m_leases.shrink_to_fit();

   std::sort(m_leases.begin(), m_leases.end(),
      [] (const DhcpLeaseRecord& l1, const DhcpLeaseRecord& l2) { return l1.ipAddress.compareTo(l2.ipAddress) < 0; });

   m_macIndex.resize(m_leases.size());
   for(size_t i = 0; i < m_macIndex.size(); i++)
      m_macIndex[i] = static_cast<uint32_t>(i);
   std::sort(m_macIndex.begin(), m_macIndex.end(),
      [this] (uint32_t i1, uint32_t i2) { return CompareMacAddresses(m_leases[i1].macAddress, m_leases[i2].macAddress) < 0; });
}

/**
 * Check if lease is still active at given time
 */
bool DhcpLeaseSnapshot::isActive(const DhcpLeaseRecord& lease, time_t now) const
{
   return (lease.expiration != 0) ? (lease.expiration > now) : (now - m_timestamp < MAX_AGE_FOR_LEASES_WITHOUT_EXPIRATION);
}

/**
 * Find active lease by IP address. Returned pointer is valid while snapshot exists.
 */
const DhcpLeaseRecord *DhcpLeaseSnapshot::findByIP(const InetAddress& ipAddr, time_t now) const
{
   InetAddress key = HostAddress(ipAddr);
   auto it = std::lower_bound(m_leases.begin(), m_leases.end(), key,
      [] (const DhcpLeaseRecord& l, const InetAddress& a) { return l.ipAddress.compareTo(a) < 0; });
   const DhcpLeaseRecord *match = nullptr;
   for(; (it != m_leases.end()) && it->ipAddress.equals(key); ++it)
   {
      if (isActive(*it, now) && ((match == nullptr) || IsBetterMatch(*it, *match)))
         match = &(*it);
   }
   return match;
}

/**
 * Find active lease by MAC address. Returned pointer is valid while snapshot exists.
 */
const DhcpLeaseRecord *DhcpLeaseSnapshot::findByMAC(const MacAddress& macAddr, time_t now) const
{
   if (macAddr.length() != MAC_ADDR_LENGTH)
      return nullptr;

   auto it = std::lower_bound(m_macIndex.begin(), m_macIndex.end(), macAddr,
      [this] (uint32_t i, const MacAddress& a) { return CompareMacAddresses(m_leases[i].macAddress, a) < 0; });
   const DhcpLeaseRecord *match = nullptr;
   for(; (it != m_macIndex.end()) && m_leases[*it].macAddress.equals(macAddr); ++it)
   {
      const DhcpLeaseRecord& lease = m_leases[*it];
      if (isActive(lease, now) && ((match == nullptr) || IsBetterMatch(lease, *match)))
         match = &lease;
   }
   return match;
}

/**
 * Find MAC addresses with active leases that contain given pattern. Search stops when result set reaches given size.
 */
void DhcpLeaseSnapshot::findMacAddressByPattern(const BYTE *macPattern, size_t macPatternSize, HashSet<MacAddress> *hs, int limit, time_t now) const
{
   for(const DhcpLeaseRecord& lease : m_leases)
   {
      if (hs->size() >= limit)
         break;
      if (isActive(lease, now) && (memmem(lease.macAddress.value(), MAC_ADDR_LENGTH, macPattern, macPatternSize) != nullptr))
         hs->put(lease.macAddress);
   }
}

/**
 * Lease snapshots for all DHCP servers (key is node object ID)
 */
static std::map<uint32_t, shared_ptr<DhcpLeaseSnapshot>> s_leaseSnapshots;
static RWLock s_leaseSnapshotLock;

/**
 * Set current lease snapshot for given DHCP server node
 */
void NXCORE_EXPORTABLE SetDhcpLeaseSnapshot(uint32_t nodeId, const shared_ptr<DhcpLeaseSnapshot>& snapshot)
{
   WriteLockGuard lockGuard(s_leaseSnapshotLock);
   s_leaseSnapshots[nodeId] = snapshot;
}

/**
 * Remove lease snapshot of given node
 */
void NXCORE_EXPORTABLE RemoveDhcpLeaseSnapshot(uint32_t nodeId)
{
   WriteLockGuard lockGuard(s_leaseSnapshotLock);
   s_leaseSnapshots.erase(nodeId);
}

/**
 * Get current lease snapshot of given node. Returns nullptr if leases were not read yet or node is not a DHCP server.
 */
shared_ptr<DhcpLeaseSnapshot> NXCORE_EXPORTABLE GetDhcpLeaseSnapshot(uint32_t nodeId)
{
   ReadLockGuard lockGuard(s_leaseSnapshotLock);
   auto it = s_leaseSnapshots.find(nodeId);
   return (it != s_leaseSnapshots.end()) ? it->second : shared_ptr<DhcpLeaseSnapshot>();
}

/**
 * Find active DHCP lease for given IP address on any DHCP server in given zone
 */
bool NXCORE_EXPORTABLE FindDhcpLeaseByIP(int32_t zoneUIN, const InetAddress& ipAddr, DhcpLeaseRecord *lease)
{
   if (!ipAddr.isValidUnicast())
      return false;

   time_t now = time(nullptr);
   ReadLockGuard lockGuard(s_leaseSnapshotLock);
   const DhcpLeaseRecord *match = nullptr;
   for(const auto& s : s_leaseSnapshots)
   {
      if (s.second->getZoneUIN() != zoneUIN)
         continue;
      const DhcpLeaseRecord *r = s.second->findByIP(ipAddr, now);
      if ((r != nullptr) && ((match == nullptr) || IsBetterMatch(*r, *match)))
         match = r;
   }
   if (match == nullptr)
      return false;
   *lease = *match;
   return true;
}

/**
 * Find active DHCP lease for given MAC address on any DHCP server
 */
bool NXCORE_EXPORTABLE FindDhcpLeaseByMAC(const MacAddress& macAddr, DhcpLeaseRecord *lease)
{
   if (!macAddr.isValid())
      return false;

   time_t now = time(nullptr);
   ReadLockGuard lockGuard(s_leaseSnapshotLock);
   const DhcpLeaseRecord *match = nullptr;
   for(const auto& s : s_leaseSnapshots)
   {
      const DhcpLeaseRecord *r = s.second->findByMAC(macAddr, now);
      if ((r != nullptr) && ((match == nullptr) || IsBetterMatch(*r, *match)))
         match = r;
   }
   if (match == nullptr)
      return false;
   *lease = *match;
   return true;
}

/**
 * Find MAC addresses with active leases on any DHCP server that contain given pattern
 */
void FindDhcpLeaseMacAddressByPattern(const BYTE *macPattern, size_t macPatternSize, HashSet<MacAddress> *hs, int limit)
{
   time_t now = time(nullptr);
   ReadLockGuard lockGuard(s_leaseSnapshotLock);
   for(const auto& s : s_leaseSnapshots)
      s.second->findMacAddressByPattern(macPattern, macPatternSize, hs, limit, now);
}

/**
 * Update snapshot of DHCP leases used for address resolution (topology poll). Previous snapshot is kept if leases cannot be read,
 * because expiration of each lease is checked when it is used.
 */
void Node::updateDhcpLeaseSnapshot()
{
   if (!isDHCPServer())
   {
      RemoveDhcpLeaseSnapshot(m_id);
      return;
   }

   ObjectArray<DhcpLeaseInfo> leases(0, 1024, Ownership::True);
   DataCollectionError rc = getDhcpLeases(nullptr, &leases);
   if (rc == DCE_SUCCESS)
   {
      auto snapshot = make_shared<DhcpLeaseSnapshot>(m_zoneUIN, leases, time(nullptr));
      SetDhcpLeaseSnapshot(m_id, snapshot);
      sendPollerMsg(PollOutputLevel::INFO, L"DHCP leases retrieved (%d active leases)", static_cast<int>(snapshot->size()));
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"DHCP leases retrieved from node %s [%u] (%d records, %d active leases with known MAC address)",
         m_name, m_id, leases.size(), static_cast<int>(snapshot->size()));
   }
   else if (rc == DCE_NOT_SUPPORTED)
   {
      RemoveDhcpLeaseSnapshot(m_id);
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"DHCP server on node %s [%u] does not provide lease information", m_name, m_id);
   }
   else
   {
      sendPollerMsg(PollOutputLevel::WARNING, L"Cannot read DHCP leases");
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"Cannot read DHCP leases from node %s [%u] (%hs)", m_name, m_id, DataCollectionErrorName(rc));
   }
}
