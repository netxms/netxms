/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published
** by the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: nxai.h
**
**/

#ifndef _nxai_h_
#define _nxai_h_

#include <unordered_map>
#include <unordered_set>
#include <atomic>

#define AI_ASSISTANT_COMPONENT   L"AI-ASSISTANT"

/**
 * Result of AI tool call: text returned to the caller and failure indicator. Tool handler reports success by
 * returning text (implicit conversion from string) and failure by returning AIToolResult::error(text).
 * Call is failed when tool could not do what was asked (invalid arguments, object not found, access denied,
 * backend failure, refused action). Empty result set, negative outcome of a check, or failure of some (but not
 * all) elements within bulk operation is not a failure of the call.
 */
struct AIToolResult
{
   std::string text;
   bool failed;

   AIToolResult(std::string text, bool failed = false) : text(std::move(text)), failed(failed) { }
   AIToolResult(const char *text) : text(text), failed(false) { }

   static AIToolResult error(std::string text)
   {
      return AIToolResult(std::move(text), true);
   }
};

/**
 * AI tool handler
 */
typedef std::function<AIToolResult(json_t*, uint32_t)> AIToolHandler;

/**
 * AI tool flags
 */
#define AI_TOOL_READ_ONLY     0x0001   // Tool does not modify server, object, or device state
#define AI_TOOL_DESTRUCTIVE   0x0002   // Tool may delete data or perform an action that cannot be undone
#define AI_TOOL_NOT_FOR_MCP   0x0004   // Tool is used only by AI assistant, tasks, or operator and is not exposed to MCP clients

/**
 * AI tool descriptor
 */
struct AITool
{
   /**
    * Tool parameter descriptor. Type names follow JSON schema: "string", "integer", "number", "boolean", "array", "object".
    * For "array" parameters itemType gives the type of array elements. Nested to avoid clash with agent-side AITool::Parameter.
    */
   struct Parameter
   {
      std::string name;
      std::string description;
      std::string type;
      std::string itemType;

      Parameter(const char *name, const char *description, const char *type = "string", const char *itemType = "string")
         : name(name), description(description), type(type), itemType(itemType)
      {
      }
   };

   std::string name;
   std::string description;
   std::vector<Parameter> parameters;
   AIToolHandler handler;
   uint32_t flags;  // AI_TOOL_* flags

   AITool(const std::string& name, const std::string& description,
      const std::vector<Parameter>& parameters, AIToolHandler handler, uint32_t flags = 0)
      : name(name), description(description), parameters(parameters), handler(handler), flags(flags)
   {
   }
};

/**
 * Set of AI tools
 */
typedef std::unordered_map<std::string, shared_ptr<AITool>> AIToolSet;

/**
 * AI task state
 */
enum class AITaskState
{
   SCHEDULED = 0,
   RUNNING = 1,
   COMPLETED = 2,
   FAILED = 3
};

/**
 * Confirmation type for binary questions
 */
enum class ConfirmationType
{
   APPROVE_REJECT = 0,
   YES_NO = 1,
   CONFIRM_CANCEL = 2
};

/**
 * Pending question for user interaction
 */
struct PendingQuestion
{
   uint64_t id;
   bool isMultipleChoice;
   ConfirmationType confirmationType;
   std::string text;
   std::string context;
   StringList options;
   time_t expiresAt;
   Condition responseReceived;
   bool responded;
   bool positiveResponse;
   int selectedOption;

   PendingQuestion() : responseReceived(false)
   {
      id = 0;
      isMultipleChoice = false;
      confirmationType = ConfirmationType::APPROVE_REJECT;
      expiresAt = 0;
      responded = false;
      positiveResponse = false;
      selectedOption = -1;
   }
};

/**
 * AI task
 */
class AITask
{
private:
   uint32_t m_id;
   uint32_t m_userId;
   mutable Mutex m_mutex;
   std::string m_prompt;
   time_t m_lastExecutionTime;
   time_t m_nextExecutionTime;
   std::string m_memento;
   StringBuffer m_explanation;
   String m_description;
   AITaskState m_state;
   uint32_t m_runCount;

   // Runtime state (not persisted), protected by AI task list lock
   bool m_executing;

   void logExecution();   // must be called from executing thread with task lock released
   void clearExecutingState();

public:
   AITask(const wchar_t *descripion, uint32_t userId, const wchar_t *prompt);
   AITask(DB_RESULT hResult, int row);

   void execute();

   uint32_t getId() const { return m_id; }
   uint32_t getUserId() const { return m_userId; }
   const wchar_t *getDescription() const { return m_description.cstr(); }
   std::string getPrompt() const { return GetAttributeWithLock(m_prompt, m_mutex); }
   AITaskState getState() const { return m_state; }
   time_t getLastExecutionTime() const { return m_lastExecutionTime; }
   time_t getNextExecutionTime() const { return m_nextExecutionTime; }
   uint32_t getRunCount() const { return m_runCount; }
   String getExplanation() const { return GetAttributeWithLock<String>(m_explanation, m_mutex); }
   bool isExecuting() const { return m_executing; }
   void setExecuting() { m_executing = true; }

   void saveToDatabase() const;
   void deleteFromDatabase();

   json_t *toJson() const;

   void setNextExecutionTime(time_t t);
};

#define AI_OPERATOR_COMPONENT   L"AI-OPERATOR"

/**
 * AI operator observation state
 */
enum class AIObservationState
{
   NEW = 0,
   ACKNOWLEDGED = 1,
   DISMISSED = 2
};

/**
 * Action applied when a standing check fires
 */
enum class AICheckAction
{
   WAKE = 0,      // Queue an out-of-schedule cycle of the owning instance
   OBSERVE = 1    // Record an observation directly, without LLM involvement
};

/**
 * Standing check verdict
 */
enum class AICheckVerdict
{
   NONE = 0,      // Check was never run
   QUIET = 1,
   FIRED = 2,
   FAILED = 3     // Script returned an unexpected value or failed at runtime
};

