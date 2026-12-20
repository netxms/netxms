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
** File: cve5.cpp
**
**/

#include "ingest.h"

/**
 * Get text in English from list of texts in different languages ("lang" and "value" in every element)
 */
static const char *GetEnglishText(json_t *list)
{
   size_t i;
   json_t *element;
   json_array_foreach(list, i, element)
   {
      const char *language = json_object_get_string_utf8(element, "lang", "");
      const char *value = json_object_get_string_utf8(element, "value", nullptr);
      if ((value != nullptr) && !strncmp(language, "en", 2))
         return value;
   }
   return "";
}

/**
 * Add scores from list of metrics of a CVE record container
 */
static void AddScores(json_t *metrics, const char *source, IngestContribution *contribution)
{
   static const char *formats[] = { "cvssV4_0", "cvssV3_1", "cvssV3_0", "cvssV2_0", nullptr };
   size_t i;
   json_t *element;
   json_array_foreach(metrics, i, element)
   {
      for(int j = 0; formats[j] != nullptr; j++)
      {
         json_t *cvss = json_object_get(element, formats[j]);
         json_t *baseScore = json_object_get(cvss, "baseScore");
         const char *vector = json_object_get_string_utf8(cvss, "vectorString", nullptr);
         if (!json_is_number(baseScore) || (vector == nullptr) || (json_number_value(baseScore) < 0) || (json_number_value(baseScore) > 10))
            continue;

         IngestScore score;
         score.version = json_object_get_string_utf8(cvss, "version", &formats[j][5]);
         score.vector = vector;
         score.score = json_number_value(baseScore);
         score.source = source;
         contribution->scores.push_back(score);
      }
   }
}

/**
 * Add weaknesses from list of problem types of a CVE record container
 */
static void AddWeaknesses(json_t *problemTypes, IngestContribution *contribution)
{
   size_t i, j;
   json_t *problemType, *description;
   json_array_foreach(problemTypes, i, problemType)
   {
      json_array_foreach(json_object_get(problemType, "descriptions"), j, description)
      {
         const char *id = json_object_get_string_utf8(description, "cweId", "");
         if (!strncmp(id, "CWE-", 4))
            AddUnique(&contribution->cwe, id);
      }
   }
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
      if (!strcmp(tag, "vendor-advisory"))
         return "advisory";
      if (!strcmp(tag, "patch") || !strcmp(tag, "release-notes"))
         type = "fix";
      else if (!strcmp(type, "other") && (!strcmp(tag, "exploit") || !strcmp(tag, "technical-description") || !strcmp(tag, "third-party-advisory")))
         type = "report";
   }
   return type;
}

/**
 * Report statement on versions that could not be converted
 */
static void ReportProblem(IngestCollector *collector, const char *id, const std::string& platform, const std::string& problem)
{
   collector->cve.problems++;
   collector->addMessage(std::string(id) + ": " + platform + ": " + problem);
}

/**
 * Version statement of a product ("versions" element of an "affected" element of a CVE record) and platform
 * it names in its texts. Some vendors name the product next to the version ("Prior to iLO 4 version 2.80"),
 * and so tell which platform a statement is about when product name covers more than one.
 */
struct VersionStatement
{
   json_t *element;
   const ProductMapping *platform;   // Platform named in texts of the statement, nullptr if none
   bool unclear;                     // Texts of the statement name more than one platform
   bool named[3];                    // Platform is named in "version", "lessThan", "lessThanOrEqual"
};

/**
 * Texts of a version statement that can have product name in them
 */
static const char *s_statementTexts[] = { "version", "lessThan", "lessThanOrEqual", nullptr };

/**
 * Find platform named in texts of a version statement
 */
static VersionStatement GetVersionStatement(json_t *element, const ProductMap& map, const char *vendorName)
{
   VersionStatement statement;
   statement.element = element;
   statement.platform = nullptr;
   statement.unclear = false;
   for(int i = 0; s_statementTexts[i] != nullptr; i++)
      statement.named[i] = false;
   for(int i = 0; s_statementTexts[i] != nullptr; i++)
   {
      const char *text = json_object_get_string_utf8(element, s_statementTexts[i], nullptr);
      if (text == nullptr)
         continue;
      bool ambiguous;
      const ProductMapping *platform = map.findByName(vendorName, text, &ambiguous);
      if (ambiguous || ((platform != nullptr) && (statement.platform != nullptr) && (platform->platform != statement.platform->platform)))
      {
         statement.platform = nullptr;
         statement.unclear = true;
         break;
      }
      if (platform != nullptr)
      {
         statement.platform = platform;
         statement.named[i] = true;
      }
   }
   return statement;
}

