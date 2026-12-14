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
** File: ai_chats.cpp
**
** AI assistant chat registry and saved chats: chats created for users are kept in memory while in use,
** saved to database after each request, loaded back on access, and deleted by housekeeper after
** retention time.
**
**/

#include "nxcore.h"
#include <nxai.h>
#include <nms_incident.h>
#include <algorithm>
#include <unordered_map>

#define DEBUG_TAG L"ai.assistant"

char *StripThinkingTags(const char *input);
std::string GenerateAIChatTitle(const char *prompt, const char *answer);

/**
 * Idle time after which saved chat is unloaded from memory (it is loaded again on next access)
 */
#define IDLE_TIMEOUT_STORED      3600

/**
 * Idle time after which chat that was never saved (no request was made in it) is discarded
 */
#define IDLE_TIMEOUT_NOT_STORED  86400

/**
 * Interval between checks for idle chats (milliseconds)
 */
#define IDLE_CHECK_INTERVAL      300000

/**
 * Maximum length (in characters) of automatically created title
 */
#define MAX_AUTO_TITLE_LENGTH    80

/**
 * Thread pool for background tasks (title generation)
 */
static ThreadPool *s_taskThreadPool = nullptr;

/**
 * Registry entry
 */
struct ChatRegistryEntry
{
   shared_ptr<Chat> chat;
   time_t lastAccessTime;

   ChatRegistryEntry(const shared_ptr<Chat>& _chat, time_t _lastAccessTime) : chat(_chat)
   {
      lastAccessTime = _lastAccessTime;
   }
};

/**
 * Chats in memory
 */
static std::unordered_map<uint32_t, ChatRegistryEntry> s_chats;
static Mutex s_chatsLock;

/**
 * Serializes loading of saved chats with deletion of chats that are not in memory, so that chat being deleted
 * cannot be loaded and saved back
 */
static Mutex s_storageLock;

/**
 * Notify sessions of chat owner about change in saved chats
 */
static void NotifyChatOwner(uint32_t userId, uint32_t code, uint32_t chatId)
{
   NXCPMessage msg(CMD_NOTIFY, 0);
   msg.setField(VID_NOTIFICATION_CODE, code);
   msg.setField(VID_NOTIFICATION_DATA, chatId);
   NotifyClientSessions(msg,
      [userId] (ClientSession *session) -> bool
      {
         return session->getUserId() == userId;
      });
}

/**
 * Check that saved chat exists and is owned by given user (user ID 0 matches any owner). Owner ID is returned on success.
 */
static uint32_t CheckSavedChatOwner(DB_HANDLE hdb, uint32_t chatId, uint32_t userId, uint32_t *ownerId)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT user_id FROM ai_chats WHERE id=?");
   if (hStmt == nullptr)
      return RCC_DB_FAILURE;

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chatId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         *ownerId = DBGetFieldUInt32(hResult, 0, 0);
         rcc = ((userId == 0) || (*ownerId == userId)) ? RCC_SUCCESS : RCC_ACCESS_DENIED;
      }
      else
      {
         rcc = RCC_INVALID_CHAT_ID;
      }
      DBFreeResult(hResult);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }
   DBFreeStatement(hStmt);
   return rcc;
}

/**
 * Fill NXCP message with chat summary
 */
void AIChatSummary::fillMessage(NXCPMessage *msg, uint32_t baseId) const
{
   msg->setField(baseId, id);
   msg->setField(baseId + 1, title);
   msg->setField(baseId + 2, pinned);
   msg->setField(baseId + 3, incidentId);
   msg->setFieldFromTime(baseId + 4, creationTime);
   msg->setFieldFromTime(baseId + 5, lastUpdateTime);
   msg->setField(baseId + 6, contextUsage.tokens);
   msg->setField(baseId + 7, contextUsage.window);
}

/**
 * Create JSON document with chat summary
 */
