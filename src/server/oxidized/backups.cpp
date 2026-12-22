/*
** NetXMS Oxidized integration module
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
** File: backups.cpp
**/

#include "oxidized.h"
#include <unordered_map>
#include <vector>
#include <string>

/**
 * Number of leading OID hex digits used as backup ID. 13 digits (52 bits) plus one keeps IDs positive and
 * within 2^53, so they survive JSON clients that store numbers as doubles.
 */
#define BACKUP_ID_HEX_DIGITS  13

/**
 * Largest possible backup ID
 */
static const int64_t MAX_BACKUP_ID = (INT64_C(1) << (BACKUP_ID_HEX_DIGITS * 4));

/**
 * Derive backup ID from git object ID, so the same revision always gets the same ID.
 * Returns -1 if OID is not a valid hex string of sufficient length.
 */
static int64_t BackupIdFromOid(const char *oid)
{
   int64_t id = 0;
   for(int i = 0; i < BACKUP_ID_HEX_DIGITS; i++)
   {
      char c = oid[i];
      int digit;
      if ((c >= '0') && (c <= '9'))
         digit = c - '0';
      else if ((c >= 'a') && (c <= 'f'))
         digit = c - 'a' + 10;
      else if ((c >= 'A') && (c <= 'F'))
         digit = c - 'A' + 10;
      else
         return -1;  // also stops at terminating zero of short strings
      id = (id << 4) | digit;
   }
   return id + 1;
}

/**
 * Cached version metadata
 */
struct VersionInfo
{
   std::string oid;
   int64_t id;
   time_t timestamp;

   VersionInfo() : id(-1), timestamp(0) {}
   VersionInfo(const char *_oid, int64_t _id, time_t _timestamp) : oid(_oid), id(_id), timestamp(_timestamp) {}
};

/**
 * Versions fetched from one group, newest first
 */
struct VersionList
{
   std::string group;
   std::vector<VersionInfo> versions;
};

static std::unordered_map<uint32_t, shared_ptr<const VersionList>> s_versionCache;
static Mutex s_versionCacheMutex;

/**
 * Get Oxidized node name and group from custom attributes.
 * Returns false if node is not registered.
 */
static bool GetOxidizedNodeInfo(const Node& node, char *name, size_t nameSize, char *group, size_t groupSize)
{
   SharedString model = node.getCustomAttribute(L"$oxidized.model");
   if (model.isEmpty())
      return false;

   snprintf(name, nameSize, "%u", node.getId());

   SharedString wgroup = GetPublishedOxidizedGroup(node);
   if (!wgroup.isEmpty())
      wchar_to_utf8(wgroup.cstr(), -1, group, groupSize);
   else
      group[0] = 0;

   return true;
}

/**
 * Build node_full string for version API (group/name or just name)
 */
static void BuildNodeFull(const char *name, const char *group, char *nodeFullOut, size_t size)
{
   if (group[0] != 0)
      snprintf(nodeFullOut, size, "%s/%s", group, name);
   else
      strlcpy(nodeFullOut, name, size);
}

/**
 * Build URL path with optional group prefix
 */
static void BuildNodePath(const char *prefix, const char *name, const char *group, const char *suffix, char *pathOut, size_t size)
{
   if (group[0] != 0)
      snprintf(pathOut, size, "%s/%s/%s%s", prefix, group, name, suffix);
   else
      snprintf(pathOut, size, "%s/%s%s", prefix, name, suffix);
}

/**
 * Parse Oxidized timestamp string to time_t.
 * Format: "YYYY-MM-DD HH:MM:SS +ZZZZ" or "YYYY-MM-DD HH:MM:SS UTC"
 */
static time_t ParseOxidizedTimestamp(const char *ts)
{
   if (ts == nullptr)
      return 0;

   struct tm tm;
   memset(&tm, 0, sizeof(tm));
   const char *zone = strptime(ts, "%Y-%m-%d %H:%M:%S", &tm);
   if (zone == nullptr)
      return 0;

   time_t t = timegm(&tm);
   while(*zone == ' ')
      zone++;
   if (((*zone == '+') || (*zone == '-')) && isdigit(zone[1]) && isdigit(zone[2]) && isdigit(zone[3]) && isdigit(zone[4]))
   {
      int offset = ((zone[1] - '0') * 10 + (zone[2] - '0')) * 3600 + ((zone[3] - '0') * 10 + (zone[4] - '0')) * 60;
      t -= (*zone == '-') ? -offset : offset;
   }
   return t;
}

/**
 * Compare the complete response, which may contain embedded NULs, to an Oxidized error message.
 */
