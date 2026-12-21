/*
** NetXMS ntopng traffic connector module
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
** File: metrics.cpp
** Metric, table, and host-level data serving with a two-tier host cache.
**/

#include "ntopng.h"
#include <functional>
#include <algorithm>
#include <map>
#include <vector>

static json_t *GetCachedInterfaceData(json_t *credentials, const char *ifid);
static Mutex s_cacheLock(MutexType::FAST);

/**
 * Buffer size for URL encoded point ID or host key (each is at most 127 characters, and percent
 * encoding triples the length). Both come from stored objects and DCI instances, so they are
 * encoded before going into a query string.
 */
#define ENCODED_ID_BUFFER_SIZE   384

/**
 * Locate a field addressed by a "/"-separated spec, tolerating ntopng's
 * inconsistent shapes: a field may be a flat simple key, a nested object
 * traversed by "/", or a flat key that literally contains dots (host/data.lua
 * uses "bytes.rcvd" while host/active.lua uses nested {"bytes":{"rcvd":...}}).
 */
static json_t *LookupField(json_t *root, const char *spec)
{
   json_t *v = json_object_get(root, spec);   // flat key (incl. flat-dotted)
   if (v != nullptr)
      return v;
   v = json_object_get_by_path_a(root, spec);   // nested, traversed by '/'
   if (v != nullptr)
      return v;
   if (strchr(spec, '/') != nullptr)
   {
      char flat[256];
      strlcpy(flat, spec, sizeof(flat));
      for (char *p = flat; *p != 0; p++)
         if (*p == '/')
            *p = '.';
      v = json_object_get(root, flat);
   }
   return v;
}

static json_t *FindField(json_t *root, const char *spec)
{
   if (root == nullptr)
      return nullptr;
   json_t *v = LookupField(root, spec);
   if (v != nullptr)
      return v;

   // ntopng is inconsistent about "rcvd" vs "recvd" between the active-host list
   // and the per-host detail document - retry once with the alternate spelling.
   const char *alt = (strstr(spec, "recvd") != nullptr) ? "recvd" : ((strstr(spec, "rcvd") != nullptr) ? "rcvd" : nullptr);
   if (alt != nullptr)
   {
      const char *pos = strstr(spec, alt);
      const char *other = !strcmp(alt, "rcvd") ? "recvd" : "rcvd";
      char retry[256];
      snprintf(retry, sizeof(retry), "%.*s%s%s", static_cast<int>(pos - spec), spec, other, pos + strlen(alt));
      v = LookupField(root, retry);
   }
   return v;
}

/**
 * Read numeric value addressed by a "/"-separated spec and format it into a
 * DCI result buffer. Returns DCE_SUCCESS if the field was found and is numeric,
 * DCE_COLLECTION_ERROR if the field is absent or non-numeric.
 */
static DataCollectionError FormatNumericField(json_t *root, const char *path, wchar_t *value, size_t size)
{
   json_t *field = FindField(root, path);
   if (field == nullptr)
      return DCE_COLLECTION_ERROR;
   if (json_is_integer(field))
      nx_swprintf(value, size, L"%lld", static_cast<long long>(json_integer_value(field)));
   else if (json_is_real(field))
      nx_swprintf(value, size, L"%f", json_real_value(field));
   else if (json_is_boolean(field))
      wcslcpy(value, json_is_true(field) ? L"1" : L"0", size);
   else if (json_is_string(field))
      utf8_to_wchar(json_string_value(field), -1, value, size);
   else
      return DCE_COLLECTION_ERROR;
   return DCE_SUCCESS;
}

/**
 * Cache key prefix: base URL (without trailing slashes) and token hash. ntopng tokens belong to
 * users that can be limited to some interfaces and networks, so observers that point to the same
 * instance with different tokens must not share cached documents.
 */
static void GetCacheKeyPrefix(json_t *credentials, char *buffer, size_t size)
{
   const char *baseUrl = json_object_get_string_utf8(credentials, "url", "");
   size_t len = strlen(baseUrl);
   while ((len > 0) && (baseUrl[len - 1] == '/'))
      len--;

   const char *token = json_object_get_string_utf8(credentials, "token", "");
   BYTE hash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(token, strlen(token), hash);
   char hashText[33];
   BinToStrA(hash, 16, hashText);

   snprintf(buffer, size, "%.*s|%s", static_cast<int>(len), baseUrl, hashText);
}

/**
 * Cache TTL in seconds (from credentials, default 30)
 */
static inline uint32_t GetCacheTtl(json_t *credentials)
{
   return json_object_get_uint32(credentials, "cacheTtl", 30);
}

/* ------------------------------------------------------------------------- *
 *  Observer level                                                           *
 * ------------------------------------------------------------------------- */

/**
 * Observer level metric collection. ntopng has no single instance-wide stats
 * endpoint, so version comes from about.lua and uptime from any interface (it is
 * a process-wide counter).
 */