json_t *AIChatSummary::toJson() const
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(id));
   json_object_set_new(json, "title", json_string_w(title));
   json_object_set_new(json, "pinned", json_boolean(pinned));
   json_object_set_new(json, "incidentId", json_integer(incidentId));
   json_object_set_new(json, "created", json_time_string(creationTime));
   json_object_set_new(json, "lastUpdated", json_time_string(lastUpdateTime));
   json_object_set_new(json, "contextUsage", contextUsage.toJson());
   return json;
}

/**
 * Read chat summary from result of query "SELECT id,title,pinned,incident_id,creation_time,last_update_time,context_tokens,context_window FROM ai_chats"
 */
static void ReadChatSummary(DB_RESULT hResult, int row, AIChatSummary *summary)
{
   summary->id = DBGetFieldUInt32(hResult, row, 0);
   DBGetField(hResult, row, 1, summary->title, 256);
   wchar_t pinned[2];
   DBGetField(hResult, row, 2, pinned, 2);
   summary->pinned = (pinned[0] == L'1');
   summary->incidentId = DBGetFieldUInt32(hResult, row, 3);
   summary->creationTime = DBGetFieldTime(hResult, row, 4);
   summary->lastUpdateTime = DBGetFieldTime(hResult, row, 5);
   summary->contextUsage.tokens = DBGetFieldInt64(hResult, row, 6);
   summary->contextUsage.window = DBGetFieldInt32(hResult, row, 7);
}

/**
 * Build chat title from given text (first prompt or generated title): whitespace runs are replaced by single space, long text is shortened
 */
static String BuildChatTitle(const char *source)
{
   StringBuffer title;
   wchar_t *text = WideStringFromUTF8String(source);
   bool pendingSpace = false;
   for(const wchar_t *p = text; *p != 0; p++)
   {
      if (iswspace(*p))
      {
         pendingSpace = !title.isEmpty();
         continue;
      }
      if (title.length() + (pendingSpace ? 1 : 0) >= MAX_AUTO_TITLE_LENGTH)
      {
         title.append(L"...");
         break;
      }
      if (pendingSpace)
      {
         title.append(L' ');
         pendingSpace = false;
      }
      title.append(*p);
   }
   MemFree(text);
   return title;
}

/**
 * Generate chat title with LLM in background and replace title built from first prompt, unless chat was renamed or deleted meanwhile
 */
static void ScheduleTitleGeneration(uint32_t chatId, uint32_t userId, const String& initialTitle, const char *prompt, const char *answer)
{
   String currentTitle(initialTitle);
   std::string promptText(prompt);
   char *cleanAnswer = StripThinkingTags(answer);
   std::string answerText(CHECK_NULL_EX_A(cleanAnswer));
   MemFree(cleanAnswer);
   ThreadPoolExecute(s_taskThreadPool,
      [chatId, userId, currentTitle, promptText, answerText] () -> void
      {
         std::string generated = GenerateAIChatTitle(promptText.c_str(), answerText.empty() ? nullptr : answerText.c_str());
         String title = BuildChatTitle(generated.c_str());
         if (title.isEmpty())
         {
            nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u]: title was not generated", chatId);
            return;
         }

         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE ai_chats SET title=? WHERE id=? AND title=?");
         bool success = false;
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, title, DB_BIND_STATIC, 255);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, chatId);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, currentTitle, DB_BIND_STATIC, 255);
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
         DBConnectionPoolReleaseConnection(hdb);

         if (success)
         {
            nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u]: generated title \"%s\"", chatId, title.cstr());
            NotifyChatOwner(userId, NX_NOTIFY_AI_CHAT_CHANGED, chatId);
         }
      });
}

/**
 * Save new messages and chat state to database. Called with chat mutex locked.
 */
