/*
** nxbundle - command line tool for creation of signed assessment bundles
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
** File: nvd.cpp
**
**/

#include "ingest.h"

/**
 * Split CPE name (version 2.3, formatted string) into components; quoting backslashes are removed
 */
static std::vector<std::string> SplitCpeName(const char *cpe)
{
   std::vector<std::string> components;
   std::string current;
   for(const char *p = cpe; *p != 0; p++)
   {
      if ((*p == '\\') && (*(p + 1) != 0))
      {
         current.push_back(*(++p));
      }
      else if (*p == ':')
      {
         components.push_back(current);
         current.clear();
      }
      else
      {
         current.push_back(*p);
      }
   }
   components.push_back(current);
   return components;
}

/**
 * Convert to uppercase (ASCII only)
 */
static std::string ToUpperCase(const std::string& text)
{
   std::string result(text);
   for(size_t i = 0; i < result.length(); i++)
   {
      if ((result[i] >= 'a') && (result[i] <= 'z'))
         result[i] -= 'a' - 'A';
   }
   return result;
}

/**
 * Get version from version and update components of CPE name, which are always in lowercase. Junos release
 * is split between the two ("21.4" and "r3-s5"; no update is the first release), RouterOS pre-release as well
 * ("7.1" and "rc3"). Returns empty string if name does not have a version.
 */
static std::string GetCpeVersion(FirmwareVersionScheme scheme, const std::string& version, const std::string& update)
{
   if ((version == "*") || (version == "-") || version.empty())
      return std::string();

   if (scheme == FirmwareVersionScheme::JUNOS)
   {
      if (update == "*")
         return version;   // Release line
      return (update == "-") ? version + "R1" : version + ToUpperCase(update);
   }
   if ((scheme == FirmwareVersionScheme::ROUTEROS) && (!update.compare(0, 4, "beta") || !update.compare(0, 2, "rc")))
      return version + update;
   return version;
}

/**
 * Get type of reference from its tags
 */
static const char *GetReferenceType(json_t *tags)
{
   const char *type = "other";
   size_t i;
   json_t *element;
   json_array_foreach(tags, i, element)
   {
      const char *tag = json_is_string(element) ? json_string_value(element) : "";
      if (!strcmp(tag, "Vendor Advisory"))
         return "advisory";
      if (!strcmp(tag, "Patch") || !strcmp(tag, "Release Notes"))
         type = "fix";
      else if (!strcmp(type, "other") && (!strcmp(tag, "Exploit") || !strcmp(tag, "Third Party Advisory") || !strcmp(tag, "Technical Description")))
         type = "report";
   }
   return type;
}

/**
 * Import one NVD record
 */
