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
** File: evaluator.h
**
**/

#ifndef _assess_evaluator_h_
#define _assess_evaluator_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <nddrv.h>

/**
 * This header and evaluator.cpp are shared by the module and by the unit test that does not link server core,
 * so they depend on libnetxms and libnxsrv only. Everything the evaluator needs to know about the assessed
 * object comes through AssessmentSubject.
 */

/**
 * Result of condition evaluation (three-valued logic)
 */
enum class ConditionResult
{
   NOT_MET = 0,
   MET = 1,
   UNKNOWN = 2
};

/**
 * Reason for condition result being unknown. Values are stored in database (assess_findings.reason),
 * so existing codes cannot be changed.
 */
enum class AssessmentReason
{
   NONE = 0,
   NO_FIRMWARE = 1,                 // Object has no firmware entry on platform named in condition
   VERSION_NOT_COMPARABLE = 2,      // Version scheme does not define order for versions being compared
   ATTRIBUTE_NOT_AVAILABLE = 3,     // Value of attribute is not known for the object
   NO_BACKUP = 4,                   // Object has no stored configuration from requested source
   BINARY_BACKUP = 5,               // Stored configuration is binary
   NO_CONFIG_DIALECT = 6,           // Configuration dialect of the object is not known
   BLOCK_NOT_SUPPORTED = 7,         // Condition is restricted to a block, but configuration dialect has no blocks
   SCRIPT_ERROR = 8,                // Script cannot be found, compiled or executed
   SCRIPT_NO_RESULT = 9,            // Script returned null
   SCRIPT_TIMEOUT = 10,             // Script execution was stopped on timeout
   NO_RULE = 11,                    // Vulnerability depends on feature or configuration of the device and there is no rule to check that
   RULE_NOT_SUPPORTED = 12,         // Advisory rule has condition that this server cannot evaluate
   UNKNOWN_PLATFORM = 13            // Firmware platform named in condition is not known to the server, so versions cannot be compared
};

/**
 * State of object attribute
 */
enum class AttributeState
{
   PRESENT,    // Attribute is set, value is provided
   ABSENT,     // Attribute is known to be not set
   UNKNOWN     // Attribute cannot be determined for this object
};

/**
 * Source of device configuration
 */
enum class ConfigSource
{
   RUNNING,
   STARTUP
};

/**
 * State of stored device configuration
 */
enum class ConfigState
{
   AVAILABLE,
   NO_BACKUP,
   BINARY
};

/**
 * Stored device configuration (text is set only when configuration is available)
 */
struct ConfigSnapshot
{
   int64_t backupId;
   time_t timestamp;
   StringBuffer text;

   ConfigSnapshot()
   {
      backupId = 0;
      timestamp = 0;
   }
};

/**
 * Outcome of script execution
 */
enum class ScriptOutcome
{
   RETURNED_TRUE,
   RETURNED_FALSE,
   NO_RESULT,     // Script returned null
   FAILED,        // Script cannot be found, compiled or executed
   TIMEOUT
};

/**
 * Device configuration as lines and blocks. Lines have no leading and trailing whitespace; each line refers
 * to the line that opens the block it belongs to.
 */
class ParsedConfig
{
private:
   StringList m_lines;
   IntegerArray<int32_t> m_parents;

public:
   ParsedConfig() : m_parents(0, 256) { }

   int add(const wchar_t *text, size_t length, int parent);

   int size() const { return m_lines.size(); }
   const wchar_t *text(int index) const { return m_lines.get(index); }
   int parent(int index) const { return m_parents.get(index); }   // -1 for top level line
};

/**
 * Condition evaluation outcome
 */
struct ConditionOutcome
{
   ConditionResult result;
   AssessmentReason reason;   // Set only when result is UNKNOWN

   ConditionOutcome(ConditionResult _result, AssessmentReason _reason = AssessmentReason::NONE)
   {
      result = _result;
      reason = _reason;
   }
};

/**
 * Stored device configuration of an assessment subject, prepared for evaluation of conditions
 */
struct PreparedConfiguration
{
   bool loaded;
   ConfigState state;
   int64_t backupId;       // Backup ID and time are set unless there is no backup
   time_t timestamp;
   ConfigDialect dialect;
   ParsedConfig lines;     // Filled only when configuration is available and its dialect is known

   PreparedConfiguration()
   {
      loaded = false;
      state = ConfigState::NO_BACKUP;
      backupId = 0;
      timestamp = 0;
      dialect = ConfigDialect::NONE;
   }
};

/**
 * Data source for evaluation of conditions against single object. Subject is created for one evaluation of
 * the object and is used by one thread: stored configuration is read and parsed once for its lifetime.
 */
class AssessmentSubject
{
private:
   mutable PreparedConfiguration m_configurations[2];   // Running and startup configuration

public:
   virtual ~AssessmentSubject() { }

