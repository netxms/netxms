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
** File: assess.h
**
**/

#ifndef _assess_h_
#define _assess_h_

#include <nms_core.h>
#include <nxmodule.h>
#include <nxassess.h>
#include <nxbundle.h>
#include <netxms-webapi.h>
#include "evaluator.h"
#include "advisory.h"

#define DEBUG_TAG_ASSESS   L"assess"

/**
 * Server component ID reported to clients when module is loaded
 */
#define ASSESSMENT_COMPONENT   L"ASSESS"

/**
 * Assessment subject backed by server object
 */
class ObjectSubject : public AssessmentSubject
{
private:
   shared_ptr<NetObj> m_object;

public:
   ObjectSubject(const shared_ptr<NetObj>& object) : m_object(object) { }

   virtual StructArray<FirmwareInfo> getFirmware() const override;
   virtual AttributeState getAttribute(const wchar_t *name, StringBuffer *value) const override;
   virtual ConfigState getConfiguration(ConfigSource source, ConfigSnapshot *snapshot) const override;
   virtual ScriptOutcome runScript(const wchar_t *name, StringBuffer *errorText) const override;
   virtual bool isWithinContainer(uint32_t containerId) const override { return m_object->isParent(containerId); }
};

/**
 * Policy assignment: selection of objects where policy is enforced
 */
struct PolicyAssignment
{
   uint32_t id;
   AssessmentSelection *selection;
   json_t *selectionJson;
   int severityOverride;   // -1 = use policy severity
   bool enabled;
   uint32_t createdBy;

   PolicyAssignment(uint32_t _id, AssessmentSelection *_selection, json_t *_selectionJson, int _severityOverride, bool _enabled, uint32_t _createdBy)
   {
      id = _id;
      selection = _selection;
      selectionJson = json_deep_copy(_selectionJson);   // assignment is shared between threads, document of the caller is not
      severityOverride = _severityOverride;
      enabled = _enabled;
      createdBy = _createdBy;
   }

   ~PolicyAssignment()
   {
      delete selection;
      json_decref(selectionJson);
   }
};

/**
 * Policy with its assignments. Objects of this class are never changed after they are placed into registry:
 * any modification replaces the object, so that a policy obtained from registry can be used without locking.
 */
class Policy
{
private:
   shared_ptr<PolicyDefinition> m_definition;
   bool m_enabled;
   SharedObjectArray<PolicyAssignment> m_assignments;

public:
   Policy(const shared_ptr<PolicyDefinition>& definition, bool enabled) : m_definition(definition), m_assignments(0, 8)
   {
      m_enabled = enabled;
   }
   Policy(const Policy& src, const shared_ptr<PolicyDefinition>& definition, bool enabled) : m_definition(definition), m_assignments(src.m_assignments)
   {
      m_enabled = enabled;
   }

   const PolicyDefinition& getDefinition() const { return *m_definition; }
   const shared_ptr<PolicyDefinition>& getSharedDefinition() const { return m_definition; }
   const wchar_t *getId() const { return m_definition->getId(); }
   bool isEnabled() const { return m_enabled; }
   const SharedObjectArray<PolicyAssignment>& getAssignments() const { return m_assignments; }
   int findAssignment(uint32_t id) const;

   void addAssignment(const shared_ptr<PolicyAssignment>& assignment) { m_assignments.add(assignment); }
   void replaceAssignment(int index, const shared_ptr<PolicyAssignment>& assignment) { m_assignments.replace(index, assignment); }
   void removeAssignment(int index) { m_assignments.remove(index); }

   bool isInScope(const AssessmentSubject& subject, int *severity) const;
};

/**
 * Result of operation on policies, assignments and local advisory rules
 */
enum class PolicyOperationResult
{
   SUCCESS,
   INVALID_DEFINITION,
   NOT_FOUND,
   DB_FAILURE
};

void LoadPolicies();
unique_ptr<SharedObjectArray<Policy>> GetPolicies();
shared_ptr<Policy> FindPolicy(const wchar_t *id);
PolicyOperationResult UpdatePolicy(json_t *definition, bool enabled, StringBuffer *error);
PolicyOperationResult SetPolicyEnabled(const wchar_t *id, bool enabled);
PolicyOperationResult DeletePolicy(const wchar_t *id);
PolicyOperationResult UpdateAssignment(uint32_t id, const wchar_t *policyId, json_t *selection, int severityOverride, bool enabled, uint32_t userId, uint32_t *assignmentId, StringBuffer *error);
PolicyOperationResult DeleteAssignment(uint32_t id);

