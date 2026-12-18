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
** File: ingest.cpp
**
**/

#include "ingest.h"

/**
 * Maximum number of messages kept for the report of the run
 */
#define MAX_INGEST_MESSAGES   1000

/**
 * Limits on what goes into a record
 */
#define MAX_TITLE_LENGTH         250
#define MAX_DESCRIPTION_LENGTH   4000
#define MAX_REMEDIATION_LENGTH   2000
#define MAX_REFERENCES           32

/**
 * Names of data quality grades
 */
static const char *s_qualityNames[] = { "vendor-csaf", "vendor-cna", "third-party-cna", "nvd" };

/**
 * Get entry of a contribution for given platform, hardware and kind (conditional or not); entry is created
 * if contribution does not have it yet
 */
IngestEntry *IngestContribution::getEntry(const ProductMapping *product, const std::string& hardwareKey, const std::string& models, bool conditional, IngestQuality quality)
{
   for(IngestEntry& e : entries)
   {
      if ((e.platform == product->platform) && (e.hardwareKey == hardwareKey) && (e.conditional == conditional))
         return &e;
   }
   IngestEntry entry;
   entry.platform = product->platform;
   entry.hardwareKey = hardwareKey;
   entry.models = models;
   entry.conditional = conditional;
   entry.quality = quality;
   entries.push_back(entry);
   return &entries.back();
}

/**
 * Translate names of hardware given by a source into model matchers of the product. Sets hardware part of
 * entry ID (empty if no hardware is named or product does not tell hardware apart) and list of model matchers
 * (empty if any of the names is not known for the product, which is also reported through "unknown": the entry
 * is then limited to hardware this tool cannot describe).
 */
void ResolveHardware(const ProductMapping *product, const std::vector<std::string>& names, std::string *hardwareKey, std::string *models, bool *unknown)
{
   hardwareKey->clear();
   models->clear();
   *unknown = false;
   if ((product->hardware == nullptr) || names.empty())
      return;

   json_t *matchers = json_array();
   for(const std::string& name : names)
   {
      json_t *known = json_object_get(product->hardware, ToLowerCase(name).c_str());
      if (known != nullptr)
         json_array_extend(matchers, known);
      else
         *unknown = true;
   }
   *hardwareKey = GetHardwareKey(names);
   if (!*unknown)
   {
      char *text = json_dumps(matchers, JSON_COMPACT | JSON_SORT_KEYS);
      *models = text;
      MemFree(text);
   }
   json_decref(matchers);
}

/**
 * Collector constructor
 */
IngestCollector::IngestCollector()
{
   m_droppedMessages = 0;
}

/**
 * Add what a source says about a vulnerability. Source is identified by its type and document ID.
 */
void IngestCollector::add(const std::string& id, IngestContribution&& contribution)
{
   // Document that is read again (delta of a checkout given after the checkout itself) replaces what was read before
   std::vector<IngestContribution>& list = m_records[id];
   for(IngestContribution& c : list)
   {
      if (!strcmp(c.type, contribution.type) && (c.ref == contribution.ref))
      {
         c = std::move(contribution);
         return;
      }
   }
   list.push_back(std::move(contribution));
}

/**
 * Add message for the report of the run
 */
void IngestCollector::addMessage(const std::string& text)
{
   if (m_messages.size() < MAX_INGEST_MESSAGES)
      m_messages.push_back(text);
   else
      m_droppedMessages++;
}

/**
 * Cut UTF-8 text to given number of bytes without breaking a character
 */
static std::string Truncate(const std::string& text, size_t limit)
{
   if (text.length() <= limit)
      return text;
   size_t length = limit;
   while((length > 0) && ((static_cast<unsigned char>(text[length]) & 0xC0) == 0x80))
      length--;
   return text.substr(0, length) + "...";
}

/**
 * Order of preference between source types of the same quality
 */
static int GetTypeOrder(const char *type)
{
   if (!strcmp(type, "csaf"))
      return 0;
   return !strcmp(type, "cve5") ? 1 : 2;
}

/**
 * Create JSON array of strings
 */
static json_t *CreateStringArray(const std::vector<std::string>& strings)
{
   json_t *array = json_array();
   for(const std::string& s : strings)
      json_array_append_new(array, json_string(s.c_str()));
   return array;
}

/**
 * Add versions and ranges to affects entry
 */
