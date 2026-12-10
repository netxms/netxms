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
** File: api.cpp
**/

#include "oxidized.h"
#include <nxlibcurl.h>
#include <netxms-version.h>

/**
 * Lifetime of cached node list and interval between fetch attempts after a failed one (seconds)
 */
#define NODE_LIST_CACHE_TTL         60
#define NODE_LIST_RETRY_INTERVAL    60

/**
 * Node list cache
 */
static Mutex s_cacheMutex;
static Condition s_fetchCompleted(true);
static bool s_fetchInProgress = false;
static time_t s_cacheTimestamp = 0;
static time_t s_lastFetchFailure = 0;
static uint32_t s_cacheGeneration = 0;
static json_t *s_cachedNodeList = nullptr;

/**
 * Internal curl request - returns raw response in ByteStream
 */
static CURLcode ExecuteCurlRequest(const char *url, ByteStream *responseData, long *httpCode)
{
   CURL *curl = curl_easy_init();
   if (curl == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Call to curl_easy_init() failed");
      return CURLE_FAILED_INIT;
   }

#if HAVE_DECL_CURLOPT_NOSIGNAL
   curl_easy_setopt(curl, CURLOPT_NOSIGNAL, (long)1);
#endif

   curl_easy_setopt(curl, CURLOPT_HEADER, (long)0);
   curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60);
   curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ByteStream::curlWriteFunction);
   curl_easy_setopt(curl, CURLOPT_WRITEDATA, responseData);
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, (long)0);
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, (long)0);
   curl_easy_setopt(curl, CURLOPT_USERAGENT, "NetXMS Oxidized Integration/" NETXMS_VERSION_STRING_A);

   // Set HTTP Basic Auth if credentials are configured
   if (g_oxidizedLogin[0] != 0)
   {
      curl_easy_setopt(curl, CURLOPT_HTTPAUTH, (long)CURLAUTH_BASIC);
      curl_easy_setopt(curl, CURLOPT_USERNAME, g_oxidizedLogin);
      curl_easy_setopt(curl, CURLOPT_PASSWORD, g_oxidizedPassword);
   }

   char errorBuffer[CURL_ERROR_SIZE];
   curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);
   curl_easy_setopt(curl, CURLOPT_URL, url);

   CURLcode rc = curl_easy_perform(curl);
   if (rc != CURLE_OK)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Call to curl_easy_perform(%hs) failed (%d: %hs)", url, rc, errorBuffer);
   }
   else
   {
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, httpCode);
      nxlog_debug_tag(DEBUG_TAG, 7, L"Got %d bytes from %hs (HTTP %d)", static_cast<int>(responseData->size()), url, static_cast<int>(*httpCode));
   }

   curl_easy_cleanup(curl);
   return rc;
}

/**
 * Do GET request to Oxidized REST API, returns parsed JSON response
 */
json_t *OxidizedApiRequest(const char *endpoint)
{
   if (IsShutdownInProgress())
      return nullptr;

   char url[512];
   snprintf(url, sizeof(url), "%s/%s", g_oxidizedBaseURL, endpoint);

   ByteStream responseData(32768);
   responseData.setAllocationStep(32768);
   long httpCode = 0;

   CURLcode rc = ExecuteCurlRequest(url, &responseData, &httpCode);
   if (rc != CURLE_OK)
      return nullptr;

   if ((httpCode < 200) || (httpCode > 299))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Error response from Oxidized server: HTTP %d", static_cast<int>(httpCode));
      return nullptr;
   }

   if (responseData.size() <= 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Empty response from Oxidized server");
      return nullptr;
   }

   responseData.write('\0');
   const char *data = reinterpret_cast<const char*>(responseData.buffer());
   json_error_t error;
   json_t *json = json_loads(data, 0, &error);
   if (json == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Failed to parse JSON on line %d: %hs", error.line, error.text);
      return nullptr;
   }

   nxlog_debug_tag(DEBUG_TAG, 7, L"Successful JSON response from Oxidized server: %hs", data);
   return json;
}

/**
 * Do GET request to Oxidized REST API, returns raw text response
 */
char *OxidizedApiRequestText(const char *endpoint, size_t *responseSize)
{
   if (IsShutdownInProgress())
      return nullptr;

   char url[512];
   snprintf(url, sizeof(url), "%s/%s", g_oxidizedBaseURL, endpoint);

   ByteStream responseData(32768);
   responseData.setAllocationStep(32768);
   long httpCode = 0;

   CURLcode rc = ExecuteCurlRequest(url, &responseData, &httpCode);
   if (rc != CURLE_OK)
      return nullptr;

   if ((httpCode < 200) || (httpCode > 399))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Error response from Oxidized server: HTTP %d", static_cast<int>(httpCode));
      return nullptr;
   }

   size_t size = responseData.size();

   if (responseSize != nullptr)
      *responseSize = size;

   char *result = MemAllocArrayNoInit<char>(size + 1);
   if (size > 0)
      memcpy(result, responseData.buffer(), size);
   result[size] = 0;
   return result;
}

/**
 * Get cached node list from Oxidized. Returns independent copy owned by the caller (json_t reference
 * counts are not thread-safe, so the cached document itself is never handed out).
 *
 * Only one thread at a time requests the list from Oxidized, others wait for its result. After a failed
 * request no new one is made for NODE_LIST_RETRY_INTERVAL seconds: callers get the last known list, or
 * nullptr if there is none.
 */
json_t *GetCachedNodeList()
{
   s_cacheMutex.lock();
   while(true)
   {
      time_t now = time(nullptr);
      if ((s_cachedNodeList != nullptr) && (now - s_cacheTimestamp < NODE_LIST_CACHE_TTL))
         break;
      if (now - s_lastFetchFailure < NODE_LIST_RETRY_INTERVAL)
         break;

      if (s_fetchInProgress)
      {
         s_cacheMutex.unlock();
         s_fetchCompleted.wait();
         s_cacheMutex.lock();
         continue;
      }

      s_fetchInProgress = true;
      s_fetchCompleted.reset();
      uint32_t generation = s_cacheGeneration;
      s_cacheMutex.unlock();

      json_t *response = OxidizedApiRequest("nodes.json");

      s_cacheMutex.lock();
      if (response != nullptr)
      {
         json_decref(s_cachedNodeList);
         s_cachedNodeList = response;
         // List requested before cache invalidation can miss the change that caused it, so it is kept only as last known list
         s_cacheTimestamp = (generation == s_cacheGeneration) ? time(nullptr) : 0;
         s_lastFetchFailure = 0;
      }
      else
      {
         s_lastFetchFailure = time(nullptr);
      }
      s_fetchInProgress = false;
      s_fetchCompleted.set();
   }

   json_t *nodeList = (s_cachedNodeList != nullptr) ? json_deep_copy(s_cachedNodeList) : nullptr;
   s_cacheMutex.unlock();
   return nodeList;
}

/**
 * Invalidate node list cache
 */
void InvalidateNodeCache()
{
   LockGuard lg(s_cacheMutex);
   s_cacheTimestamp = 0;
   s_lastFetchFailure = 0;
   s_cacheGeneration++;
}

/**
 * Find node in Oxidized node list by name (NetXMS node ID)
 */
json_t *FindOxidizedNodeByName(json_t *nodeList, const char *nodeName)
{
   if (!json_is_array(nodeList))
      return nullptr;

   size_t index;
   json_t *node;
   json_array_foreach(nodeList, index, node)
   {
      const char *name = json_object_get_string_utf8(node, "name", nullptr);
      if ((name != nullptr) && !strcmp(name, nodeName))
         return node;
   }

   return nullptr;
}