/**
 * Result of a single standing check run. Text fields are UTF-8.
 */
struct AICheckResult
{
   AICheckVerdict verdict;
   std::string title;
   int severity;
   std::string details;
   std::string error;   // Set when verdict is FAILED

   AICheckResult() : verdict(AICheckVerdict::QUIET), severity(SEVERITY_WARNING)
   {
   }
};

/**
 * State transition decided after a standing check run
 */
enum class AICheckTransition
{
   NONE = 0,            // Nothing to do (verdict recorded)
   SUPPRESSED = 1,      // Fired on the edge but inside cooldown - action deferred, previous verdict kept
   CLEAR = 2,           // Fired -> quiet
   FIRE_EDGE = 3,       // Quiet -> fired
   FIRE_RENOTIFY = 4,   // Still fired and renotify interval elapsed
   FAILURE = 5          // Script error
};

class NXSL_Value;

/**
 * Evaluate value returned by a standing check script: null, false, 0, and empty string are quiet;
 * a string or a hash { title, severity, details } fires; anything else is a check error.
 */
AICheckResult NXCORE_EXPORTABLE EvaluateAICheckResult(NXSL_Value *value, const wchar_t *checkName);

/**
 * Decide state transition for a standing check given its previous verdict and the current run result
 */
AICheckTransition NXCORE_EXPORTABLE EvaluateAICheckTransition(AICheckVerdict previous, time_t lastFire, time_t now,
   uint32_t cooldown, uint32_t renotifyInterval, AICheckVerdict current);

/**
 * AI operator standing check - NXSL script run by the scheduler without LLM involvement.
 * All fields are protected by the owning instance's lock; the script itself runs outside the lock.
 */
class NXCORE_EXPORTABLE AIOperatorCheck
{
private:
   uint32_t m_id;
   uint32_t m_instanceId;
   wchar_t m_name[64];
   MutableString m_description;
   bool m_enabled;
   bool m_locked;             // Set by a human; the model cannot modify or delete a locked check
   bool m_createdByModel;
   std::string m_source;      // NXSL source (UTF-8)
   uint32_t m_interval;       // Seconds between runs
   uint32_t m_objectId;       // Object bound as $object (0 = none)
   AICheckAction m_action;
   uint32_t m_cooldown;       // Minimum seconds between two action applications
   uint32_t m_renotifyInterval;  // Re-apply action while still fired (0 = only on the quiet->fired edge)
   time_t m_lastRun;
   AICheckVerdict m_lastVerdict;
   time_t m_lastFire;
   std::string m_lastPayload; // JSON (UTF-8) of the last fired result
   uint32_t m_consecutiveErrors;
   uint32_t m_runCount;
   time_t m_creationTime;
   time_t m_modificationTime;

   // Runtime state (not persisted)
   shared_ptr<NXSL_Program> m_program;  // Compiled at create/modify/load; null if compilation failed
   MutableString m_compileError;
   bool m_running;


public:
   AIOperatorCheck(uint32_t instanceId, bool createdByModel);
   AIOperatorCheck(DB_RESULT hResult, int row);

   uint32_t getId() const { return m_id; }
   uint32_t getInstanceId() const { return m_instanceId; }
   const wchar_t *getName() const { return m_name; }
   bool isEnabled() const { return m_enabled; }
   bool isLocked() const { return m_locked; }
   bool isCreatedByModel() const { return m_createdByModel; }
   uint32_t getInterval() const { return m_interval; }
   uint32_t getObjectId() const { return m_objectId; }
   AICheckAction getAction() const { return m_action; }
   uint32_t getCooldown() const { return m_cooldown; }
   uint32_t getRenotifyInterval() const { return m_renotifyInterval; }
   time_t getLastRun() const { return m_lastRun; }
   AICheckVerdict getLastVerdict() const { return m_lastVerdict; }
   time_t getLastFire() const { return m_lastFire; }
   uint32_t getConsecutiveErrors() const { return m_consecutiveErrors; }
   const shared_ptr<NXSL_Program>& getProgram() const { return m_program; }
   const String& getCompileError() const { return m_compileError; }
   bool isRunning() const { return m_running; }

   bool isDue(time_t now) const { return m_enabled && !m_running && (m_lastRun + static_cast<time_t>(m_interval) <= now); }
   void setRunning(bool running) { m_running = running; }
   void setEnabled(bool enabled) { m_enabled = enabled; m_modificationTime = time(nullptr); }

   /**
    * Record outcome of a run. Returns true if persistent state changed and the check should be saved.
    */
   bool recordRun(time_t now, const AICheckResult& result, AICheckTransition transition);

   uint32_t modifyFromJSON(json_t *config, bool byModel, uint32_t ownerUserId, MutableString *errorText);

   bool saveToDatabase() const;
   void deleteFromDatabase();

   // Serialization reads mutable string members, so it must be called with the owning instance's lock held
   json_t *toJson() const;
   json_t *toPromptJson() const;
   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
};

/**
 * Pending interrupt raised by a fired standing check with "wake" action
 */
struct AIOperatorInterrupt
{
   uint32_t checkId;
   std::string checkName;   // UTF-8
   std::string payload;     // JSON (UTF-8)
   time_t timestamp;
};

/**
 * AI operator instance - perpetual adaptive monitoring loop
 */
