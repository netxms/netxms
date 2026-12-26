/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: console.cpp
**
**/

#include "assess.h"

/**
 * Parse JSON document given as command argument
 */
static json_t *ParseJsonArgument(ServerConsole *console, const wchar_t *text)
{
   char *utf8text = UTF8StringFromWideString(text);
   json_error_t error;
   json_t *json = json_loads(utf8text, 0, &error);
   MemFree(utf8text);
   if (json == nullptr)
      console->printf(L"Cannot parse JSON document (%hs)\n", error.text);
   return json;
}

/**
 * Print JSON document. Text is converted explicitly and printed without formatting, so it is neither cut to the size
 * of formatting buffer nor dependent on system locale.
 */
static void PrintJson(ServerConsole *console, json_t *json, size_t flags)
{
   char *text = json_dumps(json, flags);
   console->print(String(text, "utf8"));
   console->print(L"\n");
   MemFree(text);
}

/**
 * Print result of operation on policy, assignment or local advisory rule
 */
static void PrintOperationResult(ServerConsole *console, PolicyOperationResult result, const StringBuffer& error)
{
   switch(result)
   {
      case PolicyOperationResult::SUCCESS:
         console->print(L"Done\n");
         break;
      case PolicyOperationResult::INVALID_DEFINITION:
         console->printf(L"Invalid definition (%s)\n", error.cstr());
         break;
      case PolicyOperationResult::NOT_FOUND:
         console->print(L"Policy, assignment or rule not found\n");
         break;
      default:
         console->print(L"Database failure\n");
         break;
   }
}

/**
 * Console command "assess evaluate <object> <condition>": evaluate condition given as JSON against an object
 */
static void HandleEvaluateCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   const wchar_t *definition = ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectById(wcstoul(buffer, nullptr, 0));
   if (object == nullptr)
   {
      console->print(L"Invalid object ID\n");
      return;
   }

   json_t *json = ParseJsonArgument(console, definition);
   if (json == nullptr)
      return;

   StringBuffer error;
   AssessmentCondition *condition = AssessmentCondition::parse(json, true, &error);
   json_decref(json);
   if (condition == nullptr)
   {
      console->printf(L"Invalid condition (%s)\n", error.cstr());
      return;
   }

   json_t *evidence = json_array();
   ConditionOutcome outcome = condition->evaluate(ObjectSubject(object), evidence);
   delete condition;

   console->printf(L"Result:   %hs\n", ConditionResultName(outcome.result));
   if (outcome.result == ConditionResult::UNKNOWN)
      console->printf(L"Reason:   %hs\n", AssessmentReasonName(outcome.reason));
   console->print(L"Evidence: ");
   PrintJson(console, evidence, JSON_COMPACT);
   json_decref(evidence);
}

/**
 * Console command "assess policies": list policies and their assignments
 */
static void HandlePoliciesCommand(ServerConsole *console)
{
   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   for(int i = 0; i < policies->size(); i++)
   {
      const Policy *policy = policies->get(i);
      console->printf(L"%s (revision %d, %hs, %s): %s\n", policy->getId(), policy->getDefinition().getRevision(),
         PolicySeverityName(policy->getDefinition().getSeverity()), policy->isEnabled() ? L"enabled" : L"disabled", policy->getDefinition().getTitle());
      for(int j = 0; j < policy->getAssignments().size(); j++)
      {
         const PolicyAssignment *a = policy->getAssignments().get(j);
         char *selection = json_dumps(a->selectionJson, JSON_COMPACT);
         console->printf(L"   assignment [%u] (%s, severity %hs): %s\n", a->id, a->enabled ? L"enabled" : L"disabled",
            (a->severityOverride != -1) ? PolicySeverityName(a->severityOverride) : "not changed", String(selection, "utf8").cstr());
         MemFree(selection);
      }
   }
   console->printf(L"%d policies\n", policies->size());
}

/**
 * Console command "assess policy set <definition> | enable <id> | disable <id> | delete <id>"
 */
