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
** File: rules.cpp
**
**/


#include "advisory.h"

/**
 * Get name of rule state
 */
const wchar_t *AdvisoryRuleStateName(AdvisoryRuleState state)
{
   static const wchar_t *names[] = { L"active", L"disabled", L"replaced by local rule", L"no target" };
   return names[static_cast<int>(state)];
}

/**
 * Check if rule ID is valid: ASCII letters, digits, dot, underscore, colon and hyphen
 */
static bool IsValidRuleId(const char *id)
{
   size_t length = strlen(id);
   if ((length == 0) || (length >= MAX_ADVISORY_RULE_ID_LENGTH))
      return false;
   for(const char *p = id; *p != 0; p++)
   {
      if (!(((*p >= 'a') && (*p <= 'z')) || ((*p >= 'A') && (*p <= 'Z')) || ((*p >= '0') && (*p <= '9')) || (strchr("._:-", *p) != nullptr)))
         return false;
   }
   return true;
}

/**
 * Rule constructor
 */
AdvisoryRule::AdvisoryRule()
{
   m_revision = 0;
   m_enabled = true;
   m_origin = AdvisoryRuleOrigin::BUNDLE;
   m_condition = nullptr;
   m_json = nullptr;
   memset(m_digest, 0, SHA256_DIGEST_SIZE);
}

/**
 * Rule destructor
 */
AdvisoryRule::~AdvisoryRule()
{
   delete m_condition;
   json_decref(m_json);
}

/**
 * Parse rule definition. Returns nullptr and sets error text if definition is not a valid rule. Rule with
 * condition that cannot be parsed is still a rule (bundle can be made for newer server that knows more kinds
 * of conditions): it is returned as not supported, with the reason kept in the rule. Rule defined on this
 * server can use scripts in its condition; rule of a bundle and local copy of it cannot.
 */
AdvisoryRule *AdvisoryRule::parse(json_t *definition, AdvisoryRuleOrigin origin, StringBuffer *error)
{
   if (!json_is_object(definition))
   {
      error->append(L"rule definition must be an object");
      return nullptr;
   }

   const char *id = json_object_get_string_utf8(definition, "rule_id", "");
   if (!IsValidRuleId(id))
   {
      error->append(L"missing or invalid rule ID");
      return nullptr;
   }

   json_t *revision = json_object_get(definition, "rev");
   if (!json_is_integer(revision) || (json_integer_value(revision) <= 0) || (json_integer_value(revision) > 0x7FFFFFFF))
   {
      error->append(L"missing or invalid rule revision");
      return nullptr;
   }

   const char *recordId = json_object_get_string_utf8(definition, "vuln", "");
   const char *aid = json_object_get_string_utf8(definition, "aid", "");
   if (!IsValidVulnRecordId(recordId) || !IsValidVulnRecordId(aid))
   {
      error->append(L"missing or invalid ID of vulnerability record or affects entry");
      return nullptr;
   }

   json_t *effect = json_object_get(definition, "effect");
   if (!json_is_string(effect))
   {
      error->append(L"missing or invalid effect");
      return nullptr;
   }
   if (strcmp(json_string_value(effect), "require"))
   {
      error->appendFormattedString(L"effect \"%hs\" is not supported", json_string_value(effect));
      return nullptr;
   }

   json_t *enabled = json_object_get(definition, "enabled");
   json_t *description = json_object_get(definition, "description");
   if (((enabled != nullptr) && !json_is_boolean(enabled)) || ((description != nullptr) && !json_is_string(description)))
   {
      error->append(L"invalid enabled flag or description");
      return nullptr;
   }

   json_t *condition = json_object_get(definition, "condition");
   if (condition == nullptr)
   {
      error->append(L"missing condition");
      return nullptr;
   }

   AdvisoryRule *rule = new AdvisoryRule();
   rule->m_id = String(id, "utf8");
   rule->m_revision = static_cast<int32_t>(json_integer_value(revision));
   rule->m_recordId = String(recordId, "utf8");
   rule->m_aid = String(aid, "utf8");
   rule->m_enabled = (enabled == nullptr) || json_is_true(enabled);
   rule->m_origin = origin;
   rule->m_json = json_deep_copy(definition);   // rule is shared between threads, document of the caller is not

   StringBuffer conditionError;
   rule->m_condition = AssessmentCondition::parse(condition, origin == AdvisoryRuleOrigin::LOCAL, &conditionError);
   rule->m_conditionError = conditionError;

   char *text = json_dumps(definition, JSON_COMPACT | JSON_SORT_KEYS);
   SHA256_STATE state;
   SHA256Init(&state);
   SHA256Update(&state, text, strlen(text));
   static const char originCodes[] = { 'B', 'L', 'C' };
   SHA256Update(&state, &originCodes[static_cast<int>(origin)], 1);
   SHA256Final(&state, rule->m_digest);
   MemFree(text);
   return rule;
}