static void ImportRecord(json_t *cve, const char *id, const ProductMap& map, IngestCollector *collector)
{
   if (!stricmp(json_object_get_string_utf8(cve, "vulnStatus", ""), "Rejected"))
      return;

   IngestContribution c;
   c.type = "nvd";
   c.ref = id;
   c.url = std::string("https://nvd.nist.gov/vuln/detail/") + id;

   // Only software named as vulnerable is taken; hardware it has to run on is not, because it is given as a list
   // of all models and adds nothing to data that already has the lowest quality grade
   size_t i, j, k;
   json_t *configuration, *node, *match;
   json_array_foreach(json_object_get(cve, "configurations"), i, configuration)
   {
      json_array_foreach(json_object_get(configuration, "nodes"), j, node)
      {
         json_array_foreach(json_object_get(node, "cpeMatch"), k, match)
         {
            const char *criteria = json_object_get_string_utf8(match, "criteria", "");
            if (!json_is_true(json_object_get(match, "vulnerable")))
               continue;
            const ProductMapping *mapping = map.findByCpe(criteria);
            if (mapping == nullptr)
               continue;

            // CPE names are in lowercase, so versions that have letters in both cases cannot be taken from them
            if (mapping->scheme == FirmwareVersionScheme::EXACT)
               continue;

            std::vector<std::string> components = SplitCpeName(criteria);
            if (components.size() < 7)
               continue;

            IngestEntry *entry = c.getEntry(mapping, std::string(), std::string(), false, IngestQuality::NVD);
            std::string problem;
            bool success;
            std::string version = GetCpeVersion(mapping->scheme, components[5], components[6]);
            if (!version.empty())
            {
               success = AddVersionExpression(mapping->scheme, version, &entry->affected, &problem);
            }
            else if (components[5] == "-")
            {
               continue;   // Version is not applicable
            }
            else
            {
               const char *startIncluding = json_object_get_string_utf8(match, "versionStartIncluding", nullptr);
               const char *startExcluding = json_object_get_string_utf8(match, "versionStartExcluding", nullptr);
               const char *endIncluding = json_object_get_string_utf8(match, "versionEndIncluding", nullptr);
               const char *endExcluding = json_object_get_string_utf8(match, "versionEndExcluding", nullptr);

               // Range that starts after a version is taken as starting from it: there is no way to say "the version after"
               const char *lower = (startIncluding != nullptr) ? startIncluding : ((startExcluding != nullptr) ? startExcluding : "0");
               const char *upper = (endExcluding != nullptr) ? endExcluding : ((endIncluding != nullptr) ? endIncluding : "*");
               success = AddVersionRange(mapping->scheme, lower, upper, endExcluding == nullptr, &entry->affected, &entry->fixedIn, &problem);
            }
            if (!success)
            {
               collector->nvd.problems++;
               collector->addMessage(std::string(id) + " (NVD): " + mapping->platform + ": " + problem);
            }
         }
      }
   }

   bool usable = false;
   for(const IngestEntry& e : c.entries)
   {
      if (!e.affected.isEmpty())
         usable = true;
   }
   if (!usable)
      return;

   ParseSourceTimestamp(json_object_get_string_utf8(cve, "published", ""), &c.published);
   if (!ParseSourceTimestamp(json_object_get_string_utf8(cve, "lastModified", ""), &c.modified))
      c.modified = c.published;

   // First sentence of the description stands in for a title
   json_t *element;
   json_array_foreach(json_object_get(cve, "descriptions"), i, element)
   {
      if (c.title.empty() && !strncmp(json_object_get_string_utf8(element, "lang", ""), "en", 2))
      {
         c.title = Trim(json_object_get_string_utf8(element, "value", ""));
         for(size_t n = 0; n < c.title.length(); n++)
         {
            if ((c.title[n] == '\n') || (c.title[n] == '\r') || (c.title[n] == '\t'))
               c.title[n] = ' ';
         }
         size_t end = c.title.find(". ");
         if (end != std::string::npos)
            c.title.erase(end + 1);
      }
   }

   const char *key;
   json_t *list;
   json_object_foreach(json_object_get(cve, "metrics"), key, list)
   {
      if (strncmp(key, "cvssMetric", 10))
         continue;
      json_array_foreach(list, i, element)
      {
         json_t *data = json_object_get(element, "cvssData");
         json_t *baseScore = json_object_get(data, "baseScore");
         const char *vector = json_object_get_string_utf8(data, "vectorString", nullptr);
         if (!json_is_number(baseScore) || (vector == nullptr) || (json_number_value(baseScore) < 0) || (json_number_value(baseScore) > 10))
            continue;
         IngestScore score;
         score.version = json_object_get_string_utf8(data, "version", "");
         score.vector = vector;
         score.score = json_number_value(baseScore);
         score.source = !strcmp(json_object_get_string_utf8(element, "source", ""), "nvd@nist.gov") ? "nvd" : "cna";
         c.scores.push_back(score);
      }
   }

   json_t *description;
   json_array_foreach(json_object_get(cve, "weaknesses"), i, element)
   {
      json_array_foreach(json_object_get(element, "description"), j, description)
      {
         const char *value = json_object_get_string_utf8(description, "value", "");
         if (!strncmp(value, "CWE-", 4))
            AddUnique(&c.cwe, value);
      }
   }

   json_array_foreach(json_object_get(cve, "references"), i, element)
   {
      const char *url = json_object_get_string_utf8(element, "url", "");
      if (*url == 0)
         continue;
      IngestReference r;
      r.url = url;
      r.type = GetReferenceType(json_object_get(element, "tags"));
      c.references.push_back(r);
   }

   collector->nvd.mapped++;
   collector->add(id, std::move(c));
}

/**
 * Import NVD records: JSON 2.0 data feed file or saved response of the vulnerability API (both have
 * list of records in element "vulnerabilities")
 */
void ImportNvdRecords(json_t *document, const ProductMap& map, IngestCollector *collector)
{
   json_t *vulnerabilities = json_object_get(document, "vulnerabilities");
   if (!json_is_array(vulnerabilities))
   {
      collector->nvd.documents++;
      collector->nvd.invalid++;
      return;
   }

   size_t i;
   json_t *element;
   json_array_foreach(vulnerabilities, i, element)
   {
      collector->nvd.documents++;
      json_t *cve = json_object_get(element, "cve");
      const char *id = json_object_get_string_utf8(cve, "id", "");
      if (*id == 0)
         collector->nvd.invalid++;
      else
         ImportRecord(cve, id, map, collector);
   }
}
