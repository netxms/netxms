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
** File: advisory.cpp
**
**/

#include "advisory.h"
#include <nxbundle.h>

/**
 * Maximum number of messages kept in import report
 */
#define MAX_REPORT_MESSAGES   200

/**
 * Names of data quality grades as used in bundles
 */
static const char *s_qualityNames[] = { "curated", "vendor-csaf", "vendor-cna", "third-party-cna", "nvd" };

/**
 * Get name of data quality grade
 */
const wchar_t *AdvisoryQualityName(AdvisoryQuality quality)
{
   static const wchar_t *names[] = { L"curated", L"vendor-csaf", L"vendor-cna", L"third-party-cna", L"nvd" };
   return names[static_cast<int>(quality)];
}

/**
 * Check that optional element of JSON object has given type
 */
static inline bool IsOptional(json_t *object, const char *name, json_type type)
{
   json_t *value = json_object_get(object, name);
   return (value == nullptr) || (json_typeof(value) == type);
}

/**
 * Check that optional element of JSON object is a boolean
 */
static inline bool IsOptionalBoolean(json_t *object, const char *name)
{
   json_t *value = json_object_get(object, name);
   return (value == nullptr) || json_is_boolean(value);
}

/**
 * Check that optional element of JSON object is an array of strings
 */
static bool IsOptionalStringArray(json_t *object, const char *name)
{
   json_t *value = json_object_get(object, name);
   if (value == nullptr)
      return true;
   if (!json_is_array(value))
      return false;
   size_t i;
   json_t *element;
   json_array_foreach(value, i, element)
   {
      if (!json_is_string(element))
         return false;
   }
   return true;
}

/**
 * Check ID of vendor or platform: lowercase letters, digits and hyphens, starting with letter or digit
 */
static bool IsValidEntityId(const char *id)
{
   size_t length = strlen(id);
   if ((length == 0) || (length >= MAX_ADVISORY_ENTITY_ID_LENGTH) || (*id == '-'))
      return false;
   for(const char *p = id; *p != 0; p++)
   {
      if (!(((*p >= 'a') && (*p <= 'z')) || ((*p >= '0') && (*p <= '9')) || (*p == '-')))
         return false;
   }
   return true;
}

/**
 * Check ID of vulnerability record or affects entry: printable ASCII characters without spaces
 */
bool IsValidVulnRecordId(const char *id)
{
   size_t length = strlen(id);
   if ((length == 0) || (length >= MAX_VULN_RECORD_ID_LENGTH))
      return false;
   for(const char *p = id; *p != 0; p++)
   {
      if ((*p <= ' ') || (*p > '~'))
         return false;
   }
   return true;
}

/**
 * Read optional timestamp. Returns false if element is present and is not a valid timestamp.
 */
static bool GetOptionalTimestamp(json_t *object, const char *name, time_t *timestamp)
{
   json_t *value = json_object_get(object, name);
   if (value == nullptr)
      return true;
   return json_is_string(value) && ParseBundleTimestamp(json_string_value(value), timestamp);
}

/**
 * Vulnerability record constructor
 */
VulnRecord::VulnRecord() : m_affects(0, 8, Ownership::True)
{
   m_revision = 0;
   m_published = 0;
   m_modified = 0;
   m_cvssScore = -1;
   m_withdrawn = false;
   m_skippedEntries = 0;
   m_json = nullptr;
}

/**
 * Vulnerability record destructor
 */
VulnRecord::~VulnRecord()
{
   json_decref(m_json);
}

/**
 * Advisory dataset constructor
 */
AdvisoryDataset::AdvisoryDataset() : m_vendors(Ownership::True), m_platforms(Ownership::True), m_records(Ownership::True), m_index(Ownership::True)
{
   m_vendors.setIgnoreCase(false);
   m_platforms.setIgnoreCase(false);
   // Case of record IDs is ignored when checking for duplicates, because database can have case insensitive collation
   m_index.setIgnoreCase(false);
   m_entryCount = 0;
}

/**
 * Add vendor
 */
