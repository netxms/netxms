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
** File: advisory.h
**
**/

#ifndef _advisory_h_
#define _advisory_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <nxsnmp.h>
#include <nxcrypto.h>
#include "evaluator.h"

/**
 * This header, advisory.cpp, enrichment.cpp, matching.cpp and rules.cpp are shared by the module and by the unit test that does not link
 * server core, so they depend on libnetxms, libnxsnmp and libnxsrv only.
 */

/**
 * Maximum length of IDs of vendors and platforms, and of IDs of vulnerability records and their affects entries
 */
#define MAX_ADVISORY_ENTITY_ID_LENGTH  64
#define MAX_VULN_RECORD_ID_LENGTH      128

/**
 * Maximum length of advisory rule ID
 */
#define MAX_ADVISORY_RULE_ID_LENGTH    128

/**
 * Vendor of firmware platforms (used for display and reporting only)
 */
struct AdvisoryVendor
{
   MutableString id;
   MutableString name;
   json_t *json;

   AdvisoryVendor()
   {
      json = nullptr;
   }

   ~AdvisoryVendor()
   {
      json_decref(json);
   }
};

/**
 * Firmware platform as defined by advisory bundle. Platform with version scheme this server does not implement
 * is disabled: it is kept, but nothing is matched against it.
 */
struct AdvisoryPlatform
{
   MutableString id;
   MutableString vendor;
   MutableString name;
   MutableString schemeName;
   MutableString configDialectName;
   FirmwareVersionScheme scheme;
   ConfigDialect configDialect;   // NONE if dialect is not given or is not known to this server
   bool enabled;
   json_t *json;

   AdvisoryPlatform()
   {
      scheme = FirmwareVersionScheme::EXACT;
      configDialect = ConfigDialect::NONE;
      enabled = false;
      json = nullptr;
   }

   ~AdvisoryPlatform()
   {
      json_decref(json);
   }
};

/**
 * Data quality grade of affects entry. Values are stored in database (vuln_affects.quality),
 * so existing codes cannot be changed.
 */
enum class AdvisoryQuality
{
   CURATED = 0,
   VENDOR_CSAF = 1,
   VENDOR_CNA = 2,
   THIRD_PARTY_CNA = 3,
   NVD = 4
};

/**
 * Type of model matcher
 */
enum class ModelMatcherType
{
   SNMP_OID,
   PRODUCT_CODE,
   PRODUCT_NAME,
   CIP
};

/**
 * Model matcher: restricts affects entry to particular models of devices on the platform
 */
struct ModelMatcher
{
   ModelMatcherType type;
   SNMP_ObjectId oidPrefix;      // SNMP_OID
   MutableString pattern;        // PRODUCT_CODE and PRODUCT_NAME
   int32_t cipVendor;            // CIP
   int32_t cipDeviceType;        // CIP, -1 = any
   int32_t cipProductCode;       // CIP, -1 = any
};

/**
 * Version range of affects entry (empty string for bound that is not set)
 */
struct VersionRange
{
   MutableString introduced;
   MutableString fixed;
   MutableString lastAffected;
};

/**
 * Affects entry of vulnerability record: versions of one firmware platform the vulnerability does or does not apply to
 */
struct AffectsEntry
{
   MutableString aid;
   MutableString platform;
   bool notAffected;          // Explicit statement that listed versions are not affected
   AdvisoryQuality quality;
   bool conditional;          // Vulnerability applies only with particular feature or configuration
   StringList versions;
   ObjectArray<VersionRange> ranges;
   ObjectArray<ModelMatcher> models;
   StringList fixedIn;        // Fixed versions as given by the source (for display, not used for matching)

   AffectsEntry() : ranges(0, 4, Ownership::True), models(0, 4, Ownership::True)
   {
      notAffected = false;
      quality = AdvisoryQuality::NVD;
      conditional = false;
   }
};

/**
 * Vulnerability record
 */
class VulnRecord
{
private:
   MutableString m_id;
   int32_t m_revision;
   MutableString m_title;
   time_t m_published;
   time_t m_modified;
   int32_t m_cvssScore;         // Highest CVSS score multiplied by 10, -1 if record has no score
   MutableString m_cvssVector;
   bool m_withdrawn;
   ObjectArray<AffectsEntry> m_affects;
   int m_skippedEntries;        // Affects entries with target this server does not support
   json_t *m_json;

   VulnRecord();

   friend class AdvisoryDataset;

public:
   ~VulnRecord();