void Chat::saveToDatabase()
{
   LockGuard storageLockGuard(m_storageMutex);
   if (m_deleted)
      return;

   size_t messageCount = json_array_size(m_messages);

   std::string loadedSkills;
   for(const std::string& s : m_loadedSkills)
   {
      if (!loadedSkills.empty())
         loadedSkills.append(",");
      loadedSkills.append(s);
   }
   AIContextUsage contextUsage = getContextUsage();

   bool newChat = !m_stored;
   MutableString title;
   const char *firstPrompt = nullptr, *firstAnswer = nullptr;
   if (newChat)
   {
      for(size_t i = 0; i < messageCount; i++)
      {
         if ((firstPrompt == nullptr) && (m_messageInfo[i].kind == AIChatMessageKind::PROMPT))
            firstPrompt = json_object_get_string_utf8(json_array_get(m_messages, i), "content", "");
         else if ((firstPrompt != nullptr) && (m_messageInfo[i].kind == AIChatMessageKind::ANSWER))
         {
            firstAnswer = json_object_get_string_utf8(json_array_get(m_messages, i), "content", nullptr);
            break;
         }
      }
      if (firstPrompt != nullptr)
         title = BuildChatTitle(firstPrompt);
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      DB_STATEMENT hStmt = m_stored ?
         DBPrepare(hdb, L"UPDATE ai_chats SET last_update_time=?,loaded_skills=?,system_additions=?,context_tokens=?,context_window=? WHERE id=?") :
         DBPrepare(hdb, L"INSERT INTO ai_chats (last_update_time,loaded_skills,system_additions,context_tokens,context_window,id,user_id,title,pinned,flags,incident_id,creation_time) VALUES (?,?,?,?,?,?,?,?,'0',?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastUpdateTime));
         DBBind(hStmt, 2, DB_SQLTYPE_TEXT, loadedSkills, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_TEXT, m_systemPromptAdditions, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_BIGINT, contextUsage.tokens);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, contextUsage.window);
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_id);

         if (newChat)
         {
            DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_userId);
            DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, title, DB_BIND_STATIC, 255);
            DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, m_flags);
            DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, m_boundIncidentId);
            DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_creationTime));
         }
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   if (success && (messageCount > m_storedMessageCount))
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO ai_chat_messages (chat_id,message_index,message_time,message_kind,content) VALUES (?,?,?,?,?)", messageCount - m_storedMessageCount > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         for(size_t i = m_storedMessageCount; (i < messageCount) && success; i++)
         {
            char *content = json_dumps(json_array_get(m_messages, i), JSON_COMPACT);
            wchar_t kind[2] = { static_cast<wchar_t>('0' + static_cast<int>(m_messageInfo[i].kind)), 0 };
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(i));
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_messageInfo[i].timestamp));
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, kind, DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, content, DB_BIND_STATIC);
            success = DBExecute(hStmt);
            MemFree(content);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   if (success)
   {
      DBCommit(hdb);
      m_stored = true;
      m_storedMessageCount = messageCount;
      nxlog_debug_tag(DEBUG_TAG, 6, L"Chat [%u] saved to database (%d messages)", m_id, static_cast<int>(messageCount));
      NotifyChatOwner(m_userId, NX_NOTIFY_AI_CHAT_CHANGED, m_id);
      if (newChat && (firstPrompt != nullptr) && (s_taskThreadPool != nullptr) && ConfigReadBoolean(L"AI.Chat.GenerateTitles", true))
         ScheduleTitleGeneration(m_id, m_userId, title, firstPrompt, firstAnswer);
   }
   else
   {
      DBRollback(hdb);
      nxlog_debug_tag(DEBUG_TAG, 4, L"Chat [%u]: cannot save chat to database", m_id);
   }
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Restore message history from database. Called on newly constructed chat before it is made available to other threads.
 */