bool AdvisoryDataset::addVendor(json_t *json, StringBuffer *error)
{
   const char *id = json_is_object(json) ? json_object_get_string_utf8(json, "id", nullptr) : nullptr;
   if ((id == nullptr) || !IsValidEntityId(id))
   {
      error->append(L"missing or invalid vendor ID");
      return false;
   }

   const char *name = json_object_get_string_utf8(json, "name", nullptr);
   if ((name == nullptr) || (*name == 0))
   {
      error->append(L"missing vendor name");
      return false;
   }

   if (!IsOptionalStringArray(json, "aliases") || !IsOptional(json, "snmp_pen", JSON_ARRAY) || !IsOptional(json, "cip_vendor", JSON_ARRAY))
   {
      error->append(L"invalid aliases, SNMP enterprise numbers or CIP vendor codes");
      return false;
   }

   auto vendor = new AdvisoryVendor();
   vendor->id = String(id, "utf8");
   if (m_vendors.contains(vendor->id))
   {
      error->append(L"duplicate vendor ID");
      delete vendor;
      return false;
   }
   vendor->name = String(name, "utf8");
   vendor->json = json_incref(json);
   m_vendors.set(vendor->id, vendor);
   return true;
}

/**
 * Add platform. Platform that refers to version scheme not known to this server is added as disabled.
 */
bool AdvisoryDataset::addPlatform(json_t *json, StringBuffer *error)
{
   const char *id = json_is_object(json) ? json_object_get_string_utf8(json, "id", nullptr) : nullptr;
   if ((id == nullptr) || !IsValidEntityId(id))
   {
      error->append(L"missing or invalid platform ID");
      return false;
   }

   const char *vendor = json_object_get_string_utf8(json, "vendor", nullptr);
   if ((vendor == nullptr) || ((*vendor != 0) && !m_vendors.contains(String(vendor, "utf8"))))
   {
      error->append(L"missing or unknown vendor");
      return false;
   }

   const char *scheme = json_object_get_string_utf8(json, "scheme", nullptr);
   if ((scheme == nullptr) || (*scheme == 0) || !IsOptional(json, "name", JSON_STRING) || !IsOptional(json, "config_dialect", JSON_STRING))
   {
      error->append(L"missing version scheme, or invalid name or configuration dialect");
      return false;
   }

   auto platform = new AdvisoryPlatform();
   platform->id = String(id, "utf8");
   if (m_platforms.contains(platform->id))
   {
      error->append(L"duplicate platform ID");
      delete platform;
      return false;
   }
   platform->vendor = String(vendor, "utf8");
   platform->name = String(json_object_get_string_utf8(json, "name", ""), "utf8");
   platform->schemeName = String(scheme, "utf8");
   platform->configDialectName = String(json_object_get_string_utf8(json, "config_dialect", ""), "utf8");
   platform->enabled = ParseFirmwareVersionSchemeName(platform->schemeName, &platform->scheme);
   ParseConfigDialectName(platform->configDialectName, &platform->configDialect);
   platform->json = json_incref(json);
   m_platforms.set(platform->id, platform);
   return true;
}

/**
 * Get version scheme of platform: platform defined by the dataset takes precedence over platform with
 * the same ID from built-in registry. Returns false if platform is not known.
 */
bool AdvisoryDataset::resolvePlatform(const wchar_t *id, FirmwareVersionScheme *scheme, bool *enabled) const
{
   const AdvisoryPlatform *platform = m_platforms.get(id);
   if (platform != nullptr)
   {
      *scheme = platform->scheme;
      *enabled = platform->enabled;
      return true;
   }

   const FirmwarePlatform *builtin = FindFirmwarePlatform(id);
   if (builtin == nullptr)
      return false;
   *scheme = builtin->scheme;
   *enabled = true;
   return true;
}

/**
 * Parse model matcher
 */
