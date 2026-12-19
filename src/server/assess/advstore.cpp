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
** File: advstore.cpp
**
**/

#include "assess.h"

/**
 * Advisory dataset, rule set and enrichment data in use. None of them is ever changed: import builds a new
 * dataset or new enrichment data, import and change of a local rule build a new rule set, and pointers are
 * replaced. What is obtained from here can be used without locking for as long as the pointer is held.
 * Rule set is always the one built for the dataset.
 */
static shared_ptr<AdvisoryDataset> s_dataset = make_shared<AdvisoryDataset>();
static shared_ptr<AdvisoryRuleSet> s_rules = make_shared<AdvisoryRuleSet>();
static shared_ptr<EnrichmentData> s_enrichment = make_shared<EnrichmentData>();
static Mutex s_datasetLock(MutexType::FAST);

/**
 * Lock that makes imports and changes of local rules run one at a time. Lists of stored rules are
 * protected by it.
 */
static Mutex s_updateLock;
static SharedObjectArray<AdvisoryRule> s_bundleRules(0, 64);
static SharedObjectArray<AdvisoryRule> s_localRules(0, 16);

/**
 * Get advisory dataset in use
 */
shared_ptr<AdvisoryDataset> GetAdvisoryDataset()
{
   LockGuard lockGuard(s_datasetLock);
   return s_dataset;
}

/**
 * Get advisory data in use: dataset, rule set built for it, and enrichment data
 */
AdvisoryData GetAdvisoryData()
{
   AdvisoryData data;
   LockGuard lockGuard(s_datasetLock);
   data.dataset = s_dataset;
   data.rules = s_rules;
   data.enrichment = s_enrichment;
   return data;
}

/**
 * Make enabled platforms defined by advisory dataset known to the server, in place of built-in platforms with the
 * same IDs, so that policies, device drivers and clients see them. Platforms with version scheme not known to this
 * server are left out. IDs of platforms whose definition in use has changed are added to given set if it is not null.
 */
static void PublishPlatforms(const AdvisoryDataset& dataset, StringSet *changed)
{
   StructArray<FirmwarePlatform> platforms(0, 64);
   dataset.getPlatforms().forEach(
      [&platforms] (const wchar_t *id, const AdvisoryPlatform *p) -> EnumerationCallbackResult
      {
         if (p->enabled)
         {
            FirmwarePlatform platform;
            platform.id = p->id;
            platform.vendor = p->vendor;
            platform.name = p->name;
            platform.scheme = p->scheme;
            platform.configDialect = p->configDialect;
            platforms.add(platform);
         }
         return _CONTINUE;
      });
   SetImportedFirmwarePlatforms(platforms, changed);
}

/**
 * Put advisory dataset and enrichment data to use (either can be the one already in use), together with
 * rule set built for the dataset from stored rules. Nodes with firmware on platforms whose affects entries
 * or rules did change are evaluated; change of enrichment data evaluates nothing, priority of existing
 * findings is updated instead. Update lock must be held.
 */
static void ActivateAdvisoryData(const shared_ptr<AdvisoryDataset>& dataset, const shared_ptr<EnrichmentData>& enrichment)
{
   auto rules = make_shared<AdvisoryRuleSet>(*dataset, s_bundleRules, s_localRules);

   s_datasetLock.lock();
   shared_ptr<AdvisoryDataset> previousDataset = s_dataset;
   shared_ptr<AdvisoryRuleSet> previousRules = s_rules;
   shared_ptr<EnrichmentData> previousEnrichment = s_enrichment;
   s_dataset = dataset;
   s_rules = rules;
   s_enrichment = enrichment;
   s_datasetLock.unlock();

   StringSet changedPlatforms;
   if (dataset != previousDataset)
   {
      dataset->getChangedPlatforms(*previousDataset, &changedPlatforms);
      PublishPlatforms(*dataset, &changedPlatforms);
   }
   rules->getChangedPlatforms(*previousRules, &changedPlatforms);
   if (changedPlatforms.size() > 0)
      RequestEvaluationForPlatforms(changedPlatforms);

   if (enrichment != previousEnrichment)
      UpdateAdvisoryPriorities(*dataset, *previousEnrichment, *enrichment);

   NotifyClientSessions(NX_NOTIFY_ADVISORY_DATA_CHANGED, 0);
}

/**
 * Load definitions selected by given query (single column with JSON document) into dataset. Returns
 * number of definitions that were not accepted.
 */
static int LoadDefinitions(DB_HANDLE hdb, const wchar_t *query, const wchar_t *description, const std::function<bool (json_t*, StringBuffer*)>& handler)
{
   int rejected = 0;
   DB_UNBUFFERED_RESULT hResult = DBSelectUnbuffered(hdb, query);
   if (hResult == nullptr)
      return 0;

   while(DBFetch(hResult))
   {
      char *text = DBGetFieldUTF8(hResult, 0, nullptr, 0);
      json_error_t jsonError;
      json_t *json = (text != nullptr) ? json_loads(text, 0, &jsonError) : nullptr;
      MemFree(text);

      StringBuffer error;
      if ((json == nullptr) || !handler(json, &error))
      {
         // Stored data was valid when it was imported; this can happen only after change of server version
         if (rejected++ < 10)
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Stored %s cannot be loaded (%s)", description, (json != nullptr) ? error.cstr() : L"not a valid JSON document");
      }
      json_decref(json);
   }
   DBFreeResult(hResult);
   return rejected;
}