void Chat::restoreHistory(DB_HANDLE hdb)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT message_index,message_time,message_kind,content FROM ai_chat_messages WHERE chat_id=? ORDER BY message_index");
   if (hStmt == nullptr)
      return;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         if (DBGetFieldUInt32(hResult, i, 0) != static_cast<uint32_t>(i))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Chat [%u]: message history has gap at index %d, remaining messages ignored", m_id, i);
            break;
         }

         char *content = DBGetFieldUTF8(hResult, i, 3, nullptr, 0);
         json_t *message = (content != nullptr) ? json_loads(content, 0, nullptr) : nullptr;
         MemFree(content);
         if (!json_is_object(message))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Chat [%u]: cannot parse message %d, remaining messages ignored", m_id, i);
            json_decref(message);
            break;
         }

         wchar_t kind[2];
         DBGetField(hResult, i, 2, kind, 2);
         int kindCode = kind[0] - '0';
         appendMessage(message, ((kindCode >= 0) && (kindCode <= static_cast<int>(AIChatMessageKind::INTERNAL))) ? static_cast<AIChatMessageKind>(kindCode) : AIChatMessageKind::INTERNAL);
         m_messageInfo.back().timestamp = DBGetFieldTime(hResult, i, 1);
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);

   // Model message with tool calls must be followed by tool results, otherwise provider rejects the request
   size_t size = json_array_size(m_messages);
   if (size > 0)
   {
      json_t *last = json_array_get(m_messages, size - 1);
      if (!strcmp(json_object_get_string_utf8(last, "role", ""), "assistant") && (json_array_size(json_object_get(last, "tool_calls")) > 0))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"Chat [%u]: last message contains tool calls without results and is removed", m_id);
         json_array_remove(m_messages, size - 1);
         m_messageInfo.pop_back();
      }
   }

   m_storedMessageCount = json_array_size(m_messages);

   // Remove messages that were not restored, so that indexes of new messages do not collide with them
   hStmt = DBPrepare(hdb, L"DELETE FROM ai_chat_messages WHERE chat_id=? AND message_index>=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_storedMessageCount));
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
}

/**
 * Load saved chat from database. System prompt is built anew (current memory, skills, incident state),
 * so only parts of chat state that cannot be rebuilt are restored.
 */
shared_ptr<Chat> Chat::load(uint32_t chatId, uint32_t userId, uint32_t *rcc)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT user_id,flags,incident_id,loaded_skills,system_additions,creation_time,last_update_time,context_tokens,context_window FROM ai_chats WHERE id=?");
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      *rcc = RCC_DB_FAILURE;
      return nullptr;
   }

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chatId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
   {
      DBFreeStatement(hStmt);
      DBConnectionPoolReleaseConnection(hdb);
      *rcc = RCC_DB_FAILURE;
      return nullptr;
   }

   shared_ptr<Chat> chat;
   if (DBGetNumRows(hResult) > 0)
   {
      uint32_t ownerId = DBGetFieldUInt32(hResult, 0, 0);
      if ((userId == 0) || (ownerId == userId))
      {
         chat = shared_ptr<Chat>(new Chat(chatId, nullptr, nullptr, ownerId, nullptr, true, true));
         chat->m_persistent = true;
         chat->m_stored = true;
         chat->m_creationTime = DBGetFieldTime(hResult, 0, 5);
         chat->m_lastUpdateTime = DBGetFieldTime(hResult, 0, 6);

         if (DBGetFieldUInt32(hResult, 0, 1) & AI_CHAT_VISUALIZATIONS)
            chat->enableVisualizationOutput();

         uint32_t incidentId = DBGetFieldUInt32(hResult, 0, 2);
         if (incidentId != 0)
            chat->bindToIncident(incidentId);

         char *additions = DBGetFieldUTF8(hResult, 0, 4, nullptr, 0);
         if ((additions != nullptr) && (additions[0] != 0))
         {
            chat->addMessage("system", additions);
            chat->m_systemPromptAdditions = additions;
         }
         MemFree(additions);

         char *skills = DBGetFieldUTF8(hResult, 0, 3, nullptr, 0);
         if (skills != nullptr)
         {
            for(char *curr = skills, *next; curr != nullptr; curr = next)
            {
               next = strchr(curr, ',');
               if (next != nullptr)
                  *next++ = 0;
               if ((*curr != 0) && (std::find(chat->m_loadedSkills.begin(), chat->m_loadedSkills.end(), curr) == chat->m_loadedSkills.end()))
               {
                  AIToolResult result = chat->loadSkill(curr);
                  if (result.failed)
                     nxlog_debug_tag(DEBUG_TAG, 4, L"Chat [%u]: cannot restore skill \"%hs\" (%hs)", chatId, curr, result.text.c_str());
               }
            }
            MemFree(skills);
         }

         AIContextUsage contextUsage;
         contextUsage.tokens = DBGetFieldInt64(hResult, 0, 7);
         contextUsage.window = DBGetFieldInt32(hResult, 0, 8);
         chat->m_contextUsage = contextUsage;

         chat->restoreHistory(hdb);

         nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u] for user [%u] loaded from database (%d messages)",
            chatId, ownerId, static_cast<int>(chat->m_storedMessageCount));
         *rcc = RCC_SUCCESS;
      }
      else
      {
         *rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      *rcc = RCC_INVALID_CHAT_ID;
   }

   DBFreeResult(hResult);
   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
   return chat;
}