class NXCORE_EXPORTABLE AIOperatorInstance
{
private:
   uint32_t m_id;
   mutable Mutex m_mutex;
   wchar_t m_name[64];
   MutableString m_description;
   uint32_t m_ownerUserId;    // Account the instance executes as; bounds tool calls and check scripts
   bool m_enabled;
   std::string m_scopeFilter;
   char m_modelSlot[64];
   uint32_t m_minInterval;    // Minimum interval between executions in seconds
   uint32_t m_maxInterval;    // Maximum interval between executions in seconds
   uint32_t m_dailyTokenBudget;  // Daily LLM token budget (0 = unlimited)
   int64_t m_tokensUsed;         // Tokens used within current usage day
   uint32_t m_usageDay;          // Day number (UTC) the usage counter applies to
   std::string m_personaPrompt;
   wchar_t m_currentFocus[256];
   std::string m_watchList;
   std::string m_memento;
   uint32_t m_observationRetentionDays;  // 0 = server default
   uint32_t m_observationMaxRecords;     // 0 = server default
   std::string m_instructions;   // Standing instructions authored by the model (UTF-8)
   bool m_instructionsLocked;    // Set by a human; model updates are ignored while set
   time_t m_lastExecutionTime;
   time_t m_nextExecutionTime;
   uint32_t m_cycle;
   time_t m_creationTime;
   time_t m_modificationTime;

   // Runtime state (not persisted)
   bool m_executing;    // protected by instance list lock
   int m_consecutiveFailures;
   StringBuffer m_lastExplanation;
   SharedObjectArray<AIOperatorCheck> m_checks;
   std::vector<AIOperatorInterrupt> m_pendingInterrupts;
   bool m_interruptPending;   // mirrors !m_pendingInterrupts.empty() for lock-free scheduler checks

   bool processResponse(const char *response, time_t now);
   void handleFailure(const char *error, time_t now);
   void logExecution(wchar_t status, uint32_t durationMs, int64_t inputTokens, int64_t outputTokens, const wchar_t *explanation);
   void clearExecutingState();
   bool saveToDatabase() const;   // must be called with instance lock held
   size_t setInstructions(const char *text, time_t now);  // must be called with instance lock held; returns number of bytes kept if text was truncated, 0 otherwise
   int findCheckIndex(uint32_t checkId) const;   // must be called with instance lock held
   void appendChecksToPrompt(std::string& prompt) const;   // must be called with instance lock held

public:
   AIOperatorInstance(const wchar_t *name, uint32_t ownerUserId);
   AIOperatorInstance(DB_RESULT hResult, int row);

   void execute();

   uint32_t getId() const { return m_id; }
   const wchar_t *getName() const { return m_name; }
   uint32_t getOwnerUserId() const { return m_ownerUserId; }
   bool isEnabled() const { return m_enabled; }
   bool isExecuting() const { return m_executing; }
   void setExecuting() { m_executing = true; }
   time_t getNextExecutionTime() const { return m_nextExecutionTime; }
   time_t getLastExecutionTime() const { return m_lastExecutionTime; }
   uint32_t getCycle() const { return m_cycle; }
   int64_t getTokensUsedToday() const { return m_tokensUsed; }
   uint32_t getObservationRetentionDays() const { return m_observationRetentionDays; }
   uint32_t getObservationMaxRecords() const { return m_observationMaxRecords; }
   uint32_t getMinInterval() const { return m_minInterval; }
   uint32_t getMaxInterval() const { return m_maxInterval; }
   uint32_t getDailyTokenBudget() const { return m_dailyTokenBudget; }
   int getConsecutiveFailures() const { return m_consecutiveFailures; }
   time_t getCreationTime() const { return m_creationTime; }
   time_t getModificationTime() const { return m_modificationTime; }
   String getDescription() const { return GetAttributeWithLock<String>(m_description, m_mutex); }
   std::string getScopeFilter() const { return GetAttributeWithLock(m_scopeFilter, m_mutex); }
   std::string getModelSlot() const { LockGuard lockGuard(m_mutex); return std::string(m_modelSlot); }
   std::string getPersonaPrompt() const { return GetAttributeWithLock(m_personaPrompt, m_mutex); }
   String getCurrentFocus() const { LockGuard lockGuard(m_mutex); return String(m_currentFocus); }
   std::string getWatchList() const { return GetAttributeWithLock(m_watchList, m_mutex); }
   std::string getMemento() const { return GetAttributeWithLock(m_memento, m_mutex); }
   String getLastExplanation() const { return GetAttributeWithLock<String>(m_lastExplanation, m_mutex); }
   std::string getInstructions() const { return GetAttributeWithLock(m_instructions, m_mutex); }
   bool isInstructionsLocked() const { return m_instructionsLocked; }
   bool hasPendingInterrupts() const { return m_interruptPending; }

   uint32_t modifyFromJSON(json_t *config, uint32_t userId);
   void setEnabled(bool enabled);
   void resetMemento();

   // Standing checks
   uint32_t createCheck(json_t *config, bool byModel, uint32_t *checkId, MutableString *errorText);
   uint32_t modifyCheck(uint32_t checkId, json_t *config, bool byModel, MutableString *errorText);
   uint32_t deleteCheck(uint32_t checkId, bool byModel);
   json_t *getCheckAsJson(uint32_t checkId) const;   // returns nullptr if check does not exist
   json_t *getChecksAsJson() const;
   void fillCheckListMessage(NXCPMessage *msg) const;
   int getCheckCount(int *enabledCount) const;
   void loadCheck(const shared_ptr<AIOperatorCheck>& check) { m_checks.add(check); }  // startup only, no locking
   void collectDueChecks(time_t now, std::vector<shared_ptr<AIOperatorCheck>> *checks);
   void dropPendingInterrupts();
   void runCheck(shared_ptr<AIOperatorCheck> check);

   void deleteFromDatabase();

   json_t *toJson() const;
   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
};

/**
 * Initialize AI operator subsystem
 */
void InitAIOperators();

/**
 * Create AI operator instance from JSON configuration. Instance ID is returned via instanceId.
 * Owner defaults to the out-of-band AI operator account unless "ownerUserId" is given in configuration.
 * User (userId) on whose behalf instance is created can select as owner only own account or the default
 * AI operator account, unless holding the right to manage users (RCC_ACCESS_DENIED otherwise).
 */
uint32_t NXCORE_EXPORTABLE CreateAIOperatorInstance(json_t *config, uint32_t userId, uint32_t *instanceId);