static bool MatchesErrorResponse(const char *data, size_t size, const char *message, size_t messageSize)
{
   return (size == messageSize) && !memcmp(data, message, size);
}

/**
 * Fetch version list from Oxidized and update OID cache for given node.
 * Returns the same list that was cached, or nullptr on failure.
 */
static shared_ptr<const VersionList> FetchAndCacheVersionList(uint32_t nodeId, const char *name, const char *group)
{
   char nodeFull[512], encodedNodeFull[512], endpoint[512];
   BuildNodeFull(name, group, nodeFull, sizeof(nodeFull));
   URLEncode(nodeFull, encodedNodeFull, sizeof(encodedNodeFull));
   snprintf(endpoint, sizeof(endpoint), "node/version.json?node_full=%s", encodedNodeFull);

   json_t *versions = OxidizedApiRequest(endpoint);
   if (versions == nullptr || !json_is_array(versions))
   {
      if (versions != nullptr)
         json_decref(versions);
      return nullptr;
   }

   auto list = make_shared<VersionList>();
   list->group = group;
   size_t index;
   json_t *entry;
   json_array_foreach(versions, index, entry)
   {
      const char *oid = json_object_get_string_utf8(entry, "oid", nullptr);
      if ((oid == nullptr) || (*oid == 0))
         continue;
      int64_t id = BackupIdFromOid(oid);
      if (id < 0)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"FetchAndCacheVersionList(%hs): ignoring version with invalid OID \"%hs\"", nodeFull, oid);
         continue;
      }
      time_t timestamp = ParseOxidizedTimestamp(json_object_get_string_utf8(entry, "time", nullptr));
      list->versions.emplace_back(oid, id, timestamp);
   }
   json_decref(versions);

   {
      LockGuard lg(s_versionCacheMutex);
      s_versionCache[nodeId] = list;
   }

   return list;
}

/**
 * Find version with given backup ID in version list. Returns number of matching versions (0, 1, or 2 if
 * ID is ambiguous); on single match version is copied to "version".
 */
static int FindVersion(const VersionList& list, int64_t backupId, VersionInfo *version)
{
   int matches = 0;
   for(const VersionInfo& v : list.versions)
   {
      if (v.id != backupId)
         continue;
      if (++matches > 1)
         break;
      *version = v;
   }
   return matches;
}

/**
 * Get version info for given backup ID. Uses cached version list and fetches it again from Oxidized
 * if ID is not there (cache is empty after restart and does not contain versions added since last fetch).
 * Returns false if ID does not identify exactly one version.
 */
static bool GetVersionById(const Node& node, const char *name, const char *group, int64_t backupId, VersionInfo *version)
{
   if ((backupId <= 0) || (backupId > MAX_BACKUP_ID))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"GetVersionById(%s [%u], " INT64_FMTW L"): invalid backup ID", node.getName(), node.getId(), backupId);
      return false;
   }

   shared_ptr<const VersionList> list;
   {
      LockGuard lg(s_versionCacheMutex);
      auto it = s_versionCache.find(node.getId());
      if ((it != s_versionCache.end()) && (it->second->group == group))
         list = it->second;
   }

   int matches = (list != nullptr) ? FindVersion(*list, backupId, version) : 0;
   if (matches == 0)
   {
      list = FetchAndCacheVersionList(node.getId(), name, group);
      if (list == nullptr)
         return false;
      matches = FindVersion(*list, backupId, version);
   }

   if (matches != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"GetVersionById(%s [%u], " INT64_FMTW L"): %s", node.getName(), node.getId(), backupId,
         (matches == 0) ? L"no such version" : L"backup ID matches more than one version");
      return false;
   }
   return true;
}

/**
 * Fetch configuration of given version. Returns configuration text or nullptr on failure.
 */
static char *FetchVersionContent(const Node& node, const char *name, const char *group, const VersionInfo& version, size_t *size)
{
   // node/fetch ignores the version and always returns the latest config, while
   // version/view.json breaks on binary content - .text returns the exact version as raw text.
   char encodedName[512], encodedGroup[256], encodedOid[256], fetchEndpoint[1280];
   URLEncode(name, encodedName, sizeof(encodedName));
   URLEncode(group, encodedGroup, sizeof(encodedGroup));
   URLEncode(version.oid.c_str(), encodedOid, sizeof(encodedOid));
   snprintf(fetchEndpoint, sizeof(fetchEndpoint), "node/version/view.text?node=%s&oid=%s%s%s",
      encodedName, encodedOid, (group[0] != 0) ? "&group=" : "", encodedGroup);

   *size = 0;
   char *configText = OxidizedApiRequestText(fetchEndpoint, size);
   if ((configText == nullptr) || (*size == 0))
   {
      MemFree(configText);
      return nullptr;
   }

   static const char versionNotFound[] = "version not found";
   if (MatchesErrorResponse(configText, *size, versionNotFound, sizeof(versionNotFound) - 1))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"FetchVersionContent(%s [%u], %hs): version not found", node.getName(), node.getId(), version.oid.c_str());
      MemFree(configText);
      return nullptr;
   }
   return configText;
}