/**
 * Evaluate condition of the rule. Rule with condition this server cannot evaluate gives unknown result.
 */
ConditionOutcome AdvisoryRule::evaluate(const AssessmentSubject& subject, json_t *evidence) const
{
   if (m_condition == nullptr)
      return ConditionOutcome(ConditionResult::UNKNOWN, AssessmentReason::RULE_NOT_SUPPORTED);
   return m_condition->evaluate(subject, evidence);
}

/**
 * Build key of affects entry in index of rules
 */
static inline void GetEntryKey(const wchar_t *recordId, const wchar_t *aid, StringBuffer *key)
{
   key->append(recordId);
   key->append(L'\x1F');
   key->append(aid);
}

/**
 * Comparator for ordering members of rule set by rule ID, rule of the bundle before local one
 */
static int CompareMembers(const AdvisoryRuleSetMember **m1, const AdvisoryRuleSetMember **m2)
{
   int rc = wcscmp((*m1)->rule->getId(), (*m2)->rule->getId());
   return (rc != 0) ? rc : (((*m1)->rule->isLocal() ? 1 : 0) - ((*m2)->rule->isLocal() ? 1 : 0));
}

/**
 * Create empty rule set
 */
AdvisoryRuleSet::AdvisoryRuleSet() : m_members(0, 16, Ownership::True), m_index(Ownership::True), m_digests(Ownership::True)
{
   m_index.setIgnoreCase(false);
   m_digests.setIgnoreCase(false);
   m_activeCount = 0;
}

/**
 * Create rule set for given advisory dataset from rules of the bundle and local rules
 */