   const wchar_t *getId() const { return m_id; }
   int32_t getRevision() const { return m_revision; }
   const wchar_t *getTitle() const { return m_title; }
   const char *getDescription() const { return json_object_get_string_utf8(m_json, "description", ""); }   // UTF-8, kept only in definition
   time_t getPublicationTime() const { return m_published; }
   time_t getModificationTime() const { return m_modified; }
   int32_t getCvssScore() const { return m_cvssScore; }
   const wchar_t *getCvssVector() const { return m_cvssVector; }
   bool isWithdrawn() const { return m_withdrawn; }
   const ObjectArray<AffectsEntry>& getAffects() const { return m_affects; }
   int getSkippedEntryCount() const { return m_skippedEntries; }
   json_t *getJson() const { return m_json; }
};

/**
 * Affects entry together with the record it belongs to
 */
struct AffectsReference
{
   const VulnRecord *record;
   const AffectsEntry *entry;
};

/**
 * Affects entries on one platform, with digest of their content. Digest changes whenever an entry is added
 * to or removed from the platform, or any property of a record with an entry on the platform is changed.
 */
struct PlatformEntries
{
   StructArray<AffectsReference> entries;
   BYTE digest[SHA256_DIGEST_SIZE];

   PlatformEntries() : entries(0, 64)
   {
      memset(digest, 0, SHA256_DIGEST_SIZE);
   }
};

/**
 * Advisory dataset: vendors, firmware platforms and vulnerability records, with index of affects entries by
 * platform. Dataset is filled with addVendor(), addPlatform() and addRecord() in this order (platform refers to
 * vendor, record refers to platforms), and is not changed after it is put to use.
 */
class AdvisoryDataset
{
private:
   StringObjectMap<AdvisoryVendor> m_vendors;
   StringObjectMap<AdvisoryPlatform> m_platforms;
   StringObjectMap<VulnRecord> m_records;
   StringObjectMap<PlatformEntries> m_index;   // Entries on enabled platforms of records that are not withdrawn
   int m_entryCount;

   bool parseAffectsEntry(json_t *json, json_t *sources, AffectsEntry *entry, bool *unsupportedTarget, StringBuffer *error) const;

public:
   AdvisoryDataset();

   bool addVendor(json_t *json, StringBuffer *error);
   bool addPlatform(json_t *json, StringBuffer *error);
   bool addRecord(json_t *json, StringBuffer *error);

   bool resolvePlatform(const wchar_t *id, FirmwareVersionScheme *scheme, bool *enabled) const;

   const StringObjectMap<AdvisoryVendor>& getVendors() const { return m_vendors; }
   const StringObjectMap<AdvisoryPlatform>& getPlatforms() const { return m_platforms; }
   const StringObjectMap<VulnRecord>& getRecords() const { return m_records; }
   const VulnRecord *findRecord(const wchar_t *id) const
   {
      const VulnRecord *record = m_records.get(id);
      return ((record != nullptr) && !wcscmp(record->getId(), id)) ? record : nullptr;
   }
   const AffectsEntry *findEntry(const wchar_t *recordId, const wchar_t *aid) const;
   const StructArray<AffectsReference> *getEntriesForPlatform(const wchar_t *platform) const
   {
      const PlatformEntries *p = m_index.get(platform);
      return (p != nullptr) ? &p->entries : nullptr;
   }
   const BYTE *getPlatformDigest(const wchar_t *platform) const
   {
      const PlatformEntries *p = m_index.get(platform);
      return (p != nullptr) ? p->digest : nullptr;
   }
   void getChangedPlatforms(const AdvisoryDataset& other, StringSet *platforms) const;
   StringList getIndexedPlatforms() const { return m_index.keys(); }
   int getEntryCount() const { return m_entryCount; }   // Affects entries in all records
};

/**
 * Origin of advisory rule (stored in database as digit)
 */
enum class AdvisoryRuleOrigin
{
   BUNDLE = 0,       // Rule of advisory bundle
   LOCAL = 1,        // Rule defined on this server
   LOCAL_COPY = 2    // Copy of bundle rule made on this server to change its state
};

/**
 * Advisory rule: condition that tells if vulnerability applies to an object that runs affected firmware
 * (feature in use, configuration present). Rule targets one affects entry of a vulnerability record.
 * Rule objects are never changed after creation.
 */
class AdvisoryRule
{
private:
   MutableString m_id;
   int32_t m_revision;
   MutableString m_recordId;
   MutableString m_aid;
   bool m_enabled;
   AdvisoryRuleOrigin m_origin;
   AssessmentCondition *m_condition;   // nullptr if this server cannot evaluate the condition
   MutableString m_conditionError;     // Why the condition cannot be evaluated
   json_t *m_json;
   BYTE m_digest[SHA256_DIGEST_SIZE];

   AdvisoryRule();

public:
   ~AdvisoryRule();