/**
 * Delete saved chat from database
 */
bool Chat::deleteFromDatabase(DB_HANDLE hdb, uint32_t chatId)
{
   bool success = ExecuteQueryOnObject(hdb, chatId, L"DELETE FROM ai_chat_messages WHERE chat_id=?");
   if (success)
      success = ExecuteQueryOnObject(hdb, chatId, L"DELETE FROM ai_chats WHERE id=?");
   return success;
}

/**
 * Mark chat as deleted: request in progress is cancelled and chat is not saved to database anymore
 */
void Chat::markDeleted()
{
   m_cancelled = true;
   LockGuard storageLockGuard(m_storageMutex);
   m_deleted = true;
}

/**
 * Create new chat
 */
shared_ptr<Chat> NXCORE_EXPORTABLE CreateAIAssistantChat(uint32_t userId, uint32_t incidentId, bool persistent, uint32_t *rcc)
{
   if (!IsComponentRegistered(AI_ASSISTANT_COMPONENT))
   {
      *rcc = RCC_AI_ASSISTANT_NOT_AVAILABLE;
      return nullptr;
   }

   // Validate incident if specified
   if (incidentId != 0)
   {
      shared_ptr<Incident> incident = LoadIncidentById(incidentId);
      if (incident == nullptr)
      {
         *rcc = RCC_INVALID_INCIDENT_ID;
         return nullptr;
      }
   }

   shared_ptr<Chat> chat = make_shared<Chat>(nullptr, nullptr, userId, nullptr);
   if (persistent)
      chat->enablePersistence();

   // Bind to incident if specified
   if (incidentId != 0)
   {
      chat->bindToIncident(incidentId);
   }

   s_chatsLock.lock();
   s_chats.emplace(chat->getId(), ChatRegistryEntry(chat, time(nullptr)));
   s_chatsLock.unlock();

   nxlog_debug_tag(DEBUG_TAG, 5, L"New chat [%u] created for user [%u], bound to incident [%u]%s",
      chat->getId(), userId, incidentId, persistent ? L"" : L", not saved");
   *rcc = RCC_SUCCESS;
   return chat;
}

/**
 * Get chat with given ID. Saved chat that is not in memory is loaded from database.
 */
