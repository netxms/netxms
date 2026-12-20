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
** File: policy.cpp
**
**/

#include "evaluator.h"

/**
 * Policy severity names
 */
static const char *s_severityNames[] = { "normal", "warning", "minor", "major", "critical" };

/**
 * Get name of policy severity
 */
const char *PolicySeverityName(int severity)
{
   return ((severity >= POLICY_SEVERITY_NORMAL) && (severity <= POLICY_SEVERITY_CRITICAL)) ? s_severityNames[severity] : "unknown";
}

/**
 * Get policy severity by name. Returns -1 if name is not valid.
 */
int PolicySeverityFromName(const char *name)
{
   for(int i = POLICY_SEVERITY_NORMAL; i <= POLICY_SEVERITY_CRITICAL; i++)
   {
      if (!strcmp(s_severityNames[i], name))
         return i;
   }
   return -1;
}

/**
 * Selection combinator "all" or "any"
 */
class CombinatorSelection : public AssessmentSelection
{
private:
   ObjectArray<AssessmentSelection> m_children;
   bool m_all;

public:
   CombinatorSelection(bool all) : m_children(0, 8, Ownership::True)
   {
      m_all = all;
   }

   void add(AssessmentSelection *s) { m_children.add(s); }

   virtual bool checkPlatforms(StringBuffer *error) const override
   {
      for(int i = 0; i < m_children.size(); i++)
         if (!m_children.get(i)->checkPlatforms(error))
            return false;
      return true;
   }

   virtual bool matches(const AssessmentSubject& subject) const override
   {
      for(int i = 0; i < m_children.size(); i++)
      {
         if (m_children.get(i)->matches(subject) != m_all)
            return !m_all;
      }
      return m_all;
   }
};

/**
 * Selection combinator "not"
 */
class NotSelection : public AssessmentSelection
{
private:
   AssessmentSelection *m_child;

public:
   NotSelection(AssessmentSelection *child) { m_child = child; }
   virtual ~NotSelection() { delete m_child; }

   virtual bool matches(const AssessmentSubject& subject) const override { return !m_child->matches(subject); }
   virtual bool checkPlatforms(StringBuffer *error) const override { return m_child->checkPlatforms(error); }
};

/**
 * Selector "platform": object has firmware entry on any of listed platforms. Platforms are not looked up when
 * selection is parsed (see AssessmentSelection::checkPlatforms); platform that is not known selects nothing.
 */
class PlatformSelection : public AssessmentSelection
{
private:
   StringList m_platforms;

public:
   void add(const wchar_t *platform) { m_platforms.add(platform); }

   virtual bool matches(const AssessmentSubject& subject) const override
   {
      StructArray<FirmwareInfo> firmware = subject.getFirmware();
      for(int i = 0; i < firmware.size(); i++)
      {
         if (m_platforms.contains(firmware.get(i)->platform))
            return true;
      }
      return false;
   }

   virtual bool checkPlatforms(StringBuffer *error) const override
   {
      for(int i = 0; i < m_platforms.size(); i++)
      {
         if (FindFirmwarePlatform(m_platforms.get(i)) == nullptr)
         {
            error->appendFormattedString(L"unknown firmware platform \"%s\"", m_platforms.get(i));
            return false;
         }
      }
      return true;
   }
};

/**
 * Selector "attribute": same as attribute condition, with unknown result treated as no match
 */
class AttributeSelection : public AssessmentSelection
{
private:
   AssessmentCondition *m_condition;

public:
   AttributeSelection(AssessmentCondition *condition) { m_condition = condition; }
   virtual ~AttributeSelection() { delete m_condition; }

   virtual bool matches(const AssessmentSubject& subject) const override
   {
      json_t *evidence = json_array();
      ConditionOutcome outcome = m_condition->evaluate(subject, evidence);
      json_decref(evidence);
      return outcome.result == ConditionResult::MET;
   }
};

/**
 * Selector "container": object is direct or nested child of the container
 */
class ContainerSelection : public AssessmentSelection
{
private:
   uint32_t m_containerId;

public:
   ContainerSelection(uint32_t containerId) { m_containerId = containerId; }

   virtual bool matches(const AssessmentSubject& subject) const override { return subject.isWithinContainer(m_containerId); }
};

/**
 * Selector "filter_script": library script returning true for selected objects
 */
class ScriptSelection : public AssessmentSelection
{
private:
   MutableString m_script;

public:
   ScriptSelection(const String& script) : m_script(script) { }

   virtual bool matches(const AssessmentSubject& subject) const override
   {
      StringBuffer errorText;
      return subject.runScript(m_script, &errorText) == ScriptOutcome::RETURNED_TRUE;
   }
};

/**
 * Parse selection definition. Returns nullptr and sets error text if definition is not valid.
 */