   const wchar_t *getId() const { return m_id; }
   int32_t getRevision() const { return m_revision; }
   const wchar_t *getRecordId() const { return m_recordId; }
   const wchar_t *getAid() const { return m_aid; }
   bool isEnabled() const { return m_enabled; }
   AdvisoryRuleOrigin getOrigin() const { return m_origin; }
   bool isLocal() const { return m_origin != AdvisoryRuleOrigin::BUNDLE; }   // Stored on this server, used in place of bundle rule with the same ID
   bool isSupported() const { return m_condition != nullptr; }
   bool checkPlatforms(StringBuffer *error) const { return m_condition->checkPlatforms(error); }   // Only for supported rule
   const wchar_t *getConditionError() const { return m_conditionError; }
   json_t *getJson() const { return m_json; }
   const BYTE *getDigest() const { return m_digest; }

   ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const;

   static AdvisoryRule *parse(json_t *definition, AdvisoryRuleOrigin origin, StringBuffer *error);
};

/**
 * State of advisory rule within rule set. Values are sent to clients, so existing codes cannot be changed.
 */
enum class AdvisoryRuleState
{
   ACTIVE = 0,     // Rule is used for evaluation of its affects entry
   DISABLED = 1,
   REPLACED = 2,   // Rule of the bundle is replaced by local rule with the same ID
   NO_TARGET = 3   // Affects entry the rule targets does not exist in advisory dataset
};

/**
 * Member of advisory rule set
 */
struct AdvisoryRuleSetMember
{
   shared_ptr<AdvisoryRule> rule;
   AdvisoryRuleState state;

   AdvisoryRuleSetMember(const shared_ptr<AdvisoryRule>& _rule, AdvisoryRuleState _state) : rule(_rule)
   {
      state = _state;
   }
};

/**
 * Digest of active rules that target affects entries on one platform
 */
struct PlatformRulesDigest
{
   BYTE value[SHA256_DIGEST_SIZE];

   PlatformRulesDigest()
   {
      memset(value, 0, SHA256_DIGEST_SIZE);
   }
};

/**
 * Advisory rules in effect for an advisory dataset: rules of the bundle and local rules, where local rule
 * replaces rule of the bundle with the same ID. Rule set is built for one dataset and is not changed after
 * that: change of the dataset or of any rule means new rule set.
 */
class AdvisoryRuleSet
{
private:
   ObjectArray<AdvisoryRuleSetMember> m_members;         // All rules, ordered by ID (rule of the bundle before local one)
   StringObjectMap<ObjectArray<AdvisoryRule>> m_index;   // Active rules by affects entry
   StringObjectMap<PlatformRulesDigest> m_digests;       // Digests of active rules by platform
   int m_activeCount;

public:
   AdvisoryRuleSet();
   AdvisoryRuleSet(const AdvisoryDataset& dataset, const SharedObjectArray<AdvisoryRule>& bundleRules, const SharedObjectArray<AdvisoryRule>& localRules);

   const ObjectArray<AdvisoryRuleSetMember>& getMembers() const { return m_members; }
   int getActiveCount() const { return m_activeCount; }
   const ObjectArray<AdvisoryRule> *getRules(const wchar_t *recordId, const wchar_t *aid) const;
   const BYTE *getPlatformDigest(const wchar_t *platform) const
   {
      const PlatformRulesDigest *d = m_digests.get(platform);
      return (d != nullptr) ? d->value : nullptr;
   }
   void getChangedPlatforms(const AdvisoryRuleSet& other, StringSet *platforms) const;
};

/**
 * Enrichment of a vulnerability: listing in catalog of known exploited vulnerabilities (KEV) and exploit
 * prediction score (EPSS). Dates are start of the day in UTC, 0 if not set.
 */
struct VulnEnrichment
{
   bool kev;                 // Vulnerability is listed as known exploited
   bool kevRansomware;       // Known to be used in ransomware campaigns
   time_t kevAdded;
   time_t kevDue;
   int32_t epssScore;        // Probability of exploitation multiplied by 100000, -1 if there is no score
   int32_t epssPercentile;   // Multiplied by 100000, -1 if not set
   time_t epssDate;
};

/**
 * Scale of EPSS score and percentile kept as integers
 */
#define EPSS_SCALE   100000

/**
 * Get what enrichment adds to priority of an exposure: 300 if vulnerability is listed as known exploited,
 * plus EPSS score (probability of exploitation) on the scale from 0 to 200. Enrichment is nullptr if there
 * is none for the vulnerability.
 */
static inline int32_t GetEnrichmentPriority(const VulnEnrichment *enrichment)
{
   if (enrichment == nullptr)
      return 0;
   int32_t priority = enrichment->kev ? 300 : 0;
   if (enrichment->epssScore > 0)
      priority += static_cast<int32_t>(static_cast<int64_t>(std::min(enrichment->epssScore, EPSS_SCALE)) * 200 / EPSS_SCALE);
   return priority;
}

/**
 * Enrichment data: enrichment of vulnerabilities by ID of vulnerability record. Data is not changed after
 * it is put to use: import builds new data.
 */