/**
 * Add rule to the list of stored rules it belongs to
 */
static bool AddStoredRule(json_t *json, AdvisoryRuleOrigin origin, StringBuffer *error)
{
   AdvisoryRule *rule = AdvisoryRule::parse(json, origin, error);
   if (rule == nullptr)
      return false;
   (rule->isLocal() ? s_localRules : s_bundleRules).add(shared_ptr<AdvisoryRule>(rule));
   return true;
}

/**
 * Load advisory dataset and advisory rules from database. Nothing is evaluated because of that: nodes are
 * evaluated when their state is found to differ from the stored one.
 */
void LoadAdvisoryData()
{
   auto dataset = make_shared<AdvisoryDataset>();
   AdvisoryDataset *d = dataset.get();

   LockGuard updateLockGuard(s_updateLock);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   int rejected = LoadDefinitions(hdb, L"SELECT definition FROM vuln_vendors", L"vendor", [d] (json_t *json, StringBuffer *error) { return d->addVendor(json, error); });
   rejected += LoadDefinitions(hdb, L"SELECT definition FROM vuln_platforms", L"firmware platform", [d] (json_t *json, StringBuffer *error) { return d->addPlatform(json, error); });
   rejected += LoadDefinitions(hdb, L"SELECT definition FROM vuln_records", L"vulnerability record", [d] (json_t *json, StringBuffer *error) { return d->addRecord(json, error); });
   rejected += LoadDefinitions(hdb, L"SELECT definition FROM vuln_rules WHERE origin='0'", L"advisory rule", [] (json_t *json, StringBuffer *error) { return AddStoredRule(json, AdvisoryRuleOrigin::BUNDLE, error); });
   rejected += LoadDefinitions(hdb, L"SELECT definition FROM vuln_rules WHERE origin='1'", L"local advisory rule", [] (json_t *json, StringBuffer *error) { return AddStoredRule(json, AdvisoryRuleOrigin::LOCAL, error); });
   rejected += LoadDefinitions(hdb, L"SELECT definition FROM vuln_rules WHERE origin='2'", L"local copy of advisory rule", [] (json_t *json, StringBuffer *error) { return AddStoredRule(json, AdvisoryRuleOrigin::LOCAL_COPY, error); });

   auto enrichment = make_shared<EnrichmentData>();
   DB_UNBUFFERED_RESULT hResult = DBSelectUnbuffered(hdb, L"SELECT id,kev,kev_added,kev_due,kev_ransomware,epss_score,epss_percentile,epss_date FROM vuln_enrichment");
   if (hResult != nullptr)
   {
      while(DBFetch(hResult))
      {
         wchar_t id[MAX_VULN_RECORD_ID_LENGTH];
         DBGetField(hResult, 0, id, MAX_VULN_RECORD_ID_LENGTH);
         VulnEnrichment e;
         e.kev = (DBGetFieldInt32(hResult, 1) != 0);
         e.kevAdded = static_cast<time_t>(DBGetFieldUInt32(hResult, 2));
         e.kevDue = static_cast<time_t>(DBGetFieldUInt32(hResult, 3));
         e.kevRansomware = (DBGetFieldInt32(hResult, 4) != 0);
         e.epssScore = DBGetFieldInt32(hResult, 5);
         e.epssPercentile = DBGetFieldInt32(hResult, 6);
         e.epssDate = static_cast<time_t>(DBGetFieldUInt32(hResult, 7));
         enrichment->add(id, e);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);

   auto rules = make_shared<AdvisoryRuleSet>(*dataset, s_bundleRules, s_localRules);
   if (rejected > 0)
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"%d stored vendors, firmware platforms, vulnerability records and advisory rules were not loaded", rejected);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 2, L"Advisory data loaded (%d vulnerability records with %d affects entries, %d firmware platforms, %d advisory rules with %d active, enrichment of %d vulnerabilities)",
      dataset->getRecords().size(), dataset->getEntryCount(), dataset->getPlatforms().size(), rules->getMembers().size(), rules->getActiveCount(), enrichment->size());

   PublishPlatforms(*dataset, nullptr);

   LockGuard lockGuard(s_datasetLock);
   s_dataset = dataset;
   s_rules = rules;
   s_enrichment = enrichment;
}

/**
 * Bind JSON document as text; statement owns the text
 */
static inline void BindDefinition(DB_STATEMENT hStmt, int pos, json_t *json)
{
   DBBind(hStmt, pos, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, json_dumps(json, JSON_COMPACT), DB_BIND_DYNAMIC);
}