static void HandlePolicyCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   arg = ExtractWord(arg, buffer);
   StringBuffer error;
   if (IsCommand(L"SET", buffer, 1))
   {
      json_t *json = ParseJsonArgument(console, arg);
      if (json == nullptr)
         return;
      // State of existing policy is kept, new policy is enabled
      shared_ptr<Policy> current = FindPolicy(json_object_get_string(json, "policy_id", L""));
      PrintOperationResult(console, UpdatePolicy(json, (current == nullptr) || current->isEnabled(), &error), error);
      json_decref(json);
   }
   else if (IsCommand(L"ENABLE", buffer, 1) || IsCommand(L"DISABLE", buffer, 2))
   {
      bool enable = IsCommand(L"ENABLE", buffer, 1);
      ExtractWord(arg, buffer);
      PrintOperationResult(console, SetPolicyEnabled(buffer, enable), error);
   }
   else if (IsCommand(L"DELETE", buffer, 3))
   {
      ExtractWord(arg, buffer);
      PrintOperationResult(console, DeletePolicy(buffer), error);
   }
   else
   {
      console->print(L"Invalid policy command\n");
   }
}

/**
 * Console command "assess assign <policy> <severity or -> <selection>": create assignment
 */
static void HandleAssignCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t policyId[256], severityName[256];
   arg = ExtractWord(arg, policyId);
   arg = ExtractWord(arg, severityName);

   int severity = -1;
   if (wcscmp(severityName, L"-") != 0)
   {
      char name[32];
      wchar_to_ASCII(severityName, -1, name, sizeof(name));
      name[sizeof(name) - 1] = 0;
      severity = PolicySeverityFromName(name);
      if (severity == -1)
      {
         console->print(L"Invalid severity\n");
         return;
      }
   }

   json_t *json = ParseJsonArgument(console, arg);
   if (json == nullptr)
      return;

   StringBuffer error;
   uint32_t id;
   PolicyOperationResult result = UpdateAssignment(0, policyId, json, severity, true, 0, &id, &error);
   json_decref(json);
   if (result == PolicyOperationResult::SUCCESS)
      console->printf(L"Assignment [%u] created\n", id);
   else
      PrintOperationResult(console, result, error);
}

/**
 * Console command "assess scope <policy>": list nodes in scope of the policy
 */
static void HandleScopeCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t policyId[256];
   ExtractWord(arg, policyId);
   shared_ptr<Policy> policy = FindPolicy(policyId);
   if (policy == nullptr)
   {
      console->print(L"Policy not found\n");
      return;
   }

   int count = 0;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
   {
      int severity;
      if (policy->isInScope(ObjectSubject(nodes->getShared(i)), &severity))
      {
         console->printf(L"%s [%u] severity %hs\n", nodes->get(i)->getName(), nodes->get(i)->getId(), PolicySeverityName(severity));
         count++;
      }
   }
   console->printf(L"%d nodes in scope\n", count);
}

/**
 * Find object given as command argument
 */
static shared_ptr<NetObj> FindObjectArgument(ServerConsole *console, const wchar_t *arg)
{
   shared_ptr<NetObj> object = FindObjectById(wcstoul(arg, nullptr, 0));
   if (object == nullptr)
      console->print(L"Invalid object ID\n");
   return object;
}

/**
 * Console command "assess run <object>": evaluate all policies and advisories for an object and update its findings
 */
static void HandleRunCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectArgument(console, buffer);
   if (object == nullptr)
      return;

   AdvisoryData data = GetAdvisoryData();
   EvaluationSummary summary;
   if (EvaluateObject(object, data, EvaluationMode::NORMAL, &summary))
   {
      if (summary.unreported > 0)
         PostSummaryEvent(object->getId(), L"object", L"", summary);
      console->printf(L"Policies: %d, compliant: %d, violations: %d, not assessable: %d, suppressed: %d\n", summary.policies, summary.compliant,
         summary.violations, summary.notAssessable, summary.suppressed);
      console->printf(L"Advisories: %d exposures, %d possible exposures, %d not exposed, %d suppressed\n", summary.exposures, summary.possibleExposures,
         summary.notExposed, summary.suppressedExposures);
      console->printf(L"Findings created: %d, changed: %d, deleted: %d\n", summary.created, summary.changed, summary.deleted);
   }
   else
   {
      console->print(L"Evaluation failed\n");
   }
}

/**
 * Console command "assess findings <object>": list findings of an object
 */