   /**
    * Get latest stored configuration of the object, parsed according to configuration dialect of the object.
    * Many conditions can refer to configuration within one evaluation, so it is read and parsed only once.
    */
   const PreparedConfiguration& getPreparedConfiguration(ConfigSource source) const;

   /**
    * Get firmware running on the object
    */
   virtual StructArray<FirmwareInfo> getFirmware() const = 0;

   /**
    * Get attribute by name as it is written in condition (productCode, capability:<name>, customAttribute:<name>, ...).
    * Value is set only when attribute is present.
    */
   virtual AttributeState getAttribute(const wchar_t *name, StringBuffer *value) const = 0;

   /**
    * Get latest stored configuration of the object. Backup ID and time are set unless there is no backup.
    */
   virtual ConfigState getConfiguration(ConfigSource source, ConfigSnapshot *snapshot) const = 0;

   /**
    * Run library script with the object as $object. Error text is set when script has failed.
    */
   virtual ScriptOutcome runScript(const wchar_t *name, StringBuffer *errorText) const = 0;

   /**
    * Check if object is direct or nested child of given container
    */
   virtual bool isWithinContainer(uint32_t containerId) const = 0;
};

/**
 * Condition: tree of combinators over leaf conditions, built from JSON definition
 */
class AssessmentCondition
{
public:
   virtual ~AssessmentCondition() { }

   /**
    * Evaluate condition. Evidence (JSON array) gets one element for every leaf condition evaluated.
    */
   virtual ConditionOutcome evaluate(const AssessmentSubject& subject, json_t *evidence) const = 0;

   /**
    * Check that firmware platforms the condition refers to are known to the server and that versions are valid for
    * their version schemes. Parsing accepts any platform ID, so that stored definitions are loaded whatever platforms
    * are known at that moment (platforms of advisory data come and go with imports); definitions made by users are
    * checked with this method before they are accepted.
    */
   virtual bool checkPlatforms(StringBuffer *error) const { return true; }

   /**
    * Parse condition definition. Leaf "nxsl" is accepted only if scripts are allowed: definitions that come from
    * signed bundles cannot refer to executable code.
    */
   static AssessmentCondition *parse(json_t *definition, bool allowScripts, StringBuffer *error);
};

/**
 * Selection of objects: tree of combinators over leaf selectors, built from JSON definition.
 * Selection is two-valued: what cannot be determined for the object does not match.
 */
class AssessmentSelection
{
public:
   virtual ~AssessmentSelection() { }

   virtual bool matches(const AssessmentSubject& subject) const = 0;

   /**
    * Check that firmware platforms the selection refers to are known to the server (see
    * AssessmentCondition::checkPlatforms)
    */
   virtual bool checkPlatforms(StringBuffer *error) const { return true; }

   static AssessmentSelection *parse(json_t *definition, StringBuffer *error);
};

/**
 * Lowest and highest severity of policy (same values as event severity)
 */
#define POLICY_SEVERITY_NORMAL     0
#define POLICY_SEVERITY_CRITICAL   4

/**
 * Maximum length of policy ID
 */
#define MAX_POLICY_ID_LENGTH       128

/**
 * Policy definition: what the policy requires and which kinds of objects it makes sense for
 */
class PolicyDefinition
{
private:
   MutableString m_id;
   int32_t m_revision;
   MutableString m_title;
   int m_severity;
   AssessmentSelection *m_appliesTo;   // nullptr if policy is applicable to any object
   AssessmentCondition *m_check;
   json_t *m_json;

   PolicyDefinition();

public:
   ~PolicyDefinition();

   const wchar_t *getId() const { return m_id; }
   int32_t getRevision() const { return m_revision; }
   const wchar_t *getTitle() const { return m_title; }
   int getSeverity() const { return m_severity; }
   json_t *getJson() const { return m_json; }

   bool isApplicable(const AssessmentSubject& subject) const { return (m_appliesTo == nullptr) || m_appliesTo->matches(subject); }
   ConditionOutcome check(const AssessmentSubject& subject, json_t *evidence) const { return m_check->evaluate(subject, evidence); }
   bool checkPlatforms(StringBuffer *error) const { return ((m_appliesTo == nullptr) || m_appliesTo->checkPlatforms(error)) && m_check->checkPlatforms(error); }

   static PolicyDefinition *parse(json_t *definition, StringBuffer *error);
};

const char *PolicySeverityName(int severity);
int PolicySeverityFromName(const char *name);

ConfigDialect GetConfigDialect(const AssessmentSubject& subject);
void ParseDeviceConfiguration(ConfigDialect dialect, const wchar_t *text, ParsedConfig *config);

const char *ConditionResultName(ConditionResult result);
const char *AssessmentReasonName(AssessmentReason reason);

#endif