static ModelMatcher *ParseModelMatcher(json_t *json, StringBuffer *error)
{
   const char *type = json_is_object(json) ? json_object_get_string_utf8(json, "type", nullptr) : nullptr;
   if (type == nullptr)
   {
      error->append(L"model matcher without type");
      return nullptr;
   }

   auto matcher = new ModelMatcher();
   matcher->cipVendor = matcher->cipDeviceType = matcher->cipProductCode = -1;
   bool valid = false;
   if (!strcmp(type, "snmp_oid"))
   {
      matcher->type = ModelMatcherType::SNMP_OID;
      const char *prefix = json_object_get_string_utf8(json, "prefix", nullptr);
      uint32_t oid[MAX_OID_LEN];
      size_t length = (prefix != nullptr) ? SnmpParseOIDA(prefix, oid, MAX_OID_LEN) : 0;
      if (length > 0)
      {
         matcher->oidPrefix = SNMP_ObjectId(oid, length);
         valid = true;
      }
   }
   else if (!strcmp(type, "product_code") || !strcmp(type, "product_name"))
   {
      matcher->type = !strcmp(type, "product_code") ? ModelMatcherType::PRODUCT_CODE : ModelMatcherType::PRODUCT_NAME;
      const char *pattern = json_object_get_string_utf8(json, "pattern", nullptr);
      if ((pattern != nullptr) && (*pattern != 0))
      {
         matcher->pattern = String(pattern, "utf8");
         valid = true;
      }
   }
   else if (!strcmp(type, "cip"))
   {
      matcher->type = ModelMatcherType::CIP;
      json_t *vendor = json_object_get(json, "vendor");
      json_t *deviceType = json_object_get(json, "device_type");
      json_t *productCode = json_object_get(json, "product_code");
      if (json_is_integer(vendor) && (json_integer_value(vendor) >= 0) && (json_integer_value(vendor) <= 0xFFFF) &&
          ((deviceType == nullptr) || (json_is_integer(deviceType) && (json_integer_value(deviceType) >= 0) && (json_integer_value(deviceType) <= 0xFFFF))) &&
          ((productCode == nullptr) || (json_is_integer(productCode) && (json_integer_value(productCode) >= 0) && (json_integer_value(productCode) <= 0xFFFF))))
      {
         matcher->cipVendor = static_cast<int32_t>(json_integer_value(vendor));
         if (deviceType != nullptr)
            matcher->cipDeviceType = static_cast<int32_t>(json_integer_value(deviceType));
         if (productCode != nullptr)
            matcher->cipProductCode = static_cast<int32_t>(json_integer_value(productCode));
         valid = true;
      }
   }
   else
   {
      error->appendFormattedString(L"unknown model matcher type \"%hs\"", type);
      delete matcher;
      return nullptr;
   }

   if (!valid)
   {
      error->appendFormattedString(L"invalid model matcher of type \"%hs\"", type);
      delete matcher;
      return nullptr;
   }
   return matcher;
}

/**
 * Read version that is a bound of a range into given string. Returns false if element is present and is not
 * a version in canonical form of given scheme.
 */
static bool GetRangeBound(json_t *range, const char *name, FirmwareVersionScheme scheme, MutableString *version)
{
   json_t *value = json_object_get(range, name);
   if (value == nullptr)
      return true;
   if (!json_is_string(value))
      return false;
   *version = String(json_string_value(value), "utf8");
   return IsValidFirmwareVersion(scheme, *version);
}

/**
 * Parse affects entry. Entry with target this server does not support is not an error: it is reported
 * through separate flag and should be left out.
 */