static void HandleFindingsCommand(ServerConsole *console, const wchar_t *arg)
{
   static const wchar_t *stateNames[] = { L"compliant", L"violation", L"not assessable", L"suppressed" };

   wchar_t buffer[256];
   ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectArgument(console, buffer);
   if (object == nullptr)
      return;

   ObjectArray<AssessmentFinding> findings(0, 32, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = LoadObjectFindings(hdb, object->getId(), &findings) && LoadObjectSuppressions(hdb, object->getId(), &suppressions);
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
   {
      console->print(L"Database failure\n");
      return;
   }

   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      console->printf(L"[" INT64_FMT L"] %s %s%s%s: %s (result %s", f->id, FindingSourceTypeName(f->sourceType), f->sourceId, (f->sourceSubId[0] != 0) ? L" " : L"", f->sourceSubId,
         stateNames[static_cast<int>(GetEffectiveFindingState(*f, suppressions))], FindingResultName(f->result));
      if (f->result == FindingResult::UNKNOWN)
         console->printf(L", reason %hs", AssessmentReasonName(static_cast<AssessmentReason>(f->reason)));
      if (f->sourceType == FindingSourceType::ADVISORY)
         console->printf(L", confidence %hs", AdvisoryConfidenceName(static_cast<AdvisoryConfidence>(f->confidence)));
      if (f->reported)
         console->print(L", reported by event");
      console->printf(L", severity %hs, priority %d, first seen %s, changed %s, evaluated %s)\n   %hs\n", PolicySeverityName(f->severity), f->priority,
         FormatTimestamp(f->firstSeen).cstr(), FormatTimestamp(f->lastChanged).cstr(), FormatTimestamp(f->lastEvaluated).cstr(), f->evidence.c_str());
   }
   console->printf(L"%d findings, %d suppressions\n", findings.size(), suppressions.size());
}

/**
 * Console commands "assess suppress <object> <policy> [<comments>]" and "assess unsuppress <object> <policy>",
 * or with "advisory <record ID>" in place of policy for findings of all affects entries of a vulnerability record
 */
static void HandleSuppressCommand(ServerConsole *console, const wchar_t *arg, bool suppress)
{
   wchar_t buffer[256], sourceId[256];
   arg = ExtractWord(arg, buffer);
   arg = ExtractWord(arg, sourceId);
   FindingSourceType sourceType = FindingSourceType::POLICY;
   if (!wcsicmp(sourceId, L"advisory"))
   {
      sourceType = FindingSourceType::ADVISORY;
      arg = ExtractWord(arg, sourceId);
   }

   shared_ptr<NetObj> object = FindObjectArgument(console, buffer);
   if (object == nullptr)
      return;
   if (object->getObjectClass() != OBJECT_NODE)
   {
      console->print(L"Object is not a node\n");
      return;
   }

   // Suppression is accepted only for a source that exists: a policy, or a vulnerability record known to the server
   // (ID that does not fit into finding source ID cannot belong to any of them). Suppression for a policy that
   // does not exist can be removed, because nothing else deletes it when it is already stored.
   if (sourceType == FindingSourceType::POLICY)
   {
      if ((wcslen(sourceId) >= MAX_FINDING_SOURCE_ID_LENGTH) || (suppress && (FindPolicy(sourceId) == nullptr)))
      {
         console->print(L"Policy not found\n");
         return;
      }
   }
   else if ((wcslen(sourceId) >= MAX_FINDING_SOURCE_ID_LENGTH) || (GetAdvisoryDataset()->findRecord(sourceId) == nullptr))
   {
      console->print(L"Vulnerability record not found\n");
      return;
   }

   if (suppress)
   {
      console->print(SuppressFinding(object->getId(), -1, sourceType, sourceId, L"", 0, StringBuffer(arg).trim()) ? L"Done\n" : L"Database failure\n");
      return;
   }

   switch(UnsuppressFinding(object->getId(), -1, sourceType, sourceId, L""))
   {
      case PolicyOperationResult::SUCCESS:
         console->print(L"Done\n");
         break;
      case PolicyOperationResult::NOT_FOUND:
         console->print(L"Findings of this source are not suppressed for the object\n");
         break;
      default:
         console->print(L"Database failure\n");
         break;
   }
}

/**
 * Console command "assess keys": list keys in trust store of assessment bundles
 */
static void HandleKeysCommand(ServerConsole *console)
{
   StructArray<TrustedKey> keys(0, 16);
   if (!GetTrustedKeys(&keys))
   {
      console->print(L"Database failure\n");
      return;
   }

   for(int i = 0; i < keys.size(); i++)
   {
      const TrustedKey *key = keys.get(i);
      char publicKey[64];
      base64_encode(reinterpret_cast<const char*>(key->publicKey), ED25519_KEY_SIZE, publicKey, sizeof(publicKey));
      console->printf(L"%s  %-8s  %s\n   public key %hs, added %s by user [%u]\n", key->keyId, key->enabled ? L"enabled" : L"disabled", key->publisher,
         publicKey, FormatTimestamp(key->creationTime).cstr(), key->createdBy);
   }
   console->printf(L"%d keys\n", keys.size());
}