/**
 * Build backup data from version info and its content (takes ownership of content)
 */
static BackupData CreateBackupData(const VersionInfo& version, char *configText, size_t configSize)
{
   BackupData backup;
   backup.id = version.id;
   backup.timestamp = version.timestamp;
   backup.lastCheckTime = version.timestamp;
   backup.isBinary = false;
   backup.runningConfig = reinterpret_cast<BYTE*>(configText);
   backup.runningConfigSize = configSize;
   CalculateSHA256Hash(backup.runningConfig, backup.runningConfigSize, backup.runningConfigHash);
   // startupConfig stays nullptr (Oxidized only provides one config)
   return backup;
}

/**
 * Get status of last backup job
 */
std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo> OxidizedGetLastJobStatus(const Node& node)
{
   char name[256], group[128];
   if (!GetOxidizedNodeInfo(node, name, sizeof(name), group, sizeof(group)))
      return std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo>(DeviceBackupApiStatus::DEVICE_NOT_REGISTERED, DeviceBackupJobInfo());

   json_t *nodeList = GetCachedNodeList();
   if (nodeList == nullptr)
      return std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, DeviceBackupJobInfo());

   json_t *entry = FindOxidizedNodeByName(nodeList, name);
   if (entry == nullptr)
   {
      json_decref(nodeList);
      return std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo>(DeviceBackupApiStatus::DEVICE_NOT_REGISTERED, DeviceBackupJobInfo());
   }

   DeviceBackupJobInfo info;

   // Get last backup status from the "last" sub-object
   json_t *last = json_object_get(entry, "last");
   const char *status = nullptr;
   if (last != nullptr)
      status = json_object_get_string_utf8(last, "status", nullptr);

   // Also check top-level status
   if (status == nullptr)
      status = json_object_get_string_utf8(entry, "status", nullptr);

   if (status != nullptr)
   {
      if (!stricmp(status, "success"))
         info.status = DeviceBackupJobStatus::SUCCESSFUL;
      else if (!stricmp(status, "no_connection") || !stricmp(status, "timeout"))
         info.status = DeviceBackupJobStatus::FAILED;
      else if (!stricmp(status, "never"))
         info.status = DeviceBackupJobStatus::UNKNOWN;
      else
         info.status = DeviceBackupJobStatus::UNKNOWN;

      // Set failure message
      if (info.status == DeviceBackupJobStatus::FAILED)
      {
         WCHAR wstatus[256];
         utf8_to_wchar(status, -1, wstatus, 256);
         wcsncpy(info.message, wstatus, 255);
         info.message[255] = 0;
      }
   }

   // Parse timestamp from last.end
   if (last != nullptr)
   {
      const char *endTime = json_object_get_string_utf8(last, "end", nullptr);
      if (endTime != nullptr)
         info.timestamp = ParseOxidizedTimestamp(endTime);
   }

   nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedGetLastJobStatus(%s [%u]): status=%hs",
      node.getName(), node.getId(), (status != nullptr) ? status : "unknown");

   json_decref(nodeList);
   return std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo>(DeviceBackupApiStatus::SUCCESS, info);
}

/**
 * Initiate on-demand backup
 */
DeviceBackupApiStatus OxidizedStartJob(const Node& node)
{
   char name[256], group[128];
   if (!GetOxidizedNodeInfo(node, name, sizeof(name), group, sizeof(group)))
      return DeviceBackupApiStatus::DEVICE_NOT_REGISTERED;

   char endpoint[512];
   BuildNodePath("node/next", name, group, "", endpoint, sizeof(endpoint));

   char *text = OxidizedApiRequestText(endpoint);
   if (text != nullptr)
   {
      MemFree(text);
      nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedStartJob(%s [%u]): backup triggered", node.getName(), node.getId());
      InvalidateNodeCache();
      return DeviceBackupApiStatus::SUCCESS;
   }

   nxlog_debug_tag(DEBUG_TAG, 4, L"OxidizedStartJob(%s [%u]): failed to trigger backup",
      node.getName(), node.getId());
   return DeviceBackupApiStatus::EXTERNAL_API_ERROR;
}

/**
 * Fetch configuration currently stored by Oxidized, without version information. Used when version list is not
 * available (only git output keeps versions). Such backup has ID 0 and no timestamp.
 */