bool AdvisoryDataset::parseAffectsEntry(json_t *json, json_t *sources, AffectsEntry *entry, bool *unsupportedTarget, StringBuffer *error) const
{
   *unsupportedTarget = false;

   const char *aid = json_is_object(json) ? json_object_get_string_utf8(json, "aid", nullptr) : nullptr;
   if ((aid == nullptr) || !IsValidVulnRecordId(aid))
   {
      error->append(L"affects entry without valid ID");
      return false;
   }
   entry->aid = String(aid, "utf8");

   json_t *target = json_object_get(json, "target");
   if (target != nullptr)
   {
      if (!json_is_string(target))
      {
         error->appendFormattedString(L"affects entry %hs: invalid target", aid);
         return false;
      }
      if (strcmp(json_string_value(target), "object"))
      {
         *unsupportedTarget = true;
         return true;
      }
   }

   const char *platform = json_object_get_string_utf8(json, "platform", nullptr);
   FirmwareVersionScheme scheme;
   bool platformEnabled;
   if (platform != nullptr)
      entry->platform = String(platform, "utf8");
   if ((platform == nullptr) || !resolvePlatform(entry->platform, &scheme, &platformEnabled))
   {
      error->appendFormattedString(L"affects entry %hs: missing or unknown platform", aid);
      return false;
   }

   json_t *status = json_object_get(json, "status");
   if (status != nullptr)
   {
      if (json_is_string(status) && !strcmp(json_string_value(status), "not_affected"))
      {
         entry->notAffected = true;
      }
      else if (!json_is_string(status) || strcmp(json_string_value(status), "affected"))
      {
         error->appendFormattedString(L"affects entry %hs: invalid status", aid);
         return false;
      }
   }

   const char *quality = json_object_get_string_utf8(json, "quality", nullptr);
   int qualityIndex = -1;
   for(int i = 0; (quality != nullptr) && (i < 5); i++)
      if (!strcmp(quality, s_qualityNames[i]))
         qualityIndex = i;
   if (qualityIndex == -1)
   {
      error->appendFormattedString(L"affects entry %hs: missing or invalid data quality grade", aid);
      return false;
   }
   entry->quality = static_cast<AdvisoryQuality>(qualityIndex);

   // Source of the entry is one of the sources of the record
   const char *source = json_object_get_string_utf8(json, "source", nullptr);
   bool sourceFound = false;
   size_t i;
   json_t *element;
   json_array_foreach(sources, i, element)
   {
      if ((source != nullptr) && !strcmp(json_object_get_string_utf8(element, "id", ""), source))
         sourceFound = true;
   }
   if (!sourceFound)
   {
      error->appendFormattedString(L"affects entry %hs: missing or unknown source", aid);
      return false;
   }

   if (!IsOptionalBoolean(json, "conditional") || !IsOptionalStringArray(json, "fixed_in"))
   {
      error->appendFormattedString(L"affects entry %hs: invalid conditional flag or list of fixed versions", aid);
      return false;
   }
   entry->conditional = json_is_true(json_object_get(json, "conditional"));

   json_array_foreach(json_object_get(json, "fixed_in"), i, element)
   {
      entry->fixedIn.addUTF8String(json_string_value(element));
   }

   json_t *models = json_object_get(json, "models");
   if ((models != nullptr) && !json_is_array(models))
   {
      error->appendFormattedString(L"affects entry %hs: invalid list of model matchers", aid);
      return false;
   }
   json_array_foreach(models, i, element)
   {
      StringBuffer matcherError;
      ModelMatcher *matcher = ParseModelMatcher(element, &matcherError);
      if (matcher == nullptr)
      {
         error->appendFormattedString(L"affects entry %hs: %s", aid, matcherError.cstr());
         return false;
      }
      entry->models.add(matcher);
   }

   // Versions of a platform with unknown version scheme cannot be checked; nothing is matched against them anyway
   json_t *versions = json_object_get(json, "versions");
   json_t *ranges = json_object_get(json, "ranges");
   if (!IsOptionalStringArray(json, "versions") || ((ranges != nullptr) && !json_is_array(ranges)) ||
       ((json_array_size(versions) == 0) && (json_array_size(ranges) == 0)))
   {
      error->appendFormattedString(L"affects entry %hs: versions or version ranges are missing or invalid", aid);
      return false;
   }
   if (!platformEnabled)
      return true;

   json_array_foreach(versions, i, element)
   {
      String version(json_string_value(element), "utf8");
      if (!IsValidFirmwareVersion(scheme, version))
      {
         error->appendFormattedString(L"affects entry %hs: version \"%s\" is not valid on platform %s", aid, version.cstr(), entry->platform.cstr());
         return false;
      }
      entry->versions.add(version);
   }

   if ((json_array_size(ranges) > 0) && (scheme == FirmwareVersionScheme::EXACT))
   {
      error->appendFormattedString(L"affects entry %hs: version ranges cannot be used on platform %s, which has no order of versions", aid, entry->platform.cstr());
      return false;
   }
   json_array_foreach(ranges, i, element)
   {
      auto range = new VersionRange();
      entry->ranges.add(range);
      if (!json_is_object(element) || !GetRangeBound(element, "introduced", scheme, &range->introduced) ||
          !GetRangeBound(element, "fixed", scheme, &range->fixed) || !GetRangeBound(element, "last_affected", scheme, &range->lastAffected))
      {
         error->appendFormattedString(L"affects entry %hs: version range with bound that is not valid on platform %s", aid, entry->platform.cstr());
         return false;
      }
      if (!range->fixed.isEmpty() && !range->lastAffected.isEmpty())
      {
         error->appendFormattedString(L"affects entry %hs: version range with both fixed and last affected version", aid);
         return false;
      }
   }
   return true;
}