/**
 * Console command "assess key add <publisher> <public key> | enable <key ID> | disable <key ID> | delete <key ID>"
 */
static void HandleKeyCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256], keyId[256];
   arg = ExtractWord(arg, buffer);

   TrustStoreResult result;
   if (IsCommand(L"ADD", buffer, 1))
   {
      wchar_t publisher[256], publicKey[256];
      arg = ExtractWord(arg, publisher);
      ExtractWord(arg, publicKey);
      result = AddTrustedKey(publisher, publicKey, 0, keyId);
      if (result == TrustStoreResult::SUCCESS)
         console->printf(L"Key %s added\n", keyId);
   }
   else if (IsCommand(L"ENABLE", buffer, 1) || IsCommand(L"DISABLE", buffer, 2))
   {
      ExtractWord(arg, keyId);
      wcslwr(keyId);
      result = SetTrustedKeyState(keyId, IsCommand(L"ENABLE", buffer, 1), 0);
      if (result == TrustStoreResult::SUCCESS)
         console->print(L"Done\n");
   }
   else if (IsCommand(L"DELETE", buffer, 3))
   {
      ExtractWord(arg, keyId);
      wcslwr(keyId);
      result = DeleteTrustedKey(keyId, 0);
      if (result == TrustStoreResult::SUCCESS)
         console->print(L"Done\n");
   }
   else
   {
      console->print(L"Usage: assess key add <publisher> <public key> | enable <key ID> | disable <key ID> | delete <key ID>\n");
      return;
   }

   switch(result)
   {
      case TrustStoreResult::SUCCESS:
         break;
      case TrustStoreResult::INVALID_PUBLISHER:
         console->print(L"Invalid publisher name (lowercase letters, digits and hyphens are allowed; \"local\" is reserved)\n");
         break;
      case TrustStoreResult::INVALID_KEY:
         console->print(L"Invalid public key (base64 encoded Ed25519 public key is expected)\n");
         break;
      case TrustStoreResult::ALREADY_EXISTS:
         console->printf(L"Key %s is already in trust store\n", keyId);
         break;
      case TrustStoreResult::NOT_FOUND:
         console->print(L"Key not found\n");
         break;
      default:
         console->print(L"Database failure\n");
         break;
   }
}

/**
 * Console command "assess verify <file>": check that bundle file would be accepted by this server, without
 * importing anything from it
 */
static void HandleVerifyCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t fileName[MAX_PATH];
   wcslcpy(fileName, arg, MAX_PATH);
   TrimW(fileName);
   if (fileName[0] == 0)
   {
      console->print(L"Usage: assess verify <file>\n");
      return;
   }

   SignedBundle bundle;
   StringBuffer errorText;
   bool valid = OpenTrustedBundle(fileName, &bundle, &errorText);
   ByteStream content(0);
   for(int i = 0; valid && (i < bundle.getMembers().size()); i++)
   {
      valid = bundle.readMember(bundle.getMembers().get(i)->name, &content);
      if (!valid)
         errorText.append(bundle.getErrorText());
   }
   if (!valid)
   {
      console->printf(L"Bundle is not accepted (%s)\n", errorText.cstr());
      return;
   }

   console->print(L"Bundle is valid\n");
   console->printf(L"   Publisher: %s\n", bundle.getPublisher());
   console->printf(L"   Key ID:    %s\n", bundle.getKeyId());
   console->printf(L"   Type:      %s\n", BundleTypeName(bundle.getType()));
   if (bundle.getType() == BundleType::POLICY_PACK)
      console->printf(L"   Pack:      %s\n", bundle.getPackId());
   console->printf(L"   Sequence:  " INT64_FMT L"\n", bundle.getSequence());
   console->printf(L"   Created:   %s\n", FormatTimestamp(bundle.getCreationTime()).cstr());
   console->print(L"   Members:\n");
   for(int i = 0; i < bundle.getMembers().size(); i++)
   {
      const BundleMember *m = bundle.getMembers().get(i);
      console->printf(L"      %-18hs " INT64_FMT L" records, " UINT64_FMT L" bytes\n", m->name, m->records, m->size);
   }
}