/**
 * Modify AI operator instance from JSON configuration on behalf of given user. User can manage only instances
 * whose owner the user could select when creating an instance (the user or AI operator account; any owner with
 * "manage users" right). Owner change is subject to the same restrictions. When RCC_ACCESS_DENIED is returned,
 * ownerChangeDenied (when provided) is set to true if user can manage the instance but cannot select requested owner.
 */
uint32_t NXCORE_EXPORTABLE ModifyAIOperatorInstance(uint32_t instanceId, json_t *config, uint32_t userId, bool *ownerChangeDenied = nullptr);

/**
 * Delete AI operator instance on behalf of given user (also deletes its observations, standing checks, and instructions history)
 */
uint32_t NXCORE_EXPORTABLE DeleteAIOperatorInstance(uint32_t instanceId, uint32_t userId);

/**
 * Reset AI operator instance accumulated state (memento, focus, watch list, cycle counter) on behalf of given user
 */
uint32_t NXCORE_EXPORTABLE ResetAIOperatorInstanceMemento(uint32_t instanceId, uint32_t userId);

/**
 * Get AI operator instance by ID
 */
shared_ptr<AIOperatorInstance> NXCORE_EXPORTABLE GetAIOperatorInstance(uint32_t instanceId);

/**
 * Get all AI operator instances
 */
unique_ptr<SharedObjectArray<AIOperatorInstance>> NXCORE_EXPORTABLE GetAIOperatorInstances();

/**
 * Get all AI operator instances as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAIOperatorInstancesAsJson();

/**
 * Fill NXCP message with all AI operator instances
 */
void FillAIOperatorListMessage(NXCPMessage *msg);

/**
 * Create standing check for AI operator instance on behalf of given user. Check ID is returned via checkId; on compilation
 * failure or validation error a diagnostic message is returned via errorText (when provided).
 */
uint32_t NXCORE_EXPORTABLE CreateAIOperatorCheck(uint32_t instanceId, json_t *config, uint32_t userId, uint32_t *checkId, MutableString *errorText);

/**
 * Modify standing check of AI operator instance on behalf of given user
 */
uint32_t NXCORE_EXPORTABLE ModifyAIOperatorCheck(uint32_t instanceId, uint32_t checkId, json_t *config, uint32_t userId, MutableString *errorText);

/**
 * Delete standing check of AI operator instance on behalf of given user
 */
uint32_t NXCORE_EXPORTABLE DeleteAIOperatorCheck(uint32_t instanceId, uint32_t checkId, uint32_t userId);

/**
 * Get standing check of AI operator instance as JSON object (caller must call json_decref on result).
 * Returns nullptr if instance or check does not exist.
 */
json_t NXCORE_EXPORTABLE *GetAIOperatorCheckAsJson(uint32_t instanceId, uint32_t checkId);

/**
 * Get standing checks of AI operator instance as JSON array (caller must call json_decref on result).
 * Returns nullptr if instance does not exist.
 */
json_t NXCORE_EXPORTABLE *GetAIOperatorChecksAsJson(uint32_t instanceId);

/**
 * Fill NXCP message with standing checks of AI operator instance
 */
uint32_t FillAIOperatorCheckListMessage(uint32_t instanceId, NXCPMessage *msg);

/**
 * Get standing instructions history of AI operator instance as JSON array (caller must call json_decref on result).
 * Returns nullptr if instance does not exist.
 */
json_t NXCORE_EXPORTABLE *GetAIOperatorInstructionsHistoryAsJson(uint32_t instanceId);

/**
 * Fill NXCP message with standing instructions history of AI operator instance
 */
uint32_t FillAIOperatorInstructionsHistoryMessage(uint32_t instanceId, NXCPMessage *msg);

/**
 * Update AI operator observation state (acknowledge/dismiss)
 */
uint32_t NXCORE_EXPORTABLE UpdateAIOperatorObservationState(int64_t observationId, AIObservationState state, uint32_t userId, uint32_t *sourceObjectId = nullptr);

/**
 * Housekeeping for AI operator observations (retention time and per-instance record cap)
 */
void CleanAIOperatorObservations(DB_HANDLE hdb, time_t cycleStartTime);

/**
 * Print AI operator instances to server console
 */
void ShowAIOperators(ServerConsole *console);

/**
 * AI memory scope
 */
enum class AIMemoryScope
{
   ENVIRONMENT = 0,  // facts about the monitored environment as a whole (scope ID is 0)
   USER = 1,         // notes about a user (scope ID is user ID)
   OBJECT = 2        // notes about an object (scope ID is object ID)
};

/**
 * Origin of a chat, recorded as provenance of memory entries written by the model
 */
enum class AIChatOrigin : char
{
   CHAT = 'C',         // interactive chat, chat bot session, or one-shot request
   AI_TASK = 'T',      // AI task execution
   AI_OPERATOR = 'O'   // AI operator instance cycle
};

/**
 * Get symbolic name of chat origin code for external representation (returns "unknown" for unrecognized code)
 */
static inline const char *AIChatOriginName(char origin)
{
   switch(origin)
   {
      case static_cast<char>(AIChatOrigin::CHAT):
         return "chat";
      case static_cast<char>(AIChatOrigin::AI_TASK):
         return "task";
      case static_cast<char>(AIChatOrigin::AI_OPERATOR):
         return "operator";
   }
   return "unknown";
}

/**
 * Source type of memory entry written by human
 */
#define AI_MEMORY_SOURCE_HUMAN   'H'

/**
 * AI memory entry. Title and content are UTF-8. Entries published in the memory store are immutable: a modification
 * creates an updated copy and replaces the stored entry, so references obtained from the store stay valid without locking.
 */
class NXCORE_EXPORTABLE AIMemoryEntry
{
private:
   uint32_t m_id;
   AIMemoryScope m_scope;
   uint32_t m_scopeId;
   std::string m_title;
   std::string m_content;
   bool m_createdByModel;
   uint32_t m_sourceUserId;
   char m_sourceType;
   uint32_t m_sourceId;
   time_t m_createdAt;
   time_t m_updatedAt;
   bool m_locked;

public:
   AIMemoryEntry(uint32_t id, AIMemoryScope scope, uint32_t scopeId, const char *title, const char *content,
      bool createdByModel, uint32_t sourceUserId, char sourceType, uint32_t sourceId, time_t now);
   AIMemoryEntry(DB_RESULT hResult, int row);