/**
 * Add vulnerability record
 */
bool AdvisoryDataset::addRecord(json_t *json, StringBuffer *error)
{
   const char *id = json_is_object(json) ? json_object_get_string_utf8(json, "id", nullptr) : nullptr;
   if ((id == nullptr) || !IsValidVulnRecordId(id))
   {
      error->append(L"missing or invalid record ID");
      return false;
   }

   json_t *revision = json_object_get(json, "rev");
   if (!json_is_integer(revision) || (json_integer_value(revision) <= 0) || (json_integer_value(revision) > 0x7FFFFFFF))
   {
      error->append(L"missing or invalid revision");
      return false;
   }

   if (!IsOptional(json, "title", JSON_STRING) || !IsOptional(json, "description", JSON_STRING) || !IsOptionalStringArray(json, "aliases") ||
       !IsOptionalStringArray(json, "cwe") || !IsOptional(json, "references", JSON_ARRAY) || !IsOptional(json, "remediation", JSON_OBJECT) ||
       !IsOptionalBoolean(json, "withdrawn"))
   {
      error->append(L"invalid title, description, aliases, weaknesses, references, remediation or withdrawal flag");
      return false;
   }

   auto record = new VulnRecord();
   record->m_id = String(id, "utf8");
   record->m_revision = static_cast<int32_t>(json_integer_value(revision));
   record->m_title = String(json_object_get_string_utf8(json, "title", ""), "utf8");
   record->m_withdrawn = json_is_true(json_object_get(json, "withdrawn"));

   bool valid = false;
   json_t *sources = json_object_get(json, "sources");
   json_t *cvss = json_object_get(json, "cvss");
   json_t *affects = json_object_get(json, "affects");
   size_t i;
   json_t *element;
   if (m_records.contains(record->m_id))
   {
      error->append(L"duplicate record ID");
   }
   else if (!GetOptionalTimestamp(json, "published", &record->m_published) || !GetOptionalTimestamp(json, "modified", &record->m_modified))
   {
      error->append(L"invalid publication or modification time");
   }
   else if (!json_is_array(sources) || (json_array_size(sources) == 0))
   {
      error->append(L"missing sources");
   }
   else if ((cvss != nullptr) && !json_is_array(cvss))
   {
      error->append(L"invalid list of CVSS scores");
   }
   else if (((affects != nullptr) && !json_is_array(affects)) || ((json_array_size(affects) == 0) && !record->m_withdrawn))
   {
      error->append(L"missing or invalid list of affects entries");
   }
   else
   {
      valid = true;
   }

   // Every source has an ID that is unique within the record
   if (valid)
   {
      StringSet sourceIds;
      json_array_foreach(sources, i, element)
      {
         const char *sourceId = json_is_object(element) ? json_object_get_string_utf8(element, "id", nullptr) : nullptr;
         String wideSourceId((sourceId != nullptr) ? sourceId : "", "utf8");
         if (wideSourceId.isEmpty() || sourceIds.contains(wideSourceId))
         {
            error->append(L"source without ID or with duplicate ID");
            valid = false;
            break;
         }
         sourceIds.add(wideSourceId);
      }
   }

   if (valid)
   {
      json_array_foreach(cvss, i, element)
      {
         json_t *score = json_is_object(element) ? json_object_get(element, "score") : nullptr;
         const char *vector = json_is_object(element) ? json_object_get_string_utf8(element, "vector", nullptr) : nullptr;
         if (!json_is_number(score) || (json_number_value(score) < 0) || (json_number_value(score) > 10) || (vector == nullptr))
         {
            error->append(L"invalid CVSS score");
            valid = false;
            break;
         }
         int32_t value = static_cast<int32_t>(json_number_value(score) * 10 + 0.5);
         if (value > record->m_cvssScore)
         {
            record->m_cvssScore = value;
            record->m_cvssVector = String(vector, "utf8");
         }
      }
   }

   if (valid)
   {
      StringSet entryIds;
      json_array_foreach(affects, i, element)
      {
         auto entry = new AffectsEntry();
         bool unsupportedTarget;
         if (!parseAffectsEntry(element, sources, entry, &unsupportedTarget, error))
         {
            delete entry;
            valid = false;
            break;
         }
         StringBuffer entryKey(entry->aid);   // Case is ignored for the same reason as in record IDs
         entryKey.toUppercase();
         if (entryIds.contains(entryKey))
         {
            error->appendFormattedString(L"duplicate ID of affects entry (%s)", entry->aid.cstr());
            delete entry;
            valid = false;
            break;
         }
         entryIds.add(entryKey);
         if (unsupportedTarget)
         {
            record->m_skippedEntries++;
            delete entry;
         }
         else
         {
            record->m_affects.add(entry);
         }
      }
   }

   if (!valid)
   {
      delete record;
      return false;
   }

   record->m_json = json_incref(json);
   m_records.set(record->m_id, record);
   m_entryCount += record->m_affects.size();
   if (!record->m_withdrawn)
   {
      // Digest of the whole record: any change in the record is a change for every platform it has entries on
      char *text = json_dumps(json, JSON_COMPACT | JSON_SORT_KEYS);
      BYTE recordDigest[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(text, strlen(text), recordDigest);
      MemFree(text);

      for(int j = 0; j < record->m_affects.size(); j++)
      {
         const AffectsEntry *entry = record->m_affects.get(j);
         FirmwareVersionScheme scheme;
         bool platformEnabled;
         if (!resolvePlatform(entry->platform, &scheme, &platformEnabled) || !platformEnabled)
            continue;

         PlatformEntries *platform = m_index.get(entry->platform);
         if (platform == nullptr)
         {
            platform = new PlatformEntries();
            m_index.set(entry->platform, platform);
         }
         AffectsReference reference;
         reference.record = record;
         reference.entry = entry;
         platform->entries.add(reference);

         // Digests of entries are combined in a way that does not depend on the order records are added in,
         // because that order is different when dataset is built from a bundle and when it is loaded from database
         SHA256_STATE context;
         SHA256Init(&context);
         SHA256Update(&context, recordDigest, SHA256_DIGEST_SIZE);
         char *aid = entry->aid.getUTF8String();
         SHA256Update(&context, aid, strlen(aid));
         MemFree(aid);
         BYTE entryDigest[SHA256_DIGEST_SIZE];
         SHA256Final(&context, entryDigest);
         for(int k = 0; k < SHA256_DIGEST_SIZE; k++)
            platform->digest[k] ^= entryDigest[k];
      }
   }
   return true;
}

/**
 * Find affects entry by IDs of vulnerability record and of the entry
 */
const AffectsEntry *AdvisoryDataset::findEntry(const wchar_t *recordId, const wchar_t *aid) const
{
   const VulnRecord *record = findRecord(recordId);
   if (record == nullptr)
      return nullptr;
   for(int i = 0; i < record->getAffects().size(); i++)
   {
      if (!wcscmp(record->getAffects().get(i)->aid, aid))
         return record->getAffects().get(i);
   }
   return nullptr;
}

/**
 * Get platforms whose affects entries in this dataset differ from those in the other one
 */
void AdvisoryDataset::getChangedPlatforms(const AdvisoryDataset& other, StringSet *platforms) const
{
   m_index.forEach(
      [&other, platforms] (const wchar_t *id, const PlatformEntries *platform)
      {
         const BYTE *otherDigest = other.getPlatformDigest(id);
         if ((otherDigest == nullptr) || memcmp(platform->digest, otherDigest, SHA256_DIGEST_SIZE))
            platforms->add(id);
         return _CONTINUE;
      });
   other.m_index.forEach(
      [this, platforms] (const wchar_t *id, const PlatformEntries *platform)
      {
         if (m_index.get(id) == nullptr)
            platforms->add(id);
         return _CONTINUE;
      });
}

/**
 * Add message to import report
 */
void AdvisoryImportReport::addMessage(const char *member, int line, const wchar_t *text)
{
   if (messages.size() >= MAX_REPORT_MESSAGES)
   {
      droppedMessages++;
      return;
   }
   StringBuffer message;
   message.appendFormattedString(L"%hs, line %d: %s", member, line, text);
   messages.add(message);
}

/**
 * Create JSON document from import report
 */
json_t *AdvisoryImportReport::toJson() const
{
   json_t *json = json_object();
   json_object_set_new(json, "vendors", json_integer(vendors.total));
   json_object_set_new(json, "vendorsSkipped", json_integer(vendors.skipped));
   json_object_set_new(json, "platforms", json_integer(platforms.total));
   json_object_set_new(json, "platformsSkipped", json_integer(platforms.skipped));
   json_object_set_new(json, "platformsDisabled", json_integer(disabledPlatforms));
   json_object_set_new(json, "records", json_integer(records.total));
   json_object_set_new(json, "recordsSkipped", json_integer(records.skipped));
   json_object_set_new(json, "unsupportedEntries", json_integer(unsupportedEntries));
   json_object_set_new(json, "rules", json_integer(rules.total));
   json_object_set_new(json, "rulesSkipped", json_integer(rules.skipped));
   json_object_set_new(json, "rulesUnsupported", json_integer(unsupportedRules));
   json_object_set_new(json, "enrichment", json_integer(enrichment.total));
   json_object_set_new(json, "enrichmentSkipped", json_integer(enrichment.skipped));
   json_t *list = json_array();
   for(int i = 0; i < messages.size(); i++)
      json_array_append_new(list, json_string_w(messages.get(i)));
   json_object_set_new(json, "messages", list);
   json_object_set_new(json, "droppedMessages", json_integer(droppedMessages));
   return json;
}

/**
 * Process content of bundle member (JSON Lines: one JSON object per line). Handler adds the record to
 * the dataset; a record it does not accept is counted as skipped. Text set by the handler is added to
 * the report, also for a record it did accept.
 */
static void ProcessMember(const char *member, const ByteStream& content, ImportCounter *counter, AdvisoryImportReport *report,
      const std::function<bool (json_t*, StringBuffer*)>& handler)
{
   const char *text = reinterpret_cast<const char*>(content.buffer());
   size_t size = content.size();
   size_t start = 0;
   int line = 0;
   while(start < size)
   {
      const char *eol = static_cast<const char*>(memchr(text + start, '\n', size - start));
      size_t length = (eol != nullptr) ? static_cast<size_t>(eol - (text + start)) : size - start;
      line++;

      // Same definition of empty line as in CountBundleRecords()
      bool empty = true;
      for(size_t i = 0; (i < length) && empty; i++)
         empty = (text[start + i] == '\r') || (text[start + i] == ' ') || (text[start + i] == '\t');
      if (!empty)
      {
         counter->total++;
         json_error_t jsonError;
         json_t *json = json_loadb(text + start, length, JSON_REJECT_DUPLICATES, &jsonError);
         StringBuffer error;
         if (json == nullptr)
            error.append(L"not a valid JSON document");
         if ((json == nullptr) || !handler(json, &error))
            counter->skipped++;
         if (!error.isEmpty())
            report->addMessage(member, line, error);
         json_decref(json);
      }
      start += length + 1;
   }
}

/**
 * Build advisory dataset from content of members of full bundle. Records that are not valid are left out
 * and reported; it is up to the caller to decide if the dataset can be used when there are such records.
 */
AdvisoryDataset *BuildAdvisoryDataset(const ByteStream& vendors, const ByteStream& platforms, const ByteStream& records, AdvisoryImportReport *report)
{
   auto dataset = new AdvisoryDataset();
   ProcessMember("vendors.jsonl", vendors, &report->vendors, report, [dataset] (json_t *json, StringBuffer *error) { return dataset->addVendor(json, error); });
   ProcessMember("platforms.jsonl", platforms, &report->platforms, report, [dataset] (json_t *json, StringBuffer *error) { return dataset->addPlatform(json, error); });
   ProcessMember("vulns.jsonl", records, &report->records, report,
      [dataset] (json_t *json, StringBuffer *error)
      {
         StringBuffer reason;
         if (dataset->addRecord(json, &reason))
            return true;

         // Record ID is the first thing a reader of the report looks for
         const char *id = json_is_object(json) ? json_object_get_string_utf8(json, "id", nullptr) : nullptr;
         if ((id != nullptr) && IsValidVulnRecordId(id))
            error->appendFormattedString(L"record %hs: ", id);
         error->append(reason);
         return false;
      });

   dataset->getPlatforms().forEach(
      [report] (const wchar_t *id, const AdvisoryPlatform *platform)
      {
         if (!platform->enabled)
            report->disabledPlatforms++;
         return _CONTINUE;
      });
   dataset->getRecords().forEach(
      [report] (const wchar_t *id, const VulnRecord *record)
      {
         report->unsupportedEntries += record->getSkippedEntryCount();
         return _CONTINUE;
      });
   return dataset;
}

/**
 * Build list of advisory rules from member of full bundle. Rule is left out and reported if it is not valid,
 * if its ID does not start with name of the publisher, if another rule has the same ID, or if the affects
 * entry it targets does not exist in the dataset built from the same bundle. Rule with condition this server
 * cannot evaluate is kept and reported.
 */
void BuildAdvisoryRules(const ByteStream& content, const wchar_t *publisher, const AdvisoryDataset& dataset, AdvisoryImportReport *report, SharedObjectArray<AdvisoryRule> *rules)
{
   StringBuffer prefix(publisher);
   prefix.append(L':');
   StringSet ids;
   ProcessMember("rules.jsonl", content, &report->rules, report,
      [&prefix, &dataset, &ids, report, rules] (json_t *json, StringBuffer *error)
      {
         StringBuffer reason;
         AdvisoryRule *rule = AdvisoryRule::parse(json, AdvisoryRuleOrigin::BUNDLE, &reason);
         if (rule == nullptr)
         {
            const char *id = json_object_get_string_utf8(json, "rule_id", "");
            if (*id != 0)
               error->appendFormattedString(L"rule %hs: ", id);
            error->append(reason);
            return false;
         }

         StringBuffer key(rule->getId());   // Case is ignored for the same reason as in record IDs
         key.toUppercase();
         if (wcsncmp(rule->getId(), prefix, prefix.length()) != 0)
            error->appendFormattedString(L"rule %s: rule ID does not start with name of the publisher", rule->getId());
         else if (ids.contains(key))
            error->appendFormattedString(L"rule %s: duplicate rule ID", rule->getId());
         else if (dataset.findEntry(rule->getRecordId(), rule->getAid()) == nullptr)
            error->appendFormattedString(L"rule %s: affects entry %s of vulnerability record %s does not exist", rule->getId(), rule->getAid(), rule->getRecordId());
         if (!error->isEmpty())
         {
            delete rule;
            return false;
         }

         if (!rule->isSupported())
         {
            report->unsupportedRules++;
            error->appendFormattedString(L"rule %s: condition cannot be evaluated by this server and gives unknown result (%s)", rule->getId(), rule->getConditionError());
         }
         ids.add(key);
         rules->add(shared_ptr<AdvisoryRule>(rule));
         return true;
      });
}

/**
 * Build enrichment data from member of enrichment bundle or of full bundle. Records that are not valid are
 * left out and reported; it is up to the caller to decide if the data can be used when there are such records.
 */
EnrichmentData *BuildEnrichmentData(const ByteStream& content, AdvisoryImportReport *report)
{
   auto data = new EnrichmentData();
   StringSet ids;
   ProcessMember("enrichment.jsonl", content, &report->enrichment, report,
      [data, &ids] (json_t *json, StringBuffer *error)
      {
         String id = json_object_get_string(json, "id", L"");
         StringBuffer key(id);   // Case is ignored for the same reason as in record IDs
         key.toUppercase();
         if (ids.contains(key))
         {
            error->appendFormattedString(L"duplicate enrichment of vulnerability %s", id.cstr());
            return false;
         }
         if (!data->add(json, error))
            return false;
         ids.add(key);
         return true;
      });
   return data;
}