DataCollectionError NtopngGetObserverMetric(const wchar_t *metric, wchar_t *value, size_t size, json_t *credentials)
{
   if (!wcscmp(metric, L"Version"))
   {
      json_t *response = NtopngApiGet(credentials, "/lua/rest/v2/get/ntopng/about.lua");
      if (response == nullptr)
         return DCE_COMM_ERROR;
      DataCollectionError rc = FormatNumericField(json_object_get(response, "rsp"), "version", value, size);
      json_decref(response);
      return rc;
   }
   if (!wcscmp(metric, L"Uptime"))
   {
      // Uptime is process-wide; read it from the first available interface
      json_t *response = NtopngApiGet(credentials, "/lua/rest/v2/get/ntopng/interfaces.lua");
      if (response == nullptr)
         return DCE_COMM_ERROR;
      json_t *interfaces = json_object_get(response, "rsp");
      int32_t ifid = -1;
      if (json_is_array(interfaces) && (json_array_size(interfaces) > 0))
         ifid = json_object_get_int32(json_array_get(interfaces, 0), "ifid", -1);
      json_decref(response);
      if (ifid < 0)
         return DCE_COLLECTION_ERROR;

      char path[128];
      snprintf(path, sizeof(path), "/lua/rest/v2/get/interface/data.lua?ifid=%d", ifid);
      response = NtopngApiGet(credentials, path);
      if (response == nullptr)
         return DCE_COMM_ERROR;
      DataCollectionError rc = FormatNumericField(json_object_get(response, "rsp"), "uptime_sec", value, size);
      json_decref(response);
      return rc;
   }
   return DCE_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------------- *
 *  Point level                                                              *
 * ------------------------------------------------------------------------- */

/**
 * Mapping of point-level metric names to fields in interface/data.lua.
 * Direction is relative to the monitored network: download -> In, upload -> Out.
 * Interface throughput fields are named "bps" but hold bytes per second (no
 * conversion in the REST script, the core counts bytes), hence the factor 8.
 */
static const struct
{
   const wchar_t *name;
   const char *path;
   int multiplier;
} s_pointMetrics[] =
{
   { L"ThroughputIn", "throughput/download/bps", 8 },
   { L"ThroughputOut", "throughput/upload/bps", 8 },
   { L"PacketsIn", "packets_download", 1 },
   { L"PacketsOut", "packets_upload", 1 },
   { L"BytesIn", "bytes_download", 1 },
   { L"BytesOut", "bytes_upload", 1 },
   { L"ActiveHosts", "num_hosts", 1 },
   { L"ActiveFlows", "num_flows", 1 },
   { L"Drops", "drops", 1 },
   { L"TcpRetransmits", "tcpPacketStats/retransmissions", 1 },
   { L"Uptime", "uptime_sec", 1 },
   { nullptr, nullptr, 0 }
};

/**
 * Point level metric collection via cached interface/data.lua document (one
 * fetch per TTL serves all point-level metrics, including the live views'
 * multi-metric stat headers)
 */
DataCollectionError NtopngGetPointMetric(const char *pointId, const wchar_t *metric, wchar_t *value, size_t size, json_t *credentials)
{
   const char *path = nullptr;
   int multiplier = 1;
   for (int i = 0; s_pointMetrics[i].name != nullptr; i++)
   {
      if (!wcscmp(metric, s_pointMetrics[i].name))
      {
         path = s_pointMetrics[i].path;
         multiplier = s_pointMetrics[i].multiplier;
         break;
      }
   }
   if (path == nullptr)
      return DCE_NOT_SUPPORTED;

   LockGuard lockGuard(s_cacheLock);
   json_t *data = GetCachedInterfaceData(credentials, pointId);
   if (data == nullptr)
      return DCE_COMM_ERROR;
   if (multiplier == 1)
      return FormatNumericField(data, path, value, size);

   json_t *field = FindField(data, path);
   if (!json_is_number(field))
      return DCE_COLLECTION_ERROR;
   nx_swprintf(value, size, L"%f", json_number_value(field) * multiplier);
   return DCE_SUCCESS;
}

/**
 * Set cell of last table row from UTF-8 string (ntopng documents are UTF-8)
 */
static inline void SetCellUTF8(Table *table, int column, const char *value)
{
   table->setPreallocated(column, WideStringFromUTF8String(value));
}

/**
 * Parse row limit argument of table metric in form Name(N). Returns true and sets limit
 * (0 = no limit) if metric is the base name with or without valid argument.
 */
static bool ParseRowLimit(const wchar_t *metric, const wchar_t *baseName, int *limit)
{
   size_t len = wcslen(baseName);
   if (wcsncmp(metric, baseName, len))
      return false;
   if (metric[len] == 0)
   {
      *limit = 0;
      return true;
   }
   if (metric[len] != L'(')
      return false;

   wchar_t *eptr;
   long n = wcstol(&metric[len + 1], &eptr, 10);
   if ((n < 1) || (n > 10000) || (*eptr != L')') || (eptr[1] != 0))
      return false;
   *limit = static_cast<int>(n);
   return true;
}

/**
 * Application traffic entry for L7 breakdown tables
 */
struct L7Entry
{
   std::string name;
   std::string breed;
   uint64_t bytesSent;
   uint64_t bytesReceived;
   uint64_t packets;
   uint64_t flows;
};

/**
 * Fill L7 breakdown table. With non-zero limit only the top entries by bytes are listed and
 * the rest is summed up in the row "Other", so tables collected by DCIs keep bounded size.
 */
static void FillL7Table(Table *table, std::vector<L7Entry>& entries, int limit)
{
   table->addColumn(L"APPLICATION", DCI_DT_STRING, L"Application", true);
   table->addColumn(L"BYTES_SENT", DCI_DT_UINT64, L"Bytes sent");
   table->addColumn(L"BYTES_RCVD", DCI_DT_UINT64, L"Bytes received");
   table->addColumn(L"PACKETS", DCI_DT_UINT64, L"Packets");
   table->addColumn(L"FLOWS", DCI_DT_UINT64, L"Flows");
   table->addColumn(L"BREED", DCI_DT_STRING, L"Breed");

   size_t count = entries.size();
   if ((limit > 0) && (count > static_cast<size_t>(limit)))
   {
      std::sort(entries.begin(), entries.end(),
         [] (const L7Entry& a, const L7Entry& b) -> bool { return a.bytesSent + a.bytesReceived > b.bytesSent + b.bytesReceived; });
      count = limit;
   }

   for (size_t i = 0; i < count; i++)
   {
      const L7Entry& e = entries[i];
      table->addRow();
      SetCellUTF8(table, 0, e.name.c_str());
      table->set(1, e.bytesSent);
      table->set(2, e.bytesReceived);
      table->set(3, e.packets);
      table->set(4, e.flows);
      SetCellUTF8(table, 5, e.breed.c_str());
   }

   if (count < entries.size())
   {
      L7Entry other = { "Other", "", 0, 0, 0, 0 };
      for (size_t i = count; i < entries.size(); i++)
      {
         other.bytesSent += entries[i].bytesSent;
         other.bytesReceived += entries[i].bytesReceived;
         other.packets += entries[i].packets;
         other.flows += entries[i].flows;
      }
      table->addRow();
      table->set(0, L"Other");
      table->set(1, other.bytesSent);
      table->set(2, other.bytesReceived);
      table->set(3, other.packets);
      table->set(4, other.flows);
      table->set(5, L"");
   }
}

/**
 * Get host key from ntopng host details link ("/lua/host_details.lua?host=10.0.0.1" or "...?host=10.0.0.1@10").
 * Returns false if link does not contain host.
 */
static bool HostKeyFromLink(const char *link, char *hostKey, size_t size)
{
   const char *p = strstr(link, "?host=");
   if (p == nullptr)
      p = strstr(link, "&host=");
   if (p == nullptr)
      return false;
   p += 6;

   size_t len = 0;
   while ((*p != 0) && (*p != '&') && (len < size - 5))
   {
      if ((*p == '%') && isxdigit(p[1]) && isxdigit(p[2]))
      {
         char hex[3] = { p[1], p[2], 0 };
         hostKey[len++] = static_cast<char>(strtoul(hex, nullptr, 16));
         p += 3;
      }
      else
      {
         hostKey[len++] = *p++;
      }
   }
   hostKey[len] = 0;
   if (len == 0)
      return false;
   if (strchr(hostKey, '@') == nullptr)
      strcat(hostKey, "@0");   // links omit VLAN 0
   return true;
}

/**
 * End of conversation (host pair)
 */
struct ConversationHost
{
   std::string key;
   std::string ip;
   std::string name;
   bool local;
};

/**
 * Conversation (host pair) built from active flows. Host A is the host with the lower key.
 */
struct Conversation
{
   ConversationHost a;
   ConversationHost b;
   uint64_t bytesAtoB;
   uint64_t bytesBtoA;
   uint64_t flows;
   double throughput;
   std::map<std::string, uint64_t> applications;
};

/**
 * Maximum number of active flows read for conversation table, and page size
 */
#define CONVERSATION_FLOW_LIMIT     5000
#define CONVERSATION_FLOW_PAGE_SIZE 500

/**
 * Read end of flow from active flow list entry
 */
static void ReadFlowEndpoint(json_t *endpoint, ConversationHost *host)
{
   host->ip = json_object_get_string_utf8(endpoint, "ip", "");
   host->name = json_object_get_string_utf8(endpoint, "name", "");
   host->local = json_object_get_boolean(endpoint, "localhost", false);
   char key[192];
   snprintf(key, sizeof(key), "%s@%d", host->ip.c_str(), json_object_get_int32(endpoint, "vlan", 0));
   host->key = key;
}

/**
 * Build conversation table (host pairs) from active flows of an interface: the flows with
 * most bytes are merged into host pairs (both directions of a pair in one row) and the top
 * pairs by bytes are returned.
 */
static DataCollectionError GetConversationTable(json_t *credentials, const char *ifid, int limit, Table *table)
{
   std::map<std::string, Conversation> conversations;
   for (int start = 0; start < CONVERSATION_FLOW_LIMIT; start += CONVERSATION_FLOW_PAGE_SIZE)
   {
      // Validated against ntopng 7.1: {"rsp":[{"client":{"ip","name","localhost"[,"vlan"]},"server":{...},
      // "bytes":{"cli_bytes","srv_bytes","total"},"throughput":{"bps"},"application":{"name"},...}],"recordsTotal"}
      char path[512];
      snprintf(path, sizeof(path), "/lua/rest/v2/get/flow/active_list.lua?ifid=%s&start=%d&length=%d&sort=bytes&order=desc",
         ifid, start, CONVERSATION_FLOW_PAGE_SIZE);
      json_t *response = NtopngApiGet(credentials, path);
      json_t *data = json_object_get(response, "rsp");
      if (!json_is_array(data))
      {
         json_decref(response);
         if (start == 0)
            return DCE_COMM_ERROR;
         // Flows already read still give the largest conversations
         nxlog_debug_tag(DEBUG_TAG, 5, L"GetConversationTable(%hs): cannot read flows from position %d, table built from %d flows", ifid, start, start);
         break;
      }

      size_t count = json_array_size(data);
      size_t i;
      json_t *flow;
      json_array_foreach(data, i, flow)
      {
         ConversationHost client, server;
         ReadFlowEndpoint(json_object_get(flow, "client"), &client);
         ReadFlowEndpoint(json_object_get(flow, "server"), &server);
         if (client.ip.empty() || server.ip.empty())
            continue;

         json_t *bytes = json_object_get(flow, "bytes");
         uint64_t clientBytes = json_object_get_uint64(bytes, "cli_bytes", 0);
         uint64_t serverBytes = json_object_get_uint64(bytes, "srv_bytes", 0);

         bool clientIsA = (client.key <= server.key);
         std::string pairKey = clientIsA ? client.key + "|" + server.key : server.key + "|" + client.key;
         auto it = conversations.find(pairKey);
         if (it == conversations.end())
         {
            Conversation c;
            c.a = clientIsA ? client : server;
            c.b = clientIsA ? server : client;
            c.bytesAtoB = 0;
            c.bytesBtoA = 0;
            c.flows = 0;
            c.throughput = 0;
            it = conversations.emplace(pairKey, c).first;
         }

         Conversation& c = it->second;
         c.bytesAtoB += clientIsA ? clientBytes : serverBytes;
         c.bytesBtoA += clientIsA ? serverBytes : clientBytes;
         c.flows++;
         c.throughput += json_number_value(json_object_get(json_object_get(flow, "throughput"), "bps"));
         c.applications[json_object_get_string_utf8(json_object_get(flow, "application"), "name", "Unknown")] += clientBytes + serverBytes;
      }
      json_decref(response);

      if (count < CONVERSATION_FLOW_PAGE_SIZE)
         break;
   }

   std::vector<const Conversation*> sorted;
   sorted.reserve(conversations.size());
   for (const auto& e : conversations)
      sorted.push_back(&e.second);
   std::sort(sorted.begin(), sorted.end(),
      [] (const Conversation *x, const Conversation *y) -> bool { return x->bytesAtoB + x->bytesBtoA > y->bytesAtoB + y->bytesBtoA; });
   if (sorted.size() > static_cast<size_t>(limit))
      sorted.resize(limit);

   table->addColumn(L"HOST_A_KEY", DCI_DT_STRING, L"Host A key", true);
   table->addColumn(L"HOST_A_IP", DCI_DT_STRING, L"Host A IP");
   table->addColumn(L"HOST_A_NAME", DCI_DT_STRING, L"Host A name");
   table->addColumn(L"HOST_A_LOCAL", DCI_DT_INT, L"Host A local");
   table->addColumn(L"HOST_B_KEY", DCI_DT_STRING, L"Host B key", true);
   table->addColumn(L"HOST_B_IP", DCI_DT_STRING, L"Host B IP");
   table->addColumn(L"HOST_B_NAME", DCI_DT_STRING, L"Host B name");
   table->addColumn(L"HOST_B_LOCAL", DCI_DT_INT, L"Host B local");
   table->addColumn(L"BYTES_A_TO_B", DCI_DT_UINT64, L"Bytes A to B");
   table->addColumn(L"BYTES_B_TO_A", DCI_DT_UINT64, L"Bytes B to A");
   table->addColumn(L"FLOWS", DCI_DT_UINT64, L"Flows");
   table->addColumn(L"THROUGHPUT", DCI_DT_FLOAT, L"Throughput");
   table->addColumn(L"APPLICATION", DCI_DT_STRING, L"Application");

   for (const Conversation *c : sorted)
   {
      const std::string *application = nullptr;
      uint64_t applicationBytes = 0;
      for (const auto& a : c->applications)
      {
         if ((application == nullptr) || (a.second > applicationBytes))
         {
            application = &a.first;
            applicationBytes = a.second;
         }
      }

      table->addRow();
      SetCellUTF8(table, 0, c->a.key.c_str());
      SetCellUTF8(table, 1, c->a.ip.c_str());
      SetCellUTF8(table, 2, c->a.name.c_str());
      table->set(3, c->a.local ? 1 : 0);
      SetCellUTF8(table, 4, c->b.key.c_str());
      SetCellUTF8(table, 5, c->b.ip.c_str());
      SetCellUTF8(table, 6, c->b.name.c_str());
      table->set(7, c->b.local ? 1 : 0);
      table->set(8, c->bytesAtoB);
      table->set(9, c->bytesBtoA);
      table->set(10, c->flows);
      table->set(11, c->throughput);
      SetCellUTF8(table, 12, (application != nullptr) ? application->c_str() : "");
   }
   return DCE_SUCCESS;
}

/**
 * Point level table collection
 */
DataCollectionError NtopngGetPointTable(const char *pointId, const wchar_t *metric, shared_ptr<Table> *value, json_t *credentials)
{
   char ifid[ENCODED_ID_BUFFER_SIZE], url[512];
   URLEncode(pointId, ifid, sizeof(ifid));
   auto table = make_shared<Table>();

   int limit;
   if (ParseRowLimit(metric, L"L7Breakdown", &limit))
   {
      snprintf(url, sizeof(url), "/lua/rest/v2/get/interface/l7/data.lua?ifid=%s", ifid);
      json_t *response = NtopngApiGet(credentials, url);
      if (response == nullptr)
         return DCE_COMM_ERROR;

      std::vector<L7Entry> entries;
      json_t *data = json_object_get(response, "rsp");
      if (json_is_array(data))
      {
         size_t i;
         json_t *entry;
         json_array_foreach(data, i, entry)
         {
            // Validated against ntopng 6.7: {"application":{"id","name"},"bytes":{"sent","rcvd","total"},
            // "packets":{"sent","rcvd","total"},"tot_num_flows",...,"breed"}
            json_t *application = json_object_get(entry, "application");
            json_t *bytes = json_object_get(entry, "bytes");
            json_t *packets = json_object_get(entry, "packets");
            L7Entry e;
            e.name = json_is_object(application) ? json_object_get_string_utf8(application, "name", "") : json_object_get_string_utf8(entry, "application", "");
            e.breed = json_object_get_string_utf8(entry, "breed", "");
            e.bytesSent = json_object_get_uint64(bytes, "sent", 0);
            e.bytesReceived = json_object_get_uint64(bytes, "rcvd", 0);
            e.packets = json_object_get_uint64(packets, "total", 0);
            e.flows = json_object_get_uint64(entry, "tot_num_flows", 0);
            entries.push_back(e);
         }
      }
      json_decref(response);
      FillL7Table(table.get(), entries, limit);
   }
   else if (!wcscmp(metric, L"TopTalkers"))
   {
      snprintf(url, sizeof(url), "/lua/rest/v2/get/interface/top/hosts.lua?ifid=%s", ifid);
      json_t *response = NtopngApiGet(credentials, url);
      if (response == nullptr)
         return DCE_COMM_ERROR;

      table->addColumn(L"HOST", DCI_DT_STRING, L"Host", true);
      table->addColumn(L"BYTES", DCI_DT_UINT64, L"Bytes");
      table->addColumn(L"HOST_KEY", DCI_DT_STRING, L"Host key");

      json_t *data = json_object_get(response, "rsp");
      if (json_is_array(data))
      {
         size_t i;
         json_t *entry;
         json_array_foreach(data, i, entry)
         {
            // Validated against ntopng 7.1: {"label","value","url":"/lua/host_details.lua?host=<ip>[@<vlan>]"}
            char hostKey[128];
            if (!HostKeyFromLink(json_object_get_string_utf8(entry, "url", ""), hostKey, sizeof(hostKey)))
               hostKey[0] = 0;
            table->addRow();
            SetCellUTF8(table.get(), 0, json_object_get_string_utf8(entry, "label", json_object_get_string_utf8(entry, "name", "")));
            table->set(1, json_object_get_uint64(entry, "value", json_object_get_uint64(entry, "bytes", 0)));
            SetCellUTF8(table.get(), 2, hostKey);
         }
      }
      json_decref(response);
   }
   else if (!wcscmp(metric, L"DSCPBreakdown"))
   {
      snprintf(url, sizeof(url), "/lua/rest/v2/get/interface/dscp/stats.lua?ifid=%s", ifid);
      json_t *response = NtopngApiGet(credentials, url);
      if (response == nullptr)
         return DCE_COMM_ERROR;

      table->addColumn(L"CLASS", DCI_DT_STRING, L"DSCP class", true);
      table->addColumn(L"BYTES", DCI_DT_UINT64, L"Bytes");

      json_t *data = json_object_get(response, "rsp");
      if (json_is_array(data))
      {
         size_t i;
         json_t *entry;
         json_array_foreach(data, i, entry)
         {
            table->addRow();
            table->set(0, json_object_get_string_utf8(entry, "label", json_object_get_string_utf8(entry, "name", "")));
            table->set(1, json_object_get_uint64(entry, "value", json_object_get_uint64(entry, "bytes", 0)));
         }
      }
      json_decref(response);
   }
   else if (ParseRowLimit(metric, L"Conversations", &limit))
   {
      DataCollectionError rc = GetConversationTable(credentials, ifid, (limit > 0) ? limit : 1000, table.get());
      if (rc != DCE_SUCCESS)
         return rc;
   }
   else
   {
      return DCE_NOT_SUPPORTED;
   }

   *value = table;
   return DCE_SUCCESS;
}

/* ------------------------------------------------------------------------- *
 *  Response cache (interface data, active host list, per-host detail)        *
 * ------------------------------------------------------------------------- */

/**
 * Cached JSON document with refresh-in-progress marker
 */
struct JsonCacheEntry
{
   json_t *data;
   time_t timestamp;      // time of last successful fetch
   time_t lastAttempt;    // time of last fetch attempt (successful or not) - drives retry back-off
   volatile bool processing;

   JsonCacheEntry()
   {
      data = nullptr;
      timestamp = 0;
      lastAttempt = 0;
      processing = false;
   }

   ~JsonCacheEntry()
   {
      json_decref(data);
   }
};

static StringObjectMap<JsonCacheEntry> s_interfaceDataCache(Ownership::True);
static StringObjectMap<JsonCacheEntry> s_pointHostCache(Ownership::True);
static StringObjectMap<JsonCacheEntry> s_hostDetailCache(Ownership::True);

/**
 * Drop cache entries not touched for 10 TTLs (documents referenced once by a live view, hosts
 * that disappeared, observers whose URL changed). Sweeps all maps at most once a minute; called
 * with s_cacheLock held. Entries in flight are never deleted.
 */
static void EvictStaleEntries(time_t now, time_t ttl)
{
   static time_t lastRun = 0;
   if (lastRun > now - 60)
      return;
   lastRun = now;

   time_t cutoff = now - ttl * 10;
   StringObjectMap<JsonCacheEntry> *caches[] = { &s_interfaceDataCache, &s_pointHostCache, &s_hostDetailCache };
   int evicted = 0;
   for (StringObjectMap<JsonCacheEntry> *cache : caches)
   {
      StringList keys = cache->keys();
      for (int i = 0; i < keys.size(); i++)
      {
         JsonCacheEntry *entry = cache->get(keys.get(i));
         if ((entry != nullptr) && !entry->processing && (entry->timestamp < cutoff) && (entry->lastAttempt < cutoff))
         {
            cache->remove(keys.get(i));
            evicted++;
         }
      }
   }
   if (evicted > 0)
      nxlog_debug_tag(DEBUG_TAG, 7, L"EvictStaleEntries: %d cache entries evicted", evicted);
}

/**
 * Get host limit for active host sweep (from credentials, default 100000)
 */
static inline uint32_t GetMaxHosts(json_t *credentials)
{
   return json_object_get_uint32(credentials, "maxHosts", 100000);
}

/**
 * Fetch the full active host list for an interface, paging until exhausted.
 * Returns a new JSON object {"hosts":{hostKey:row,...},"truncated":bool} where
 * hostKey is "ip@vlan" and "truncated" is set when the sweep stopped at the host
 * limit, or nullptr on failure. Called without s_cacheLock held.
 */
static json_t *FetchActiveHosts(json_t *credentials, const char *ifid)
{
   int pageSize = static_cast<int>(json_object_get_uint32(credentials, "pageSize", 1000));
   if (pageSize < 1)
      pageSize = 1000;

   // Hard ceiling on accumulated hosts - a misbehaving backend streaming full pages
   // forever must not exhaust server memory
   size_t maxHosts = GetMaxHosts(credentials);

   char encodedIfid[ENCODED_ID_BUFFER_SIZE];
   URLEncode(ifid, encodedIfid, sizeof(encodedIfid));

   json_t *hosts = json_object();
   bool truncated = true;   // cleared when the end of the list is seen
   for (int page = 1; page <= 100000; page++)
   {
      // Deterministic order so paging under host churn skips or duplicates as little as possible.
      // Sort key name follows ntopng's internal column naming (column_ip); verify against the target version.
      char path[640];
      snprintf(path, sizeof(path), "/lua/rest/v2/get/host/active.lua?ifid=%s&perPage=%d&currentPage=%d&sortColumn=column_ip&sortOrder=asc",
         encodedIfid, pageSize, page);
      json_t *response = NtopngApiGet(credentials, path);
      if (response == nullptr)
      {
         // A truncated sweep must not be served as the authoritative host set (hosts past the
         // failed page would be reported absent); the previous complete sweep stays in cache instead
         nxlog_debug_tag(DEBUG_TAG, 5, L"FetchActiveHosts(%hs): page %d retrieval failed, sweep discarded", ifid, page);
         json_decref(hosts);
         return nullptr;
      }

      json_t *rsp = json_object_get(response, "rsp");
      json_t *data = json_is_array(rsp) ? rsp : json_object_get(rsp, "data");
      if (!json_is_array(data))
      {
         // Changed response format, not an empty list - an empty sweep would report every host absent
         nxlog_debug_tag(DEBUG_TAG, 5, L"FetchActiveHosts(%hs): page %d does not contain host list, sweep discarded", ifid, page);
         json_decref(response);
         json_decref(hosts);
         return nullptr;
      }

      // ntopng may cap the page size; the effective value is echoed in the response
      int effectivePageSize = json_is_object(rsp) ? json_object_get_int32(rsp, "perPage", pageSize) : pageSize;
      if (effectivePageSize < 1)
         effectivePageSize = pageSize;

      size_t count = json_array_size(data);
      size_t sizeBefore = json_object_size(hosts);
      size_t i;
      json_t *row;
      json_array_foreach(data, i, row)
      {
         const char *ip = json_object_get_string_utf8(row, "ip", nullptr);
         if (ip == nullptr)
            continue;
         char hostKey[128];
         snprintf(hostKey, sizeof(hostKey), "%s@%d", ip, json_object_get_int32(row, "vlan", 0));
         json_object_set(hosts, hostKey, row);   // increments reference
      }
      json_decref(response);

      if ((count == 0) || (static_cast<int>(count) < effectivePageSize))
      {
         truncated = false;
         break;
      }

      // A full page without new hosts means the backend answers a page past the end with an earlier
      // page (possible when the host count is a multiple of the page size) - the list is complete
      if (json_object_size(hosts) == sizeBefore)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, L"FetchActiveHosts(%hs): page %d contains no new hosts, end of list assumed", ifid, page);
         truncated = false;
         break;
      }

      if (json_object_size(hosts) >= maxHosts)
         break;
   }

   if (truncated)
      nxlog_debug_tag(DEBUG_TAG, 3, L"FetchActiveHosts(%hs): sweep stopped before end of list (host limit %u), list truncated", ifid, static_cast<uint32_t>(maxHosts));

   json_t *result = json_object();
   json_object_set_new(result, "hosts", hosts);
   json_object_set_new(result, "truncated", json_boolean(truncated));
   return result;
}