/**
 * Replace stored advisory dataset with given one (within transaction started by caller)
 */
static bool SaveAdvisoryDataset(DB_HANDLE hdb, const AdvisoryDataset& dataset)
{
   if (!DBQuery(hdb, L"DELETE FROM vuln_affects") || !DBQuery(hdb, L"DELETE FROM vuln_records") ||
       !DBQuery(hdb, L"DELETE FROM vuln_platforms") || !DBQuery(hdb, L"DELETE FROM vuln_vendors"))
      return false;

   bool success = true;

   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO vuln_vendors (id,name,definition) VALUES (?,?,?)", true);
   if (hStmt == nullptr)
      return false;
   dataset.getVendors().forEach(
      [hStmt, &success] (const wchar_t *id, const AdvisoryVendor *vendor)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, vendor->id, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, vendor->name, DB_BIND_STATIC, 255);
         BindDefinition(hStmt, 3, vendor->json);
         success = DBExecute(hStmt);
         return success ? _CONTINUE : _STOP;
      });
   DBFreeStatement(hStmt);
   if (!success)
      return false;

   hStmt = DBPrepare(hdb, L"INSERT INTO vuln_platforms (id,vendor,name,version_scheme,config_dialect,definition) VALUES (?,?,?,?,?,?)", true);
   if (hStmt == nullptr)
      return false;
   dataset.getPlatforms().forEach(
      [hStmt, &success] (const wchar_t *id, const AdvisoryPlatform *platform)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, platform->id, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, platform->vendor, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, platform->name, DB_BIND_STATIC, 127);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, platform->schemeName, DB_BIND_STATIC, 31);
         DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, platform->configDialectName, DB_BIND_STATIC, 31);
         BindDefinition(hStmt, 6, platform->json);
         success = DBExecute(hStmt);
         return success ? _CONTINUE : _STOP;
      });
   DBFreeStatement(hStmt);
   if (!success)
      return false;

   hStmt = DBPrepare(hdb, L"INSERT INTO vuln_records (id,rev,title,published,modified,cvss_score,cvss_vector,withdrawn,definition) VALUES (?,?,?,?,?,?,?,?,?)", true);
   if (hStmt == nullptr)
      return false;
   DB_STATEMENT hStmtAffects = DBPrepare(hdb, L"INSERT INTO vuln_affects (record_id,aid,platform,status,quality,conditional) VALUES (?,?,?,?,?,?)", true);
   if (hStmtAffects == nullptr)
   {
      DBFreeStatement(hStmt);
      return false;
   }
   dataset.getRecords().forEach(
      [hStmt, hStmtAffects, &success] (const wchar_t *id, const VulnRecord *record)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, record->getId(), DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, record->getRevision());
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, record->getTitle(), DB_BIND_STATIC, 255);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(record->getPublicationTime()));
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(record->getModificationTime()));
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, record->getCvssScore());
         DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, record->getCvssVector(), DB_BIND_STATIC, 127);
         DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, record->isWithdrawn() ? L"1" : L"0", DB_BIND_STATIC);
         BindDefinition(hStmt, 9, record->getJson());
         success = DBExecute(hStmt);
         for(int i = 0; success && (i < record->getAffects().size()); i++)
         {
            const AffectsEntry *entry = record->getAffects().get(i);
            wchar_t quality[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(entry->quality)), 0 };
            DBBind(hStmtAffects, 1, DB_SQLTYPE_VARCHAR, record->getId(), DB_BIND_STATIC);
            DBBind(hStmtAffects, 2, DB_SQLTYPE_VARCHAR, entry->aid, DB_BIND_STATIC);
            DBBind(hStmtAffects, 3, DB_SQLTYPE_VARCHAR, entry->platform, DB_BIND_STATIC);
            DBBind(hStmtAffects, 4, DB_SQLTYPE_VARCHAR, entry->notAffected ? L"1" : L"0", DB_BIND_STATIC);
            DBBind(hStmtAffects, 5, DB_SQLTYPE_VARCHAR, quality, DB_BIND_TRANSIENT);
            DBBind(hStmtAffects, 6, DB_SQLTYPE_VARCHAR, entry->conditional ? L"1" : L"0", DB_BIND_STATIC);
            success = DBExecute(hStmtAffects);
         }
         return success ? _CONTINUE : _STOP;
      });
   DBFreeStatement(hStmt);
   DBFreeStatement(hStmtAffects);
   return success;
}

/**
 * Bind properties of a rule to statement with parameters rev, record_id, aid, enabled, definition, rule_id
 */
static void BindRule(DB_STATEMENT hStmt, const AdvisoryRule& rule)
{
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, rule.getRevision());
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, rule.getRecordId(), DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, rule.getAid(), DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, rule.isEnabled() ? L"1" : L"0", DB_BIND_STATIC);
   BindDefinition(hStmt, 5, rule.getJson());
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, rule.getId(), DB_BIND_STATIC);
}

/**
 * Replace stored rules of the bundle with given ones (within transaction started by caller). Local rules
 * are not touched.
 */