/**
 * Length of buffer for hash kept as hexadecimal string
 */
#define HASH_TEXT_LENGTH   (SHA256_DIGEST_SIZE * 2 + 1)

void GetPolicySetHash(char *hash);

void StartEvaluation();
void StopEvaluation();
void RequestEvaluation(uint32_t objectId, bool force);
void RequestEvaluationOfAllNodes();
void RequestEvaluationForPlatforms(const StringSet& platforms);
void RequestPolicyEvaluation(const wchar_t *policyId, const char *oldPolicySetHash, const char *newPolicySetHash);
void RequestObjectCleanup(uint32_t objectId);

/**
 * Suppression of finding: finding source marked as false positive for an object. Suppression without sub-ID
 * covers all findings of the source for the object (all affects entries of a vulnerability record).
 */
struct FindingSuppression
{
   uint32_t id;
   uint32_t objectId;
   int32_t componentIndex;
   FindingSourceType sourceType;
   wchar_t sourceId[MAX_FINDING_SOURCE_ID_LENGTH];
   wchar_t sourceSubId[MAX_FINDING_SOURCE_ID_LENGTH];
   uint32_t userId;
   time_t timestamp;
   MutableString comments;

   bool matches(const AssessmentFinding& f) const
   {
      return (objectId == f.objectId) && (componentIndex == f.componentIndex) && (sourceType == f.sourceType) && !wcscmp(sourceId, f.sourceId) &&
         ((sourceSubId[0] == 0) || !wcscmp(sourceSubId, f.sourceSubId));
   }
};

/**
 * Summary of object evaluation
 */
struct EvaluationSummary
{
   int policies;        // Policies the object is in scope of
   int compliant;
   int violations;
   int notAssessable;
   int suppressed;
   int violationsBySeverity[POLICY_SEVERITY_CRITICAL + 1];
   int exposures;       // Affects entries of vulnerability records that apply to the object
   int exposuresBySeverity[POLICY_SEVERITY_CRITICAL + 1];
   int possibleExposures;
   int notExposed;
   int suppressedExposures;
   int created;         // Findings created
   int changed;         // Findings with changed result
   int deleted;         // Findings deleted because object left the scope
   int unreported;      // Changes of effective state not reported by individual events (reason to post summary event)

   void add(const EvaluationSummary& other);

   EvaluationSummary() { memset(this, 0, sizeof(EvaluationSummary)); }
};

/**
 * Number of findings of a policy by effective state
 */
struct PolicyFindingCounts
{
   int32_t total;
   int32_t compliant;
   int32_t violations;
   int32_t notAssessable;
   int32_t suppressed;

   PolicyFindingCounts() { memset(this, 0, sizeof(PolicyFindingCounts)); }
};

/**
 * Number of objects with findings of a vulnerability record, by the most significant effective state of those
 * findings on the object
 */
struct VulnerabilityExposure
{
   int32_t exposed;           // Objects with at least one finding in state "violation"
   int32_t possiblyExposed;   // Objects where it cannot be told if the vulnerability applies
   int32_t suppressed;        // Objects where all exposures are suppressed
   int32_t notExposed;        // Objects that run affected firmware, but the vulnerability does not apply
   uint32_t currentObjectId;  // Used while counting: object being processed and state of the record on it
   FindingState currentState;

   VulnerabilityExposure()
   {
      exposed = possiblyExposed = suppressed = notExposed = 0;
      currentObjectId = 0;
      currentState = FindingState::COMPLIANT;
   }

   static int getStateRank(FindingState state)
   {
      switch(state)
      {
         case FindingState::VIOLATION:
            return 3;
         case FindingState::NOT_ASSESSABLE:
            return 2;
         case FindingState::SUPPRESSED:
            return 1;
         default:
            return 0;
      }
   }

   void countCurrentObject()
   {
      if (currentObjectId == 0)
         return;
      switch(currentState)
      {
         case FindingState::VIOLATION:
            exposed++;
            break;
         case FindingState::NOT_ASSESSABLE:
            possiblyExposed++;
            break;
         case FindingState::SUPPRESSED:
            suppressed++;
            break;
         default:
            notExposed++;
            break;
      }
      currentObjectId = 0;
   }
};

/**
 * Open findings of an object by kind. Policy findings are counted individually; advisory findings are counted by
 * vulnerability record, so that a record with several affects entries applying to the object is counted once.
 */