/**
 * Get a document from a cache map, refreshing via the supplied fetch function if
 * stale. One caller refreshes while others wait for the result. Assumes
 * s_cacheLock is held; may temporarily release it during I/O. Returns borrowed
 * reference valid while the lock is held.
 */
static json_t *GetCachedDocument(StringObjectMap<JsonCacheEntry> *cache, json_t *credentials, const char *key, std::function<json_t*()> fetch)
{
   wchar_t wkey[640];
   utf8_to_wchar(key, -1, wkey, 640);

   time_t now = time(nullptr);
   time_t ttl = GetCacheTtl(credentials);
   EvictStaleEntries(now, ttl);

   JsonCacheEntry *ce = cache->get(wkey);
   if ((ce != nullptr) && (ce->data != nullptr) && (ce->timestamp >= now - ttl))
      return ce->data;

   if (ce == nullptr)
   {
      ce = new JsonCacheEntry();
      cache->set(wkey, ce);
   }

   if (ce->processing)
   {
      // Another thread is fetching this document - wait for it. Once the fetch completes and the
      // lock is released, EvictStaleEntries (run by a caller with a different TTL) can delete the
      // entry, so it is looked up again after each wait.
      do
      {
         s_cacheLock.unlock();
         ThreadSleepMs(200);
         s_cacheLock.lock();
         ce = cache->get(wkey);
      } while ((ce != nullptr) && ce->processing);
      if (ce == nullptr)
         return nullptr;
   }
   else if (ce->lastAttempt < now - ttl)
   {
      // No attempt within the last TTL - fetch. A failed attempt is not retried before the TTL
      // elapses, so an unreachable analyzer costs one timeout per TTL per document, not one
      // per collection.
      ce->processing = true;
      ce->lastAttempt = now;
      s_cacheLock.unlock();
      json_t *data = fetch();
      s_cacheLock.lock();

      if (data != nullptr)
      {
         json_decref(ce->data);
         ce->data = data;
         ce->timestamp = time(nullptr);
      }
      ce->processing = false;
   }

   // Serve stale data across short outages only; beyond twice the TTL callers see a communication error
   if ((ce->data != nullptr) && (ce->timestamp < now - ttl * 2))
      return nullptr;
   return ce->data;
}

