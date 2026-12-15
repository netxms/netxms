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
** File: enrich.cpp
**
**/

#include "ingest.h"

/**
 * Check text against pattern where "d" stands for a digit and any other character for itself
 */
static bool MatchDigits(const char *text, const char *pattern)
{
   if (strlen(text) != strlen(pattern))
      return false;
   for(int i = 0; pattern[i] != 0; i++)
   {
      if ((pattern[i] == 'd') ? ((text[i] < '0') || (text[i] > '9')) : (text[i] != pattern[i]))
         return false;
   }
   return true;
}

/**
 * Check for CVE ID. Enrichment records are written as text, so nothing but letters, digits and hyphens can be let through.
 */
static bool IsCveId(const std::string& id)
{
   if ((id.length() < 9) || (id.length() > 32) || id.compare(0, 4, "CVE-"))
      return false;
   for(size_t i = 4; i < id.length(); i++)
   {
      if (((id[i] < '0') || (id[i] > '9')) && (id[i] != '-'))
         return false;
   }
   return true;
}

/**
 * Check for number from 0 to 1 written the way that is also a JSON number (digits with optional fraction
 * and exponent: scores are published as "0.00054" and as "4e-05")
 */
static bool IsShare(const std::string& text)
{
   if (text.empty() || (text.length() > 24) || (text[0] < '0') || (text[0] > '9') || (text.back() < '0') || (text.back() > '9'))
      return false;
   if ((text[0] == '0') && (text.length() > 1) && (text[1] >= '0') && (text[1] <= '9'))
      return false;
   for(char ch : text)
   {
      if (((ch < '0') || (ch > '9')) && (ch != '.') && (ch != 'e') && (ch != 'E') && (ch != '-') && (ch != '+'))
         return false;
   }
   char *end;
   double value = strtod(text.c_str(), &end);
   return (*end == 0) && (value >= 0) && (value <= 1);
}

/**
 * Add catalog of known exploited vulnerabilities (JSON document published by CISA)
 */
bool EnrichmentCollector::addKevCatalog(json_t *catalog, const IngestCollector *filter, int *count, std::string *error)
{
   *count = 0;
   json_t *vulnerabilities = json_object_get(catalog, "vulnerabilities");
   if (!json_is_array(vulnerabilities))
   {
      *error = "document is not a catalog of known exploited vulnerabilities";
      return false;
   }
   m_kevVersion = json_object_get_string_utf8(catalog, "catalogVersion", "");

   size_t i;
   json_t *element;
   json_array_foreach(vulnerabilities, i, element)
   {
      std::string id(json_object_get_string_utf8(element, "cveID", ""));
      const char *added = json_object_get_string_utf8(element, "dateAdded", "");
      const char *due = json_object_get_string_utf8(element, "dueDate", "");
      if (!IsCveId(id) || !MatchDigits(added, "dddd-dd-dd"))
      {
         *error = "catalog entry without valid vulnerability ID or date";
         return false;
      }
      (*count)++;
      if ((filter != nullptr) && !filter->hasRecord(id))
         continue;

      IngestEnrichment& e = m_entries[id];
      e.kev = true;
      e.kevAdded = added;
      e.kevDue = MatchDigits(due, "dddd-dd-dd") ? due : "";
      e.kevRansomware = !stricmp(json_object_get_string_utf8(element, "knownRansomwareCampaignUse", ""), "Known");
   }
   return true;
}

/**
 * Add exploit prediction scores (CSV file published by FIRST: comment line with date of the scores, header
 * line, then vulnerability ID, score and percentile in every line)
 */
bool EnrichmentCollector::addEpssScores(const char *text, size_t size, const IngestCollector *filter, int *count, std::string *error)
{
   *count = 0;
   size_t start = 0;
   int lineNumber = 0;
   while(start < size)
   {
      const char *eol = static_cast<const char*>(memchr(text + start, '\n', size - start));
      size_t length = (eol != nullptr) ? static_cast<size_t>(eol - (text + start)) : size - start;
      std::string line(text + start, length);
      start += length + 1;
      lineNumber++;
      while(!line.empty() && ((line.back() == '\r') || (line.back() == ' ')))
         line.pop_back();
      if (line.empty())
         continue;

      if (line[0] == '#')
      {
         size_t date = line.find("score_date:");
         if ((date != std::string::npos) && MatchDigits(line.substr(date + 11, 10).c_str(), "dddd-dd-dd"))
            m_epssDate = line.substr(date + 11, 10);
         continue;
      }
      if (!line.compare(0, 4, "cve,"))
         continue;   // Header

      size_t first = line.find(',');
      size_t second = (first != std::string::npos) ? line.find(',', first + 1) : std::string::npos;
      std::string id = line.substr(0, first);
      std::string score = (first != std::string::npos) ? line.substr(first + 1, (second != std::string::npos) ? second - first - 1 : std::string::npos) : std::string();
      std::string percentile = (second != std::string::npos) ? line.substr(second + 1) : std::string();
      if (!IsCveId(id) || !IsShare(score) || (!percentile.empty() && !IsShare(percentile)))
      {
         char buffer[64];
         snprintf(buffer, 64, "line %d is not a score of a vulnerability", lineNumber);
         *error = buffer;
         return false;
      }
      (*count)++;
      if ((filter != nullptr) && !filter->hasRecord(id))
         continue;

      IngestEnrichment& e = m_entries[id];
      e.epssScore = score;
      e.epssPercentile = percentile;
   }
   if (*count == 0)
   {
      *error = "file has no scores";
      return false;
   }
   return true;
}

/**
 * Get enrichment records (content of bundle member, records ordered by vulnerability ID). Elements of a
 * record are written in alphabetical order, as in other members.
 */
std::string EnrichmentCollector::getRecords() const
{
   std::string output;
   for(auto& entry : m_entries)
   {
      const IngestEnrichment& e = entry.second;
      output.append("{");
      if (!e.epssScore.empty())
      {
         output.append("\"epss\":{");
         if (!m_epssDate.empty())
            output.append("\"date\":\"").append(m_epssDate).append("\",");
         if (!e.epssPercentile.empty())
            output.append("\"percentile\":").append(e.epssPercentile).append(",");
         output.append("\"score\":").append(e.epssScore).append("},");
      }
      output.append("\"id\":\"").append(entry.first).append("\"");
      if (e.kev)
      {
         output.append(",\"kev\":{\"added\":\"").append(e.kevAdded).append("\"");
         if (!e.kevDue.empty())
            output.append(",\"due\":\"").append(e.kevDue).append("\"");
         output.append(",\"ransomware\":").append(e.kevRansomware ? "true" : "false").append("}");
      }
      output.append("}\n");
   }
   return output;
}