static bool SaveBundleRules(DB_HANDLE hdb, const SharedObjectArray<AdvisoryRule>& rules)
{
   if (!DBQuery(hdb, L"DELETE FROM vuln_rules WHERE origin='0'"))
      return false;
   if (rules.isEmpty())
      return true;

   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO vuln_rules (rev,record_id,aid,enabled,definition,rule_id,origin) VALUES (?,?,?,?,?,?,'0')", true);
   if (hStmt == nullptr)
      return false;
   bool success = true;
   for(int i = 0; success && (i < rules.size()); i++)
   {
      BindRule(hStmt, *rules.get(i));
      success = DBExecute(hStmt);
   }
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Replace stored enrichment data with given one (within transaction started by caller)
 */
static bool SaveEnrichmentData(DB_HANDLE hdb, const EnrichmentData& data)
{
   if (!DBQuery(hdb, L"DELETE FROM vuln_enrichment"))
      return false;
   if (data.size() == 0)
      return true;

   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO vuln_enrichment (id,kev,kev_added,kev_due,kev_ransomware,epss_score,epss_percentile,epss_date) VALUES (?,?,?,?,?,?,?,?)", true);
   if (hStmt == nullptr)
      return false;
   bool success = true;
   data.getEntries().forEach(
      [hStmt, &success] (const wchar_t *id, const VulnEnrichment *e)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, id, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, e->kev ? L"1" : L"0", DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(e->kevAdded));
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(e->kevDue));
         DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, e->kevRansomware ? L"1" : L"0", DB_BIND_STATIC);
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, e->epssScore);
         DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, e->epssPercentile);
         DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(e->epssDate));
         success = DBExecute(hStmt);
         return success ? _CONTINUE : _STOP;
      });
   DBFreeStatement(hStmt);
   return success;
}

#define HISTORY_COLUMNS L"id,bundle_type,publisher,pack_id,bundle_sequence,key_id,creation_time,import_time,user_id,forced,result,record_count,skipped_count,enrichment"

/**
 * Read record of import history from query result
 */
static void ReadHistoryRecord(DB_RESULT hResult, int row, BundleImportRecord *record)
{
   record->id = DBGetFieldUInt32(hResult, row, 0);
   record->type = static_cast<BundleType>(DBGetFieldInt32(hResult, row, 1));
   DBGetField(hResult, row, 2, record->publisher, MAX_BUNDLE_PUBLISHER_LENGTH);
   DBGetField(hResult, row, 3, record->packId, MAX_BUNDLE_PACK_ID_LENGTH);
   record->sequence = DBGetFieldInt64(hResult, row, 4);
   DBGetField(hResult, row, 5, record->keyId, BUNDLE_KEY_ID_LENGTH + 1);
   record->creationTime = static_cast<time_t>(DBGetFieldUInt32(hResult, row, 6));
   record->importTime = static_cast<time_t>(DBGetFieldUInt32(hResult, row, 7));
   record->userId = DBGetFieldUInt32(hResult, row, 8);
   record->forced = (DBGetFieldInt32(hResult, row, 9) != 0);
   record->imported = (DBGetFieldInt32(hResult, row, 10) == 0);
   record->recordCount = DBGetFieldInt32(hResult, row, 11);
   record->skippedCount = DBGetFieldInt32(hResult, row, 12);
   record->enrichment = static_cast<BundleEnrichmentState>(DBGetFieldInt32(hResult, row, 13));
}

/**
 * Get history of bundle import, latest first
 */
bool GetBundleImportHistory(StructArray<BundleImportRecord> *history)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT " HISTORY_COLUMNS L" FROM assess_bundles ORDER BY id DESC");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         BundleImportRecord record;
         ReadHistoryRecord(hResult, i, &record);
         history->add(record);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return hResult != nullptr;
}

/**
 * Get the bundle of given type (and given pack for policy packs) that was imported last, among bundles of
 * given publisher or among bundles of all publishers if publisher is not given. Returns false on database
 * failure; ID in the record is 0 if there is no such bundle.
 */