/**
 * Console command "assess import [force] <file>": import assessment bundle. With "force" bundle is imported even
 * if its sequence number is not greater than that of the bundle imported last.
 */
static void HandleImportCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   const wchar_t *next = ExtractWord(arg, buffer);
   bool force = IsCommand(L"FORCE", buffer, 5);

   wchar_t fileName[MAX_PATH];
   wcslcpy(fileName, force ? next : arg, MAX_PATH);
   TrimW(fileName);
   if (fileName[0] == 0)
   {
      console->print(L"Usage: assess import [force] <file>\n");
      return;
   }

   BundleImportOutcome outcome;
   if (ImportBundle(fileName, force, 0, &outcome))
      console->printf(L"Bundle of publisher \"%s\" with sequence number " INT64_FMT L" imported\n", outcome.publisher, outcome.sequence);
   else
      console->printf(L"Bundle is not imported (%s)\n", outcome.message.cstr());
   if (!outcome.verified)
      return;

   const AdvisoryImportReport& report = outcome.report;
   if (outcome.type == BundleType::FULL)
   {
      console->printf(L"   Vendors:               %d (%d left out as invalid)\n", report.vendors.total, report.vendors.skipped);
      console->printf(L"   Firmware platforms:    %d (%d left out as invalid, %d with unknown version scheme)\n", report.platforms.total, report.platforms.skipped, report.disabledPlatforms);
      console->printf(L"   Vulnerability records: %d (%d left out as invalid)\n", report.records.total, report.records.skipped);
      if (report.unsupportedEntries > 0)
         console->printf(L"   %d affects entries have target that is not supported and are left out\n", report.unsupportedEntries);
      console->printf(L"   Advisory rules:        %d (%d left out, %d with condition this server cannot evaluate)\n", report.rules.total, report.rules.skipped, report.unsupportedRules);
   }
   if (report.enrichment.total > 0)
      console->printf(L"   Enrichment records:    %d (%d left out as invalid)\n", report.enrichment.total, report.enrichment.skipped);
   for(int i = 0; i < report.messages.size(); i++)
      console->printf(L"   %s\n", report.messages.get(i));
   if (report.droppedMessages > 0)
      console->printf(L"   ... and %d more messages\n", report.droppedMessages);
}

/**
 * Console command "assess bundles": show history of bundle import, latest first
 */
static void HandleBundlesCommand(ServerConsole *console)
{
   StructArray<BundleImportRecord> history(0, 64);
   if (!GetBundleImportHistory(&history))
   {
      console->print(L"Database failure\n");
      return;
   }

   for(int i = 0; i < history.size(); i++)
   {
      const BundleImportRecord *r = history.get(i);
      const wchar_t *enrichment = L"";
      if (r->type == BundleType::FULL)
      {
         if (r->enrichment == BundleEnrichmentState::IMPORTED)
            enrichment = L", with enrichment data";
         else if (r->enrichment == BundleEnrichmentState::OUTDATED)
            enrichment = L", enrichment data not imported as outdated";
      }
      console->printf(L"[%u] %s  %-8s  %s%s%s, sequence " INT64_FMT L", created %s, key %s, user [%u], %d records (%d left out)%s%s\n", r->id,
         FormatTimestamp(r->importTime).cstr(), r->imported ? L"imported" : L"rejected", BundleTypeName(r->type),
         (r->type == BundleType::POLICY_PACK) ? L" " : L" from ", (r->type == BundleType::POLICY_PACK) ? r->packId : r->publisher,
         r->sequence, FormatTimestamp(r->creationTime).cstr(), r->keyId, r->userId, r->recordCount, r->skippedCount, enrichment,
         r->forced ? L", rollback protection turned off" : L"");
   }
   console->printf(L"%d records\n", history.size());
}

/**
 * Console command "assess advisories": show summary of advisory dataset in use
 */
