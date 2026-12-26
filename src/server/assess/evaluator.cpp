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
** File: evaluator.cpp
**
**/

#include "evaluator.h"
#include <netxms-regex.h>

/**
 * Get name of condition result
 */
const char *ConditionResultName(ConditionResult result)
{
   switch(result)
   {
      case ConditionResult::NOT_MET:
         return "false";
      case ConditionResult::MET:
         return "true";
      default:
         return "unknown";
   }
}

/**
 * Get symbolic name of assessment reason
 */
const char *AssessmentReasonName(AssessmentReason reason)
{
   switch(reason)
   {
      case AssessmentReason::NO_FIRMWARE:
         return "no-firmware";
      case AssessmentReason::VERSION_NOT_COMPARABLE:
         return "version-not-comparable";
      case AssessmentReason::ATTRIBUTE_NOT_AVAILABLE:
         return "attribute-not-available";
      case AssessmentReason::NO_BACKUP:
         return "no-backup";
      case AssessmentReason::BINARY_BACKUP:
         return "binary-backup";
      case AssessmentReason::NO_CONFIG_DIALECT:
         return "no-config-dialect";
      case AssessmentReason::BLOCK_NOT_SUPPORTED:
         return "block-not-supported";
      case AssessmentReason::SCRIPT_ERROR:
         return "script-error";
      case AssessmentReason::SCRIPT_NO_RESULT:
         return "script-no-result";
      case AssessmentReason::SCRIPT_TIMEOUT:
         return "script-timeout";
      case AssessmentReason::NO_RULE:
         return "no-rule";
      case AssessmentReason::RULE_NOT_SUPPORTED:
         return "rule-not-supported";
      case AssessmentReason::UNKNOWN_PLATFORM:
         return "unknown-platform";
      default:
         return "none";
   }
}

/**
 * Convert boolean to condition outcome
 */
static inline ConditionOutcome ToOutcome(bool value)
{
   return ConditionOutcome(value ? ConditionResult::MET : ConditionResult::NOT_MET);
}

/**
 * Combinator "all" or "any" (Kleene logic). All children are always evaluated, so that evidence is complete.
 */
class CombinatorCondition : public AssessmentCondition
{
private:
   ObjectArray<AssessmentCondition> m_children;
   ConditionResult m_decisive;   // Result of a child that decides result of combinator: NOT_MET for "all", MET for "any"

public:
   CombinatorCondition(bool all) : m_children(0, 8, Ownership::True)
   {
      m_decisive = all ? ConditionResult::NOT_MET : ConditionResult::MET;
   }

   void add(AssessmentCondition *c) { m_children.add(c); }

   virtual bool checkPlatforms(StringBuffer *error) const override
   {
      for(int i = 0; i < m_children.size(); i++)
         if (!m_children.get(i)->checkPlatforms(error))
            return false;
      return true;
   }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override
   {
      bool decided = false;
      AssessmentReason reason = AssessmentReason::NONE;
      bool unknown = false;
      for(int i = 0; i < m_children.size(); i++)
      {
         ConditionOutcome o = m_children.get(i)->evaluate(subject, evidence);
         if (o.result == m_decisive)
         {
            decided = true;
         }
         else if ((o.result == ConditionResult::UNKNOWN) && !unknown)
         {
            unknown = true;
            reason = o.reason;
         }
      }
      if (decided)
         return ConditionOutcome(m_decisive);
      if (unknown)
         return ConditionOutcome(ConditionResult::UNKNOWN, reason);
      return ConditionOutcome((m_decisive == ConditionResult::MET) ? ConditionResult::NOT_MET : ConditionResult::MET);
   }
};

/**
 * Combinator "not"
 */
class NotCondition : public AssessmentCondition
{
private:
   AssessmentCondition *m_child;

public:
   NotCondition(AssessmentCondition *child) { m_child = child; }
   virtual ~NotCondition() { delete m_child; }