   uint32_t getId() const { return m_id; }
   AIMemoryScope getScope() const { return m_scope; }
   uint32_t getScopeId() const { return m_scopeId; }
   const std::string& getTitle() const { return m_title; }
   const std::string& getContent() const { return m_content; }
   bool isCreatedByModel() const { return m_createdByModel; }
   uint32_t getSourceUserId() const { return m_sourceUserId; }
   char getSourceType() const { return m_sourceType; }
   uint32_t getSourceId() const { return m_sourceId; }
   time_t getCreatedAt() const { return m_createdAt; }
   time_t getUpdatedAt() const { return m_updatedAt; }
   bool isLocked() const { return m_locked; }

   void update(const char *title, const char *content, time_t now);
   void setLocked(bool locked) { m_locked = locked; }

   bool insertIntoDatabase(DB_HANDLE hdb) const;
   bool updateInDatabase(DB_HANDLE hdb) const;

   json_t *toJson() const;
   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
};

/**
 * Initialize AI memory store (loads entries, registers memory tools)
 */
void InitAIMemory();

/**
 * Create memory entry. For model-originated writes (byModel) the content is checked by the prompt injection guard,
 * provenance is taken from the current chat, and the locked flag is ignored. Entry ID is returned via entryId;
 * a human-readable reason is returned via errorText (when provided) on validation or guard failure.
 */
uint32_t NXCORE_EXPORTABLE CreateAIMemoryEntry(AIMemoryScope scope, uint32_t scopeId, const char *title, const char *content,
   bool locked, bool byModel, uint32_t userId, uint32_t *entryId, std::string *errorText = nullptr);

/**
 * Modify memory entry. Recognized fields in changes: "title", "content", "locked" (locked is ignored for model-originated writes).
 */
uint32_t NXCORE_EXPORTABLE ModifyAIMemoryEntry(uint32_t entryId, json_t *changes, bool byModel, uint32_t userId, std::string *errorText = nullptr);

/**
 * Delete memory entry
 */
uint32_t NXCORE_EXPORTABLE DeleteAIMemoryEntry(uint32_t entryId, bool byModel, uint32_t userId);

/**
 * Delete all memory entries of given scope (called when user or object is deleted). Database rows are deleted using
 * given handle so that the caller's transaction covers them. Returns false on database failure.
 */
bool DeleteAIMemoryForScope(DB_HANDLE hdb, AIMemoryScope scope, uint32_t scopeId);

/**
 * Parse scope name ("environment", "user", "object"; case-insensitive). Returns false if name is not recognized.
 */
bool NXCORE_EXPORTABLE AIMemoryScopeFromName(const char *name, AIMemoryScope *scope);

/**
 * Get memory entry by ID without access check
 */
shared_ptr<AIMemoryEntry> NXCORE_EXPORTABLE GetAIMemoryEntry(uint32_t entryId);

/**
 * Check if given user can read given memory entry
 */
bool NXCORE_EXPORTABLE CanReadAIMemoryEntry(const AIMemoryEntry& entry, uint32_t userId);

/**
 * Get all memory entries readable by given user as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAIMemoryEntriesAsJson(uint32_t userId);

/**
 * Get memory entries of given scope readable by given user as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAIMemoryEntriesAsJson(uint32_t userId, AIMemoryScope scope, uint32_t scopeId);

/**
 * Fill NXCP message with all memory entries readable by given user
 */
void FillAIMemoryListMessage(NXCPMessage *msg, uint32_t userId);

/**
 * Build system prompt block with memory entries of given scope (empty string if there are no entries)
 */
std::string BuildAIMemoryPromptBlock(AIMemoryScope scope, uint32_t scopeId);

/**
 * Get system prompt describing persistent memory and memory tools
 */
const char *GetAIMemoryPrompt();

/**
 * Format memory entries into system prompt block: most recently updated entries first, total size limited
 * to maxSize bytes (0 = unlimited; UTF-8 sequences are never split). Returns empty string for empty list.
 */
std::string NXCORE_EXPORTABLE FormatAIMemoryPromptBlock(const std::vector<shared_ptr<AIMemoryEntry>>& entries, size_t maxSize, const char *tag, const char *intro);

/**
 * Print memory entries to server console
 */
void ShowAIMemory(ServerConsole *console);

#undef ERROR

/**
 * Async request state for WebAPI
 */
enum class AsyncRequestState
{
   IDLE = 0,
   PROCESSING = 1,
   COMPLETED = 2,
   ERROR = 3
};

/**
 * LLM context window usage by chat
 */
struct AIContextUsage
{
   int64_t tokens;   // tokens occupied in context by last LLM call (input + output of that call), 0 if no calls were made yet
   int32_t window;   // context window size of provider that served last call (0 if unknown)

   AIContextUsage()
   {
      tokens = 0;
      window = 0;
   }

   void fillMessage(NXCPMessage *msg) const
   {
      if (tokens > 0)
      {
         msg->setField(VID_AI_CONTEXT_TOKENS, tokens);
         msg->setField(VID_AI_CONTEXT_WINDOW, window);
      }
   }

   json_t *toJson() const
   {
      if (tokens == 0)
         return json_null();
      json_t *json = json_object();
      json_object_set_new(json, "tokens", json_integer(tokens));
      json_object_set_new(json, "window", (window > 0) ? json_integer(window) : json_null());
      return json;
   }
};

/**
 * Kind of message in chat history (stored as ASCII digit in ai_chat_messages.message_kind)
 */
enum class AIChatMessageKind : char
{
   PROMPT = 0,    // prompt entered by user
   ANSWER = 1,    // final answer of the model
   TOOL = 2,      // model message with tool calls, or tool result
   INTERNAL = 3   // message added by server (request context, notices)
};