static void SetVersions(json_t *entry, const IngestVersionSet& set)
{
   if (!set.versions.empty())
      json_object_set_new(entry, "versions", CreateStringArray(set.versions));
   if (!set.ranges.empty())
   {
      json_t *ranges = json_array();
      for(const IngestRange& r : set.ranges)
      {
         json_t *range = json_object();
         if (!r.introduced.empty())
            json_object_set_new(range, "introduced", json_string(r.introduced.c_str()));
         if (!r.fixed.empty())
            json_object_set_new(range, "fixed", json_string(r.fixed.c_str()));
         if (!r.lastAffected.empty())
            json_object_set_new(range, "last_affected", json_string(r.lastAffected.c_str()));
         json_array_append_new(ranges, range);
      }
      json_object_set_new(entry, "ranges", ranges);
   }
}

/**
 * Build vulnerability records (content of bundle member, records ordered by ID).
 *
 * Sources of a record are ordered by type (CSAF document, CVE record, NVD record) and then by ID of the document,
 * so that the record does not depend on the order sources were read in. Descriptive elements are taken from
 * the first source that has them; scores, references and identifiers are collected from all sources. For every
 * platform, affects entries are taken from one source only: the one with the best data quality, and the first
 * one among sources of the same quality. Entry ID is the platform ID, followed by hardware the entry is limited
 * to and by "not-affected" for a statement that versions are not affected; it does not change when the record does.
 */