static std::pair<DeviceBackupApiStatus, BackupData> FetchCurrentConfig(const Node& node, const char *name, const char *group)
{
   char endpoint[512];
   BuildNodePath("node/fetch", name, group, "", endpoint, sizeof(endpoint));

   size_t configSize = 0;
   char *configText = OxidizedApiRequestText(endpoint, &configSize);
   if ((configText == nullptr) || (configSize == 0))
   {
      MemFree(configText);
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, BackupData());
   }

   static const char nodeNotFound[] = "node not found";
   char missingNode[48];  // oxidized-web 0.18.x includes the node name in this error
   int missingNodeLength = snprintf(missingNode, sizeof(missingNode), "unable to find '%s'", name);
   if (MatchesErrorResponse(configText, configSize, nodeNotFound, sizeof(nodeNotFound) - 1) ||
       MatchesErrorResponse(configText, configSize, missingNode, static_cast<size_t>(missingNodeLength)))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"FetchCurrentConfig(%s [%u]): configuration not found", node.getName(), node.getId());
      MemFree(configText);
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, BackupData());
   }

   return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::SUCCESS, CreateBackupData(VersionInfo("", 0, 0), configText, configSize));
}

/**
 * Get latest backup for given device. Content is fetched by OID of the newest version, so that ID,
 * timestamp, and content always belong to the same revision. If there are no versions (Oxidized output
 * is not git), currently stored configuration is returned.
 */
std::pair<DeviceBackupApiStatus, BackupData> OxidizedGetLatestBackup(const Node& node)
{
   char name[256], group[128];
   if (!GetOxidizedNodeInfo(node, name, sizeof(name), group, sizeof(group)))
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::DEVICE_NOT_REGISTERED, BackupData());

   auto list = FetchAndCacheVersionList(node.getId(), name, group);
   if ((list == nullptr) || list->versions.empty())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedGetLatestBackup(%s [%u]): %s, reading current configuration", node.getName(), node.getId(),
         (list == nullptr) ? L"cannot get version list" : L"no versions available");
      return FetchCurrentConfig(node, name, group);
   }

   const VersionInfo& version = list->versions.front();
   size_t configSize;
   char *configText = FetchVersionContent(node, name, group, version, &configSize);
   if (configText == nullptr)
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, BackupData());

   return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::SUCCESS, CreateBackupData(version, configText, configSize));
}

/**
 * Get list of backups for given device (metadata only)
 */
std::pair<DeviceBackupApiStatus, std::vector<BackupData>> OxidizedGetBackupList(const Node& node)
{
   char name[256], group[128];
   if (!GetOxidizedNodeInfo(node, name, sizeof(name), group, sizeof(group)))
      return std::pair<DeviceBackupApiStatus, std::vector<BackupData>>(DeviceBackupApiStatus::DEVICE_NOT_REGISTERED, std::vector<BackupData>());

   auto list = FetchAndCacheVersionList(node.getId(), name, group);
   if (list == nullptr)
      return std::pair<DeviceBackupApiStatus, std::vector<BackupData>>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, std::vector<BackupData>());

   std::vector<BackupData> backups;
   backups.reserve(list->versions.size());
   for(const VersionInfo& version : list->versions)
   {
      BackupData backup;
      backup.id = version.id;
      backup.timestamp = version.timestamp;
      backup.lastCheckTime = backup.timestamp;
      backup.isBinary = false;
      backups.push_back(std::move(backup));
   }

   nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedGetBackupList(%s [%u]): returned %zu versions",
      node.getName(), node.getId(), backups.size());

   return std::pair<DeviceBackupApiStatus, std::vector<BackupData>>(DeviceBackupApiStatus::SUCCESS, std::move(backups));
}

/**
 * Get backup by ID (with full content)
 */
std::pair<DeviceBackupApiStatus, BackupData> OxidizedGetBackupById(const Node& node, int64_t id)
{
   char name[256], group[128];
   if (!GetOxidizedNodeInfo(node, name, sizeof(name), group, sizeof(group)))
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::DEVICE_NOT_REGISTERED, BackupData());

   VersionInfo version;
   if (!GetVersionById(node, name, group, id, &version))
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, BackupData());

   size_t configSize;
   char *configText = FetchVersionContent(node, name, group, version, &configSize);
   if (configText == nullptr)
      return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::EXTERNAL_API_ERROR, BackupData());

   nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedGetBackupById(%s [%u], " INT64_FMTW L"): config retrieved (%zu bytes)",
      node.getName(), node.getId(), id, configSize);

   return std::pair<DeviceBackupApiStatus, BackupData>(DeviceBackupApiStatus::SUCCESS, CreateBackupData(version, configText, configSize));
}