static bool FindLastImportedBundle(BundleType type, const wchar_t *packId, const wchar_t *publisher, BundleImportRecord *record)
{
   memset(record, 0, sizeof(BundleImportRecord));

   StringBuffer query(L"SELECT " HISTORY_COLUMNS L" FROM assess_bundles WHERE bundle_type=? AND result='0'");
   if (type == BundleType::POLICY_PACK)
      query.append(L" AND pack_id=?");
   if (publisher != nullptr)
      query.append(L" AND publisher=?");
   query.append(L" ORDER BY id DESC");

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt != nullptr)
   {
      wchar_t typeText[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(type)), 0 };
      int pos = 1;
      DBBind(hStmt, pos++, DB_SQLTYPE_VARCHAR, typeText, DB_BIND_STATIC);
      if (type == BundleType::POLICY_PACK)
         DBBind(hStmt, pos++, DB_SQLTYPE_VARCHAR, packId, DB_BIND_STATIC);
      if (publisher != nullptr)
         DBBind(hStmt, pos++, DB_SQLTYPE_VARCHAR, publisher, DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
            ReadHistoryRecord(hResult, 0, record);
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Get the bundle of given type (and given pack for policy packs) that was imported last: the one data
 * in use came from. Returns false on database failure; ID in the record is 0 if nothing was imported.
 */
bool GetLastImportedBundle(BundleType type, const wchar_t *packId, BundleImportRecord *record)
{
   return FindLastImportedBundle(type, packId, nullptr, record);
}

/**
 * Get the bundle (full or enrichment) that enrichment data was imported from last, among bundles of given
 * publisher or among bundles of all publishers if publisher is not given. Returns false on database failure;
 * ID in the record is 0 if there is no such bundle.
 */
static bool FindLastEnrichmentSource(const wchar_t *publisher, BundleImportRecord *record)
{
   memset(record, 0, sizeof(BundleImportRecord));

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, (publisher != nullptr) ?
      L"SELECT " HISTORY_COLUMNS L" FROM assess_bundles WHERE id=(SELECT max(id) FROM assess_bundles WHERE publisher=? AND enrichment='1')" :
      L"SELECT " HISTORY_COLUMNS L" FROM assess_bundles WHERE id=(SELECT max(id) FROM assess_bundles WHERE enrichment='1')");
   if (hStmt != nullptr)
   {
      if (publisher != nullptr)
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, publisher, DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
            ReadHistoryRecord(hResult, 0, record);
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Get the bundle (full or enrichment) that enrichment data in use came from. Returns false on database
 * failure; ID in the record is 0 if no enrichment data was imported.
 */
bool GetEnrichmentSourceBundle(BundleImportRecord *record)
{
   return FindLastEnrichmentSource(nullptr, record);
}

/**
 * Get record of import history with its import report (JSON document, UTF-8). Returns false on database
 * failure; ID in the record is 0 if there is no record with given ID.
 */
bool GetBundleImportRecord(uint32_t id, BundleImportRecord *record, std::string *report)
{
   memset(record, 0, sizeof(BundleImportRecord));

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " HISTORY_COLUMNS L",report FROM assess_bundles WHERE id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            ReadHistoryRecord(hResult, 0, record);
            char *text = DBGetFieldUTF8(hResult, 0, 14, nullptr, 0);
            if (text != nullptr)
            {
               *report = text;
               MemFree(text);
            }
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Add record to import history (within transaction started by caller, or as single statement)
 */
static bool SaveHistoryRecord(DB_HANDLE hdb, const SignedBundle& bundle, uint32_t userId, bool forced, const BundleImportOutcome& outcome, uint32_t *recordId)
{
   uint32_t id = 1;
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM assess_bundles");
   if (hResult == nullptr)
      return false;
   if (DBGetNumRows(hResult) > 0)
      id = DBGetFieldUInt32(hResult, 0, 0) + 1;
   DBFreeResult(hResult);

   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO assess_bundles (" HISTORY_COLUMNS L",report) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
   if (hStmt == nullptr)
      return false;

   wchar_t typeText[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(bundle.getType())), 0 };
   json_t *report = outcome.report.toJson();
   if (!outcome.imported)
      json_object_set_new(report, "error", json_string_w(outcome.message));

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, typeText, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, bundle.getPublisher(), DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, bundle.getPackId(), DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_BIGINT, bundle.getSequence());
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, bundle.getKeyId(), DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(bundle.getCreationTime()));
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
   DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, userId);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, forced ? L"1" : L"0", DB_BIND_STATIC);
   DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, outcome.imported ? L"0" : L"1", DB_BIND_STATIC);
   const ImportCounter& counter = (bundle.getType() == BundleType::ENRICHMENT) ? outcome.report.enrichment : outcome.report.records;
   DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, counter.total);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, counter.skipped);
   wchar_t enrichmentText[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(outcome.imported ? outcome.enrichment : BundleEnrichmentState::NONE)), 0 };
   DBBind(hStmt, 14, DB_SQLTYPE_VARCHAR, enrichmentText, DB_BIND_STATIC);
   BindDefinition(hStmt, 15, report);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   json_decref(report);
   if (success)
      *recordId = id;
   return success;
}

/**
 * What a bundle brings: advisory dataset with rules (full bundle), enrichment data (enrichment bundle, or full
 * bundle that has enrichment member)
 */
struct BundleContent
{
   shared_ptr<AdvisoryDataset> dataset;
   SharedObjectArray<AdvisoryRule> rules;
   shared_ptr<EnrichmentData> enrichment;

   BundleContent() : rules(0, 64) { }
};

/**
 * Check share of records of one kind that were left out as invalid. Bundle where it is above the limit is
 * not used: what is absent from a bundle is removed from the server, so a broken producer could silently
 * remove a large part of the data.
 */
