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
** File: instance_key.cpp
**
** Functions in this file do not depend on server core and are compiled into unit test (tests/test-otlp).
**
**/

#include "instance_key.h"

/**
 * Maximum length of instance key (longer value will be truncated when DCI is saved to the database)
 */
#define MAX_KEY_LENGTH  (MAX_INSTANCE_LEN - 1)

/**
 * Parse OTLP discovery config from instance discovery data string.
 * Format: metric_pattern[;key_attr1,key_attr2[;name_format]]
 * Key attributes and name format are optional. Metric name is always
 * implicitly included as the first component of the instance key.
 */
bool ParseOTLPDiscoveryConfig(const wchar_t *data, OTLPDiscoveryConfig *config)
{
   if ((data == nullptr) || (*data == 0))
      return false;

   // Split on ';'
   StringList parts(data, L";");

   // Part 1: metric pattern (required)
   wcsncpy(config->metricPattern, parts.get(0), 511);
   config->metricPattern[511] = 0;

   // Part 2: key attributes (optional, comma-separated)
   config->keyAttributes.clear();
   if (parts.size() >= 2)
   {
      String::split(parts.get(1), L",", true,
         [config] (const String& attr) -> void
         {
            if (!attr.isEmpty())
               config->keyAttributes.push_back(attr.getUTF8StdString());
         });
   }

   // Part 3: name format (optional)
   if (parts.size() >= 3)
   {
      wcsncpy(config->nameFormat, parts.get(2), 511);
      config->nameFormat[511] = 0;
   }
   else
   {
      config->nameFormat[0] = 0;
   }

   return true;
}

/**
 * Append UTF-8 string to instance key, escaping backslash, component separator, and optional additional character
 */
static void AppendEscaped(StringBuffer *key, const char *text, wchar_t additionalChar = 0)
{
   size_t size = strlen(text) + 1;
   Buffer<wchar_t, 1024> wtext(size);
   utf8_to_wchar(text, -1, wtext, size);
   for (const wchar_t *p = wtext; *p != 0; p++)
   {
      if ((*p == L'\\') || (*p == L':') || (*p == additionalChar))
         key->append(L'\\');
      key->append(*p);
   }
}

/**
 * Build instance key from metric name and data point attributes.
 * Metric name is always the first component, followed by colon-separated attribute components.
 * When key attributes are specified, component is attribute's value. Component is empty if attribute
 * is missing, and is set to "\e" if attribute is present but has empty value.
 * When key attributes are not specified, all data point attributes are included (sorted by name)
 * as name=value pairs to avoid collapsing distinct data points.
 * Backslash and colon within component are escaped with backslash, as well as equal sign within attribute name.
 * If resulting key is too long, its tail is replaced with "\#" followed by SHA-256 hash of the full key.
 * Example: "jvm.memory.used:heap:G1 Eden Space", "jvm.memory.used:jvm.memory.type=heap",
 * or just "jvm.threads.count" (no attributes).
 */
String BuildInstanceKey(const char *metricName, const OTLPDiscoveryConfig& config, const std::map<std::string, std::string>& dpAttributes)
{
   StringBuffer key;
   AppendEscaped(&key, metricName);

   if (!config.keyAttributes.empty())
   {
      for (const std::string& name : config.keyAttributes)
      {
         key.append(L':');
         auto it = dpAttributes.find(name);
         if (it != dpAttributes.end())
         {
            if (it->second.empty())
               key.append(L"\\e");
            else
               AppendEscaped(&key, it->second.c_str());
         }
      }
   }
   else
   {
      // std::map is already sorted by attribute name
      for (const auto& kv : dpAttributes)
      {
         key.append(L':');
         AppendEscaped(&key, kv.first.c_str(), L'=');
         key.append(L'=');
         AppendEscaped(&key, kv.second.c_str());
      }
   }

   if (key.length() <= MAX_KEY_LENGTH)
      return key;

   // Hash is calculated on UTF-8 representation so it does not depend on platform's wchar_t size
   std::string utf8key = key.getUTF8StdString();
   BYTE hash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(utf8key.data(), utf8key.length(), hash);

   StringBuffer shortKey(key.cstr(), MAX_KEY_LENGTH - SHA256_DIGEST_SIZE * 2 - 2);
   shortKey.append(L"\\#");
   shortKey.appendAsHexString(hash, SHA256_DIGEST_SIZE);
   return shortKey;
}

/**
 * Format instance display name from format string and data point attributes.
 * Replaces %{attr_name} placeholders with actual attribute values. Placeholders for missing
 * attributes are replaced with empty string, attribute values are not expanded further.
 * If format or resulting name is empty, returns the instance key.
 */
String FormatInstanceName(const wchar_t *format, const std::map<std::string, std::string>& dpAttributes, const wchar_t *instanceKey)
{
   if ((format == nullptr) || (*format == 0))
      return String(instanceKey);

   StringBuffer result;
   const wchar_t *curr = format;
   while (true)
   {
      const wchar_t *start = wcsstr(curr, L"%{");
      const wchar_t *end = (start != nullptr) ? wcschr(start + 2, L'}') : nullptr;
      if (end == nullptr)
      {
         result.append(curr);
         break;
      }

      result.append(curr, start - curr);
      auto it = dpAttributes.find(String(start + 2, end - start - 2).getUTF8StdString());
      if (it != dpAttributes.end())
         result.appendUtf8String(it->second.c_str());
      curr = end + 1;
   }

   if (result.isEmpty())
      return String(instanceKey);
   return result;
}

/**
 * Format floating point number using shortest of 15 or 17 significant digits that is converted
 * back to the same value. Buffer should be at least 32 bytes long.
 */
void FormatDoubleExact(double value, char *buffer, size_t size)
{
   snprintf(buffer, size, "%.15g", value);
   if (strtod(buffer, nullptr) != value)
      snprintf(buffer, size, "%.17g", value);
}