   virtual bool checkPlatforms(StringBuffer *error) const override { return m_child->checkPlatforms(error); }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override
   {
      ConditionOutcome o = m_child->evaluate(subject, evidence);
      if (o.result == ConditionResult::UNKNOWN)
         return o;
      return ToOutcome(o.result == ConditionResult::NOT_MET);
   }
};

/**
 * Comparison operations of leaf conditions
 */
enum class ConditionOperation
{
   EQ,
   NE,
   LT,
   LE,
   GT,
   GE,
   REGEX,
   EXISTS,
   ABSENT
};

/**
 * Operation names
 */
static const struct
{
   const char *name;
   ConditionOperation op;
} s_operations[] =
{
   { "eq", ConditionOperation::EQ },
   { "ne", ConditionOperation::NE },
   { "lt", ConditionOperation::LT },
   { "le", ConditionOperation::LE },
   { "gt", ConditionOperation::GT },
   { "ge", ConditionOperation::GE },
   { "regex", ConditionOperation::REGEX },
   { "exists", ConditionOperation::EXISTS },
   { "absent", ConditionOperation::ABSENT }
};

/**
 * Parse operation name
 */
static bool ParseOperation(json_t *leaf, ConditionOperation *op)
{
   const char *name = json_object_get_string_utf8(leaf, "op", nullptr);
   if (name == nullptr)
      return false;
   for(size_t i = 0; i < sizeof(s_operations) / sizeof(s_operations[0]); i++)
   {
      if (!strcmp(name, s_operations[i].name))
      {
         *op = s_operations[i].op;
         return true;
      }
   }
   return false;
}

/**
 * Leaf condition "firmware": comparison of object's firmware version on given platform with version from condition.
 * Platform is looked up in the registry on every evaluation, because platforms of advisory data can be added,
 * changed or removed by an import after the condition was parsed.
 */
class FirmwareCondition : public AssessmentCondition
{
private:
   String m_platformId;
   ConditionOperation m_op;
   String m_version;

   bool isComparison() const { return (m_op != ConditionOperation::EXISTS) && (m_op != ConditionOperation::ABSENT); }
   ConditionOutcome compare(FirmwareVersionScheme scheme, const wchar_t *version) const;

public:
   FirmwareCondition(const String& platformId, ConditionOperation op, const String& version) : m_platformId(platformId), m_version(version)
   {
      m_op = op;
   }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override;
   virtual bool checkPlatforms(StringBuffer *error) const override;
};

/**
 * Compare firmware version of the object with version from condition
 */
ConditionOutcome FirmwareCondition::compare(FirmwareVersionScheme scheme, const wchar_t *version) const
{
   ConditionOutcome notComparable(ConditionResult::UNKNOWN, AssessmentReason::VERSION_NOT_COMPARABLE);
   if (!IsValidFirmwareVersion(scheme, version) || !IsValidFirmwareVersion(scheme, m_version))
      return notComparable;

   // Scheme without ordering reports different versions as incomparable, but they are still not equal
   if ((scheme == FirmwareVersionScheme::EXACT) && ((m_op == ConditionOperation::EQ) || (m_op == ConditionOperation::NE)))
      return ToOutcome((wcscmp(version, m_version) == 0) == (m_op == ConditionOperation::EQ));

   FirmwareVersionOrder order = CompareFirmwareVersions(scheme, version, m_version);
   if (order == FirmwareVersionOrder::INCOMPARABLE)
      return notComparable;

   switch(m_op)
   {
      case ConditionOperation::EQ:
         return ToOutcome(order == FirmwareVersionOrder::EQUAL);
      case ConditionOperation::NE:
         return ToOutcome(order != FirmwareVersionOrder::EQUAL);
      case ConditionOperation::LT:
         return ToOutcome(order == FirmwareVersionOrder::LESS);
      case ConditionOperation::LE:
         return ToOutcome(order != FirmwareVersionOrder::GREATER);
      case ConditionOperation::GT:
         return ToOutcome(order == FirmwareVersionOrder::GREATER);
      default:
         return ToOutcome(order != FirmwareVersionOrder::LESS);
   }
}