shared_ptr<Chat> NXCORE_EXPORTABLE GetAIAssistantChat(uint32_t chatId, uint32_t userId, uint32_t *rcc)
{
   s_chatsLock.lock();
   auto it = s_chats.find(chatId);
   if (it != s_chats.end())
   {
      shared_ptr<Chat> chat;
      if ((userId == 0) || (it->second.chat->getUserId() == userId))
      {
         it->second.lastAccessTime = time(nullptr);
         chat = it->second.chat;
         *rcc = RCC_SUCCESS;
      }
      else
      {
         *rcc = RCC_ACCESS_DENIED;
      }
      s_chatsLock.unlock();
      return chat;
   }
   s_chatsLock.unlock();

   if ((chatId == 0) || !IsComponentRegistered(AI_ASSISTANT_COMPONENT))
   {
      *rcc = RCC_INVALID_CHAT_ID;
      return nullptr;
   }

   LockGuard storageLockGuard(s_storageLock);

   // Chat could be loaded by another thread while this one was waiting for lock
   s_chatsLock.lock();
   it = s_chats.find(chatId);
   if (it != s_chats.end())
   {
      shared_ptr<Chat> chat;
      if ((userId == 0) || (it->second.chat->getUserId() == userId))
      {
         it->second.lastAccessTime = time(nullptr);
         chat = it->second.chat;
         *rcc = RCC_SUCCESS;
      }
      else
      {
         *rcc = RCC_ACCESS_DENIED;
      }
      s_chatsLock.unlock();
      return chat;
   }
   s_chatsLock.unlock();

   shared_ptr<Chat> chat = Chat::load(chatId, userId, rcc);
   if (chat != nullptr)
   {
      s_chatsLock.lock();
      s_chats.emplace(chatId, ChatRegistryEntry(chat, time(nullptr)));
      s_chatsLock.unlock();
   }
   return chat;
}

/**
 * Clear history for given chat
 */
uint32_t NXCORE_EXPORTABLE ClearAIAssistantChat(uint32_t chatId, uint32_t userId)
{
   uint32_t rcc;
   shared_ptr<Chat> chat = GetAIAssistantChat(chatId, userId, &rcc);
   if (chat != nullptr)
   {
      bool wasStored = chat->isStored();
      chat->clear();
      nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u] history cleared", chatId);
      if (wasStored)
         NotifyChatOwner(chat->getUserId(), NX_NOTIFY_AI_CHAT_DELETED, chatId);
   }
   return rcc;
}

/**
 * Delete chat
 */
uint32_t NXCORE_EXPORTABLE DeleteAIAssistantChat(uint32_t chatId, uint32_t userId)
{
   LockGuard storageLockGuard(s_storageLock);

   uint32_t rcc, ownerId = 0;
   shared_ptr<Chat> chat;
   s_chatsLock.lock();
   auto it = s_chats.find(chatId);
   if (it != s_chats.end())
   {
      if ((userId == 0) || (it->second.chat->getUserId() == userId))
      {
         chat = it->second.chat;
         s_chats.erase(it);
         rcc = RCC_SUCCESS;
      }
      else
      {
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_CHAT_ID;
   }
   s_chatsLock.unlock();

   bool stored = false;
   if (chat != nullptr)
   {
      chat->markDeleted();
      ownerId = chat->getUserId();
      if (chat->isPersistent())
      {
         stored = chat->isStored();
         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         if (!Chat::deleteFromDatabase(hdb, chatId))
            rcc = RCC_DB_FAILURE;
         DBConnectionPoolReleaseConnection(hdb);
      }
   }
   else if (rcc == RCC_INVALID_CHAT_ID)
   {
      // Saved chat that is not loaded
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      rcc = CheckSavedChatOwner(hdb, chatId, userId, &ownerId);
      if (rcc == RCC_SUCCESS)
      {
         stored = true;
         if (!Chat::deleteFromDatabase(hdb, chatId))
            rcc = RCC_DB_FAILURE;
      }
      DBConnectionPoolReleaseConnection(hdb);
   }

   if (rcc == RCC_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u] deleted", chatId);
      if (stored)
         NotifyChatOwner(ownerId, NX_NOTIFY_AI_CHAT_DELETED, chatId);
   }
   return rcc;
}

/**
 * Get saved chats of given user, most recently updated first
 */