static bool CheckSkippedRecords(const ImportCounter& counter, const wchar_t *description, BundleImportOutcome *outcome)
{
   int32_t maxSkipped = ConfigReadInt(L"Assessment.Import.MaxSkippedRecords", 1);
   if (static_cast<int64_t>(counter.skipped) * 100 <= static_cast<int64_t>(counter.total) * maxSkipped)
      return true;
   outcome->message.appendFormattedString(L"%d of %d %s are not valid, which is more than %d%% allowed", counter.skipped, counter.total, description, maxSkipped);
   return false;
}

/**
 * Check bundle and build from its members what it brings. Returns false and sets message if bundle cannot
 * be imported.
 */
static bool ReadBundleContent(SignedBundle *bundle, bool force, BundleImportOutcome *outcome, BundleContent *content)
{
   if (bundle->getType() == BundleType::POLICY_PACK)
   {
      outcome->message.appendFormattedString(L"import of bundles of type \"%s\" is not supported", BundleTypeName(bundle->getType()));
      return false;
   }

   // Rollback protection: bundle should be newer than the bundle of the same type and publisher that was
   // imported last, also when bundles of other publishers were imported since then
   BundleImportRecord last, lastOfPublisher;
   if (!GetLastImportedBundle(bundle->getType(), bundle->getPackId(), &last) ||
       !FindLastImportedBundle(bundle->getType(), bundle->getPackId(), bundle->getPublisher(), &lastOfPublisher))
   {
      outcome->message.append(L"database failure");
      return false;
   }
   if ((lastOfPublisher.id != 0) && (bundle->getSequence() <= lastOfPublisher.sequence) && !force)
   {
      outcome->message.appendFormattedString(L"sequence number " INT64_FMT L" is not greater than sequence number " INT64_FMT L" of the bundle of this publisher imported last",
         bundle->getSequence(), lastOfPublisher.sequence);
      return false;
   }
   outcome->publisherChanged = (last.id != 0) && (wcscmp(last.publisher, bundle->getPublisher()) != 0);

   if (bundle->getType() == BundleType::FULL)
   {
      ByteStream vendors(0), platforms(0), records(0);
      if (!bundle->readMember("vendors.jsonl", &vendors) || !bundle->readMember("platforms.jsonl", &platforms) || !bundle->readMember("vulns.jsonl", &records))
      {
         outcome->message.append(bundle->getErrorText());
         return false;
      }
      content->dataset.reset(BuildAdvisoryDataset(vendors, platforms, records, &outcome->report));
   }

   // Content of every member is read, so that a bundle with damaged member is not accepted
   for(int i = 0; i < bundle->getMembers().size(); i++)
   {
      const char *name = bundle->getMembers().get(i)->name;
      if (!strcmp(name, "vendors.jsonl") || !strcmp(name, "platforms.jsonl") || !strcmp(name, "vulns.jsonl"))
         continue;

      ByteStream member(0);
      if (!bundle->readMember(name, &member))
      {
         outcome->message.append(bundle->getErrorText());
         return false;
      }
      if (!strcmp(name, "rules.jsonl") && (content->dataset != nullptr))
      {
         BuildAdvisoryRules(member, bundle->getPublisher(), *content->dataset, &outcome->report, &content->rules);
      }
      else if (!strcmp(name, "enrichment.jsonl"))
      {
         content->enrichment.reset(BuildEnrichmentData(member, &outcome->report));
      }
      else if (bundle->getMembers().get(i)->records > 0)
      {
         StringBuffer note;
         note.appendFormattedString(L"%hs: " INT64_FMT L" records are not imported (not supported by this version of the server)", name, bundle->getMembers().get(i)->records);
         outcome->report.messages.add(note);
      }
   }

   if (!CheckSkippedRecords(outcome->report.records, L"vulnerability records", outcome) ||
       !CheckSkippedRecords(outcome->report.enrichment, L"enrichment records", outcome))
      return false;

   // Enrichment data comes in bundles of both types, and their sequence numbers are separate, so it is ordered by
   // creation time: bundle created earlier than the bundle that enrichment data of this publisher was imported
   // from last does not replace enrichment data. Enrichment bundle is rejected, full bundle is imported without it.
   if ((content->enrichment != nullptr) && !force)
   {
      BundleImportRecord source;
      if (!FindLastEnrichmentSource(bundle->getPublisher(), &source))
      {
         outcome->message.append(L"database failure");
         return false;
      }
      if ((source.id != 0) && (bundle->getCreationTime() < source.creationTime))
      {
         StringBuffer reason;
         reason.appendFormattedString(L"bundle was created %s, earlier than %s bundle with sequence number " INT64_FMT L" created %s that enrichment data of this publisher was imported from last",
            FormatTimestamp(bundle->getCreationTime()).cstr(), BundleTypeName(source.type), source.sequence, FormatTimestamp(source.creationTime).cstr());
         if (bundle->getType() == BundleType::ENRICHMENT)
         {
            outcome->message.append(reason);
            return false;
         }

         StringBuffer note(L"enrichment.jsonl: enrichment data is not imported (");
         note.append(reason);
         note.append(L')');
         outcome->report.messages.add(note);
         content->enrichment.reset();
         outcome->enrichment = BundleEnrichmentState::OUTDATED;
      }
   }
   return true;
}