/**
 * Evaluate firmware condition. When object has several firmware entries on the platform (device components),
 * comparison has to hold for all of them.
 */
ConditionOutcome FirmwareCondition::evaluate(const AssessmentSubject& subject, json_t *evidence) const
{
   const FirmwarePlatform *platform = isComparison() ? FindFirmwarePlatform(m_platformId) : nullptr;
   StructArray<FirmwareInfo> firmware = subject.getFirmware();
   int count = 0;
   bool failed = false, unknown = false;
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      if (wcscmp(fw->platform, m_platformId) != 0)
         continue;
      count++;

      json_t *e = json_object();
      json_object_set_new(e, "type", json_string("firmware"));
      json_object_set_new(e, "platform", json_string_w(m_platformId));
      json_object_set_new(e, "componentIndex", json_integer(fw->componentIndex));
      json_object_set_new(e, "version", json_string_w(fw->version));
      if (isComparison())
      {
         ConditionOutcome o = (platform != nullptr) ? compare(platform->scheme, fw->version) : ConditionOutcome(ConditionResult::UNKNOWN, AssessmentReason::UNKNOWN_PLATFORM);
         if (o.result == ConditionResult::NOT_MET)
            failed = true;
         else if (o.result == ConditionResult::UNKNOWN)
            unknown = true;
         json_object_set_new(e, "result", json_string(ConditionResultName(o.result)));
      }
      json_array_append_new(evidence, e);
   }

   ConditionOutcome outcome(ConditionResult::MET);
   if (m_op == ConditionOperation::EXISTS)
      outcome = ToOutcome(count > 0);
   else if (m_op == ConditionOperation::ABSENT)
      outcome = ToOutcome(count == 0);
   else if (count == 0)
      outcome = ConditionOutcome(ConditionResult::UNKNOWN, AssessmentReason::NO_FIRMWARE);
   else if (failed)
      outcome = ConditionOutcome(ConditionResult::NOT_MET);
   else if (unknown)
      outcome = ConditionOutcome(ConditionResult::UNKNOWN, (platform != nullptr) ? AssessmentReason::VERSION_NOT_COMPARABLE : AssessmentReason::UNKNOWN_PLATFORM);

   if (count == 0)
   {
      json_t *e = json_object();
      json_object_set_new(e, "type", json_string("firmware"));
      json_object_set_new(e, "platform", json_string_w(m_platformId));
      json_object_set_new(e, "result", json_string(ConditionResultName(outcome.result)));
      json_array_append_new(evidence, e);
   }
   return outcome;
}

/**
 * Check that platform is known and version is valid for its version scheme
 */
bool FirmwareCondition::checkPlatforms(StringBuffer *error) const
{
   const FirmwarePlatform *platform = FindFirmwarePlatform(m_platformId);
   if (platform == nullptr)
   {
      error->appendFormattedString(L"unknown firmware platform \"%s\"", m_platformId.cstr());
      return false;
   }
   if (isComparison() && !IsValidFirmwareVersion(platform->scheme, m_version))
   {
      error->appendFormattedString(L"\"%s\" is not a valid version for firmware platform \"%s\"", m_version.cstr(), m_platformId.cstr());
      return false;
   }
   return true;
}

/**
 * Compiled regular expression
 */
class Regex
{
private:
   PCREW *m_code;

public:
   Regex(PCREW *code) { m_code = code; }
   ~Regex() { _pcre_free_w(m_code); }

   bool match(const wchar_t *text) const
   {
      int ovector[30];
      return _pcre_exec_w(m_code, nullptr, reinterpret_cast<const PCRE_WCHAR*>(text), static_cast<int>(wcslen(text)), 0, 0, ovector, 30) >= 0;
   }

   static Regex *compile(const wchar_t *expression)
   {
      const char *errptr;
      int erroffset;
      PCREW *code = _pcre_compile_w(reinterpret_cast<const PCRE_WCHAR*>(expression), PCRE_COMMON_FLAGS_W, &errptr, &erroffset, nullptr);
      return (code != nullptr) ? new Regex(code) : nullptr;
   }
};