static void HandleAdvisoriesCommand(ServerConsole *console)
{
   BundleImportRecord last;
   if (GetLastImportedBundle(BundleType::FULL, L"", &last) && (last.id != 0))
      console->printf(L"Advisory data from publisher \"%s\", sequence number " INT64_FMT L", created %s, imported %s\n",
         last.publisher, last.sequence, FormatTimestamp(last.creationTime).cstr(), FormatTimestamp(last.importTime).cstr());
   else
      console->print(L"No advisory bundle was imported\n");

   AdvisoryData data = GetAdvisoryData();
   const shared_ptr<AdvisoryDataset>& dataset = data.dataset;
   const shared_ptr<AdvisoryRuleSet>& rules = data.rules;
   console->printf(L"%d vulnerability records with %d affects entries, %d firmware platforms and %d vendors defined by the bundle\n",
      dataset->getRecords().size(), dataset->getEntryCount(), dataset->getPlatforms().size(), dataset->getVendors().size());
   console->printf(L"%d advisory rules, %d active\n", rules->getMembers().size(), rules->getActiveCount());
   console->printf(L"Enrichment of %d vulnerabilities, %d listed as known exploited\n", data.enrichment->size(), data.enrichment->getKevCount());

   StringList platforms = dataset->getIndexedPlatforms();
   platforms.sort();
   for(int i = 0; i < platforms.size(); i++)
      console->printf(L"   %-24s %d entries\n", platforms.get(i), dataset->getEntriesForPlatform(platforms.get(i))->size());

   dataset->getPlatforms().forEach(
      [console] (const wchar_t *id, const AdvisoryPlatform *platform)
      {
         if (!platform->enabled)
            console->printf(L"   %-24s disabled (version scheme \"%s\" is not known)\n", id, platform->schemeName.cstr());
         return _CONTINUE;
      });
}

/**
 * Console command "assess advisory <record ID>": show vulnerability record
 */
static void HandleAdvisoryCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t id[256];
   ExtractWord(arg, id);
   AdvisoryData data = GetAdvisoryData();
   const shared_ptr<AdvisoryDataset>& dataset = data.dataset;
   const shared_ptr<AdvisoryRuleSet>& rules = data.rules;
   const VulnRecord *record = dataset->findRecord(id);
   if (record == nullptr)
   {
      console->print(L"Vulnerability record not found\n");
      return;
   }

   console->printf(L"%s (revision %d%s): %s\n", record->getId(), record->getRevision(), record->isWithdrawn() ? L", withdrawn" : L"", record->getTitle());
   if (*record->getDescription() != 0)
   {
      StringBuffer description;
      description.appendUtf8String(record->getDescription());
      description.replace(L"\n", L"\n   ");
      console->printf(L"   %s\n", description.cstr());
   }
   if (record->getCvssScore() >= 0)
      console->printf(L"   CVSS score %d.%d (%s)\n", record->getCvssScore() / 10, record->getCvssScore() % 10, record->getCvssVector());
   const VulnEnrichment *enrichment = data.enrichment->find(record->getId());
   if ((enrichment != nullptr) && enrichment->kev)
   {
      console->printf(L"   Known exploited: listed %s%s%s%s\n", FormatAdvisoryDate(enrichment->kevAdded).cstr(), (enrichment->kevDue != 0) ? L", remediation due " : L"",
         FormatAdvisoryDate(enrichment->kevDue).cstr(), enrichment->kevRansomware ? L", used in ransomware campaigns" : L"");
   }
   if ((enrichment != nullptr) && (enrichment->epssScore >= 0))
   {
      console->printf(L"   EPSS score %d.%05d", enrichment->epssScore / EPSS_SCALE, enrichment->epssScore % EPSS_SCALE);
      if (enrichment->epssPercentile >= 0)
         console->printf(L", percentile %d.%05d", enrichment->epssPercentile / EPSS_SCALE, enrichment->epssPercentile % EPSS_SCALE);
      if (enrichment->epssDate != 0)
         console->printf(L" (%s)", FormatAdvisoryDate(enrichment->epssDate).cstr());
      console->print(L"\n");
   }
   for(int i = 0; i < record->getAffects().size(); i++)
   {
      const AffectsEntry *entry = record->getAffects().get(i);
      console->printf(L"   %s: %s on platform %s, quality %s%s, %d versions, %d version ranges, %d model matchers\n", entry->aid.cstr(),
         entry->notAffected ? L"not affected" : L"affected", entry->platform.cstr(), AdvisoryQualityName(entry->quality),
         entry->conditional ? L", conditional" : L"", entry->versions.size(), entry->ranges.size(), entry->models.size());
      const ObjectArray<AdvisoryRule> *entryRules = rules->getRules(record->getId(), entry->aid);
      for(int j = 0; (entryRules != nullptr) && (j < entryRules->size()); j++)
         console->printf(L"      rule %s (%s, revision %d)\n", entryRules->get(j)->getId(), entryRules->get(j)->isLocal() ? L"local" : L"bundle", entryRules->get(j)->getRevision());
   }
   if (record->getSkippedEntryCount() > 0)
      console->printf(L"   %d affects entries with target that is not supported\n", record->getSkippedEntryCount());

   PrintJson(console, record->getJson(), JSON_INDENT(3));
}

