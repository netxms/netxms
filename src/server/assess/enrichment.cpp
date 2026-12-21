/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: enrichment.cpp
**
**/


#include "advisory.h"
#include <nxbundle.h>

/**
 * Parse date as it is written in bundles (YYYY-MM-DD) into start of that day in UTC
 */
static bool ParseDate(const char *text, time_t *date)
{
   // Anything that is not a date gives text that is not a timestamp
   char timestamp[32];
   snprintf(timestamp, sizeof(timestamp), "%sT00:00:00Z", text);
   return ParseBundleTimestamp(timestamp, date);
}

/**
 * Read optional date from JSON object. Returns false if element is present and is not a valid date.
 */
static bool GetOptionalDate(json_t *object, const char *name, time_t *date)
{
   json_t *value = json_object_get(object, name);
   if (value == nullptr)
      return true;
   return json_is_string(value) && ParseDate(json_string_value(value), date);
}

/**
 * Read share (number from 0 to 1) from JSON object as integer on EPSS scale. Returns false if element is
 * missing or is not a number in that range.
 */
static bool GetShare(json_t *object, const char *name, int32_t *share)
{
   json_t *value = json_object_get(object, name);
   if (!json_is_number(value))
      return false;
   double v = json_number_value(value);
   if (!(v >= 0) || (v > 1))
      return false;
   *share = static_cast<int32_t>(v * EPSS_SCALE + 0.5);
   return true;
}

/**
 * Format date kept as start of the day in UTC (empty string if date is not set)
 */
String FormatAdvisoryDate(time_t date)
{
   if (date == 0)
      return String();
   struct tm t;
#ifdef _WIN32
   gmtime_s(&t, &date);
#else
   gmtime_r(&date, &t);
#endif
   wchar_t buffer[16];
   nx_swprintf(buffer, 16, L"%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
   return String(buffer);
}

/**
 * Enrichment data constructor
 */
EnrichmentData::EnrichmentData() : m_entries(Ownership::True)
{
   m_entries.setIgnoreCase(false);   // IDs of vulnerability records are case sensitive
   m_kevCount = 0;
}

/**
 * Add enrichment of a vulnerability
 */
void EnrichmentData::add(const wchar_t *id, const VulnEnrichment& enrichment)
{
   const VulnEnrichment *current = m_entries.get(id);
   if ((current != nullptr) && current->kev)
      m_kevCount--;
   m_entries.set(id, new VulnEnrichment(enrichment));
   if (enrichment.kev)
      m_kevCount++;
}

/**
 * Add enrichment of a vulnerability from its JSON definition. Returns false and sets error text if
 * definition is not valid or if there already is enrichment for the same vulnerability.
 */
bool EnrichmentData::add(json_t *json, StringBuffer *error)
{
   if (!json_is_object(json))
   {
      error->append(L"enrichment record must be an object");
      return false;
   }

   json_t *idValue = json_object_get(json, "id");
   if (!json_is_string(idValue) || !IsValidVulnRecordId(json_string_value(idValue)))
   {
      error->append(L"missing or invalid ID of vulnerability record");
      return false;
   }
   String id(json_string_value(idValue), "utf8");
   if (m_entries.contains(id))
   {
      error->appendFormattedString(L"duplicate enrichment of vulnerability %s", id.cstr());
      return false;
   }

   VulnEnrichment e;
   memset(&e, 0, sizeof(e));
   e.epssScore = -1;
   e.epssPercentile = -1;

   json_t *kev = json_object_get(json, "kev");
   if (kev != nullptr)
   {
      json_t *ransomware = json_object_get(kev, "ransomware");
      if (!json_is_object(kev) || !json_is_string(json_object_get(kev, "added")) || !GetOptionalDate(kev, "added", &e.kevAdded) ||
          !GetOptionalDate(kev, "due", &e.kevDue) || ((ransomware != nullptr) && !json_is_boolean(ransomware)))
      {
         error->appendFormattedString(L"enrichment of vulnerability %s: invalid data on known exploitation", id.cstr());
         return false;
      }
      e.kev = true;
      e.kevRansomware = json_is_true(ransomware);
   }

   json_t *epss = json_object_get(json, "epss");
   if (epss != nullptr)
   {
      if (!json_is_object(epss) || !GetShare(epss, "score", &e.epssScore) ||
          ((json_object_get(epss, "percentile") != nullptr) && !GetShare(epss, "percentile", &e.epssPercentile)) ||
          !GetOptionalDate(epss, "date", &e.epssDate))
      {
         error->appendFormattedString(L"enrichment of vulnerability %s: invalid exploit prediction score", id.cstr());
         return false;
      }
   }

   add(id, e);
   return true;
}