/**
 * Leaf condition "attribute"
 */
class AttributeCondition : public AssessmentCondition
{
private:
   MutableString m_name;
   ConditionOperation m_op;
   MutableString m_value;
   Regex *m_regex;

public:
   AttributeCondition(const String& name, ConditionOperation op, const String& value, Regex *regex) : m_name(name), m_value(value)
   {
      m_op = op;
      m_regex = regex;
   }

   virtual ~AttributeCondition() { delete m_regex; }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override;
};

/**
 * Evaluate attribute condition. Attribute that is not set is not equal to anything and does not match anything.
 */
ConditionOutcome AttributeCondition::evaluate(const AssessmentSubject& subject, json_t *evidence) const
{
   StringBuffer value;
   AttributeState state = subject.getAttribute(m_name, &value);

   ConditionOutcome outcome(ConditionResult::UNKNOWN, AssessmentReason::ATTRIBUTE_NOT_AVAILABLE);
   if (state != AttributeState::UNKNOWN)
   {
      bool present = (state == AttributeState::PRESENT);
      switch(m_op)
      {
         case ConditionOperation::EXISTS:
            outcome = ToOutcome(present);
            break;
         case ConditionOperation::ABSENT:
            outcome = ToOutcome(!present);
            break;
         case ConditionOperation::EQ:
            outcome = ToOutcome(present && (wcscmp(value, m_value) == 0));
            break;
         case ConditionOperation::NE:
            outcome = ToOutcome(!present || (wcscmp(value, m_value) != 0));
            break;
         default:
            outcome = ToOutcome(present && m_regex->match(value));
            break;
      }
   }

   json_t *e = json_object();
   json_object_set_new(e, "type", json_string("attribute"));
   json_object_set_new(e, "name", json_string_w(m_name));
   if (state == AttributeState::PRESENT)
      json_object_set_new(e, "value", json_string_w(value));
   json_object_set_new(e, "result", json_string(ConditionResultName(outcome.result)));
   json_array_append_new(evidence, e);
   return outcome;
}

/**
 * Get configuration dialect of the object: dialect of platform of its main firmware
 */
ConfigDialect GetConfigDialect(const AssessmentSubject& subject)
{
   StructArray<FirmwareInfo> firmware = subject.getFirmware();
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      if ((fw->role == FirmwareRole::MAIN) && (fw->componentIndex == -1))
      {
         const FirmwarePlatform *platform = FindFirmwarePlatform(fw->platform);
         return (platform != nullptr) ? platform->configDialect : ConfigDialect::NONE;
      }
   }
   return ConfigDialect::NONE;
}

/**
 * Get latest stored configuration of the subject, parsed according to its configuration dialect
 */
const PreparedConfiguration& AssessmentSubject::getPreparedConfiguration(ConfigSource source) const
{
   PreparedConfiguration& configuration = m_configurations[(source == ConfigSource::RUNNING) ? 0 : 1];
   if (!configuration.loaded)
   {
      ConfigSnapshot snapshot;
      configuration.state = getConfiguration(source, &snapshot);
      configuration.backupId = snapshot.backupId;
      configuration.timestamp = snapshot.timestamp;
      if (configuration.state == ConfigState::AVAILABLE)
      {
         configuration.dialect = GetConfigDialect(*this);
         if (configuration.dialect != ConfigDialect::NONE)
            ParseDeviceConfiguration(configuration.dialect, snapshot.text, &configuration.lines);
      }
      configuration.loaded = true;
   }
   return configuration;
}

/**
 * Leaf condition "config": presence of a line in stored device configuration, optionally within a block
 */
class ConfigCondition : public AssessmentCondition
{
private:
   ConfigSource m_source;
   ObjectArray<Regex> m_block;   // Expressions for lines opening enclosing blocks, outermost first
   Regex *m_line;
   bool m_present;

