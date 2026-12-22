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
** File: timeseries.cpp
**
** Metric history from ntopng timeseries (get/timeseries/ts.lua).
**/

#include "ntopng.h"

/**
 * ntopng REST return code for unknown host or series
 */
#define NTOPNG_RC_NOT_FOUND (-1)

/**
 * Timeseries query: schema, series to sum (nullptr = all series of the answer) and value multiplier
 */
struct TimeseriesQuery
{
   const char *schema;
   const char *series;
   double multiplier;
};

/**
 * Map metric name to ntopng timeseries schema. Validated against ntopng 7.1 Community with RRD driver:
 * traffic series are bytes per second (multiplied by 8 for bits per second), iface:traffic_rxtx
 * "bytes_rcvd" matches interface download (In) and "bytes_sent" upload (Out), host:traffic exists for
 * local hosts only, host:ndpi only when per-host nDPI timeseries are enabled in ntopng.
 */
static bool MapMetric(const wchar_t *metric, bool host, TimeseriesQuery *query, char *application, size_t size)
{
   application[0] = 0;
   if (!wcsncmp(metric, L"L7:", 3) && (metric[3] != 0))
   {
      // Comma separates tags in ntopng query, so application name with comma could override interface or host
      if (wcschr(&metric[3], L',') != nullptr)
         return false;
      size_t bytes = wchar_to_utf8(&metric[3], -1, application, size - 1);
      application[bytes] = 0;
      query->schema = host ? "host:ndpi" : "iface:ndpi";
      query->series = nullptr;   // iface:ndpi has single series "bytes", host:ndpi one per direction
      query->multiplier = 8;
      return true;
   }

   if (host)
   {
      query->schema = "host:traffic";
      query->multiplier = 8;
      if (!wcscmp(metric, L"Throughput"))
         query->series = nullptr;
      else if (!wcscmp(metric, L"ThroughputIn"))
         query->series = "bytes_rcvd";
      else if (!wcscmp(metric, L"ThroughputOut"))
         query->series = "bytes_sent";
      else
         return false;
      return true;
   }

   if (!wcscmp(metric, L"ThroughputIn"))
   {
      query->schema = "iface:traffic_rxtx";
      query->series = "bytes_rcvd";
      query->multiplier = 8;
   }
   else if (!wcscmp(metric, L"ThroughputOut"))
   {
      query->schema = "iface:traffic_rxtx";
      query->series = "bytes_sent";
      query->multiplier = 8;
   }
   else if (!wcscmp(metric, L"ActiveHosts"))
   {
      query->schema = "iface:hosts";
      query->series = "num_hosts";
      query->multiplier = 1;
   }
   else if (!wcscmp(metric, L"ActiveFlows"))
   {
      query->schema = "iface:flows";
      query->series = "num_flows";
      query->multiplier = 1;
   }
   else
   {
      return false;
   }
   return true;
}

/**
 * Get metric history from ntopng timeseries
 */
DataCollectionError NtopngGetTimeseries(const char *pointId, const char *hostKey, const wchar_t *metric, time_t from, time_t to,
      uint32_t maxPoints, StructArray<TrafficTimeseriesPoint> *series, json_t *credentials)
{
   TimeseriesQuery query;
   char application[128];
   if (!MapMetric(metric, hostKey != nullptr, &query, application, sizeof(application)))
      return DCE_NOT_SUPPORTED;

   // Timeseries tags identify a host by address, with VLAN suffix only for VLAN other than 0
   StringBuffer tags(L"ifid:");
   tags.appendUtf8String(pointId);
   if (hostKey != nullptr)
   {
      tags.append(L",host:");
      size_t len = strlen(hostKey);
      if ((len > 2) && !strcmp(&hostKey[len - 2], "@0"))
         len -= 2;
      tags.appendUtf8String(hostKey, len);
   }
   if (application[0] != 0)
   {
      tags.append(L",protocol:");
      tags.appendUtf8String(application);
   }

   StringBuffer encodedTags;
   URLEncode(tags, &encodedTags);
   char *encodedTagsUtf8 = encodedTags.getUTF8String();

   if (maxPoints < 2)
      maxPoints = 2;
   else if (maxPoints > 10000)
      maxPoints = 10000;

   char path[1024];
   snprintf(path, sizeof(path), "/lua/rest/v2/get/timeseries/ts.lua?ts_schema=%s&ts_query=%s&epoch_begin=%lld&epoch_end=%lld&limit=%u",
      query.schema, encodedTagsUtf8, static_cast<long long>(from), static_cast<long long>(to), maxPoints);
   MemFree(encodedTagsUtf8);

   TrafficConnectorStatus status;
   json_t *response = NtopngApiGet(credentials, path, &status);
   if (response == nullptr)
      return (status == TrafficConnectorStatus::API_ERROR) ? DCE_COLLECTION_ERROR : DCE_COMM_ERROR;

   int32_t rc = json_object_get_int32(response, "rc", 0);
   if (rc != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"NtopngGetTimeseries(%hs): ntopng error %d (%hs)", path, rc, json_object_get_string_utf8(response, "rc_str", ""));
      json_decref(response);
      return (rc == NTOPNG_RC_NOT_FOUND) ? DCE_NO_SUCH_INSTANCE : DCE_COLLECTION_ERROR;
   }

   json_t *rsp = json_object_get(response, "rsp");
   json_t *metadata = json_object_get(rsp, "metadata");
   json_t *seriesList = json_object_get(rsp, "series");
   time_t begin = json_object_get_time(metadata, "epoch_begin");
   time_t step = static_cast<time_t>(json_object_get_int64(metadata, "epoch_step", 0));
   if (!json_is_array(seriesList) || (json_array_size(seriesList) == 0) || (begin == 0) || (step <= 0))
   {
      // ntopng answers with metadata only when it keeps no such series (for example remote hosts)
      json_decref(response);
      return DCE_NO_SUCH_INSTANCE;
   }

   // Sum matching series point by point; a point is valid if at least one series has value for it
   size_t numPoints = 0;
   bool matched = false;
   size_t i;
   json_t *s;
   json_array_foreach(seriesList, i, s)
   {
      if ((query.series == nullptr) || !strcmp(json_object_get_string_utf8(s, "id", ""), query.series))
         matched = true;
      json_t *data = json_object_get(s, "data");
      if (json_is_array(data) && (json_array_size(data) > numPoints))
         numPoints = json_array_size(data);
   }
   if (!matched && (numPoints > 0))
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"NtopngGetTimeseries: series \"%hs\" not found in answer for schema %hs", query.series, query.schema);
      json_decref(response);
      return DCE_COLLECTION_ERROR;
   }

   // The newest bucket is still being filled and ntopng reports it as 0 or null
   time_t now = time(nullptr);
   for (size_t p = 0; p < numPoints; p++)
   {
      time_t timestamp = begin + static_cast<time_t>(p) * step;
      if (timestamp + step > now)
         break;

      double sum = 0;
      bool valid = false;
      json_array_foreach(seriesList, i, s)
      {
         if ((query.series != nullptr) && strcmp(json_object_get_string_utf8(s, "id", ""), query.series))
            continue;
         json_t *v = json_array_get(json_object_get(s, "data"), p);
         if (json_is_number(v))
         {
            sum += json_number_value(v);
            valid = true;
         }
      }
      if (valid)
      {
         TrafficTimeseriesPoint *point = series->addPlaceholder();
         point->timestamp = timestamp;
         point->value = sum * query.multiplier;
      }
   }
   json_decref(response);
   return DCE_SUCCESS;
}
