/*
** NetXMS - Network Management System
** Copyright (C) 2024-2026 Raden Solutions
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
** File: instance.cpp
**
**/

#include "otlp.h"
#include <uthash.h>

/**
 * Short-circuit cache entry
 */
struct InstanceCacheEntry
{
   UT_hash_handle hh;
   BYTE key[SHA256_DIGEST_SIZE];
   uint32_t dciId;
   uint32_t nodeId;
};

static InstanceCacheEntry *s_instanceCache = nullptr;
static Mutex s_instanceCacheLock;
static Mutex s_instanceCreationLock;   // Prevents creation of duplicate instance DCIs by requests processed in parallel

/**
 * Initialize instance discovery engine
 */
void InitInstanceDiscovery()
{
   nxlog_debug_tag(DEBUG_TAG_OTLP, 1, L"OTLP instance discovery engine initialized");
}

/**
 * Shutdown instance discovery engine
 */
void ShutdownInstanceDiscovery()
{
   s_instanceCacheLock.lock();
   InstanceCacheEntry *entry, *tmp;
   HASH_ITER(hh, s_instanceCache, entry, tmp)
   {
      HASH_DEL(s_instanceCache, entry);
      MemFree(entry);
   }
   s_instanceCacheLock.unlock();
   nxlog_debug_tag(DEBUG_TAG_OTLP, 1, L"OTLP instance discovery engine shut down");
}

/**
 * Compute cache key from node ID, instance discovery prototype ID, and instance key
 */
static void ComputeInstanceCacheKey(uint32_t nodeId, uint32_t prototypeId, const wchar_t *instanceKey, BYTE *key)
{
   SHA256_STATE ctx;
   SHA256Init(&ctx);
   SHA256Update(&ctx, &nodeId, sizeof(nodeId));
   SHA256Update(&ctx, &prototypeId, sizeof(prototypeId));
   size_t ikLen = wcslen(instanceKey) * sizeof(wchar_t);
   SHA256Update(&ctx, instanceKey, ikLen);
   SHA256Final(&ctx, key);
}

/**
 * Invalidate instance cache entries for a given node
 */
void InvalidateInstanceCache(uint32_t nodeId)
{
   s_instanceCacheLock.lock();
   InstanceCacheEntry *entry, *tmp;
   HASH_ITER(hh, s_instanceCache, entry, tmp)
   {
      if (entry->nodeId == nodeId)
      {
         HASH_DEL(s_instanceCache, entry);
         MemFree(entry);
      }
   }
   s_instanceCacheLock.unlock();
   nxlog_debug_tag(DEBUG_TAG_OTLP, 5, L"Invalidated instance cache for node [%u]", nodeId);
}

/**
 * Find instance DCI in short-circuit cache. Returns DCI ID or 0 if there is no such entry.
 */
static uint32_t FindCachedInstance(const BYTE *cacheKey)
{
   LockGuard lockGuard(s_instanceCacheLock);
   InstanceCacheEntry *entry = nullptr;
   HASH_FIND(hh, s_instanceCache, cacheKey, SHA256_DIGEST_SIZE, entry);
   return (entry != nullptr) ? entry->dciId : 0;
}

/**
 * Add instance DCI to short-circuit cache, replacing existing entry with same key
 */
static void AddInstanceToCache(const BYTE *cacheKey, uint32_t nodeId, uint32_t dciId)
{
   LockGuard lockGuard(s_instanceCacheLock);
   InstanceCacheEntry *entry = nullptr;
   HASH_FIND(hh, s_instanceCache, cacheKey, SHA256_DIGEST_SIZE, entry);
   if (entry == nullptr)
   {
      entry = MemAllocStruct<InstanceCacheEntry>();
      memcpy(entry->key, cacheKey, SHA256_DIGEST_SIZE);
      HASH_ADD(hh, s_instanceCache, key, SHA256_DIGEST_SIZE, entry);
   }
   entry->dciId = dciId;
   entry->nodeId = nodeId;
}

/**
 * Remove instance DCI from short-circuit cache
 */
static void RemoveInstanceFromCache(const BYTE *cacheKey)
{
   LockGuard lockGuard(s_instanceCacheLock);
   InstanceCacheEntry *entry = nullptr;
   HASH_FIND(hh, s_instanceCache, cacheKey, SHA256_DIGEST_SIZE, entry);
   if (entry != nullptr)
   {
      HASH_DEL(s_instanceCache, entry);
      MemFree(entry);
   }
}

/**
 * Find instance DCI created from given prototype by instance key
 */
static shared_ptr<DCObject> FindInstanceDCI(const Node& node, uint32_t prototypeId, const wchar_t *instanceKey)
{
   return node.getDCObjectByFilter(
      [prototypeId, instanceKey] (DCObject *dco) -> bool
      {
         return (dco->getTemplateItemId() == prototypeId) &&
                (dco->getInstanceDiscoveryMethod() == IDM_NONE) &&
                !wcscmp(dco->getInstanceDiscoveryData(), instanceKey);
      });
}

/**
 * Resolve an OTel data point to an instance DCI
 */