uint32_t NXCORE_EXPORTABLE GetAIAssistantChats(uint32_t userId, std::vector<AIChatSummary> *chats)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT id,title,pinned,incident_id,creation_time,last_update_time,context_tokens,context_window FROM ai_chats WHERE user_id=? ORDER BY last_update_time DESC");
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, userId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      chats->resize(count);
      for(int i = 0; i < count; i++)
         ReadChatSummary(hResult, i, &chats->at(i));
      DBFreeResult(hResult);
      rcc = RCC_SUCCESS;
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }
   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Get summary and visible messages (prompts and final answers) of saved chat. Messages of request that
 * is still being processed are not included because chat is saved when request completes. Only summary
 * is read if messages is nullptr.
 */
uint32_t NXCORE_EXPORTABLE GetAIAssistantChatHistory(uint32_t chatId, uint32_t userId, AIChatSummary *summary, std::vector<AIChatHistoryMessage> *messages)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT id,title,pinned,incident_id,creation_time,last_update_time,context_tokens,context_window,user_id FROM ai_chats WHERE id=?");
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chatId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         if ((userId == 0) || (DBGetFieldUInt32(hResult, 0, 8) == userId))
         {
            ReadChatSummary(hResult, 0, summary);
            rcc = RCC_SUCCESS;
         }
         else
         {
            rcc = RCC_ACCESS_DENIED;
         }
      }
      else
      {
         rcc = RCC_INVALID_CHAT_ID;
      }
      DBFreeResult(hResult);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }
   DBFreeStatement(hStmt);

   if ((rcc == RCC_SUCCESS) && (messages != nullptr))
   {
      hStmt = DBPrepare(hdb, L"SELECT message_time,message_kind,content FROM ai_chat_messages WHERE chat_id=? AND message_kind IN ('0','1') ORDER BY message_index");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chatId);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               char *content = DBGetFieldUTF8(hResult, i, 2, nullptr, 0);
               json_t *message = (content != nullptr) ? json_loads(content, 0, nullptr) : nullptr;
               MemFree(content);
               const char *text = json_object_get_string_utf8(message, "content", nullptr);
               if (text != nullptr)
               {
                  wchar_t kind[2];
                  DBGetField(hResult, i, 1, kind, 2);
                  if (kind[0] == L'0')
                  {
                     messages->emplace_back(DBGetFieldTime(hResult, i, 0), true, text);
                  }
                  else
                  {
                     char *answer = StripThinkingTags(text);
                     messages->emplace_back(DBGetFieldTime(hResult, i, 0), false, answer);
                     MemFree(answer);
                  }
               }
               json_decref(message);
            }
            DBFreeResult(hResult);
         }
         else
         {
            rcc = RCC_DB_FAILURE;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         rcc = RCC_DB_FAILURE;
      }
   }

   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Update attribute of saved chat. Only title and pinned flag can be changed, and these are not written
 * by chat itself after initial save, so update goes directly to database.
 */
static uint32_t UpdateSavedChat(uint32_t chatId, uint32_t userId, const wchar_t *query, const wchar_t *value)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   uint32_t ownerId;
   uint32_t rcc = CheckSavedChatOwner(hdb, chatId, userId, &ownerId);
   if (rcc == RCC_SUCCESS)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, query);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, value, DB_BIND_STATIC, 255);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, chatId);
         if (!DBExecute(hStmt))
            rcc = RCC_DB_FAILURE;
         DBFreeStatement(hStmt);
      }
      else
      {
         rcc = RCC_DB_FAILURE;
      }
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (rcc == RCC_SUCCESS)
      NotifyChatOwner(ownerId, NX_NOTIFY_AI_CHAT_CHANGED, chatId);
   return rcc;
}

/**
 * Set title of saved chat
 */
uint32_t NXCORE_EXPORTABLE RenameAIAssistantChat(uint32_t chatId, uint32_t userId, const wchar_t *title)
{
   if ((title == nullptr) || (*title == 0))
      return RCC_INVALID_ARGUMENT;
   uint32_t rcc = UpdateSavedChat(chatId, userId, L"UPDATE ai_chats SET title=? WHERE id=?", title);
   if (rcc == RCC_SUCCESS)
      nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u] renamed to \"%s\"", chatId, title);
   return rcc;
}

