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
** File: ingest.h
**
**/

#ifndef _ingest_h_
#define _ingest_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <nxbundle.h>
#include <map>
#include <set>
#include <string>
#include <vector>

/**
 * Conversion of vulnerability data published by vendors and public databases (CVE records, CSAF documents,
 * NVD records, catalog of known exploited vulnerabilities, exploit prediction scores) into members of
 * assessment bundle. Sources are read from files; the tool does not fetch anything.
 */

/**
 * Version range of affects entry (bounds are in canonical form of version scheme, empty if not set)
 */
struct IngestRange
{
   std::string introduced;
   std::string fixed;
   std::string lastAffected;

   bool operator==(const IngestRange& other) const
   {
      return (introduced == other.introduced) && (fixed == other.fixed) && (lastAffected == other.lastAffected);
   }
};

/**
 * Versions and version ranges
 */
struct IngestVersionSet
{
   std::vector<std::string> versions;
   std::vector<IngestRange> ranges;

   bool isEmpty() const { return versions.empty() && ranges.empty(); }
   void addVersion(const std::string& version);
   void addRange(const std::string& introduced, const std::string& fixed, const std::string& lastAffected);
};

/**
 * Mapping of a product as named by sources to firmware platform
 */
struct ProductMapping
{
   std::string platform;
   std::string vendor;              // Vendor ID
   FirmwareVersionScheme scheme;
   std::vector<std::string> names;  // Product names (patterns with * and ?, case insensitive)
   std::vector<std::string> cpe;    // Vendor and product components of CPE names ("vendor:product", lowercase)
   json_t *hardware;                // Hardware names used by sources (lowercase) -> array of model matchers, or nullptr
};

/**
 * Vendor known to product map
 */
struct MappedVendor
{
   std::string name;
   std::vector<std::string> names;   // Name and aliases, lowercase
   std::vector<std::string> cna;     // Short names of vendor as CVE numbering authority, lowercase
   json_t *json;                     // Vendor record for the bundle
};

/**
 * Platform known to product map
 */
struct MappedPlatform
{
   std::string vendor;
   FirmwareVersionScheme scheme;
   json_t *json;                     // Platform record for the bundle
};

/**
 * Product map: vendors, platforms, and names products of each platform have in the sources
 */
class ProductMap
{
private:
   std::map<std::string, MappedVendor> m_vendors;
   std::map<std::string, MappedPlatform> m_platforms;
   std::vector<ProductMapping> m_products;

   void clearProducts(const std::string& platform);

public:
   ProductMap();
   ProductMap(const ProductMap& src) = delete;
   ~ProductMap();

   bool load(json_t *map, std::string *error);
   bool loadBuiltIn(std::string *error);

   const ProductMapping *findByName(const char *vendor, const char *product, bool *ambiguous) const;
   const ProductMapping *findByCpe(const char *cpe) const;
   bool isVendorName(const std::string& vendorId, const char *name) const;
   bool isVendorCna(const std::string& vendorId, const char *shortName) const;
   const char *findVendorByCna(const char *shortName) const;

   std::string getVendorRecords() const;
   std::string getPlatformRecords() const;
   size_t getProductCount() const { return m_products.size(); }
};

const char *GetBuiltInProductMap();

/**
 * Data quality grade of affects entry, in order of preference
 */
enum class IngestQuality
{
   VENDOR_CSAF = 0,
   VENDOR_CNA = 1,
   THIRD_PARTY_CNA = 2,
   NVD = 3
};

/**
 * What one source says about one platform (and optionally about particular hardware it runs on)
 */
struct IngestEntry
{
   std::string platform;
   std::string hardwareKey;      // Part of entry ID that identifies hardware, empty if entry is for any hardware
   std::string models;           // Model matchers (JSON array as text), empty if entry is not limited to particular models
   IngestQuality quality;
   bool conditional;
   IngestVersionSet affected;
   IngestVersionSet notAffected;
   std::vector<std::string> fixedIn;

   IngestEntry()
   {
      quality = IngestQuality::NVD;
      conditional = false;
   }
};

/**
 * Reference to a document
 */
struct IngestReference
{
   std::string url;
   const char *type;
};

/**
 * CVSS score
 */
struct IngestScore
{
   std::string version;
   std::string vector;
   double score;
   const char *source;
};

/**
 * What one source (CVE record, CSAF document, NVD record) says about one vulnerability
 */
struct IngestContribution
{
   const char *type;          // Source type: "csaf", "cve5" or "nvd"
   std::string ref;           // ID of the source document
   std::string assigner;
   std::string url;
   std::string title;
   std::string description;
   time_t published;
   time_t modified;
   std::vector<std::string> aliases;
   std::vector<std::string> cwe;
   std::vector<IngestReference> references;
   std::vector<IngestScore> scores;
   std::string remediation;
   bool hasWorkaround;
   std::vector<std::string> remediationLinks;
   std::vector<IngestEntry> entries;