/**
 * Get interface/data.lua document ("rsp" subtree) for a point from cache
 */
static json_t *GetCachedInterfaceData(json_t *credentials, const char *ifid)
{
   char key[512], prefix[384];
   GetCacheKeyPrefix(credentials, prefix, sizeof(prefix));
   snprintf(key, sizeof(key), "%s|%s", prefix, ifid);
   return GetCachedDocument(&s_interfaceDataCache, credentials, key,
      [credentials, ifid]() -> json_t*
      {
         char encodedIfid[ENCODED_ID_BUFFER_SIZE], path[512];
         URLEncode(ifid, encodedIfid, sizeof(encodedIfid));
         snprintf(path, sizeof(path), "/lua/rest/v2/get/interface/data.lua?ifid=%s", encodedIfid);
         json_t *response = NtopngApiGet(credentials, path);
         json_t *data = (response != nullptr) ? json_incref(json_object_get(response, "rsp")) : nullptr;
         json_decref(response);
         return data;
      });
}

/**
 * Get active host list document for a point from cache (see FetchActiveHosts for format)
 */
static json_t *GetCachedActiveHosts(json_t *credentials, const char *ifid)
{
   char key[512], prefix[384];
   GetCacheKeyPrefix(credentials, prefix, sizeof(prefix));
   snprintf(key, sizeof(key), "%s|%s|%u", prefix, ifid, GetMaxHosts(credentials));
   return GetCachedDocument(&s_pointHostCache, credentials, key,
      [credentials, ifid]() { return FetchActiveHosts(credentials, ifid); });
}