AdvisoryRuleSet::AdvisoryRuleSet(const AdvisoryDataset& dataset, const SharedObjectArray<AdvisoryRule>& bundleRules, const SharedObjectArray<AdvisoryRule>& localRules) :
   m_members(bundleRules.size() + localRules.size(), 16, Ownership::True), m_index(Ownership::True), m_digests(Ownership::True)
{
   // IDs of vulnerability records and affects entries are case sensitive
   m_index.setIgnoreCase(false);
   m_digests.setIgnoreCase(false);
   m_activeCount = 0;

   StringSet localIds;
   for(int i = 0; i < localRules.size(); i++)
      localIds.add(localRules.get(i)->getId());

   for(int i = 0; i < bundleRules.size() + localRules.size(); i++)
   {
      const shared_ptr<AdvisoryRule>& rule = (i < bundleRules.size()) ? bundleRules.getShared(i) : localRules.getShared(i - bundleRules.size());
      AdvisoryRuleState state;
      if (!rule->isLocal() && localIds.contains(rule->getId()))
         state = AdvisoryRuleState::REPLACED;
      else if (!rule->isEnabled())
         state = AdvisoryRuleState::DISABLED;
      else if (dataset.findEntry(rule->getRecordId(), rule->getAid()) == nullptr)
         state = AdvisoryRuleState::NO_TARGET;
      else
         state = AdvisoryRuleState::ACTIVE;
      m_members.add(new AdvisoryRuleSetMember(rule, state));
   }
   m_members.sort(CompareMembers);

   // Rules of an entry are kept in order of their IDs, so that evidence of evaluation does not depend
   // on the order rules were loaded in
   for(int i = 0; i < m_members.size(); i++)
   {
      const AdvisoryRuleSetMember *member = m_members.get(i);
      if (member->state != AdvisoryRuleState::ACTIVE)
         continue;

      AdvisoryRule *rule = member->rule.get();
      StringBuffer key;
      GetEntryKey(rule->getRecordId(), rule->getAid(), &key);
      ObjectArray<AdvisoryRule> *entryRules = m_index.get(key);
      if (entryRules == nullptr)
      {
         entryRules = new ObjectArray<AdvisoryRule>(4, 4, Ownership::False);
         m_index.set(key, entryRules);
      }
      entryRules->add(rule);
      m_activeCount++;

      // Digest of a platform does not depend on order of rules: digests of rules are hashed once more
      // (so that rules cannot be made to cancel each other out) and combined with exclusive or
      const wchar_t *platform = dataset.findEntry(rule->getRecordId(), rule->getAid())->platform;
      PlatformRulesDigest *digest = m_digests.get(platform);
      if (digest == nullptr)
      {
         digest = new PlatformRulesDigest();
         m_digests.set(platform, digest);
      }
      BYTE hash[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(rule->getDigest(), SHA256_DIGEST_SIZE, hash);
      for(int j = 0; j < SHA256_DIGEST_SIZE; j++)
         digest->value[j] ^= hash[j];
   }
}

/**
 * Get active rules of given affects entry (nullptr if there are none)
 */
const ObjectArray<AdvisoryRule> *AdvisoryRuleSet::getRules(const wchar_t *recordId, const wchar_t *aid) const
{
   if (m_activeCount == 0)
      return nullptr;
   StringBuffer key;
   GetEntryKey(recordId, aid, &key);
   return m_index.get(key);
}

/**
 * Get platforms whose active rules in this rule set differ from those in the other one
 */
void AdvisoryRuleSet::getChangedPlatforms(const AdvisoryRuleSet& other, StringSet *platforms) const
{
   m_digests.forEach(
      [&other, platforms] (const wchar_t *id, const PlatformRulesDigest *digest)
      {
         const BYTE *otherDigest = other.getPlatformDigest(id);
         if ((otherDigest == nullptr) || memcmp(digest->value, otherDigest, SHA256_DIGEST_SIZE))
            platforms->add(id);
         return _CONTINUE;
      });
   other.m_digests.forEach(
      [this, platforms] (const wchar_t *id, const PlatformRulesDigest *digest)
      {
         if (m_digests.get(id) == nullptr)
            platforms->add(id);
         return _CONTINUE;
      });
}

/**
 * Find out if vulnerability applies to an object that runs firmware matched by an affects entry. Condition
 * result "met" means that the object is exposed, "not met" that it runs affected version but vulnerability
 * does not apply to it (condition of a rule is false). Result is unknown when a rule cannot be evaluated, and
 * for an entry that depends on feature or configuration of the device and has no rules. All rules of the entry
 * are evaluated, so that evidence is complete: one element for every rule, followed by elements of its condition.
 * Confidence is the lowest of confidence of the match and of grade given by rules.
 */
ConditionOutcome EvaluateExposure(const AdvisoryMatch& match, const AdvisoryRuleSet& rules, const AssessmentSubject& subject, json_t *evidence, AdvisoryConfidence *confidence)
{
   *confidence = GetMatchConfidence(match);

   const ObjectArray<AdvisoryRule> *entryRules = rules.getRules(match.record->getId(), match.entry->aid);
   if (entryRules == nullptr)
   {
      if (!match.entry->conditional)
         return ConditionOutcome(ConditionResult::MET);
      *confidence = AdvisoryConfidence::POSSIBLE;
      return ConditionOutcome(ConditionResult::UNKNOWN, AssessmentReason::NO_RULE);
   }

   bool notMet = false, unknown = false;
   AssessmentReason reason = AssessmentReason::NONE;
   for(int i = 0; i < entryRules->size(); i++)
   {
      const AdvisoryRule *rule = entryRules->get(i);
      json_t *item = json_object();
      json_object_set_new(item, "type", json_string("rule"));
      json_object_set_new(item, "rule", json_string_w(rule->getId()));
      json_object_set_new(item, "origin", json_string(rule->isLocal() ? "local" : "bundle"));
      json_array_append(evidence, item);

      ConditionOutcome o = rule->evaluate(subject, evidence);
      if (!rule->isSupported())
         json_object_set_new(item, "error", json_string_w(rule->getConditionError()));
      json_object_set_new(item, "result", json_string(ConditionResultName(o.result)));
      json_decref(item);

      if (o.result == ConditionResult::NOT_MET)
      {
         notMet = true;
      }
      else if ((o.result == ConditionResult::UNKNOWN) && !unknown)
      {
         unknown = true;
         reason = o.reason;
      }
   }

   if (notMet)
      return ConditionOutcome(ConditionResult::NOT_MET);
   if (unknown)
   {
      *confidence = AdvisoryConfidence::POSSIBLE;
      return ConditionOutcome(ConditionResult::UNKNOWN, reason);
   }
   return ConditionOutcome(ConditionResult::MET);
}