/**
 * Console command "assess rules": list advisory rules of the bundle and local rules
 */
static void HandleRulesCommand(ServerConsole *console)
{
   AdvisoryData data = GetAdvisoryData();
   const shared_ptr<AdvisoryRuleSet>& rules = data.rules;
   for(int i = 0; i < rules->getMembers().size(); i++)
   {
      const AdvisoryRuleSetMember *m = rules->getMembers().get(i);
      console->printf(L"%-48s %-6s revision %-4d %s %s: %s%s\n", m->rule->getId(), m->rule->isLocal() ? L"local" : L"bundle", m->rule->getRevision(),
         m->rule->getRecordId(), m->rule->getAid(), AdvisoryRuleStateName(m->state), m->rule->isSupported() ? L"" : L", condition cannot be evaluated");
   }
   console->printf(L"%d rules, %d active\n", rules->getMembers().size(), rules->getActiveCount());
}

/**
 * Console command "assess rule set <definition> | enable <id> | disable <id> | delete <id> | show <id>". Rule
 * is created or replaced as local rule; local rule with ID of a rule of the bundle is used in place of it.
 * Disabling a rule of the bundle creates local copy of it that is disabled, and deleting that local rule
 * puts the rule of the bundle back in effect.
 */
static void HandleRuleCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   arg = ExtractWord(arg, buffer);
   StringBuffer error;
   if (IsCommand(L"SET", buffer, 1))
   {
      json_t *json = ParseJsonArgument(console, arg);
      if (json == nullptr)
         return;
      PolicyOperationResult result = UpdateLocalRule(json, 0, &error);
      PrintOperationResult(console, result, error);
      if ((result == PolicyOperationResult::SUCCESS) &&
          (GetAdvisoryDataset()->findEntry(json_object_get_string(json, "vuln", L""), json_object_get_string(json, "aid", L"")) == nullptr))
         console->print(L"Affects entry the rule targets does not exist; rule has no effect until it does\n");
      json_decref(json);
   }
   else if (IsCommand(L"ENABLE", buffer, 1) || IsCommand(L"DISABLE", buffer, 2))
   {
      bool enable = IsCommand(L"ENABLE", buffer, 1);
      ExtractWord(arg, buffer);
      PrintOperationResult(console, SetRuleEnabled(buffer, enable, 0), error);
   }
   else if (IsCommand(L"DELETE", buffer, 3))
   {
      ExtractWord(arg, buffer);
      PrintOperationResult(console, DeleteLocalRule(buffer, 0), error);
   }
   else if (IsCommand(L"SHOW", buffer, 2))
   {
      ExtractWord(arg, buffer);
      AdvisoryData data = GetAdvisoryData();
      const shared_ptr<AdvisoryRuleSet>& rules = data.rules;
      bool found = false;
      for(int i = 0; i < rules->getMembers().size(); i++)
      {
         const AdvisoryRuleSetMember *m = rules->getMembers().get(i);
         if (wcscmp(m->rule->getId(), buffer) != 0)
            continue;
         console->printf(L"%s rule, %s\n", m->rule->isLocal() ? L"Local" : L"Bundle", AdvisoryRuleStateName(m->state));
         if (!m->rule->isSupported())
            console->printf(L"Condition cannot be evaluated (%s)\n", m->rule->getConditionError());
         PrintJson(console, m->rule->getJson(), JSON_INDENT(3));
         found = true;
      }
      if (!found)
         console->print(L"Rule not found\n");
   }
   else
   {
      console->print(L"Invalid rule command\n");
   }
}

/**
 * Console command "assess match <object>": show affects entries of vulnerability records that apply to an object
 */