   bool isInBlock(const ParsedConfig& config, int index) const;

public:
   ConfigCondition(ConfigSource source, Regex *line, bool present) : m_block(0, 8, Ownership::True)
   {
      m_source = source;
      m_line = line;
      m_present = present;
   }

   virtual ~ConfigCondition() { delete m_line; }

   void addBlock(Regex *regex) { m_block.add(regex); }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override;
};

/**
 * Check if line is within requested block: lines opening its enclosing blocks, taken from outermost to innermost,
 * contain matches for all block expressions in order. Other blocks may be in between.
 */
bool ConfigCondition::isInBlock(const ParsedConfig& config, int index) const
{
   IntegerArray<int32_t> ancestors(16, 16);
   for(int p = config.parent(index); p != -1; p = config.parent(p))
      ancestors.add(p);

   int next = 0;
   for(int i = ancestors.size() - 1; (i >= 0) && (next < m_block.size()); i--)
   {
      if (m_block.get(next)->match(config.text(ancestors.get(i))))
         next++;
   }
   return next == m_block.size();
}

/**
 * Evaluate configuration condition
 */
ConditionOutcome ConfigCondition::evaluate(const AssessmentSubject& subject, json_t *evidence) const
{
   json_t *e = json_object();
   json_object_set_new(e, "type", json_string("config"));
   json_object_set_new(e, "source", json_string((m_source == ConfigSource::RUNNING) ? "running" : "startup"));

   ConditionOutcome outcome(ConditionResult::UNKNOWN, AssessmentReason::NO_BACKUP);
   const PreparedConfiguration& configuration = subject.getPreparedConfiguration(m_source);
   if (configuration.state != ConfigState::NO_BACKUP)
   {
      json_object_set_new(e, "backupId", json_integer(configuration.backupId));
      json_object_set_new(e, "backupTime", json_time_string(configuration.timestamp));
   }

   if (configuration.state == ConfigState::BINARY)
   {
      outcome.reason = AssessmentReason::BINARY_BACKUP;
   }
   else if (configuration.state == ConfigState::AVAILABLE)
   {
      if (configuration.dialect == ConfigDialect::NONE)
      {
         outcome.reason = AssessmentReason::NO_CONFIG_DIALECT;
      }
      else if ((m_block.size() > 0) && ((configuration.dialect == ConfigDialect::JUNOS) || (configuration.dialect == ConfigDialect::FLAT)))
      {
         outcome.reason = AssessmentReason::BLOCK_NOT_SUPPORTED;
      }
      else
      {
         const ParsedConfig& config = configuration.lines;
         int found = -1;
         for(int i = 0; (i < config.size()) && (found == -1); i++)
         {
            if (m_line->match(config.text(i)) && ((m_block.size() == 0) || isInBlock(config, i)))
               found = i;
         }
         if (found != -1)
            json_object_set_new(e, "line", json_string_w(config.text(found)));
         outcome = ToOutcome((found != -1) == m_present);
      }
   }

   json_object_set_new(e, "result", json_string(ConditionResultName(outcome.result)));
   json_array_append_new(evidence, e);
   return outcome;
}

/**
 * Parse "config" leaf
 */