/**
 * Find host in cached active host list. On success row is set to the host row, or to nullptr
 * when the host is not active. A host missing from a list truncated at the host limit may still
 * be active, so that is a collection error rather than absence. Assumes s_cacheLock is held.
 */
static DataCollectionError FindActiveHost(json_t *credentials, const char *ifid, const char *hostKey, json_t **row)
{
   json_t *document = GetCachedActiveHosts(credentials, ifid);
   if (document == nullptr)
      return DCE_COMM_ERROR;
   *row = json_object_get(json_object_get(document, "hosts"), hostKey);
   if ((*row == nullptr) && json_is_true(json_object_get(document, "truncated")))
      return DCE_COLLECTION_ERROR;
   return DCE_SUCCESS;
}

/**
 * Get per-host detail document from cache
 */
static json_t *GetCachedHostDetail(json_t *credentials, const char *ifid, const char *hostKey)
{
   char key[640], prefix[384];
   GetCacheKeyPrefix(credentials, prefix, sizeof(prefix));
   snprintf(key, sizeof(key), "%s|%s|%s", prefix, ifid, hostKey);
   return GetCachedDocument(&s_hostDetailCache, credentials, key,
      [credentials, ifid, hostKey]() -> json_t*
      {
         char encodedIfid[ENCODED_ID_BUFFER_SIZE], encodedHostKey[ENCODED_ID_BUFFER_SIZE], path[1024];
         URLEncode(ifid, encodedIfid, sizeof(encodedIfid));
         URLEncode(hostKey, encodedHostKey, sizeof(encodedHostKey));
         snprintf(path, sizeof(path), "/lua/rest/v2/get/host/data.lua?ifid=%s&host=%s", encodedIfid, encodedHostKey);
         json_t *response = NtopngApiGet(credentials, path);
         json_t *data = (response != nullptr) ? json_incref(json_object_get(response, "rsp")) : nullptr;
         json_decref(response);
         return data;
      });
}