shared_ptr<DCObject> ResolveOTelInstance(const shared_ptr<Node>& node,
   const char *metricName,
   const std::map<std::string, std::string>& dpAttributes)
{
   // Find all IDM_OTLP prototypes on this node
   SharedObjectArray<DCObject> prototypes = node->getDCObjectsByFilter(
      [](DCObject *dco) -> bool {
         return (dco->getInstanceDiscoveryMethod() == IDM_OTLP) && (dco->getStatus() != ITEM_STATUS_DISABLED);
      });

   if (prototypes.isEmpty())
      return shared_ptr<DCObject>();

   wchar_t wmetric[256];
   utf8_to_wchar(metricName, -1, wmetric, 256);

   for (int i = 0; i < prototypes.size(); i++)
   {
      DCObject *proto = prototypes.get(i);

      // Parse config
      OTLPDiscoveryConfig config;
      SharedString instData = proto->getInstanceDiscoveryData();
      if (!ParseOTLPDiscoveryConfig(instData.cstr(), &config))
         continue;

      // Match metric name against pattern
      if (!MatchStringW(config.metricPattern, wmetric, false))
         continue;

      // Build instance key from metric name and data point attributes
      String instanceKey = BuildInstanceKey(metricName, config, dpAttributes);

      // Check short-circuit cache
      BYTE cacheKey[SHA256_DIGEST_SIZE];
      ComputeInstanceCacheKey(node->getId(), proto->getId(), instanceKey.cstr(), cacheKey);
      uint32_t cachedId = FindCachedInstance(cacheKey);
      if (cachedId != 0)
      {
         shared_ptr<DCObject> dco = node->getDCObjectById(cachedId, 0);
         if ((dco != nullptr) && (dco->getStatus() == ITEM_STATUS_ACTIVE))
         {
            nxlog_debug_tag(DEBUG_TAG_OTLP, 7, L"Instance cache hit for metric %hs instance \"%s\" -> DCI %u",
               metricName, instanceKey.cstr(), cachedId);
            return dco;
         }
         // DCI was deleted or disabled, remove stale cache entry
         RemoveInstanceFromCache(cacheKey);
      }

      // Check if instance DCI already exists
      shared_ptr<DCObject> existing = FindInstanceDCI(*node, proto->getId(), instanceKey.cstr());
      if (existing != nullptr)
      {
         if (existing->getStatus() == ITEM_STATUS_DISABLED)
         {
            // Instance DCI exists but was disabled by user - do not collect data and do not re-create it
            nxlog_debug_tag(DEBUG_TAG_OTLP, 6, L"Existing instance DCI %u for metric %hs instance \"%s\" on node %s [%u] is disabled, ignoring data point",
               existing->getId(), metricName, instanceKey.cstr(), node->getName(), node->getId());
            continue;
         }

         AddInstanceToCache(cacheKey, node->getId(), existing->getId());
         nxlog_debug_tag(DEBUG_TAG_OTLP, 6, L"Found existing instance DCI %u for metric %hs instance \"%s\" on node %s [%u]",
            existing->getId(), metricName, instanceKey.cstr(), node->getName(), node->getId());
         return existing;
      }

      // Format instance name
      String instanceName = FormatInstanceName(config.nameFormat, dpAttributes, instanceKey.cstr());

      // Run instance filter
      StringMap instances;
      instances.set(instanceKey.cstr(), instanceName.cstr());
      StringObjectMap<InstanceDiscoveryData> *filtered = proto->filterInstanceList(&instances);
      if ((filtered == nullptr) || filtered->isEmpty())
      {
         delete filtered;
         nxlog_debug_tag(DEBUG_TAG_OTLP, 5, L"Instance \"%s\" filtered out for OTel prototype DCI %u on node %s [%u]",
            instanceKey.cstr(), proto->getId(), node->getName(), node->getId());
         continue;
      }

      // Create new instance DCI, unless it was created by another request since the check above
      s_instanceCreationLock.lock();
      existing = FindInstanceDCI(*node, proto->getId(), instanceKey.cstr());
      if (existing != nullptr)
      {
         s_instanceCreationLock.unlock();
         delete filtered;
         AddInstanceToCache(cacheKey, node->getId(), existing->getId());
         return existing;
      }

      StringList filteredKeys = filtered->keys();
      const InstanceDiscoveryData *idd = filtered->get(filteredKeys.get(0));

      DCObject *newDco = proto->clone();
      newDco->setTemplateId(node->getId(), proto->getId());
      newDco->setInstanceName(idd->getInstanceName());
      newDco->setInstanceDiscoveryMethod(IDM_NONE);
      newDco->setInstanceDiscoveryData(instanceKey.cstr());
      newDco->setInstanceFilter(nullptr);
      newDco->expandInstance();
      newDco->setRelatedObject(idd->getRelatedObject());
      newDco->changeBinding(CreateUniqueId(IDG_ITEM), static_pointer_cast<DataCollectionOwner>(node), false);
      node->addDCObject(newDco, false, true);
      s_instanceCreationLock.unlock();
      ScheduleClusterInstanceDiscovery(*proto);

      delete filtered;

      // Get shared_ptr for newly added DCI and cache it
      shared_ptr<DCObject> result = node->getDCObjectById(newDco->getId(), 0);
      if (result != nullptr)
      {
         AddInstanceToCache(cacheKey, node->getId(), result->getId());
         nxlog_debug_tag(DEBUG_TAG_OTLP, 4, L"Created OTel instance DCI %u (instance=\"%s\", name=\"%s\") from prototype %u on node %s [%u]",
            result->getId(), instanceKey.cstr(), result->getName().cstr(), proto->getId(), node->getName(), node->getId());
      }

      return result;
   }

   return shared_ptr<DCObject>();
}