struct ObjectFindingSummary
{
   uint32_t objectId;
   int32_t violations;           // Policy findings in state "violation"
   int32_t notAssessable;        // Policy findings in state "not assessable"
   int32_t exposures;            // Vulnerability records with at least one finding in state "violation"
   int32_t possibleExposures;    // Vulnerability records without such finding, but with finding in state "not assessable"
   int32_t knownExploited;       // Exposures to vulnerabilities listed as known exploited
   int32_t suppressed;           // Findings in state "suppressed"
   int32_t maxPriority;          // Highest priority of findings in state "violation" or "not assessable"
};

/**
 * How changes found by evaluation are reported
 */
enum class EvaluationMode
{
   NORMAL,              // Violations and exposures opened and resolved are reported by individual events
   FIRST_EVALUATION,    // First evaluation of the object: no individual events
   ADVISORY_BASELINE,   // First evaluation of the object against advisories for platforms of its firmware: no individual events for exposures
   POLICY_CHANGE        // Evaluation of single policy after its change: new findings are not reported individually
};

/**
 * Advisory data in use: dataset, rule set built for it, and enrichment data
 */
struct AdvisoryData
{
   shared_ptr<AdvisoryDataset> dataset;
   shared_ptr<AdvisoryRuleSet> rules;
   shared_ptr<EnrichmentData> enrichment;
};

void InitFindings();
void PostSummaryEvent(uint32_t objectId, const wchar_t *scope, const wchar_t *policyId, const EvaluationSummary& summary);
bool EvaluateObject(const shared_ptr<NetObj>& object, const AdvisoryData& advisoryData, EvaluationMode mode, EvaluationSummary *summary);
void UpdateAdvisoryPriorities(const AdvisoryDataset& dataset, const EnrichmentData& previous, const EnrichmentData& current);
bool EvaluateObjectForPolicy(const shared_ptr<NetObj>& object, const wchar_t *policyId, EvaluationSummary *summary);
bool LoadObjectFindings(DB_HANDLE hdb, uint32_t objectId, ObjectArray<AssessmentFinding> *findings);
bool LoadObjectSuppressions(DB_HANDLE hdb, uint32_t objectId, ObjectArray<FindingSuppression> *suppressions);
bool LoadSourceFindings(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<AssessmentFinding> *findings);
bool LoadSourceSuppressions(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<FindingSuppression> *suppressions);
bool GetPolicyFindingCounts(uint32_t userId, StringObjectMap<PolicyFindingCounts> *counts);
bool GetVulnerabilityExposure(uint32_t userId, StringObjectMap<VulnerabilityExposure> *exposure);
bool GetObjectFindingSummaries(uint32_t userId, StructArray<ObjectFindingSummary> *summaries);
bool LoadObjectFindingDetails(uint32_t objectId, ObjectArray<FindingDetails> *details);
bool LoadSourceFindingDetails(FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<FindingDetails> *details);
bool DeleteSuppressionsBySource(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId);
FindingState GetEffectiveFindingState(const AssessmentFinding& finding, const ObjectArray<FindingSuppression>& suppressions);
bool SuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId, uint32_t userId, const wchar_t *comments);
PolicyOperationResult UnsuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId);

/**
 * Object evaluated by dry run
 */
struct DryRunExample
{
   uint32_t objectId;
   FindingResult result;
   int32_t reason;
   char *evidence;   // JSON document, UTF-8

   DryRunExample(uint32_t _objectId, FindingResult _result, int32_t _reason, char *_evidence)
   {
      objectId = _objectId;
      result = _result;
      reason = _reason;
      evidence = _evidence;
   }

   ~DryRunExample()
   {
      MemFree(evidence);
   }
};

/**
 * Result of dry run: evaluation of a policy against selection of objects without storing anything
 */
struct DryRunResult
{
   int32_t examined;       // Objects checked for being in scope
   int32_t inScope;        // Objects the policy is applicable to and that match the selection
   int32_t passed;
   int32_t failed;
   int32_t notAssessable;
   int32_t notEvaluated;   // Objects left out because time limit was reached
   ObjectArray<DryRunExample> examples;

   DryRunResult() : examples(0, 64, Ownership::True)
   {
      examined = inScope = passed = failed = notAssessable = notEvaluated = 0;
   }
};

FindingResult ToFindingResult(ConditionResult result);
void RunPolicyDryRun(const PolicyDefinition& definition, const AssessmentSelection *selection, uint32_t userId, DryRunResult *result);