/**
 * Active host list retrieval (for matching pass and live views).
 * Built from the tier-1 cache; caller owns the returned array.
 */
ObjectArray<TrafficHostEntry> *NtopngGetActiveHosts(const char *pointId, json_t *credentials)
{
   LockGuard lockGuard(s_cacheLock);
   json_t *document = GetCachedActiveHosts(credentials, pointId);
   if (document == nullptr)
      return nullptr;
   json_t *hosts = json_object_get(document, "hosts");

   auto result = new ObjectArray<TrafficHostEntry>(json_object_size(hosts), 64, Ownership::True);
   const char *hostKey;
   json_t *row;
   void *it = json_object_iter(hosts);
   while (it != nullptr)
   {
      hostKey = json_object_iter_key(it);
      row = json_object_iter_value(it);
      it = json_object_iter_next(hosts, it);

      auto entry = new TrafficHostEntry();
      strlcpy(entry->hostKey, hostKey, sizeof(entry->hostKey));
      entry->ipAddr = InetAddress::parse(json_object_get_string_utf8(row, "ip", ""));
      entry->vlan = json_object_get_int32(row, "vlan", 0);
      entry->macAddr = MacAddress::parse(json_object_get_string_utf8(row, "mac", ""));
      utf8_to_wchar(json_object_get_string_utf8(row, "name", ""), -1, entry->name, 192);
      entry->firstSeen = json_object_get_time(row, "first_seen");
      entry->lastSeen = json_object_get_time(row, "last_seen");
      if (json_object_get_boolean(row, "is_multicast", false))
         entry->flags |= TRAFFIC_HOST_MULTICAST;
      if (json_object_get_boolean(row, "is_broadcast", false))
         entry->flags |= TRAFFIC_HOST_BROADCAST;
      if (json_object_get_boolean(row, "is_blacklisted", false))
         entry->flags |= TRAFFIC_HOST_BLACKLISTED;
      if (json_object_get_boolean(row, "is_localhost", false))
         entry->flags |= TRAFFIC_HOST_LOCAL;
      result->add(entry);
   }
   return result;
}

/**
 * Host level metric collection. Cheap byte/flow/presence metrics are served from
 * the tier-1 active-host cache; packet, TCP and alert counters require the tier-2
 * per-host detail document.
 */
DataCollectionError NtopngGetHostMetric(const char *pointId, const char *hostKey, const wchar_t *metric, wchar_t *value, size_t size, json_t *credentials)
{
   LockGuard lockGuard(s_cacheLock);

   // Presence and byte/flow counters come from the active-host list
   if (!wcscmp(metric, L"Present") || !wcscmp(metric, L"BytesIn") || !wcscmp(metric, L"BytesOut") || !wcscmp(metric, L"ActiveFlows") || !wcscmp(metric, L"Throughput"))
   {
      json_t *row;
      DataCollectionError rc = FindActiveHost(credentials, pointId, hostKey, &row);
      if (rc != DCE_SUCCESS)
         return rc;

      if (!wcscmp(metric, L"Present"))
      {
         wcslcpy(value, (row != nullptr) ? L"1" : L"0", size);
         return DCE_SUCCESS;
      }
      if (row == nullptr)
         return DCE_NO_SUCH_INSTANCE;
      if (!wcscmp(metric, L"BytesIn"))
         return FormatNumericField(row, "bytes/rcvd", value, size);   // active list: nested {bytes:{rcvd}}
      if (!wcscmp(metric, L"BytesOut"))
         return FormatNumericField(row, "bytes/sent", value, size);
      if (!wcscmp(metric, L"Throughput"))
         return FormatNumericField(row, "thpt/bps", value, size);   // active list converts to bits per second
      return FormatNumericField(row, "num_flows/total", value, size);   // ActiveFlows: nested {num_flows:{total}}
   }

   // Everything else needs the detail document (host/data.lua uses flat dotted keys).
   // The active list decides whether the host still exists; a failed detail fetch is a communication error.
   json_t *row;
   DataCollectionError rc = FindActiveHost(credentials, pointId, hostKey, &row);
   if (rc != DCE_SUCCESS)
      return rc;
   if (row == nullptr)
      return DCE_NO_SUCH_INSTANCE;
   json_t *detail = GetCachedHostDetail(credentials, pointId, hostKey);
   if (detail == nullptr)
      return DCE_COMM_ERROR;

   if (!wcscmp(metric, L"PacketsIn"))
      return FormatNumericField(detail, "packets.rcvd", value, size);
   if (!wcscmp(metric, L"PacketsOut"))
      return FormatNumericField(detail, "packets.sent", value, size);
   if (!wcscmp(metric, L"Alerts"))
   {
      json_t *field = FindField(detail, "num_alerts");
      if (field == nullptr)
         field = FindField(detail, "total_alerts");
      if (!json_is_integer(field) && !json_is_real(field))
         return DCE_COLLECTION_ERROR;
      nx_swprintf(value, size, L"%lld", static_cast<long long>(json_number_value(field)));
      return DCE_SUCCESS;
   }
   if (!wcscmp(metric, L"TcpRetransmits"))
   {
      // "tcpPacketStats.sent"/"tcpPacketStats.rcvd" are flat keys holding an object
      json_t *sent = json_object_get(detail, "tcpPacketStats.sent");
      json_t *rcvd = json_object_get(detail, "tcpPacketStats.rcvd");
      if ((sent == nullptr) && (rcvd == nullptr))
         return DCE_COLLECTION_ERROR;
      nx_swprintf(value, size, L"%lld",
         static_cast<long long>((sent != nullptr) ? json_object_get_int64(sent, "retransmissions", 0) : 0) +
         static_cast<long long>((rcvd != nullptr) ? json_object_get_int64(rcvd, "retransmissions", 0) : 0));
      return DCE_SUCCESS;
   }
   return DCE_NOT_SUPPORTED;
}

