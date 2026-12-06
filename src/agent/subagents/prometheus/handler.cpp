/*
** NetXMS Prometheus subagent
** Copyright (C) 2025-2026 Raden Solutions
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

#include "prometheus.h"
#include <snappy.h>

static const char *GetLabelValue(const prometheus::TimeSeries& ts, const char *name)
{
   for (const auto& label : ts.labels())
   {
      if (strcmp(label.name().c_str(), name) == 0)
      {
         return label.value().c_str();
      }
   }
   return nullptr;
}

void AppendEscapedValue(StringBuffer& result, const TCHAR *value)
{
   bool needsQuoting = false;
   for (const TCHAR *p = value; *p != 0; p++)
   {
      if (*p == _T('(') || *p == _T(')') || *p == _T(',') || *p == _T('"') || *p == _T('\''))
      {
         needsQuoting = true;
         break;
      }
   }

   if (!needsQuoting)
   {
      result.append(value);
      return;
   }

   result.append(_T('"'));
   for (const TCHAR *p = value; *p != 0; p++)
   {
      if (*p == _T('"'))
         result.append(_T('"'));
      result.append(*p);
   }
   result.append(_T('"'));
}

static String BuildMetricName(const MetricMapping& mapping, const std::function<const char* (const char*)>& getLabel)
{
   StringBuffer result;
   result.append(mapping.netxmsName);
   result.append(_T('('));

   bool first = true;
   for(int i = 0; i < mapping.nameArguments.size(); i++)
   {
      if (!first)
         result.append(_T(','));

      char nameBuffer[256];
      ConvertToUtf8(mapping.nameArguments.get(i), nameBuffer, 256);
      const char *value = getLabel(nameBuffer);
      if (value != nullptr)
      {
         TCHAR valueBuffer[1024];
         size_t chars = utf8_to_tchar(value, -1, valueBuffer, 1023);
         valueBuffer[chars] = 0;
         AppendEscapedValue(result, valueBuffer);
      }
      first = false;
   }

   result.append(_T(')'));
   return result;
}

static String BuildValueFromLabels(const MetricMapping& mapping, const std::function<const char* (const char*)>& getLabel)
{
   StringBuffer result;
   bool first = true;
   for(int i = 0; i < mapping.valueArguments.size(); i++)
   {
      if (!first)
         result.append(_T(' '));

      char nameBuffer[256];
      ConvertToUtf8(mapping.valueArguments.get(i), nameBuffer, 256);
      const char *value = getLabel(nameBuffer);
      if (value != nullptr)
      {
         TCHAR valueBuffer[1024];
         size_t chars = utf8_to_tchar(value, -1, valueBuffer, 1023);
         valueBuffer[chars] = 0;
         result.append(valueBuffer);
      }
      first = false;
   }

   return result;
}

/**
 * Match single sample against configured metric mappings and push to server if mapping found
 */
void ProcessSample(const char *metricName, double value, const std::function<const char* (const char*)>& getLabel)
{
   const ObjectArray<MetricMapping>& mappings = GetMetricMappings();

   const MetricMapping *matchedMapping = nullptr;
   for(int j = 0; j < mappings.size(); j++)
   {
      if (strcmp(metricName, mappings.get(j)->prometheusNameUTF8) == 0)
      {
         matchedMapping = mappings.get(j);
         break;
      }
   }

   if (matchedMapping == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("No mapping found for metric: %hs"), metricName);
      return;
   }

   String metricNameStr = BuildMetricName(*matchedMapping, getLabel);

   if (matchedMapping->useMetricValue)
   {
      AgentPushParameterDataDouble(metricNameStr, value);
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Pushed metric: %s = %.2f"), metricNameStr.cstr(), value);
   }
   else
   {
      String labelValue = BuildValueFromLabels(*matchedMapping, getLabel);
      AgentPushParameterData(metricNameStr, labelValue);
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Pushed metric: %s = %s"), metricNameStr.cstr(), labelValue.cstr());
   }
}

static void ProcessWriteRequest(const prometheus::WriteRequest& request)
{
   if (GetMetricMappings().isEmpty())
   {
      return;
   }

   for (int i = 0; i < request.timeseries_size(); i++)
   {
      const auto& ts = request.timeseries(i);
      const char *metricName = GetLabelValue(ts, "__name__");
      if (metricName == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Timeseries without __name__ label"));
         continue;
      }

      for (const auto& sample : ts.samples())
      {
         ProcessSample(metricName, sample.value(), [&ts] (const char *name) { return GetLabelValue(ts, name); });
      }
   }
}

/**
 * Handle Prometheus remote write request. Returns HTTP status code.
 */
int HandleWriteRequest(const char *data, size_t size, size_t maxDecodedSize)
{
   size_t uncompressedSize;
   if (!snappy::GetUncompressedLength(data, size, &uncompressedSize))
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Failed to get uncompressed length"));
      return MHD_HTTP_BAD_REQUEST;
   }

   if (uncompressedSize > maxDecodedSize)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Request rejected: uncompressed size %zu exceeds limit of %zu bytes"), uncompressedSize, maxDecodedSize);
      return MHD_HTTP_CONTENT_TOO_LARGE;
   }

   char *uncompressed = static_cast<char*>(MemAlloc(uncompressedSize));
   if (uncompressed == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Memory allocation failed"));
      return MHD_HTTP_INTERNAL_SERVER_ERROR;
   }

   if (!snappy::RawUncompress(data, size, uncompressed))
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Snappy decompression failed"));
      MemFree(uncompressed);
      return MHD_HTTP_BAD_REQUEST;
   }

   // Narrowing is safe because the configured limit does not exceed INT_MAX
   prometheus::WriteRequest writeRequest;
   if (!writeRequest.ParseFromArray(uncompressed, static_cast<int>(uncompressedSize)))
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Protobuf parsing failed"));
      MemFree(uncompressed);
      return MHD_HTTP_BAD_REQUEST;
   }

   MemFree(uncompressed);

   if (nxlog_get_debug_level_tag(DEBUG_TAG) >= 9)
      PrintWriteRequest(writeRequest);

   ProcessWriteRequest(writeRequest);
   return MHD_HTTP_OK;
}