/**
 * Import bundle from file. Bundle that is not authentic (not an archive in accepted form, not signed with
 * enabled key from trust store, manifest that does not match the key) leaves no trace except log record.
 * Authentic bundle is recorded in import history whether it was imported or rejected. Full bundle replaces
 * advisory dataset and rules of the bundle; enrichment bundle replaces enrichment data, and so does full
 * bundle that has enrichment member, unless bundle was created earlier than the bundle that enrichment data
 * of the same publisher was imported from last (enrichment bundle is rejected then, full bundle is imported
 * without its enrichment data). Enrichment data imported last is the one in use.
 */
bool ImportBundle(const wchar_t *fileName, bool force, uint32_t userId, BundleImportOutcome *outcome)
{
   LockGuard lockGuard(s_updateLock);

   SignedBundle bundle;
   if (!OpenTrustedBundle(fileName, &bundle, &outcome->message))
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Assessment bundle offered for import by user [%u] is not accepted (%s)", userId, outcome->message.cstr());
      return false;
   }
   outcome->verified = true;
   outcome->type = bundle.getType();
   wcslcpy(outcome->publisher, bundle.getPublisher(), MAX_BUNDLE_PUBLISHER_LENGTH);
   outcome->sequence = bundle.getSequence();

   BundleContent content;
   outcome->imported = ReadBundleContent(&bundle, force, outcome, &content);
   if (outcome->imported && (content.enrichment != nullptr))
      outcome->enrichment = BundleEnrichmentState::IMPORTED;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      if (outcome->imported)
      {
         success = ((content.dataset == nullptr) || (SaveAdvisoryDataset(hdb, *content.dataset) && SaveBundleRules(hdb, content.rules))) &&
            ((content.enrichment == nullptr) || SaveEnrichmentData(hdb, *content.enrichment));
      }
      success = success && SaveHistoryRecord(hdb, bundle, userId, force, *outcome, &outcome->historyRecordId);
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (!success)
   {
      if (outcome->imported)
      {
         outcome->imported = false;
         outcome->message.append(L"database failure");
      }
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Import of %s bundle of publisher \"%s\" with sequence number " INT64_FMT L" failed (database failure)",
         BundleTypeName(bundle.getType()), bundle.getPublisher(), bundle.getSequence());
      return false;
   }

   if (!outcome->imported)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Import of %s bundle of publisher \"%s\" with sequence number " INT64_FMT L" by user [%u] rejected (%s)",
         BundleTypeName(bundle.getType()), bundle.getPublisher(), bundle.getSequence(), userId, outcome->message.cstr());
      return false;
   }

   AdvisoryData current = GetAdvisoryData();
   if (content.dataset != nullptr)
   {
      s_bundleRules.clear();
      for(int i = 0; i < content.rules.size(); i++)
         s_bundleRules.add(content.rules.getShared(i));
   }
   ActivateAdvisoryData((content.dataset != nullptr) ? content.dataset : current.dataset, (content.enrichment != nullptr) ? content.enrichment : current.enrichment);

   StringBuffer summary;
   if (content.dataset != nullptr)
   {
      summary.appendFormattedString(L"%d vulnerability records, %d left out as invalid; %d advisory rules, %d left out", outcome->report.records.total - outcome->report.records.skipped,
         outcome->report.records.skipped, outcome->report.rules.total - outcome->report.rules.skipped, outcome->report.rules.skipped);
   }
   if (content.enrichment != nullptr)
   {
      summary.appendFormattedString(L"%senrichment of %d vulnerabilities, %d records left out as invalid", summary.isEmpty() ? L"" : L"; ", content.enrichment->size(), outcome->report.enrichment.skipped);
   }
   else if (outcome->enrichment == BundleEnrichmentState::OUTDATED)
   {
      summary.append(L"; enrichment data is older than data of this publisher imported before and is not imported");
   }
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Bundle of type \"%s\" of publisher \"%s\" with sequence number " INT64_FMT L" imported by user [%u]%s%s (%s)",
      BundleTypeName(bundle.getType()), bundle.getPublisher(), bundle.getSequence(), userId, force ? L" with rollback protection turned off" : L"",
      outcome->publisherChanged ? L", publisher changed" : L"", summary.cstr());
   return true;
}

/**
 * Find rule by ID in list of stored rules. Returns index of the rule or -1.
 */
static int FindStoredRule(const SharedObjectArray<AdvisoryRule>& rules, const wchar_t *id)
{
   for(int i = 0; i < rules.size(); i++)
   {
      if (!wcscmp(rules.get(i)->getId(), id))
         return i;
   }
   return -1;
}

/**
 * Store local rule (or local copy of bundle rule) in place of local rule with the same ID, or as new rule
 * if there is none, and put it to use (update lock must be held)
 */