/**
 * Host level table collection
 */
DataCollectionError NtopngGetHostTable(const char *pointId, const char *hostKey, const wchar_t *metric, shared_ptr<Table> *value, json_t *credentials)
{
   int limit;
   if (ParseRowLimit(metric, L"L7Breakdown", &limit))
   {
      LockGuard lockGuard(s_cacheLock);
      json_t *row;
      DataCollectionError rc = FindActiveHost(credentials, pointId, hostKey, &row);
      if (rc != DCE_SUCCESS)
         return rc;
      if (row == nullptr)
         return DCE_NO_SUCH_INSTANCE;
      json_t *detail = GetCachedHostDetail(credentials, pointId, hostKey);
      if (detail == nullptr)
         return DCE_COMM_ERROR;

      json_t *ndpi = json_object_get(detail, "ndpi");
      if (!json_is_object(ndpi))
         return DCE_COLLECTION_ERROR;

      std::vector<L7Entry> entries;
      const char *app;
      json_t *stats;
      void *it = json_object_iter(ndpi);
      while (it != nullptr)
      {
         app = json_object_iter_key(it);
         stats = json_object_iter_value(it);
         it = json_object_iter_next(ndpi, it);
         if (!json_is_object(stats))
            continue;
         L7Entry e;
         e.name = app;
         e.breed = json_object_get_string_utf8(stats, "breed", "");
         e.bytesSent = json_object_get_uint64(stats, "bytes.sent", 0);
         e.bytesReceived = json_object_get_uint64(stats, "bytes.rcvd", 0);
         e.packets = json_object_get_uint64(stats, "packets.sent", 0) + json_object_get_uint64(stats, "packets.rcvd", 0);
         e.flows = json_object_get_uint64(stats, "num_flows", 0);
         entries.push_back(e);
      }

      auto table = make_shared<Table>();
      FillL7Table(table.get(), entries, limit);
      *value = table;
      return DCE_SUCCESS;
   }

   if (!wcscmp(metric, L"Peers"))
   {
      // The active list decides whether the host still exists; the lock is not held during the flow queries
      {
         LockGuard lockGuard(s_cacheLock);
         json_t *row;
         DataCollectionError rc = FindActiveHost(credentials, pointId, hostKey, &row);
         if (rc != DCE_SUCCESS)
            return rc;
         if (row == nullptr)
            return DCE_NO_SUCH_INSTANCE;
      }

      auto table = make_shared<Table>();
      table->addColumn(L"PEER", DCI_DT_STRING, L"Peer", true);
      table->addColumn(L"VLAN", DCI_DT_INT, L"VLAN", true);
      table->addColumn(L"ROLE", DCI_DT_STRING, L"Role", true);
      table->addColumn(L"BYTES_SENT", DCI_DT_UINT64, L"Bytes sent");
      table->addColumn(L"BYTES_RCVD", DCI_DT_UINT64, L"Bytes received");
      table->addColumn(L"FLOWS", DCI_DT_UINT64, L"Flows");
      table->addColumn(L"PEER_KEY", DCI_DT_STRING, L"Peer key");
      table->addColumn(L"IP", DCI_DT_STRING, L"IP address");

      char encodedIfid[ENCODED_ID_BUFFER_SIZE], encodedHostKey[ENCODED_ID_BUFFER_SIZE];
      URLEncode(pointId, encodedIfid, sizeof(encodedIfid));
      URLEncode(hostKey, encodedHostKey, sizeof(encodedHostKey));

      static const char *criteria[] = { "client", "server" };
      int failures = 0;
      for (int c = 0; c < 2; c++)
      {
         char path[1024];
         snprintf(path, sizeof(path), "/lua/rest/v2/get/flow/aggregated_live_flows.lua?ifid=%s&host=%s&aggregation_criteria=%s",
            encodedIfid, encodedHostKey, criteria[c]);
         json_t *response = NtopngApiGet(credentials, path);
         if (response == nullptr)
         {
            failures++;
            continue;
         }
         json_t *data = json_object_get(response, "rsp");
         if (json_is_object(data))
            data = json_object_get(data, "data");
         if (json_is_array(data))
         {
            size_t i;
            json_t *row;
            json_array_foreach(data, i, row)
            {
               // Peer identity is nested under the aggregation criteria key
               json_t *endpoint = json_object_get(row, criteria[c]);
               if (!json_is_object(endpoint))
                  continue;

               const char *ip = json_object_get_string_utf8(endpoint, "ip", "");
               int32_t vlan = json_object_get_int32(endpoint, "vlan_id", 0);
               char peerKey[128];
               snprintf(peerKey, sizeof(peerKey), "%s@%d", ip, vlan);
               if (!strcmp(peerKey, hostKey))
                  continue;   // aggregation row for the host itself, not a peer

               // ROLE is the role of the peer: rows of criteria "client" are the clients of the queried host
               table->addRow();
               SetCellUTF8(table.get(), 0, json_object_get_string_utf8(endpoint, "label", ip));
               table->set(1, vlan);
               table->set(2, criteria[c]);
               table->set(3, json_object_get_uint64(row, "bytes_sent", 0));
               table->set(4, json_object_get_uint64(row, "bytes_rcvd", 0));
               table->set(5, json_object_get_uint64(row, "num_flows", json_object_get_uint64(row, "flows", 0)));
               SetCellUTF8(table.get(), 6, peerKey);
               SetCellUTF8(table.get(), 7, ip);
            }
         }
         json_decref(response);
      }

      // Peers seen from one side only are still a useful answer; nothing at all is an outage, not an idle host
      if (failures == 2)
         return DCE_COMM_ERROR;
      *value = table;
      return DCE_SUCCESS;
   }

   return DCE_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------------- *
 *  Metric catalog                                                           *
 * ------------------------------------------------------------------------- */

/**
 * Static metric catalog entry
 */
struct MetricCatalogEntry
{
   const wchar_t *name;
   const wchar_t *displayName;
   const wchar_t *unit;
   const wchar_t *description;
   bool isTable;
   uint64_t requiredCapability;
};

static const MetricCatalogEntry s_observerCatalog[] =
{
   { L"Version", L"Version", L"", L"Backend software version", false, 0 },
   { L"Uptime", L"Uptime", L"s", L"Backend process uptime", false, 0 },
   { nullptr, nullptr, nullptr, nullptr, false, 0 }
};

static const MetricCatalogEntry s_pointCatalog[] =
{
   { L"ThroughputIn", L"Throughput (in)", L"bps", L"Download throughput relative to monitored network", false, 0 },
   { L"ThroughputOut", L"Throughput (out)", L"bps", L"Upload throughput relative to monitored network", false, 0 },
   { L"PacketsIn", L"Packets (in)", L"", L"Cumulative download packets", false, 0 },
   { L"PacketsOut", L"Packets (out)", L"", L"Cumulative upload packets", false, 0 },
   { L"BytesIn", L"Bytes (in)", L"B", L"Cumulative download bytes", false, 0 },
   { L"BytesOut", L"Bytes (out)", L"B", L"Cumulative upload bytes", false, 0 },
   { L"ActiveHosts", L"Active hosts", L"", L"Number of active hosts", false, 0 },
   { L"ActiveFlows", L"Active flows", L"", L"Number of active flows", false, 0 },
   { L"Drops", L"Drops", L"", L"Dropped packets", false, 0 },
   { L"TcpRetransmits", L"TCP retransmits", L"", L"TCP retransmissions", false, 0 },
   { L"L7Breakdown", L"L7 breakdown", L"", L"Per-application traffic breakdown", true, TRAFFIC_CAPABILITY_POINT_L7 },
   { L"L7Breakdown(20)", L"L7 breakdown (top 20)", L"", L"Top 20 applications by bytes and row \"Other\" with the rest (change the number for another limit)", true, TRAFFIC_CAPABILITY_POINT_L7 },
   { L"TopTalkers", L"Top talkers", L"", L"Top hosts by traffic", true, TRAFFIC_CAPABILITY_POINT_TOP_TALKERS },
   { L"DSCPBreakdown", L"DSCP breakdown", L"", L"Traffic by DSCP class", true, TRAFFIC_CAPABILITY_POINT_DSCP },
   { L"Conversations(100)", L"Conversations (top 100)", L"", L"Top 100 host pairs by bytes of their active flows (change the number for another limit)", true, TRAFFIC_CAPABILITY_POINT_CONVERSATIONS },
   { nullptr, nullptr, nullptr, nullptr, false, 0 }
};

static const MetricCatalogEntry s_hostCatalog[] =
{
   { L"Host.BytesIn({instance})", L"Bytes (in)", L"B", L"Bytes received by host", false, 0 },
   { L"Host.BytesOut({instance})", L"Bytes (out)", L"B", L"Bytes sent by host", false, 0 },
   { L"Host.PacketsIn({instance})", L"Packets (in)", L"", L"Packets received by host", false, 0 },
   { L"Host.PacketsOut({instance})", L"Packets (out)", L"", L"Packets sent by host", false, 0 },
   { L"Host.ActiveFlows({instance})", L"Active flows", L"", L"Active flows for host", false, 0 },
   { L"Host.Throughput({instance})", L"Throughput", L"bps", L"Current throughput of host (sent and received)", false, 0 },
   { L"Host.TcpRetransmits({instance})", L"TCP retransmits", L"", L"TCP retransmissions for host", false, 0 },
   { L"Host.Alerts({instance})", L"Alerts", L"", L"Engaged alerts for host", false, 0 },
   { L"Host.Present({instance})", L"Present", L"", L"1 if host is in the active table, 0 otherwise", false, TRAFFIC_CAPABILITY_HOST_SET_AUTHORITATIVE },
   { L"Host.L7Breakdown({instance})", L"L7 breakdown", L"", L"Per-application breakdown for host", true, TRAFFIC_CAPABILITY_HOST_L7 },
   { L"Host.Peers({instance})", L"Peers", L"", L"Top peers for host", true, TRAFFIC_CAPABILITY_HOST_PEERS },
   { nullptr, nullptr, nullptr, nullptr, false, 0 }
};

/**
 * Metric catalog for the DCI editor. Credentials are unused - the catalog is
 * static and the caller filters by the observer's capability set.
 */
ObjectArray<TrafficMetricDefinition> *NtopngGetMetricDefinitions(TrafficMetricLevel level, json_t *credentials)
{
   const MetricCatalogEntry *catalog;
   switch (level)
   {
      case TrafficMetricLevel::OBSERVER:
         catalog = s_observerCatalog;
         break;
      case TrafficMetricLevel::POINT:
         catalog = s_pointCatalog;
         break;
      case TrafficMetricLevel::HOST:
         catalog = s_hostCatalog;
         break;
      default:
         return nullptr;
   }

   auto result = new ObjectArray<TrafficMetricDefinition>(16, 16, Ownership::True);
   for (int i = 0; catalog[i].name != nullptr; i++)
   {
      auto def = new TrafficMetricDefinition();
      wcslcpy(def->name, catalog[i].name, MAX_PARAM_NAME);
      wcslcpy(def->displayName, catalog[i].displayName, 256);
      wcslcpy(def->unit, catalog[i].unit, 64);
      wcslcpy(def->description, catalog[i].description, 1024);
      def->isTable = catalog[i].isTable;
      def->requiredCapability = catalog[i].requiredCapability;
      result->add(def);
   }
   return result;
}

/**
 * Remove all completed entries from a cache map. Entries with a fetch in flight
 * are left in place - GetCachedDocument holds borrowed pointers to them across
 * lock releases, so deleting them here would be a use-after-free.
 */
static void ClearCacheMap(StringObjectMap<JsonCacheEntry> *cache)
{
   StringList keys = cache->keys();
   for (int i = 0; i < keys.size(); i++)
   {
      JsonCacheEntry *entry = cache->get(keys.get(i));
      if ((entry != nullptr) && !entry->processing)
         cache->remove(keys.get(i));
   }
}

/**
 * Drop all cached data. Called only from the module shutdown hook, after data
 * collection has stopped, so no waiter in GetCachedDocument can be holding an entry.
 */
void NtopngClearCache()
{
   LockGuard lockGuard(s_cacheLock);
   ClearCacheMap(&s_interfaceDataCache);
   ClearCacheMap(&s_pointHostCache);
   ClearCacheMap(&s_hostDetailCache);
}