/**
 * Check if version statement says nothing but "all versions" or "unknown versions" ("version": "unspecified")
 */
static bool IsPlaceholderStatement(json_t *element)
{
   return (json_object_get(element, "lessThan") == nullptr) && (json_object_get(element, "lessThanOrEqual") == nullptr) &&
          IsVersionPlaceholder(json_object_get_string_utf8(element, "version", ""));
}

/**
 * Get text of version statement ("version", "lessThan" or "lessThanOrEqual" by index): name of the product is
 * removed if the text has it
 */
static bool GetVersionText(const VersionStatement& statement, int index, const ProductMapping *mapping, std::string *result, std::string *problem)
{
   const char *text = json_object_get_string_utf8(statement.element, s_statementTexts[index], "");
   if (!statement.named[index])
   {
      *result = text;
      return true;
   }
   if (!RemoveProductName(mapping->scheme, text, result))
   {
      *problem = std::string("cannot read version \"") + text + "\"";
      return false;
   }
   return true;
}

/**
 * Convert version statements of one product ("affected" element of a CVE record) that are about one platform
 * into versions and ranges of an entry. Every statement is either a single version or a range ("version" is
 * where it starts, "lessThan" or "lessThanOrEqual" where it ends) with status; within a range, "changes" lists
 * versions at which status changes. Versions that are not listed have default status of the product.
 * Placeholder next to other statements of the same status is not taken as "all versions": records written by
 * the CVE services list "unspecified" next to the versions they name.
 */
static void ConvertVersions(json_t *product, const std::vector<VersionStatement>& statements, const char *id, const ProductMapping *mapping,
         IngestEntry *entry, IngestCollector *collector)
{
   bool affectedByDefault = !strcmp(json_object_get_string_utf8(product, "defaultStatus", ""), "affected");
   int affectedStatements = 0, otherStatements = 0;
   int affectedVersions = 0, otherVersions = 0;   // Statements that are not placeholders
   std::string problem;

   for(const VersionStatement& s : statements)
   {
      const char *status = json_object_get_string_utf8(s.element, "status", "");
      if (IsPlaceholderStatement(s.element))
         continue;
      if (!strcmp(status, "affected"))
         affectedVersions++;
      else if (!strcmp(status, "unaffected"))
         otherVersions++;
   }

   for(const VersionStatement& s : statements)
   {
      json_t *element = s.element;
      const char *status = json_object_get_string_utf8(element, "status", "");
      bool affected = !strcmp(status, "affected");
      if (!affected && strcmp(status, "unaffected"))
         continue;   // Status is not known
      if (affected)
         affectedStatements++;
      else
         otherStatements++;
      if (IsPlaceholderStatement(element) && ((affected ? affectedVersions : otherVersions) > 0))
         continue;

      std::string version;
      if (!GetVersionText(s, 0, mapping, &version, &problem))
      {
         ReportProblem(collector, id, mapping->platform, problem);
         continue;
      }
      const char *lessThan = json_object_get_string_utf8(element, "lessThan", nullptr);
      const char *lessThanOrEqual = json_object_get_string_utf8(element, "lessThanOrEqual", nullptr);
      IngestVersionSet *target = affected ? &entry->affected : &entry->notAffected;
      std::vector<std::string> *fixedIn = affected ? &entry->fixedIn : nullptr;

      if ((lessThan == nullptr) && (lessThanOrEqual == nullptr))
      {
         if (!AddVersionExpression(mapping->scheme, version, target, &problem))
            ReportProblem(collector, id, mapping->platform, problem);
         continue;
      }

      std::string upper;
      if (!GetVersionText(s, (lessThan != nullptr) ? 1 : 2, mapping, &upper, &problem))
      {
         ReportProblem(collector, id, mapping->platform, problem);
         continue;
      }
      bool inclusive = (lessThan == nullptr);

      // Changes of status split affected range into parts; they say nothing new about a range that is not affected
      json_t *changes = affected ? json_object_get(element, "changes") : nullptr;
      bool open = true;
      bool success = true;
      size_t j;
      json_t *change;
      json_array_foreach(changes, j, change)
      {
         const char *at = json_object_get_string_utf8(change, "at", "");
         const char *newStatus = json_object_get_string_utf8(change, "status", "");
         if (open && !strcmp(newStatus, "unaffected"))
         {
            success = AddVersionRange(mapping->scheme, version, at, false, target, fixedIn, &problem);
            open = false;
         }
         else if (!open && !strcmp(newStatus, "affected"))
         {
            version = at;
            open = true;
         }
         if (!success)
            break;
      }
      if (success && open)
         success = AddVersionRange(mapping->scheme, version, upper, inclusive, target, fixedIn, &problem);
      if (!success)
         ReportProblem(collector, id, mapping->platform, problem);
   }

   // Product affected by default: all versions, except those stated as not affected
   if (affectedByDefault && (affectedStatements == 0))
   {
      if (!AddVersionExpression(mapping->scheme, "*", &entry->affected, &problem))
      {
         if (otherStatements == 0)
            ReportProblem(collector, id, mapping->platform, problem);
      }
   }
}