static PolicyOperationResult StoreLocalRule(const shared_ptr<AdvisoryRule>& rule, uint32_t userId)
{
   int index = FindStoredRule(s_localRules, rule->getId());
   if ((index != -1) && (s_localRules.get(index)->getOrigin() == rule->getOrigin()) && json_equal(s_localRules.get(index)->getJson(), rule->getJson()))
      return PolicyOperationResult::SUCCESS;

   // Local rule and local copy of bundle rule replace each other, so there is at most one row with origin other than bundle
   StringBuffer query;
   query.appendFormattedString((index == -1) ?
      L"INSERT INTO vuln_rules (rev,record_id,aid,enabled,definition,rule_id,origin) VALUES (?,?,?,?,?,?,'%d')" :
      L"UPDATE vuln_rules SET rev=?,record_id=?,aid=?,enabled=?,definition=?,origin='%d' WHERE rule_id=? AND origin<>'0'", static_cast<int>(rule->getOrigin()));

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt != nullptr)
   {
      BindRule(hStmt, *rule);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return PolicyOperationResult::DB_FAILURE;

   if (index == -1)
      s_localRules.add(rule);
   else
      s_localRules.replace(index, rule);
   AdvisoryData current = GetAdvisoryData();
   ActivateAdvisoryData(current.dataset, current.enrichment);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Local advisory rule \"%s\" for affects entry %s of vulnerability record %s %s by user [%u] (revision %d, %s)", rule->getId(),
      rule->getAid(), rule->getRecordId(), (index == -1) ? L"created" : L"updated", userId, rule->getRevision(), rule->isEnabled() ? L"enabled" : L"disabled");
   return PolicyOperationResult::SUCCESS;
}

/**
 * Create local rule or replace existing local rule with the same ID. Local rule with ID of a rule of the
 * bundle is used in place of that rule. Affects entry the rule targets does not have to exist: rule is kept
 * and takes effect when the entry appears in advisory data.
 */
PolicyOperationResult UpdateLocalRule(json_t *definition, uint32_t userId, StringBuffer *error)
{
   shared_ptr<AdvisoryRule> rule(AdvisoryRule::parse(definition, AdvisoryRuleOrigin::LOCAL, error));
   if (rule == nullptr)
      return PolicyOperationResult::INVALID_DEFINITION;
   if (!rule->isSupported())
   {
      error->append(rule->getConditionError());
      return PolicyOperationResult::INVALID_DEFINITION;
   }

   LockGuard lockGuard(s_updateLock);

   // Stored rule can refer to a platform that is not known anymore; that does not prevent saving it unchanged
   int index = FindStoredRule(s_localRules, rule->getId());
   if (((index == -1) || !json_equal(s_localRules.get(index)->getJson(), definition)) && !rule->checkPlatforms(error))
      return PolicyOperationResult::INVALID_DEFINITION;

   return StoreLocalRule(rule, userId);
}

/**
 * Enable or disable rule. For rule of the bundle that has no local replacement, local copy of it is created
 * with requested state. Such copy is still a definition made by the bundle, so it cannot use scripts.
 */
PolicyOperationResult SetRuleEnabled(const wchar_t *id, bool enabled, uint32_t userId)
{
   LockGuard lockGuard(s_updateLock);

   int index = FindStoredRule(s_localRules, id);
   shared_ptr<AdvisoryRule> current;
   if (index != -1)
   {
      current = s_localRules.getShared(index);
   }
   else
   {
      index = FindStoredRule(s_bundleRules, id);
      if (index == -1)
         return PolicyOperationResult::NOT_FOUND;
      current = s_bundleRules.getShared(index);
   }
   if (current->isEnabled() == enabled)
      return PolicyOperationResult::SUCCESS;

   json_t *definition = json_deep_copy(current->getJson());
   json_object_set_new(definition, "enabled", json_boolean(enabled));
   StringBuffer error;
   shared_ptr<AdvisoryRule> rule(AdvisoryRule::parse(definition, current->isLocal() ? current->getOrigin() : AdvisoryRuleOrigin::LOCAL_COPY, &error));
   json_decref(definition);
   return (rule != nullptr) ? StoreLocalRule(rule, userId) : PolicyOperationResult::INVALID_DEFINITION;
}

/**
 * Delete local rule. Rule of the bundle with the same ID is in effect again.
 */
PolicyOperationResult DeleteLocalRule(const wchar_t *id, uint32_t userId)
{
   LockGuard lockGuard(s_updateLock);

   int index = FindStoredRule(s_localRules, id);
   if (index == -1)
      return PolicyOperationResult::NOT_FOUND;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = ExecuteQueryOnObject(hdb, id, L"DELETE FROM vuln_rules WHERE rule_id=? AND origin<>'0'");
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return PolicyOperationResult::DB_FAILURE;

   s_localRules.remove(index);
   AdvisoryData current = GetAdvisoryData();
   ActivateAdvisoryData(current.dataset, current.enrichment);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_ASSESS, L"Local advisory rule \"%s\" deleted by user [%u]", id, userId);
   return PolicyOperationResult::SUCCESS;
}