/**
 * Metadata of single message in chat history
 */
struct AIChatMessageInfo
{
   time_t timestamp;
   AIChatMessageKind kind;

   AIChatMessageInfo(time_t _timestamp, AIChatMessageKind _kind)
   {
      timestamp = _timestamp;
      kind = _kind;
   }
};

/**
 * Summary of saved chat
 */
struct NXCORE_EXPORTABLE AIChatSummary
{
   uint32_t id;
   uint32_t incidentId;
   bool pinned;
   time_t creationTime;
   time_t lastUpdateTime;
   AIContextUsage contextUsage;
   wchar_t title[256];

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
};

/**
 * Message of saved chat as shown to user (prompts and final answers)
 */
struct AIChatHistoryMessage
{
   time_t timestamp;
   bool prompt;
   std::string text;

   AIChatHistoryMessage(time_t _timestamp, bool _prompt, const char *_text) : text(_text)
   {
      timestamp = _timestamp;
      prompt = _prompt;
   }
};

/**
 * Chat flags (stored in ai_chats.flags)
 */
#define AI_CHAT_VISUALIZATIONS   0x0001   // visualization output is enabled

/**
 * Chat with AI assistant
 */
class NXCORE_EXPORTABLE Chat
{
private:
   uint32_t m_id;
   uint32_t m_userId;
   uint32_t m_boundIncidentId;  // ID of bound incident (0 if not bound)
   Mutex m_mutex;
   json_t *m_messages;
   std::string m_systemPrompt;
   AIToolSet m_tools;
   json_t *m_toolDeclarations;
   time_t m_creationTime;
   time_t m_lastUpdateTime;
   PendingQuestion *m_pendingQuestion;
   Mutex m_questionMutex;
   std::function<void (const PendingQuestion&)> m_questionListener;
   AsyncRequestState m_asyncState;
   char *m_asyncResult;
   char *m_asyncErrorMessage;
   const char *m_currentTool;
   AIContextUsage m_contextUsage;   // protected by m_asyncMutex
   Mutex m_asyncMutex;
   std::string m_lastError;
   bool m_isInteractive;
   char m_slot[32];  // Provider slot (e.g., "interactive", "background", "fast", "analytical")
   AIChatOrigin m_origin;
   uint32_t m_originId;   // task or operator instance ID; chat ID for AIChatOrigin::CHAT
   std::atomic<bool> m_cancelled;   // set from another thread to stop request processing at next step

   // Persistence (history is saved to database after each request); members below are protected by m_mutex
   // unless noted otherwise
   bool m_persistent;              // chat is saved to database
   bool m_stored;                  // chat record exists in database
   bool m_deleted;                 // chat was deleted and must not be saved again (protected by m_storageMutex)
   Mutex m_storageMutex;           // serializes database writes with deletion
   uint32_t m_flags;               // AI_CHAT_* flags
   size_t m_storedMessageCount;    // number of elements of m_messages already saved to database
   std::vector<AIChatMessageInfo> m_messageInfo;   // metadata for each element of m_messages
   std::vector<std::string> m_loadedSkills;        // skills loaded into this chat, in load order
   std::string m_systemPromptAdditions;            // system prompt parts added at run time that cannot be rebuilt (prompt injection guard warnings)

   Chat(uint32_t id, NetObj *context, json_t *eventData, uint32_t userId, const char *systemPrompt, bool isInteractive, bool enableTools);

   void addMessage(const char *role, const char *content, AIChatMessageKind kind = AIChatMessageKind::INTERNAL)
   {
      if (!strcmp(role, "system"))
      {
         if (!m_systemPrompt.empty())
            m_systemPrompt.append("\n\n");
         m_systemPrompt.append(content);
         nxlog_debug_tag(L"ai.chat", 8, L"Appended system prompt to chat (length=%d)", static_cast<int>(m_systemPrompt.length()));
      }
      else
      {
         json_t *message = json_object();
         json_object_set_new(message, "role", json_string(role));
         json_object_set_new(message, "content", json_string(content));
         appendMessage(message, kind);
         nxlog_debug_tag(L"ai.chat", 8, L"Added message to chat: role=\"%hs\", content=\"%hs\"", role, content);
      }
   }

   /**
    * Append message to history (takes ownership of the reference)
    */
   void appendMessage(json_t *message, AIChatMessageKind kind)
   {
      json_array_append_new(m_messages, message);
      m_messageInfo.emplace_back(time(nullptr), kind);
   }

   char *processRequest(const char *prompt, const char *context);
   void saveToDatabase();
   void restoreHistory(DB_HANDLE hdb);

   void initializeTools();
   AIToolResult callTool(const char *name, json_t *arguments);
   AIToolResult loadSkill(const char *skillName);
   AIToolResult runWorkers(json_t *workers);

public:
   Chat(NetObj *context = nullptr, json_t *eventData = nullptr, uint32_t userId = 0, const char *systemPrompt = nullptr, bool isInteractive = true, bool enableTools = true);
   ~Chat();

   static shared_ptr<Chat> load(uint32_t chatId, uint32_t userId, uint32_t *rcc);
   static bool deleteFromDatabase(DB_HANDLE hdb, uint32_t chatId);

   uint32_t getId() const { return m_id; }
   uint32_t getUserId() const { return m_userId; }
   uint32_t getBoundIncidentId() const { return m_boundIncidentId; }
   bool isInteractive() const { return m_isInteractive; }
   const char *getSlot() const { return m_slot; }
   void setSlot(const char *slot) { strlcpy(m_slot, slot, sizeof(m_slot)); }
   AIChatOrigin getOrigin() const { return m_origin; }
   uint32_t getOriginId() const { return m_originId; }
   void setOrigin(AIChatOrigin origin, uint32_t originId) { m_origin = origin; m_originId = originId; }

   /**
    * Enable saving of chat history to database. Must be called before first request.
    */
   void enablePersistence() { m_persistent = true; }
   bool isPersistent() const { return m_persistent; }
   bool isStored() const { return m_stored; }   // advisory, read without lock