/**
 * Check if vendor name in a CVE record is a placeholder ("n/a" in records converted from the old format)
 */
static bool IsVendorPlaceholder(const char *name)
{
   std::string value = ToLowerCase(Trim(name));
   return value.empty() || (value == "n/a") || (value == "na") || (value == "unknown") || (value == "-");
}

/**
 * Import CVE record (CVE JSON record format 5.x)
 */
void ImportCveRecord(json_t *document, const ProductMap& map, IngestCollector *collector)
{
   collector->cve.documents++;

   json_t *metadata = json_object_get(document, "cveMetadata");
   const char *id = json_object_get_string_utf8(metadata, "cveId", "");
   json_t *containers = json_object_get(document, "containers");
   json_t *cna = json_object_get(containers, "cna");
   if (strcmp(json_object_get_string_utf8(document, "dataType", ""), "CVE_RECORD") || (*id == 0) || !json_is_object(cna))
   {
      collector->cve.invalid++;
      return;
   }
   if (strcmp(json_object_get_string_utf8(metadata, "state", ""), "PUBLISHED"))
      return;   // Rejected record has nothing to match

   IngestContribution c;
   c.type = "cve5";
   c.ref = id;
   c.assigner = json_object_get_string_utf8(metadata, "assignerShortName", "");
   c.url = std::string("https://www.cve.org/CVERecord?id=") + id;

   // Vulnerability that needs particular configuration is reported as possible until a rule checks that configuration
   bool conditional = (json_array_size(json_object_get(cna, "configurations")) > 0);

   size_t i;
   json_t *product;
   json_array_foreach(json_object_get(cna, "affected"), i, product)
   {
      // Vendor that is not named in the record is the vendor that published it
      const char *vendorName = json_object_get_string_utf8(product, "vendor", "");
      if (IsVendorPlaceholder(vendorName))
      {
         const char *cnaVendor = map.findVendorByCna(c.assigner.c_str());
         if (cnaVendor != nullptr)
            vendorName = cnaVendor;
      }

      const char *productName = json_object_get_string_utf8(product, "product", "");
      bool ambiguous;
      const ProductMapping *mapping = map.findByName(vendorName, productName, &ambiguous);
      if ((mapping == nullptr) && !ambiguous)
      {
         size_t j;
         json_t *cpe;
         json_array_foreach(json_object_get(product, "cpes"), j, cpe)
         {
            if (json_is_string(cpe) && (mapping == nullptr))
               mapping = map.findByCpe(json_string_value(cpe));
         }
      }

      std::vector<VersionStatement> statements;
      size_t j;
      json_t *element;
      json_array_foreach(json_object_get(product, "versions"), j, element)
         statements.push_back(GetVersionStatement(element, map, vendorName));

      // Platforms the product statement is about: platform of the product, or, when product name covers more than
      // one platform or none of them, platforms named in version statements
      std::vector<const ProductMapping*> platforms;
      if (mapping != nullptr)
      {
         platforms.push_back(mapping);
      }
      else
      {
         for(const VersionStatement& s : statements)
         {
            if (s.platform == nullptr)
               continue;
            bool found = false;
            for(const ProductMapping *p : platforms)
            {
               if (p->platform == s.platform->platform)
                  found = true;
            }
            if (!found)
               platforms.push_back(s.platform);
         }
      }
      if (platforms.empty())
      {
         if (ambiguous)
         {
            collector->cve.problems++;
            collector->addMessage(std::string(id) + ": product \"" + productName + "\" matches more than one platform");
         }
         continue;
      }

      // Statements that cannot be given to a platform
      for(const VersionStatement& s : statements)
      {
         bool unclear = s.unclear;
         if (!unclear && (mapping == nullptr) && (s.platform == nullptr))
            unclear = !IsPlaceholderStatement(s.element);  // A placeholder adds nothing to the versions named for each platform
         else if (!unclear && (mapping != nullptr) && (s.platform != nullptr) && (s.platform->platform != mapping->platform))
            unclear = true;
         if (unclear)
         {
            collector->cve.problems++;
            collector->addMessage(std::string(id) + ": product \"" + productName + "\": cannot tell which platform version statement \"" +
                  json_object_get_string_utf8(s.element, "version", "") + "\" is about");
         }
      }

      // Hardware the statement is limited to ("platforms" of the product)
      std::vector<std::string> hardware;
      json_array_foreach(json_object_get(product, "platforms"), j, element)
      {
         if (!json_is_string(element))
            continue;
         std::string names(json_string_value(element));
         size_t start = 0;
         while(start <= names.length())
         {
            size_t end = names.find(',', start);
            if (end == std::string::npos)
               end = names.length();
            std::string name = Trim(names.substr(start, end - start));
            if (!name.empty())
               AddUnique(&hardware, name);
            start = end + 1;
         }
      }

      for(const ProductMapping *platform : platforms)
      {
         std::vector<VersionStatement> selected;
         for(const VersionStatement& s : statements)
         {
            if (s.unclear)
               continue;
            if ((s.platform != nullptr) ? (s.platform->platform == platform->platform) : (mapping != nullptr))
               selected.push_back(s);
         }

         std::string hardwareKey, models;
         bool unknownHardware;
         ResolveHardware(platform, hardware, &hardwareKey, &models, &unknownHardware);

         IngestQuality quality = map.isVendorCna(platform->vendor, c.assigner.c_str()) ? IngestQuality::VENDOR_CNA : IngestQuality::THIRD_PARTY_CNA;
         IngestEntry *entry = c.getEntry(platform, hardwareKey, models, conditional || unknownHardware, quality);
         ConvertVersions(product, selected, id, platform, entry, collector);

         // Statement that versions are not affected takes an object out of the whole record, so it cannot be kept
         // when hardware it is limited to cannot be described: it would apply to all hardware of the platform
         if (unknownHardware)
            entry->notAffected = IngestVersionSet();
      }
   }

   bool usable = false;
   for(const IngestEntry& e : c.entries)
   {
      if (!e.affected.isEmpty() || !e.notAffected.isEmpty())
         usable = true;
   }
   if (!usable)
      return;

   const char *description = GetEnglishText(json_object_get(cna, "descriptions"));
   c.description = NormalizeText(description);
   c.title = CollapseWhitespace(json_object_get_string_utf8(cna, "title", ""));
   if (c.title.empty())
   {
      // First sentence of the description
      c.title = CollapseWhitespace(description);
      size_t end = c.title.find(". ");
      if (end != std::string::npos)
         c.title.erase(end + 1);
   }
   ParseSourceTimestamp(json_object_get_string_utf8(metadata, "datePublished", ""), &c.published);
   if (!ParseSourceTimestamp(json_object_get_string_utf8(metadata, "dateUpdated", ""), &c.modified))
      c.modified = c.published;

   AddScores(json_object_get(cna, "metrics"), "cna", &c);
   AddWeaknesses(json_object_get(cna, "problemTypes"), &c);
   json_t *container;
   json_array_foreach(json_object_get(containers, "adp"), i, container)
   {
      AddScores(json_object_get(container, "metrics"), "adp", &c);
      AddWeaknesses(json_object_get(container, "problemTypes"), &c);
   }

   json_t *reference;
   json_array_foreach(json_object_get(cna, "references"), i, reference)
   {
      const char *url = json_object_get_string_utf8(reference, "url", "");
      if (*url == 0)
         continue;
      IngestReference r;
      r.url = url;
      r.type = GetReferenceType(json_object_get(reference, "tags"));
      c.references.push_back(r);
   }

   c.remediation = CollapseWhitespace(GetEnglishText(json_object_get(cna, "solutions")));
   c.hasWorkaround = (json_array_size(json_object_get(cna, "workarounds")) > 0);

   collector->cve.mapped++;
   collector->add(id, std::move(c));
}