static AssessmentCondition *ParseConfigCondition(json_t *leaf, StringBuffer *error)
{
   if (!json_is_object(leaf))
   {
      error->append(L"\"config\" condition is not an object");
      return nullptr;
   }

   ConfigSource source = ConfigSource::RUNNING;
   json_t *sourceName = json_object_get(leaf, "source");
   if (sourceName != nullptr)
   {
      if (json_is_string(sourceName) && !strcmp(json_string_value(sourceName), "startup"))
      {
         source = ConfigSource::STARTUP;
      }
      else if (!json_is_string(sourceName) || (strcmp(json_string_value(sourceName), "running") != 0))
      {
         error->append(L"invalid source in \"config\" condition");
         return nullptr;
      }
   }

   json_t *present = json_object_get(leaf, "present");
   if ((present != nullptr) && !json_is_boolean(present))
   {
      error->append(L"\"present\" in \"config\" condition is not a boolean");
      return nullptr;
   }

   if (!json_is_string(json_object_get(leaf, "line")))
   {
      error->append(L"missing line expression in \"config\" condition");
      return nullptr;
   }
   String lineExpression = json_object_get_string(leaf, "line", L"");
   Regex *line = Regex::compile(lineExpression);
   if (line == nullptr)
   {
      error->appendFormattedString(L"invalid regular expression \"%s\" in \"config\" condition", lineExpression.cstr());
      return nullptr;
   }

   ConfigCondition *condition = new ConfigCondition(source, line, (present == nullptr) || json_is_true(present));
   json_t *block = json_object_get(leaf, "block");
   if (block != nullptr)
   {
      if (!json_is_array(block) || (json_array_size(block) == 0))
      {
         error->append(L"\"block\" in \"config\" condition must be a non-empty array of regular expressions");
         delete condition;
         return nullptr;
      }
      size_t i;
      json_t *element;
      json_array_foreach(block, i, element)
      {
         Regex *regex = json_is_string(element) ? Regex::compile(String(json_string_value(element), "utf8")) : nullptr;
         if (regex == nullptr)
         {
            error->append(L"invalid block expression in \"config\" condition");
            delete condition;
            return nullptr;
         }
         condition->addBlock(regex);
      }
   }
   return condition;
}

/**
 * Leaf condition "nxsl": result of library script executed for the object
 */
class ScriptCondition : public AssessmentCondition
{
private:
   MutableString m_script;

public:
   ScriptCondition(const String& script) : m_script(script) { }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override;
};

/**
 * Evaluate script condition
 */
ConditionOutcome ScriptCondition::evaluate(const AssessmentSubject& subject, json_t *evidence) const
{
   StringBuffer errorText;
   ConditionOutcome outcome(ConditionResult::UNKNOWN, AssessmentReason::SCRIPT_ERROR);
   switch(subject.runScript(m_script, &errorText))
   {
      case ScriptOutcome::RETURNED_TRUE:
         outcome = ConditionOutcome(ConditionResult::MET);
         break;
      case ScriptOutcome::RETURNED_FALSE:
         outcome = ConditionOutcome(ConditionResult::NOT_MET);
         break;
      case ScriptOutcome::NO_RESULT:
         outcome.reason = AssessmentReason::SCRIPT_NO_RESULT;
         break;
      case ScriptOutcome::TIMEOUT:
         outcome.reason = AssessmentReason::SCRIPT_TIMEOUT;
         break;
      default:
         break;
   }

   json_t *e = json_object();
   json_object_set_new(e, "type", json_string("nxsl"));
   json_object_set_new(e, "script", json_string_w(m_script));
   if (!errorText.isEmpty())
      json_object_set_new(e, "error", json_string_w(errorText));
   json_object_set_new(e, "result", json_string(ConditionResultName(outcome.result)));
   json_array_append_new(evidence, e);
   return outcome;
}

/**
 * Parse "firmware" leaf
 */
static AssessmentCondition *ParseFirmwareCondition(json_t *leaf, StringBuffer *error)
{
   if (!json_is_object(leaf))
   {
      error->append(L"\"firmware\" condition is not an object");
      return nullptr;
   }

   // Platform is not looked up here: see AssessmentCondition::checkPlatforms
   String platformId = json_object_get_string(leaf, "platform", L"");
   if (platformId.isEmpty() || (platformId.length() >= 64))
   {
      error->append(L"missing or invalid firmware platform in \"firmware\" condition");
      return nullptr;
   }

   ConditionOperation op;
   if (!ParseOperation(leaf, &op) || (op == ConditionOperation::REGEX))
   {
      error->append(L"missing or invalid operation in \"firmware\" condition");
      return nullptr;
   }

   String version = json_object_get_string(leaf, "version", L"");
   if ((op != ConditionOperation::EXISTS) && (op != ConditionOperation::ABSENT) && version.isEmpty())
   {
      error->append(L"missing version in \"firmware\" condition");
      return nullptr;
   }

   return new FirmwareCondition(platformId, op, version);
}