std::string IngestCollector::getRecords() const
{
   std::string output;
   for(auto& r : m_records)
   {
      std::vector<const IngestContribution*> sources;
      for(const IngestContribution& c : r.second)
         sources.push_back(&c);
      std::sort(sources.begin(), sources.end(),
         [] (const IngestContribution *a, const IngestContribution *b)
         {
            int orderA = GetTypeOrder(a->type), orderB = GetTypeOrder(b->type);
            return (orderA != orderB) ? (orderA < orderB) : (a->ref < b->ref);
         });

      // Source to take entries of each platform from
      std::map<std::string, size_t> platformSources;
      for(size_t i = 0; i < sources.size(); i++)
      {
         for(const IngestEntry& e : sources[i]->entries)
         {
            if (e.affected.isEmpty() && e.notAffected.isEmpty())
               continue;
            auto current = platformSources.find(e.platform);
            if (current == platformSources.end())
            {
               platformSources[e.platform] = i;
            }
            else if (current->second != i)
            {
               IngestQuality best = IngestQuality::NVD;
               for(const IngestEntry& other : sources[current->second]->entries)
               {
                  if ((other.platform == e.platform) && (other.quality < best))
                     best = other.quality;
               }
               if (e.quality < best)
                  current->second = i;
            }
         }
      }
      if (platformSources.empty())
         continue;

      json_t *record = json_object();
      json_object_set_new(record, "id", json_string(r.first.c_str()));

      std::string title, description, remediation;
      time_t published = 0, modified = 0;
      bool hasWorkaround = false;
      std::vector<std::string> aliases, cwe, remediationLinks;
      json_t *sourceList = json_array();
      json_t *scores = json_array();
      json_t *references = json_array();
      std::set<std::string> knownScores, knownReferences;
      for(size_t i = 0; i < sources.size(); i++)
      {
         const IngestContribution *c = sources[i];
         json_t *source = json_object();
         char sourceId[16];
         snprintf(sourceId, 16, "s%d", static_cast<int>(i + 1));
         json_object_set_new(source, "id", json_string(sourceId));
         json_object_set_new(source, "type", json_string(c->type));
         json_object_set_new(source, "ref", json_string(c->ref.c_str()));
         if (!c->assigner.empty())
            json_object_set_new(source, "assigner", json_string(c->assigner.c_str()));
         if (!c->url.empty())
            json_object_set_new(source, "url", json_string(c->url.c_str()));
         json_array_append_new(sourceList, source);

         if (title.empty())
            title = c->title;
         if (description.empty())
            description = c->description;
         if (published == 0)
            published = c->published;
         if (c->modified > modified)
            modified = c->modified;
         if (remediation.empty())
            remediation = c->remediation;
         if (c->hasWorkaround)
            hasWorkaround = true;
         for(const std::string& s : c->aliases)
         {
            if (s != r.first)
               AddUnique(&aliases, s);
         }
         for(const std::string& s : c->cwe)
            AddUnique(&cwe, s);
         for(const std::string& s : c->remediationLinks)
            AddUnique(&remediationLinks, s);

         for(const IngestScore& s : c->scores)
         {
            if (!knownScores.insert(s.version + " " + s.vector + " " + s.source).second)
               continue;
            json_t *score = json_object();
            json_object_set_new(score, "version", json_string(s.version.c_str()));
            json_object_set_new(score, "vector", json_string(s.vector.c_str()));
            json_object_set_new(score, "score", json_real(s.score));
            json_object_set_new(score, "source", json_string(s.source));
            json_array_append_new(scores, score);
         }

         for(const IngestReference& ref : c->references)
         {
            if ((json_array_size(references) >= MAX_REFERENCES) || !knownReferences.insert(ref.url).second)
               continue;
            json_t *reference = json_object();
            json_object_set_new(reference, "url", json_string(ref.url.c_str()));
            json_object_set_new(reference, "type", json_string(ref.type));
            json_array_append_new(references, reference);
         }
      }

      // Revision changes when any source of the record does: time of the latest change, in minutes
      json_object_set_new(record, "rev", json_integer((modified >= 60) ? static_cast<json_int_t>(modified / 60) : 1));
      if (!title.empty())
         json_object_set_new(record, "title", json_string(Truncate(title, MAX_TITLE_LENGTH).c_str()));
      if (!description.empty())
         json_object_set_new(record, "description", json_string(Truncate(description, MAX_DESCRIPTION_LENGTH).c_str()));
      if (published != 0)
         json_object_set_new(record, "published", json_string(FormatISO8601Timestamp(published).c_str()));
      if (modified != 0)
         json_object_set_new(record, "modified", json_string(FormatISO8601Timestamp(modified).c_str()));
      json_object_set_new(record, "sources", sourceList);
      if (!aliases.empty())
         json_object_set_new(record, "aliases", CreateStringArray(aliases));
      if (json_array_size(scores) > 0)
         json_object_set(record, "cvss", scores);
      json_decref(scores);
      if (!cwe.empty())
         json_object_set_new(record, "cwe", CreateStringArray(cwe));
      if (json_array_size(references) > 0)
         json_object_set(record, "references", references);
      json_decref(references);
      if (!remediation.empty() || hasWorkaround || !remediationLinks.empty())
      {
         json_t *element = json_object();
         json_object_set_new(element, "summary", json_string(Truncate(remediation, MAX_REMEDIATION_LENGTH).c_str()));
         json_object_set_new(element, "has_workaround", json_boolean(hasWorkaround));
         json_object_set_new(element, "links", CreateStringArray(remediationLinks));
         json_object_set_new(record, "remediation", element);
      }

      // Entries are ordered by ID
      std::map<std::string, json_t*> entries;
      for(auto& p : platformSources)
      {
         const IngestContribution *c = sources[p.second];
         char sourceId[16];
         snprintf(sourceId, 16, "s%d", static_cast<int>(p.second + 1));
         for(const IngestEntry& e : c->entries)
         {
            if (e.platform != p.first)
               continue;

            std::string aid(e.platform);
            if (!e.hardwareKey.empty())
               aid.append(":").append(e.hardwareKey);
            for(int pass = 0; pass < 2; pass++)
            {
               const IngestVersionSet& set = (pass == 0) ? e.affected : e.notAffected;
               if (set.isEmpty())
                  continue;
               json_t *entry = json_object();
               std::string entryId = (pass == 0) ? aid : aid + ":not-affected";
               json_object_set_new(entry, "aid", json_string(entryId.c_str()));
               json_object_set_new(entry, "platform", json_string(e.platform.c_str()));
               json_object_set_new(entry, "quality", json_string(s_qualityNames[static_cast<int>(e.quality)]));
               json_object_set_new(entry, "source", json_string(sourceId));
               if (pass == 1)
                  json_object_set_new(entry, "status", json_string("not_affected"));
               else if (e.conditional)
                  json_object_set_new(entry, "conditional", json_true());
               if (!e.models.empty())
               {
                  json_error_t jsonError;
                  json_object_set_new(entry, "models", json_loads(e.models.c_str(), 0, &jsonError));
               }
               SetVersions(entry, set);
               if ((pass == 0) && !e.fixedIn.empty())
                  json_object_set_new(entry, "fixed_in", CreateStringArray(e.fixedIn));

               auto existing = entries.find(entryId);
               if (existing != entries.end())
                  json_decref(existing->second);
               entries[entryId] = entry;
            }
         }
      }

      json_t *affects = json_array();
      for(auto& e : entries)
         json_array_append_new(affects, e.second);
      json_object_set_new(record, "affects", affects);

      if (json_array_size(affects) > 0)
      {
         char *text = json_dumps(record, JSON_COMPACT | JSON_SORT_KEYS | JSON_REAL_PRECISION(10));
         output.append(text);
         output.push_back('\n');
         MemFree(text);
      }
      json_decref(record);
   }
   return output;
}
