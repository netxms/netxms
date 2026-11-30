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
 * Leaf condition "firmware": comparison of object's firmware version on given platform with version from condition
 */
class FirmwareCondition : public AssessmentCondition
{
private:
   const FirmwarePlatform *m_platform;
   ConditionOperation m_op;
   MutableString m_version;

   ConditionOutcome compare(const wchar_t *version) const;

public:
   FirmwareCondition(const FirmwarePlatform *platform, ConditionOperation op, const String& version) : m_version(version)
   {
      m_platform = platform;
      m_op = op;
   }

   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const override;
};

/**
 * Compare firmware version of the object with version from condition
 */
ConditionOutcome FirmwareCondition::compare(const wchar_t *version) const
{
   ConditionOutcome notComparable(ConditionResult::UNKNOWN, AssessmentReason::VERSION_NOT_COMPARABLE);
   if (!IsValidFirmwareVersion(m_platform->scheme, version))
      return notComparable;

   // Scheme without ordering reports different versions as incomparable, but they are still not equal
   if ((m_platform->scheme == FirmwareVersionScheme::EXACT) && ((m_op == ConditionOperation::EQ) || (m_op == ConditionOperation::NE)))
      return ToOutcome((wcscmp(version, m_version) == 0) == (m_op == ConditionOperation::EQ));

   FirmwareVersionOrder order = CompareFirmwareVersions(m_platform->scheme, version, m_version);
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
   StructArray<FirmwareInfo> firmware = subject.getFirmware();
   int count = 0;
   bool failed = false, unknown = false;
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      if (wcscmp(fw->platform, m_platform->id) != 0)
         continue;
      count++;

      json_t *e = json_object();
      json_object_set_new(e, "type", json_string("firmware"));
      json_object_set_new(e, "platform", json_string_w(m_platform->id));
      json_object_set_new(e, "componentIndex", json_integer(fw->componentIndex));
      json_object_set_new(e, "version", json_string_w(fw->version));
      if ((m_op != ConditionOperation::EXISTS) && (m_op != ConditionOperation::ABSENT))
      {
         ConditionOutcome o = compare(fw->version);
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
      outcome = ConditionOutcome(ConditionResult::UNKNOWN, AssessmentReason::VERSION_NOT_COMPARABLE);

   if (count == 0)
   {
      json_t *e = json_object();
      json_object_set_new(e, "type", json_string("firmware"));
      json_object_set_new(e, "platform", json_string_w(m_platform->id));
      json_object_set_new(e, "result", json_string(ConditionResultName(outcome.result)));
      json_array_append_new(evidence, e);
   }
   return outcome;
}

/**
 * Leaf condition "attribute"
 */
class AttributeCondition : public AssessmentCondition
{
private:
   MutableString m_name;
   ConditionOperation m_op;
   MutableString m_value;
   PCREW *m_regex;

public:
   AttributeCondition(const String& name, ConditionOperation op, const String& value, PCREW *regex) : m_name(name), m_value(value)
   {
      m_op = op;
      m_regex = regex;
   }

   virtual ~AttributeCondition()
   {
      if (m_regex != nullptr)
         _pcre_free_w(m_regex);
   }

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
         {
            int ovector[30];
            outcome = ToOutcome(present &&
               (_pcre_exec_w(m_regex, nullptr, reinterpret_cast<const PCRE_WCHAR*>(value.cstr()), static_cast<int>(value.length()), 0, 0, ovector, 30) >= 0));
            break;
         }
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
 * Parse "firmware" leaf
 */
static AssessmentCondition *ParseFirmwareCondition(json_t *leaf, StringBuffer *error)
{
   if (!json_is_object(leaf))
   {
      error->append(L"\"firmware\" condition is not an object");
      return nullptr;
   }

   String platformId = json_object_get_string(leaf, "platform", L"");
   const FirmwarePlatform *platform = FindFirmwarePlatform(platformId);
   if (platform == nullptr)
   {
      error->appendFormattedString(L"unknown firmware platform \"%s\"", platformId.cstr());
      return nullptr;
   }

   ConditionOperation op;
   if (!ParseOperation(leaf, &op) || (op == ConditionOperation::REGEX))
   {
      error->append(L"missing or invalid operation in \"firmware\" condition");
      return nullptr;
   }

   String version = json_object_get_string(leaf, "version", L"");
   if ((op != ConditionOperation::EXISTS) && (op != ConditionOperation::ABSENT) && !IsValidFirmwareVersion(platform->scheme, version))
   {
      error->appendFormattedString(L"\"%s\" is not a valid version for firmware platform \"%s\"", version.cstr(), platformId.cstr());
      return nullptr;
   }

   return new FirmwareCondition(platform, op, version);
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

   PCREW *regex = nullptr;
   if (op == ConditionOperation::REGEX)
   {
      const char *errptr;
      int erroffset;
      regex = _pcre_compile_w(reinterpret_cast<const PCRE_WCHAR*>(value.cstr()), PCRE_COMMON_FLAGS_W, &errptr, &erroffset, nullptr);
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
AssessmentCondition *AssessmentCondition::parse(json_t *definition, StringBuffer *error)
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
         AssessmentCondition *child = parse(element, error);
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
      AssessmentCondition *child = parse(body, error);
      return (child != nullptr) ? new NotCondition(child) : nullptr;
   }

   if (!strcmp(type, "firmware"))
      return ParseFirmwareCondition(body, error);

   if (!strcmp(type, "attribute"))
      return ParseAttributeCondition(body, error);

   error->appendFormattedString(L"unknown condition type \"%hs\"", type);
   return nullptr;
}