/**
 * Parse "attribute" leaf
 */
static AssessmentCondition *ParseAttributeCondition(json_t *leaf, StringBuffer *error)
{
   if (!json_is_object(leaf))
   {
      error->append(L"\"attribute\" condition is not an object");
      return nullptr;
   }

   String name = json_object_get_string(leaf, "name", L"");
   if (name.isEmpty())
   {
      error->append(L"missing attribute name in \"attribute\" condition");
      return nullptr;
   }

   ConditionOperation op;
   if (!ParseOperation(leaf, &op) || ((op != ConditionOperation::EQ) && (op != ConditionOperation::NE) &&
       (op != ConditionOperation::REGEX) && (op != ConditionOperation::EXISTS) && (op != ConditionOperation::ABSENT)))
   {
      error->append(L"missing or invalid operation in \"attribute\" condition");
      return nullptr;
   }

   bool valueRequired = (op != ConditionOperation::EXISTS) && (op != ConditionOperation::ABSENT);
   if (valueRequired && !json_is_string(json_object_get(leaf, "value")))
   {
      error->appendFormattedString(L"missing value in condition on attribute \"%s\"", name.cstr());
      return nullptr;
   }
   String value = json_object_get_string(leaf, "value", L"");

   Regex *regex = nullptr;
   if (op == ConditionOperation::REGEX)
   {
      regex = Regex::compile(value);
      if (regex == nullptr)
      {
         error->appendFormattedString(L"invalid regular expression \"%s\" in condition on attribute \"%s\"", value.cstr(), name.cstr());
         return nullptr;
      }
   }

   return new AttributeCondition(name, op, value, regex);
}

/**
 * Parse condition definition. Returns nullptr and sets error text if definition is not valid.
 */
AssessmentCondition *AssessmentCondition::parse(json_t *definition, bool allowScripts, StringBuffer *error)
{
   if (!json_is_object(definition) || (json_object_size(definition) != 1))
   {
      error->append(L"condition must be an object with single element");
      return nullptr;
   }

   const char *type = json_object_iter_key(json_object_iter(definition));
   json_t *body = json_object_get(definition, type);

   if (!strcmp(type, "all") || !strcmp(type, "any"))
   {
      if (!json_is_array(body) || (json_array_size(body) == 0))
      {
         error->appendFormattedString(L"\"%hs\" must be a non-empty array of conditions", type);
         return nullptr;
      }
      CombinatorCondition *combinator = new CombinatorCondition(type[1] == 'l');
      size_t i;
      json_t *element;
      json_array_foreach(body, i, element)
      {
         AssessmentCondition *child = parse(element, allowScripts, error);
         if (child == nullptr)
         {
            delete combinator;
            return nullptr;
         }
         combinator->add(child);
      }
      return combinator;
   }

   if (!strcmp(type, "not"))
   {
      AssessmentCondition *child = parse(body, allowScripts, error);
      return (child != nullptr) ? new NotCondition(child) : nullptr;
   }

   if (!strcmp(type, "firmware"))
      return ParseFirmwareCondition(body, error);

   if (!strcmp(type, "attribute"))
      return ParseAttributeCondition(body, error);

   if (!strcmp(type, "config"))
      return ParseConfigCondition(body, error);

   if (!strcmp(type, "nxsl"))
   {
      if (!allowScripts)
      {
         error->append(L"\"nxsl\" condition is not allowed here");
         return nullptr;
      }
      if (!json_is_string(body) || (*json_string_value(body) == 0))
      {
         error->append(L"\"nxsl\" condition must be a name of library script");
         return nullptr;
      }
      return new ScriptCondition(String(json_string_value(body), "utf8"));
   }

   error->appendFormattedString(L"unknown condition type \"%hs\"", type);
   return nullptr;
}