/**
 * Pin or unpin saved chat
 */
uint32_t NXCORE_EXPORTABLE SetAIAssistantChatPinned(uint32_t chatId, uint32_t userId, bool pinned)
{
   uint32_t rcc = UpdateSavedChat(chatId, userId, L"UPDATE ai_chats SET pinned=? WHERE id=?", pinned ? L"1" : L"0");
   if (rcc == RCC_SUCCESS)
      nxlog_debug_tag(DEBUG_TAG, 5, L"Chat [%u] %s", chatId, pinned ? L"pinned" : L"unpinned");
   return rcc;
}

/**
 * Unload saved chats that were not used for some time, and discard chats that were never saved and not used for longer time.
 * Chat bot sessions (chats that are not saved) are managed by chat bots.
 */
static void UnloadIdleChats()
{
   time_t now = time(nullptr);
   int count = 0;
   s_chatsLock.lock();
   for(auto it = s_chats.begin(); it != s_chats.end();)
   {
      const shared_ptr<Chat>& chat = it->second.chat;
      // Registry holds the only reference when no request is being processed in the chat
      if (chat->isPersistent() && (chat.use_count() == 1) &&
          (now - it->second.lastAccessTime >= (chat->isStored() ? IDLE_TIMEOUT_STORED : IDLE_TIMEOUT_NOT_STORED)))
      {
         it = s_chats.erase(it);
         count++;
      }
      else
      {
         ++it;
      }
   }
   s_chatsLock.unlock();

   if (count > 0)
      nxlog_debug_tag(DEBUG_TAG, 5, L"%d idle chats unloaded from memory", count);

   ThreadPoolScheduleRelative(g_mainThreadPool, IDLE_CHECK_INTERVAL, UnloadIdleChats);
}

/**
 * Initialize chat registry
 */
void InitAIChats(ThreadPool *taskThreadPool)
{
   s_taskThreadPool = taskThreadPool;
   ThreadPoolScheduleRelative(g_mainThreadPool, IDLE_CHECK_INTERVAL, UnloadIdleChats);
}

/**
 * Delete saved chats that were not updated within retention time (called by housekeeper). Pinned chats are kept.
 */
void DeleteExpiredAIChats(DB_HANDLE hdb, time_t cycleStartTime)
{
   uint32_t retentionTime = ConfigReadULong(L"AI.Chat.RetentionTime", 90);
   if (retentionTime == 0)
      return;

   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT id,user_id FROM ai_chats WHERE pinned='0' AND last_update_time<?");
   if (hStmt == nullptr)
      return;

   IntegerArray<uint32_t> expiredChats, owners;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(cycleStartTime - static_cast<time_t>(retentionTime) * 86400));
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         expiredChats.add(DBGetFieldUInt32(hResult, i, 0));
         owners.add(DBGetFieldUInt32(hResult, i, 1));
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);

   if (expiredChats.isEmpty())
      return;

   LockGuard storageLockGuard(s_storageLock);
   for(int i = 0; i < expiredChats.size(); i++)
   {
      uint32_t chatId = expiredChats.get(i);
      shared_ptr<Chat> chat;
      s_chatsLock.lock();
      auto it = s_chats.find(chatId);
      if (it != s_chats.end())
      {
         chat = it->second.chat;
         s_chats.erase(it);
      }
      s_chatsLock.unlock();

      if (chat != nullptr)
         chat->markDeleted();
      if (Chat::deleteFromDatabase(hdb, chatId))
         NotifyChatOwner(owners.get(i), NX_NOTIFY_AI_CHAT_DELETED, chatId);
   }
   nxlog_debug_tag(DEBUG_TAG, 4, L"%d expired chats deleted", expiredChats.size());
}