   void markDeleted();

   /**
    * Request cancellation of current request processing. Can be called from any thread; request stops before its next step.
    */
   void cancel() { m_cancelled = true; }

   void bindToIncident(uint32_t incidentId);
   void enableVisualizationOutput();

   char *sendRequest(const char *prompt, const char *context = nullptr);

   bool startAsyncRequest(const char *prompt, const char *context = nullptr);
   AsyncRequestState getAsyncState() const { return m_asyncState; }
   const char *getCurrentTool() const { return m_currentTool; }
   AIContextUsage getContextUsage() const { return GetAttributeWithLock(m_contextUsage, m_asyncMutex); }
   char *takeAsyncResult();
   char *takeAsyncErrorMessage();

   void clear();

   bool askConfirmation(const char *text, const char *context, ConfirmationType type, uint32_t timeout = 300);
   int askMultipleChoice(const char *text, const char *context, const StringList &options, uint32_t timeout = 300);
   void handleQuestionResponse(uint64_t questionId, bool positive, int selectedOption);
   bool hasPendingQuestion() const { return m_pendingQuestion != nullptr; }
   json_t *getPendingQuestion();

   /**
    * Set question listener called each time a new pending question is posted (in addition to
    * client session delivery). Called from the thread executing the chat request with question
    * mutex held - the listener must not block and should dispatch actual delivery asynchronously.
    */
   void setQuestionListener(std::function<void (const PendingQuestion&)> listener) { m_questionListener = listener; }
};

/**
 * Skill execution mode
 */
enum class SkillExecutionMode
{
   LOAD = 0,      // Load into caller's context
   WORKER = 1     // Run in a worker (separate context)
};

/**
 * AI assistant skill
 */
struct AISkill
{
   std::string name;
   std::string description;
   std::string prompt;
   std::vector<AITool> tools;
   bool supportsWorker;
   SkillExecutionMode defaultMode;

   AISkill(const std::string& _name, const std::string& _description, const std::string& _prompt,
      bool _supportsWorker = true, SkillExecutionMode _defaultMode = SkillExecutionMode::LOAD) :
      name(_name), description(_description), prompt(_prompt), supportsWorker(_supportsWorker), defaultMode(_defaultMode)
   {
   }

   AISkill(const std::string& _name, const std::string& _description, const std::string& _prompt, const std::vector<AITool>& _tools,
      bool _supportsWorker = true, SkillExecutionMode _defaultMode = SkillExecutionMode::LOAD) :
      name(_name), description(_description), prompt(_prompt), tools(_tools), supportsWorker(_supportsWorker), defaultMode(_defaultMode)
   {
   }
};

/**
 * Register AI tool. This function intended to be called only during server core or module initialization.
 */
void NXCORE_EXPORTABLE RegisterAITool(const char *name, const char *description, const std::vector<AITool::Parameter>& parameters, AIToolHandler handler, uint32_t flags = 0);

/**
 * Get unified tool list for MCP clients: global tools plus tools from all skills flattened into one namespace,
 * excluding disabled items and tools flagged with AI_TOOL_NOT_FOR_MCP. Each element is a JSON object with name, description, and MCP input schema.
 * Caller must call json_decref on result.
 */
json_t NXCORE_EXPORTABLE *GetMCPToolsAsJson();

/**
 * Call AI tool by name on behalf of MCP client. Tool name is resolved in global tools first,
 * then across all skills, honoring disabled lists and chat-only flags. If tool cannot be resolved, *found is
 * set to false (when provided) and failed result is returned.
 */
AIToolResult NXCORE_EXPORTABLE CallMCPTool(const char *name, json_t *arguments, uint32_t userId, bool *found = nullptr);

/**
 * Get enabled AI skills sorted by name. Reference documents of a skill are registered as skills named <skill>:<document>.
 */
std::vector<shared_ptr<AISkill>> NXCORE_EXPORTABLE GetEnabledAISkills();

/**
 * Fill message with registered skills and tools list (including disabled status)
 */
void FillAISkillsAndToolsMessage(NXCPMessage *msg);

/**
 * Load AI disabled items from database
 */
void LoadAIDisabledLists();

/**
 * Get snapshot of disabled skills set (for batch checking without repeated locking)
 */
std::unordered_set<std::string> NXCORE_EXPORTABLE GetAIDisabledSkills();

/**
 * Get snapshot of disabled tools set (for batch checking without repeated locking)
 */
std::unordered_set<std::string> NXCORE_EXPORTABLE GetAIDisabledTools();

/**
 * Check if a specific AI skill is disabled (convenience wrapper for single-item checks)
 */
bool NXCORE_EXPORTABLE IsAISkillDisabled(const std::string& name);

/**
 * Check if a specific AI tool is disabled (convenience wrapper for single-item checks)
 */
bool NXCORE_EXPORTABLE IsAIToolDisabled(const std::string& name);

/**
 * Add item to AI disabled list (writes to DB and updates cache)
 */
bool NXCORE_EXPORTABLE AddAIDisabledItem(char type, const char *name);

/**
 * Remove item from AI disabled list (writes to DB and updates cache)
 */
bool NXCORE_EXPORTABLE RemoveAIDisabledItem(char type, const char *name);

/**
 * Get registered skills as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAISkillsAsJson();

/**
 * Get registered tools as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAIToolsAsJson();

/**
 * Get disabled items not matching any registered entity as JSON array (caller must call json_decref on result)
 */
json_t NXCORE_EXPORTABLE *GetAIDisabledExtrasAsJson();

/**
 * Register AI skill. This function intended to be called only during server core or module initialization.
 */
void NXCORE_EXPORTABLE RegisterAISkill(const char *name, const char *description, const char *prompt);

/**
 * Register AI skill with tools. This function intended to be called only during server core or module initialization.
 */
void NXCORE_EXPORTABLE RegisterAISkill(const char *name, const char *description, const char *prompt, const std::vector<AITool>& tools);