class EnrichmentData
{
private:
   StringObjectMap<VulnEnrichment> m_entries;
   int m_kevCount;

public:
   EnrichmentData();

   bool add(json_t *json, StringBuffer *error);
   void add(const wchar_t *id, const VulnEnrichment& enrichment);

   const VulnEnrichment *find(const wchar_t *id) const { return m_entries.get(id); }
   const StringObjectMap<VulnEnrichment>& getEntries() const { return m_entries; }
   int size() const { return m_entries.size(); }
   int getKevCount() const { return m_kevCount; }
};

/**
 * Number of records of one kind processed by import
 */
struct ImportCounter
{
   int32_t total;
   int32_t skipped;

   ImportCounter()
   {
      total = 0;
      skipped = 0;
   }
};

/**
 * Report on building of advisory dataset from content of bundle members
 */
struct AdvisoryImportReport
{
   ImportCounter vendors;
   ImportCounter platforms;
   ImportCounter records;
   int32_t disabledPlatforms;    // Platforms with version scheme not known to this server
   int32_t unsupportedEntries;   // Affects entries with target this server does not support
   ImportCounter rules;
   int32_t unsupportedRules;     // Rules with condition this server cannot evaluate (kept, give unknown result)
   ImportCounter enrichment;
   StringList messages;          // Why records were skipped; only first messages are kept
   int32_t droppedMessages;

   AdvisoryImportReport()
   {
      disabledPlatforms = 0;
      unsupportedEntries = 0;
      unsupportedRules = 0;
      droppedMessages = 0;
   }

   void addMessage(const char *member, int line, const wchar_t *text);
   json_t *toJson() const;
};

/**
 * How well model matchers of an affects entry matched the object
 */
enum class ModelMatchStrength
{
   UNCONSTRAINED = 0,   // Entry has no model matchers: it applies to every model on the platform
   STRONG = 1,          // Matched by SNMP object ID, product code or EtherNet/IP identity
   WEAK = 2             // Matched by product name only
};

/**
 * Affects entry that applies to an object
 */
struct AdvisoryMatch
{
   const VulnRecord *record;
   const AffectsEntry *entry;
   ModelMatchStrength modelMatch;
   wchar_t version[64];   // Version of the firmware that matched
};

/**
 * Confidence that a vulnerability applies to an object. Values are stored in database
 * (assess_findings.confidence), so existing codes cannot be changed.
 */
enum class AdvisoryConfidence
{
   EXACT = 0,
   PROBABLE = 1,
   POSSIBLE = 2
};

const wchar_t *AdvisoryQualityName(AdvisoryQuality quality);
bool IsValidVulnRecordId(const char *id);
const char *AdvisoryConfidenceName(AdvisoryConfidence confidence);
const wchar_t *AdvisoryRuleStateName(AdvisoryRuleState state);
AdvisoryConfidence GetMatchConfidence(const AdvisoryMatch& match);

/**
 * Value of severity threshold for exposure events that leaves only known exploited vulnerabilities reported
 */
#define EXPOSURE_THRESHOLD_KNOWN_EXPLOITED   5

/**
 * Check if exposure to a vulnerability qualifies for being reported by individual events: confidence is probable
 * or better, and vulnerability either is listed as known exploited or has severity at or above the threshold.
 * Enrichment is nullptr if there is none for the vulnerability.
 */
static inline bool IsReportableExposure(int32_t severity, AdvisoryConfidence confidence, const VulnEnrichment *enrichment, int32_t severityThreshold)
{
   return (confidence != AdvisoryConfidence::POSSIBLE) && ((severity >= severityThreshold) || ((enrichment != nullptr) && enrichment->kev));
}

ConditionOutcome EvaluateExposure(const AdvisoryMatch& match, const AdvisoryRuleSet& rules, const AssessmentSubject& subject, json_t *evidence, AdvisoryConfidence *confidence);
int GetAdvisorySeverity(int32_t cvssScore);
int32_t GetAdvisoryPriority(int32_t cvssScore, AdvisoryConfidence confidence, const VulnEnrichment *enrichment);
String FormatAdvisoryDate(time_t date);
void MatchAdvisories(const AdvisoryDataset& dataset, const AssessmentSubject& subject, StructArray<AdvisoryMatch> *matches);
AdvisoryDataset *BuildAdvisoryDataset(const ByteStream& vendors, const ByteStream& platforms, const ByteStream& records, AdvisoryImportReport *report);
EnrichmentData *BuildEnrichmentData(const ByteStream& content, AdvisoryImportReport *report);
void BuildAdvisoryRules(const ByteStream& content, const wchar_t *publisher, const AdvisoryDataset& dataset, AdvisoryImportReport *report, SharedObjectArray<AdvisoryRule> *rules);

#endif