static void HandleMatchCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectById(wcstoul(buffer, nullptr, 0));
   if (object == nullptr)
   {
      console->print(L"Invalid object ID\n");
      return;
   }

   static const wchar_t *strengthNames[] = { L"any model", L"model matched", L"model matched by name" };
   AdvisoryData data = GetAdvisoryData();
   const shared_ptr<AdvisoryDataset>& dataset = data.dataset;
   const shared_ptr<AdvisoryRuleSet>& rules = data.rules;
   StructArray<AdvisoryMatch> matches(0, 64);
   MatchAdvisories(*dataset, ObjectSubject(object), &matches);
   for(int i = 0; i < matches.size(); i++)
   {
      const AdvisoryMatch *m = matches.get(i);
      const ObjectArray<AdvisoryRule> *entryRules = rules->getRules(m->record->getId(), m->entry->aid);
      console->printf(L"%s %s: %s %s, %s, quality %s%s, %d rules: %s\n", m->record->getId(), m->entry->aid.cstr(), m->entry->platform.cstr(), m->version,
         strengthNames[static_cast<int>(m->modelMatch)], AdvisoryQualityName(m->entry->quality), m->entry->conditional ? L", conditional" : L"",
         (entryRules != nullptr) ? entryRules->size() : 0, m->record->getTitle());
   }
   console->printf(L"%d affects entries apply to %s [%u]\n", matches.size(), object->getName(), object->getId());
}

/**
 * Process server console command
 */
bool ProcessModuleConsoleCommand(const wchar_t *command, ServerConsole *console)
{
   wchar_t buffer[256];
   const wchar_t *arg = ExtractWord(command, buffer);
   if (!IsCommand(L"ASSESS", buffer, 6))
      return false;

   arg = ExtractWord(arg, buffer);
   if (IsCommand(L"EVALUATE", buffer, 2))
   {
      HandleEvaluateCommand(console, arg);
   }
   else if (IsCommand(L"POLICIES", buffer, 8))
   {
      HandlePoliciesCommand(console);
   }
   else if (IsCommand(L"POLICY", buffer, 6))
   {
      HandlePolicyCommand(console, arg);
   }
   else if (IsCommand(L"ASSIGN", buffer, 2))
   {
      HandleAssignCommand(console, arg);
   }
   else if (IsCommand(L"UNASSIGN", buffer, 3))
   {
      ExtractWord(arg, buffer);
      PrintOperationResult(console, DeleteAssignment(wcstoul(buffer, nullptr, 0)), StringBuffer());
   }
   else if (IsCommand(L"SCOPE", buffer, 2))
   {
      HandleScopeCommand(console, arg);
   }
   else if (IsCommand(L"RUN", buffer, 2))
   {
      HandleRunCommand(console, arg);
   }
   else if (IsCommand(L"SWEEP", buffer, 2))
   {
      RequestEvaluationOfAllNodes();
      console->print(L"Evaluation of all nodes requested\n");
   }
   else if (IsCommand(L"FINDINGS", buffer, 2))
   {
      HandleFindingsCommand(console, arg);
   }
   else if (IsCommand(L"SUPPRESS", buffer, 3))
   {
      HandleSuppressCommand(console, arg, true);
   }
   else if (IsCommand(L"UNSUPPRESS", buffer, 3))
   {
      HandleSuppressCommand(console, arg, false);
   }
   else if (IsCommand(L"KEYS", buffer, 4))
   {
      HandleKeysCommand(console);
   }
   else if (IsCommand(L"KEY", buffer, 3))
   {
      HandleKeyCommand(console, arg);
   }
   else if (IsCommand(L"VERIFY", buffer, 1))
   {
      HandleVerifyCommand(console, arg);
   }
   else if (IsCommand(L"IMPORT", buffer, 1))
   {
      HandleImportCommand(console, arg);
   }
   else if (IsCommand(L"BUNDLES", buffer, 1))
   {
      HandleBundlesCommand(console);
   }
   else if (IsCommand(L"ADVISORIES", buffer, 10))
   {
      HandleAdvisoriesCommand(console);
   }
   else if (IsCommand(L"ADVISORY", buffer, 2))
   {
      HandleAdvisoryCommand(console, arg);
   }
   else if (IsCommand(L"MATCH", buffer, 1))
   {
      HandleMatchCommand(console, arg);
   }
   else if (IsCommand(L"RULES", buffer, 5))
   {
      HandleRulesCommand(console);
   }
   else if (IsCommand(L"RULE", buffer, 4))
   {
      HandleRuleCommand(console, arg);
   }
   else
   {
      console->print(L"Invalid ASSESS module command\n");
   }
   return true;
}