/**
 * Register AI skill with execution mode settings. This function intended to be called only during server core or module initialization.
 */
void NXCORE_EXPORTABLE RegisterAISkill(const char *name, const char *description, const char *prompt,
   bool supportsWorker, SkillExecutionMode defaultMode);

/**
 * Register AI skill with tools and execution mode settings. This function intended to be called only during server core or module initialization.
 */
void NXCORE_EXPORTABLE RegisterAISkill(const char *name, const char *description, const char *prompt,
   const std::vector<AITool>& tools, bool supportsWorker, SkillExecutionMode defaultMode);

/**
 * Add custom prompt. Prompt carries domain guidance: it is added to every chat and sent to MCP clients as part of
 * server instructions, so it must not refer to chat-only tools (load-skill, run-workers, get-session-info, ask-user-*, create-approval-request).
 */
void NXCORE_EXPORTABLE AddAIAssistantPrompt(const char *text);

/**
 * Add custom prompt from file
 */
void NXCORE_EXPORTABLE AddAIAssistantPromptFromFile(const wchar_t *fileName);

/**
 * Get general guidance on NetXMS and its AI tools for AI clients connected over MCP: NetXMS concepts,
 * timestamp formats, agent tools workflow, and prompts added with AddAIAssistantPrompt
 */
std::string NXCORE_EXPORTABLE GetAIAssistantGuidance();

/**
 * Result of prompt injection guard classification
 */
struct AIGuardCheckResult
{
   bool detected;
   int confidence;
   std::string reason;
};

/**
 * Run prompt injection guard classifier with given classifier prompt over given tagged content.
 * Returns "not detected" when guard is disabled or no guard provider is configured (fail open).
 */
AIGuardCheckResult RunAIGuardClassifier(const char *classifierPrompt, const char *taggedContent);

/**
 * Get current chat context (thread-local).
 * Returns the Chat object that is currently processing a request on this thread, or nullptr if none.
 * This allows AI tool handlers to access the Chat for user interaction (e.g., askConfirmation).
 */
Chat NXCORE_EXPORTABLE *GetCurrentAIChat();

/**
 * Create new chat
 * @param userId ID of the user creating the chat
 * @param incidentId ID of incident to bind to (0 for no binding)
 * @param persistent true if chat history should be saved to database (chat is then kept in user's chat history)
 * @param rcc Pointer to store result code
 */
shared_ptr<Chat> NXCORE_EXPORTABLE CreateAIAssistantChat(uint32_t userId, uint32_t incidentId, bool persistent, uint32_t *rcc);

/**
 * Get chat with given ID. Saved chat that is not in memory is loaded from database.
 */
shared_ptr<Chat> NXCORE_EXPORTABLE GetAIAssistantChat(uint32_t chatId, uint32_t userId, uint32_t *rcc);

/**
 * Clear history for given chat session
 */
uint32_t NXCORE_EXPORTABLE ClearAIAssistantChat(uint32_t chatId, uint32_t userId);

/**
 * Delete chat
 */
uint32_t NXCORE_EXPORTABLE DeleteAIAssistantChat(uint32_t chatId, uint32_t userId);

/**
 * Get saved chats of given user, most recently updated first
 */
uint32_t NXCORE_EXPORTABLE GetAIAssistantChats(uint32_t userId, std::vector<AIChatSummary> *chats);

/**
 * Get summary and visible messages (prompts and final answers) of saved chat
 */
uint32_t NXCORE_EXPORTABLE GetAIAssistantChatHistory(uint32_t chatId, uint32_t userId, AIChatSummary *summary, std::vector<AIChatHistoryMessage> *messages);

/**
 * Set title of saved chat
 */
uint32_t NXCORE_EXPORTABLE RenameAIAssistantChat(uint32_t chatId, uint32_t userId, const wchar_t *title);

/**
 * Pin or unpin saved chat (pinned chats are not deleted by retention)
 */
uint32_t NXCORE_EXPORTABLE SetAIAssistantChatPinned(uint32_t chatId, uint32_t userId, bool pinned);

/**
 * Send single independent query to AI assistant
 * @param prompt Query prompt
 * @param context Optional object context
 * @param slot Provider slot to use (e.g., "fast", "analytical"); falls back to "default" slot if requested slot is not configured
 * @param enableTools If true, register tools and skills; if false, no tools and single step
 * @param userId User the query is made on behalf of; tool calls are checked against this user's access rights (0 = system)
 */
char NXCORE_EXPORTABLE *QueryAIAssistant(const char *prompt, NetObj *context = nullptr, const char *slot = nullptr, bool enableTools = true, uint32_t userId = 0);

/**
 * Register AI task
 */
uint32_t NXCORE_EXPORTABLE RegisterAITask(const wchar_t *description, uint32_t userId, const wchar_t *prompt, time_t nextExecutionTime = 0);

/**
 * Delete AI task
 */
uint32_t NXCORE_EXPORTABLE DeleteAITask(uint32_t taskId, uint32_t userId);

/**
 * Convert JSON object to std::string and consume JSON object
 */
static inline std::string JsonToString(json_t *json)
{
   char *jsonText = json_dumps(json, 0);
   json_decref(json);
   std::string result(jsonText);
   MemFree(jsonText);
   return result;
}

/**
 * Find object by its name or ID
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByNameOrId(const char *name, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByNameOrId(json_t *parent, const char *tag, int objectClassHint = -1);

/**
 * Spawn background AI analysis for an incident
 * @param incidentId ID of the incident to analyze
 * @param depth Analysis depth: 0=quick, 1=standard, 2=thorough
 * @param autoAssign If true, automatically assign incident based on AI suggestion
 * @param customPrompt Optional custom instructions for analysis (can be nullptr)
 */
void NXCORE_EXPORTABLE SpawnIncidentAIAnalysis(uint32_t incidentId, int depth, bool autoAssign, const TCHAR *customPrompt);

#endif