   IngestContribution()
   {
      type = "";
      published = 0;
      modified = 0;
      hasWorkaround = false;
   }

   IngestEntry *getEntry(const ProductMapping *product, const std::string& hardwareKey, const std::string& models, bool conditional, IngestQuality quality);
};

/**
 * Counters of one kind of source
 */
struct IngestCounters
{
   int documents;       // Documents read
   int invalid;         // Documents that could not be read or are not of expected format
   int mapped;          // Documents with at least one product of known platform
   int problems;        // Statements on versions of known platforms that could not be converted

   IngestCounters()
   {
      documents = 0;
      invalid = 0;
      mapped = 0;
      problems = 0;
   }
};

/**
 * Collector of what sources say about vulnerabilities; builds vulnerability records out of it
 */
class IngestCollector
{
private:
   std::map<std::string, std::vector<IngestContribution>> m_records;
   std::vector<std::string> m_messages;
   int m_droppedMessages;

public:
   IngestCounters cve;
   IngestCounters csaf;
   IngestCounters nvd;

   IngestCollector();

   void add(const std::string& id, IngestContribution&& contribution);
   void addMessage(const std::string& text);

   const std::vector<std::string>& getMessages() const { return m_messages; }
   int getDroppedMessageCount() const { return m_droppedMessages; }
   bool hasRecord(const std::string& id) const { return m_records.find(id) != m_records.end(); }
   size_t getRecordCount() const { return m_records.size(); }

   std::string getRecords() const;
};

/**
 * Enrichment of one vulnerability. Numbers are kept as written in the source, so that output does not depend
 * on conversion to floating point number and back.
 */
struct IngestEnrichment
{
   bool kev;
   bool kevRansomware;
   std::string kevAdded;
   std::string kevDue;
   std::string epssScore;        // Empty if there is no score
   std::string epssPercentile;

   IngestEnrichment()
   {
      kev = false;
      kevRansomware = false;
   }
};

/**
 * Collector of enrichment data. With a filter, only vulnerabilities the filter has records for are kept.
 */
class EnrichmentCollector
{
private:
   std::map<std::string, IngestEnrichment> m_entries;
   std::string m_kevVersion;
   std::string m_epssDate;

public:
   bool addKevCatalog(json_t *catalog, const IngestCollector *filter, int *count, std::string *error);
   bool addEpssScores(const char *text, size_t size, const IngestCollector *filter, int *count, std::string *error);

   size_t size() const { return m_entries.size(); }
   const std::string& getKevVersion() const { return m_kevVersion; }
   const std::string& getEpssDate() const { return m_epssDate; }
   std::string getRecords() const;
};

/**
 * Tolerant reading of what sources write as versions
 */
bool IsVersionPlaceholder(const std::string& text);
bool NormalizeSourceVersion(FirmwareVersionScheme scheme, const std::string& text, std::string *version);
bool AddVersionExpression(FirmwareVersionScheme scheme, const std::string& text, IngestVersionSet *set, std::string *problem);
bool RemoveProductName(FirmwareVersionScheme scheme, const std::string& text, std::string *expression);
bool AddVersionRange(FirmwareVersionScheme scheme, const std::string& lower, const std::string& upper, bool upperInclusive,
      IngestVersionSet *set, std::vector<std::string> *fixedIn, std::string *problem);
bool AddVersConstraints(FirmwareVersionScheme scheme, const std::string& text, IngestVersionSet *set, std::vector<std::string> *fixedIn, std::string *problem);

/**
 * Helpers
 */
std::string ToLowerCase(const std::string& text);
std::string Trim(const std::string& text);
std::string CollapseWhitespace(const char *text);
std::string NormalizeText(const char *text);
bool ParseSourceTimestamp(const char *text, time_t *timestamp);
std::string GetHardwareKey(const std::vector<std::string>& names);
void ResolveHardware(const ProductMapping *product, const std::vector<std::string>& names, std::string *hardwareKey, std::string *models, bool *unknown);
void AddUnique(std::vector<std::string> *list, const std::string& value);

/**
 * Importers
 */
void ImportCveRecord(json_t *document, const ProductMap& map, IngestCollector *collector);
void ImportCsafDocument(json_t *document, const ProductMap& map, IngestCollector *collector);
void ImportNvdRecords(json_t *document, const ProductMap& map, IngestCollector *collector);

/**
 * Commands
 */
bool LoadSigningKey(const wchar_t *fileName, BYTE *privateKey, BYTE *publicKey);
void PrintPublicKey(const BYTE *publicKey);
bool WriteBundle(const wchar_t *bundleFile, json_t *manifest, const BundleMemberContent *members, size_t memberCount,
      const BYTE *privateKey, const BYTE *publicKey, const wchar_t *publisher);
int BuildBundle(int argc, char *argv[]);

#endif