AssessmentSelection *AssessmentSelection::parse(json_t *definition, StringBuffer *error)
{
   if (!json_is_object(definition) || (json_object_size(definition) != 1))
   {
      error->append(L"selection must be an object with single element");
      return nullptr;
   }

   const char *type = json_object_iter_key(json_object_iter(definition));
   json_t *body = json_object_get(definition, type);

   if (!strcmp(type, "all") || !strcmp(type, "any"))
   {
      if (!json_is_array(body) || (json_array_size(body) == 0))
      {
         error->appendFormattedString(L"\"%hs\" must be a non-empty array of selections", type);
         return nullptr;
      }
      CombinatorSelection *combinator = new CombinatorSelection(type[1] == 'l');
      size_t i;
      json_t *element;
      json_array_foreach(body, i, element)
      {
         AssessmentSelection *child = parse(element, error);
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
      AssessmentSelection *child = parse(body, error);
      return (child != nullptr) ? new NotSelection(child) : nullptr;
   }

   if (!strcmp(type, "platform"))
   {
      if (!json_is_array(body) || (json_array_size(body) == 0))
      {
         error->append(L"\"platform\" must be a non-empty array of firmware platform IDs");
         return nullptr;
      }
      PlatformSelection *selection = new PlatformSelection();
      size_t i;
      json_t *element;
      json_array_foreach(body, i, element)
      {
         String platform(json_is_string(element) ? json_string_value(element) : "", "utf8");
         if (platform.isEmpty() || (platform.length() >= 64))
         {
            error->append(L"\"platform\" must be a non-empty array of firmware platform IDs");
            delete selection;
            return nullptr;
         }
         selection->add(platform);
      }
      return selection;
   }

   if (!strcmp(type, "attribute"))
   {
      AssessmentCondition *condition = AssessmentCondition::parse(definition, false, error);
      return (condition != nullptr) ? new AttributeSelection(condition) : nullptr;
   }

   if (!strcmp(type, "container"))
   {
      if (!json_is_integer(body) || (json_integer_value(body) <= 0) || (json_integer_value(body) > 0xFFFFFFFFLL))
      {
         error->append(L"\"container\" must be an object ID");
         return nullptr;
      }
      return new ContainerSelection(static_cast<uint32_t>(json_integer_value(body)));
   }

   if (!strcmp(type, "filter_script"))
   {
      if (!json_is_string(body) || (*json_string_value(body) == 0))
      {
         error->append(L"\"filter_script\" must be a name of library script");
         return nullptr;
      }
      return new ScriptSelection(String(json_string_value(body), "utf8"));
   }

   error->appendFormattedString(L"unknown selection type \"%hs\"", type);
   return nullptr;
}

/**
 * Policy definition constructor
 */
PolicyDefinition::PolicyDefinition()
{
   m_revision = 0;
   m_severity = POLICY_SEVERITY_NORMAL;
   m_appliesTo = nullptr;
   m_check = nullptr;
   m_json = nullptr;
}

/**
 * Policy definition destructor
 */
PolicyDefinition::~PolicyDefinition()
{
   delete m_appliesTo;
   delete m_check;
   json_decref(m_json);
}

/**
 * Check that optional element of JSON object is a string
 */
static bool IsOptionalString(json_t *object, const char *name)
{
   json_t *value = json_object_get(object, name);
   return (value == nullptr) || json_is_string(value);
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
 * Check if policy ID is valid: ASCII letters, digits, dot, underscore, colon and hyphen
 */
static bool IsValidPolicyId(const char *id)
{
   size_t length = strlen(id);
   if ((length == 0) || (length >= MAX_POLICY_ID_LENGTH))
      return false;
   for(const char *p = id; *p != 0; p++)
   {
      if (!(((*p >= 'a') && (*p <= 'z')) || ((*p >= 'A') && (*p <= 'Z')) || ((*p >= '0') && (*p <= '9')) || (strchr("._:-", *p) != nullptr)))
         return false;
   }
   return true;
}

/**
 * Parse policy definition. Returns nullptr and sets error text if definition is not valid.
 */
PolicyDefinition *PolicyDefinition::parse(json_t *definition, StringBuffer *error)
{
   if (!json_is_object(definition))
   {
      error->append(L"policy definition must be an object");
      return nullptr;
   }

   const char *id = json_object_get_string_utf8(definition, "policy_id", "");
   if (!IsValidPolicyId(id))
   {
      error->append(L"missing or invalid policy ID");
      return nullptr;
   }

   json_t *revision = json_object_get(definition, "rev");
   if (!json_is_integer(revision) || (json_integer_value(revision) <= 0) || (json_integer_value(revision) > 0x7FFFFFFF))
   {
      error->append(L"missing or invalid policy revision");
      return nullptr;
   }

   const char *title = json_object_get_string_utf8(definition, "title", "");
   if (*title == 0)
   {
      error->append(L"missing policy title");
      return nullptr;
   }

   int severity = PolicySeverityFromName(json_object_get_string_utf8(definition, "severity", ""));
   if (severity == -1)
   {
      error->append(L"missing or invalid policy severity");
      return nullptr;
   }

   json_t *remediation = json_object_get(definition, "remediation");
   if (!IsOptionalString(definition, "description") || !IsOptionalStringArray(definition, "tags") ||
       ((remediation != nullptr) && (!json_is_object(remediation) || !IsOptionalString(remediation, "summary") || !IsOptionalStringArray(remediation, "links"))))
   {
      error->append(L"invalid description, tags or remediation in policy definition");
      return nullptr;
   }

   PolicyDefinition *policy = new PolicyDefinition();
   policy->m_id = String(id, "utf8");
   policy->m_revision = static_cast<int32_t>(json_integer_value(revision));
   policy->m_title = String(title, "utf8");
   policy->m_severity = severity;

   json_t *appliesTo = json_object_get(definition, "applies_to");
   if (appliesTo != nullptr)
   {
      policy->m_appliesTo = AssessmentSelection::parse(appliesTo, error);
      if (policy->m_appliesTo == nullptr)
      {
         delete policy;
         return nullptr;
      }
   }

   json_t *check = json_object_get(definition, "check");
   if (check == nullptr)
      error->append(L"missing check in policy definition");
   else
      policy->m_check = AssessmentCondition::parse(check, true, error);
   if (policy->m_check == nullptr)
   {
      delete policy;
      return nullptr;
   }

   policy->m_json = json_deep_copy(definition);   // policy is shared between threads, document of the caller is not
   return policy;
}