/**
 * Key trusted for signatures of assessment bundles
 */
struct TrustedKey
{
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   BYTE publicKey[ED25519_KEY_SIZE];
   wchar_t publisher[MAX_BUNDLE_PUBLISHER_LENGTH];
   bool enabled;
   uint32_t createdBy;
   time_t creationTime;
};

/**
 * Result of operation on trust store
 */
enum class TrustStoreResult
{
   SUCCESS,
   INVALID_PUBLISHER,
   INVALID_KEY,
   ALREADY_EXISTS,
   NOT_FOUND,
   DB_FAILURE
};

bool GetTrustedKeys(StructArray<TrustedKey> *keys);
TrustStoreResult FindTrustedKey(const wchar_t *keyId, TrustedKey *key);
TrustStoreResult AddTrustedKey(const wchar_t *publisher, const wchar_t *publicKeyText, uint32_t userId, wchar_t *keyId);
TrustStoreResult SetTrustedKeyState(const wchar_t *keyId, bool enabled, uint32_t userId);
TrustStoreResult DeleteTrustedKey(const wchar_t *keyId, uint32_t userId);
bool OpenTrustedBundle(const wchar_t *fileName, SignedBundle *bundle, StringBuffer *errorText);

/**
 * What was done with enrichment data of a bundle
 */
enum class BundleEnrichmentState
{
   NONE = 0,       // Bundle has no enrichment data, or bundle was rejected
   IMPORTED = 1,   // Enrichment data of the bundle was put to use
   OUTDATED = 2    // Left out: bundle is older than the one enrichment data of this publisher was imported from before
};

/**
 * Record of bundle import history
 */
struct BundleImportRecord
{
   uint32_t id;
   BundleType type;
   wchar_t publisher[MAX_BUNDLE_PUBLISHER_LENGTH];
   wchar_t packId[MAX_BUNDLE_PACK_ID_LENGTH];
   int64_t sequence;
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   time_t creationTime;
   time_t importTime;
   uint32_t userId;
   bool forced;       // Imported with rollback protection turned off
   bool imported;     // false if bundle was rejected
   int32_t recordCount;
   int32_t skippedCount;
   BundleEnrichmentState enrichment;
};

/**
 * Outcome of bundle import
 */
struct BundleImportOutcome
{
   bool verified;             // Bundle is authentic; the fields below are set only for such bundle
   bool imported;
   bool publisherChanged;     // Imported bundle is from another publisher than the one imported before
   uint32_t historyRecordId;  // ID of the record made in import history
   BundleEnrichmentState enrichment;
   BundleType type;
   wchar_t publisher[MAX_BUNDLE_PUBLISHER_LENGTH];
   int64_t sequence;
   StringBuffer message;      // Why bundle was not imported
   AdvisoryImportReport report;

   BundleImportOutcome()
   {
      verified = false;
      imported = false;
      publisherChanged = false;
      historyRecordId = 0;
      enrichment = BundleEnrichmentState::NONE;
      type = BundleType::FULL;
      publisher[0] = 0;
      sequence = 0;
   }
};

shared_ptr<AdvisoryDataset> GetAdvisoryDataset();
AdvisoryData GetAdvisoryData();
void LoadAdvisoryData();
PolicyOperationResult UpdateLocalRule(json_t *definition, uint32_t userId, StringBuffer *error);
PolicyOperationResult SetRuleEnabled(const wchar_t *id, bool enabled, uint32_t userId);
PolicyOperationResult DeleteLocalRule(const wchar_t *id, uint32_t userId);
bool GetBundleImportHistory(StructArray<BundleImportRecord> *history);
bool GetLastImportedBundle(BundleType type, const wchar_t *packId, BundleImportRecord *record);
bool GetEnrichmentSourceBundle(BundleImportRecord *record);
bool GetBundleImportRecord(uint32_t id, BundleImportRecord *record, std::string *report);
bool ImportBundle(const wchar_t *fileName, bool force, uint32_t userId, BundleImportOutcome *outcome);

bool ProcessModuleConsoleCommand(const wchar_t *command, ServerConsole *console);
int ProcessClientCommand(uint32_t command, NXCPMessage *request, ClientSession *session);
DataCollectionError GetAssessmentTable(DataCollectionTarget *object, const wchar_t *name, shared_ptr<Table> *value);
void RegisterWebAPIRoutes();
void RegisterAITools();

#endif
