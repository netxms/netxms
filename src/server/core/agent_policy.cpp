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
** File: agent_policy.cpp
**
**/

#include "nxcore.h"
#include <nxlpapi.h>
#include <nxstat.h>
#include <zlib.h>

#define DEBUG_TAG _T("agent.policy")

/**
 * Check if given policy type is one of the types supported by agent
 */
bool NXCORE_EXPORTABLE IsKnownAgentPolicyType(const wchar_t *type)
{
   static const wchar_t *knownTypes[] = { L"AgentConfig", L"FileDelivery", L"LogParserConfig", L"SupportApplicationConfig" };
   for(const wchar_t *t : knownTypes)
      if (!wcscmp(type, t))
         return true;
   return false;
}

/**
 * Constructor for user-initiated object creation
 */
GenericAgentPolicy::GenericAgentPolicy(const uuid& guid, const TCHAR *type, uint32_t ownerId) : m_contentLock(MutexType::FAST)
{
   m_name[0] = 0;
   _tcslcpy(m_type, type, MAX_POLICY_TYPE_LEN);
   m_guid = guid;
   m_ownerId = ownerId;
   m_content = nullptr;
   m_version = 1;
   m_flags = 0;
   m_lastModified = time(nullptr);
}

/**
 * Constructor for user-initiated object creation
 */
GenericAgentPolicy::GenericAgentPolicy(const TCHAR *name, const TCHAR *type, uint32_t ownerId) : m_contentLock(MutexType::FAST)
{
   _tcslcpy(m_name, name, MAX_OBJECT_NAME);
   _tcslcpy(m_type, type, MAX_POLICY_TYPE_LEN);
   m_guid = uuid::generate();
   m_ownerId = ownerId;
   m_content = nullptr;
   m_version = 1;
   m_flags = 0;
   m_lastModified = time(nullptr);
}

/**
 * Destructor
 */
GenericAgentPolicy::~GenericAgentPolicy()
{
   MemFree(m_content);
}

/**
 * Save to database
 */
bool GenericAgentPolicy::saveToDatabase(DB_HANDLE hdb)
{
   DB_STATEMENT hStmt;
   if (!IsDatabaseRecordExist(hdb, _T("ap_common"), _T("guid"), m_guid)) //Policy can be only created. Policy type can't be changed.
      hStmt = DBPrepare(hdb, _T("INSERT INTO ap_common (policy_name,owner_id,policy_type,file_content,version,flags,last_modified,guid) VALUES (?,?,?,?,?,?,?,?)"));
   else
      hStmt = DBPrepare(hdb, _T("UPDATE ap_common SET policy_name=?,owner_id=?,policy_type=?,file_content=?,version=?,flags=?,last_modified=? WHERE guid=?"));

   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_ownerId);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_type, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, m_content, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_version);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_flags);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastModified));
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, m_guid);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);

   return success;
}

/**
 * Delete from database
 */
bool GenericAgentPolicy::deleteFromDatabase(DB_HANDLE hdb)
{
   TCHAR query[256], guid[64];
   _sntprintf(query, 256, _T("DELETE FROM ap_common WHERE guid='%s'"), m_guid.toString(guid));
   return DBQuery(hdb, query);
}

/**
 * Load from database
 */
bool GenericAgentPolicy::loadFromDatabase(DB_HANDLE hdb)
{
   bool success = false;

   TCHAR query[256], guid[64];
   _sntprintf(query, 256, _T("SELECT policy_name,owner_id,policy_type,file_content,version,flags,last_modified FROM ap_common WHERE guid='%s'"), m_guid.toString(guid));
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         DBGetField(hResult, 0, 0, m_name, MAX_OBJECT_NAME);
         m_ownerId = DBGetFieldLong(hResult, 0, 1);
         DBGetField(hResult, 0, 2, m_type, MAX_POLICY_TYPE_LEN);
         m_content = DBGetFieldUTF8(hResult, 0, 3, nullptr, 0);
         m_version = DBGetFieldLong(hResult, 0, 4);
         m_flags = DBGetFieldLong(hResult, 0, 5);
         m_lastModified = static_cast<time_t>(DBGetFieldInt64(hResult, 0, 6));
         success = true;
      }
      DBFreeResult(hResult);
   }

   return success;
}

/**
 * Create NXCP message with policy data
 */
void GenericAgentPolicy::fillMessage(NXCPMessage *msg, uint32_t baseId) const
{
   msg->setField(baseId, m_guid);
   msg->setField(baseId + 1, m_type);
   msg->setField(baseId + 2, m_name);
   msg->setFieldFromUtf8String(baseId + 3, CHECK_NULL_EX_A(m_content));
   msg->setField(baseId + 4, m_flags);
   msg->setFieldFromTime(baseId + 5, m_lastModified);
}

/**
 * Create NXCP message with policy data for notifications
 */
void GenericAgentPolicy::fillUpdateMessage(NXCPMessage *msg) const
{
   msg->setField(VID_GUID, m_guid);
   msg->setField(VID_NAME, m_name);
   msg->setField(VID_POLICY_TYPE, m_type);
   msg->setFieldFromUtf8String(VID_CONFIG_FILE_DATA, CHECK_NULL_EX_A(m_content));
   msg->setField(VID_FLAGS, m_flags);
   msg->setFieldFromTime(VID_LAST_CHANGE_TIME, m_lastModified);
}

/**
 * Modify policy from message
 */
uint32_t GenericAgentPolicy::modifyFromMessage(const NXCPMessage& msg)
{
   m_contentLock.lock();
   msg.getFieldAsString(VID_NAME, m_name, MAX_DB_STRING);
   if (msg.isFieldExist(VID_CONFIG_FILE_DATA))
   {
      MemFree(m_content);
      m_content = msg.getFieldAsUtf8String(VID_CONFIG_FILE_DATA);
   }
   if (msg.isFieldExist(VID_FLAGS))
   {
      m_flags = msg.getFieldAsUInt32(VID_FLAGS);
   }
   m_version++;
   m_lastModified = time(nullptr);
   m_contentLock.unlock();
   return RCC_SUCCESS;
}

/**
 * Modify policy from JSON document. Only fields present in the document are changed.
 */
void GenericAgentPolicy::modifyFromJSON(json_t *data)
{
   LockGuard lockGuard(m_contentLock);
   json_object_update_string(data, "name", m_name, MAX_OBJECT_NAME);
   json_t *content = json_object_get(data, "content");
   if (json_is_string(content))
   {
      MemFree(m_content);
      m_content = MemCopyStringA(json_string_value(content));
   }
   uint32_t setFlags = 0, mask = 0;
   json_object_update_flag(data, "expandMacros", EXPAND_MACRO, &setFlags, &mask);
   m_flags = (m_flags & ~mask) | setFlags;
   m_version++;
   m_lastModified = time(nullptr);
}

/**
 * Create deployment message
 */
bool GenericAgentPolicy::createDeploymentMessage(NXCPMessage *msg, char *content, bool newTypeFormatSupported)
{
   if (content == nullptr)
      return false;  // Policy cannot be deployed

   msg->setField(VID_CONFIG_FILE_DATA, reinterpret_cast<BYTE*>(content), strlen(content));

   if (newTypeFormatSupported)
   {
      msg->setField(VID_POLICY_TYPE, m_type);
   }
   else
   {
      if (!_tcscmp(m_type, _T("AgentConfig")))
      {
         msg->setField(VID_POLICY_TYPE, static_cast<uint16_t>(AGENT_POLICY_CONFIG));
      }
      else if (!_tcscmp(m_type, _T("LogParserConfig")))
      {
         msg->setField(VID_POLICY_TYPE, static_cast<uint16_t>(AGENT_POLICY_LOG_PARSER));
      }
      else
      {
         return false;  // This policy type is not supported by old agents
      }
   }
   msg->setField(VID_GUID, m_guid);
   msg->setField(VID_VERSION, m_version);

   return true;
}

/**
 * Policy validation
 */
void GenericAgentPolicy::validate()
{
}

/**
 * Deploy policy to agent. Default implementation calls connector's deployPolicy() method
 */
void GenericAgentPolicy::deploy(shared_ptr<AgentPolicyDeploymentData> data)
{
   if (IsShutdownInProgress())
      return;

   shared_ptr<AgentConnectionEx> conn = data->node->getAgentConnection();
   if (conn == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("GenericAgentPolicy::deploy(%s): failed - no connection to agent"), data->debugId);
      return;
   }

   bool sendUpdate = true;
   m_contentLock.lock();

   if (!data->forceInstall && data->currVersion >= m_version && (m_flags & EXPAND_MACRO) == 0)
   {
      sendUpdate = false;
   }

   char *content = nullptr;
   if (m_flags & EXPAND_MACRO)
   {
      wchar_t *tmp = WideStringFromUTF8String(m_content);
      StringBuffer expanded = data->node->expandText(tmp);
      content = UTF8StringFromWideString(expanded.cstr());
      MemFree(tmp);
      BYTE newHash[MD5_DIGEST_SIZE];
      if (!data->forceInstall)
      {
         CalculateMD5Hash(reinterpret_cast<BYTE*>(content), strlen(content), newHash);
         if (!memcmp(newHash, data->currHash, MD5_DIGEST_SIZE))
            sendUpdate = false;
      }
   }
   else
   {
      content = MemCopyStringA(m_content);
   }
   m_contentLock.unlock();

   if (sendUpdate)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Calling GenericAgentPolicy::deploy at %s (type=%s, newTypeFormat=%d)"), data->debugId, m_type, data->newTypeFormat);

      NXCPMessage msg(conn->getProtocolVersion());
      if (createDeploymentMessage(&msg, content, data->newTypeFormat))
      {
         uint32_t rcc = conn->deployPolicy(&msg);
         if (rcc == RCC_SUCCESS)
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("GenericAgentPolicy::deploy(%s): policy successfully deployed"), data->debugId);
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("GenericAgentPolicy::deploy(%s) policy deploy failed: %s"), data->debugId, AgentErrorCodeToText(rcc));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("GenericAgentPolicy::deploy(%s): failed to create policy deployment message"), data->debugId);
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("GenericAgentPolicy::deploy(%s): policy not changed - nothing to install"), data->debugId);
   }

   MemFree(content);
}

/**
 * Serialize object to JSON
 */
json_t *GenericAgentPolicy::toJson() const
{
   json_t *root = json_object();
   json_object_set_new(root, "guid", json_string_t(m_guid.toString()));
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "type", json_string_t(m_type));
   json_object_set_new(root, "version", json_integer(m_version));
   json_object_set_new(root, "expandMacros", json_boolean((m_flags & EXPAND_MACRO) != 0));
   json_object_set_new(root, "lastModified", json_time_string(m_lastModified));
   json_object_set_new(root, "content", json_string(CHECK_NULL_EX_A(m_content)));
   return root;
}

/**
 * Create configuration export record. Problems that prevent export of policy parts are added to errors.
 * Raw flags are included as well because older servers read only "flags" on import.
 */
json_t *GenericAgentPolicy::createExportRecord(StringList *errors) const
{
   json_t *root = toJson();
   json_object_set_new(root, "flags", json_integer(m_flags));
   exportAdditionalData(root, errors);
   return root;
}

/**
 * Update policy from imported configuration
 */
void GenericAgentPolicy::updateFromImport(const ConfigEntry *config, ImportContext *context)
{
   _tcslcpy(m_name, config->getSubEntryValue(_T("name"), 0, _T("Unnamed")), MAX_OBJECT_NAME);
   _tcslcpy(m_type, config->getSubEntryValue(_T("type"), 0, _T("Unknown")), MAX_POLICY_TYPE_LEN);
   m_flags = config->getSubEntryValueAsUInt(_T("flags"));
   m_lastModified = static_cast<time_t>(config->getSubEntryValueAsInt64(_T("lastModified"), 0));
   if (m_lastModified == 0)
      m_lastModified = time(nullptr);
   const TCHAR *content = config->getSubEntryValue(_T("content"), 0, _T(""));
   MemFree(m_content);
   m_content = UTF8StringFromTString(content);
   importAdditionalData(config, context);
}

/**
 * Update policy from imported JSON configuration
 */
void GenericAgentPolicy::updateFromImport(json_t *data, ImportContext *context)
{
   String name = json_object_get_string(data, "name", _T("Unnamed"));
   _tcslcpy(m_name, name, MAX_OBJECT_NAME);
   String type = json_object_get_string(data, "type", _T("Unknown"));
   _tcslcpy(m_type, type, MAX_POLICY_TYPE_LEN);
   m_flags = json_object_get_uint32(data, "flags", 0);
   if (json_object_get_boolean(data, "expandMacros", (m_flags & EXPAND_MACRO) != 0))
      m_flags |= EXPAND_MACRO;
   else
      m_flags &= ~EXPAND_MACRO;
   time_t lastModified = json_object_get_time(data, "lastModified", 0);
   m_lastModified = (lastModified != 0) ? lastModified : time(nullptr);
   MemFree(m_content);
   m_content = MemCopyStringA(json_object_get_string_utf8(data, "content", ""));
   importAdditionalData(data, context);
}

/**
 * Import additional data.
 */
void GenericAgentPolicy::importAdditionalData(const ConfigEntry *config, ImportContext *context)
{
}

/**
 * Import additional data from JSON.
 */
void GenericAgentPolicy::importAdditionalData(json_t *data, ImportContext *context)
{
}

/**
 * Export additional data to JSON.
 */
void GenericAgentPolicy::exportAdditionalData(json_t *root, StringList *errors) const
{
}

/**
 * File information
 */
struct FileInfo
{
   uuid guid;
   uuid newGuid;
   TCHAR *path;
   uint32_t permissions;
   TCHAR *owner;
   TCHAR *group;

   FileInfo(const uuid& _guid, const TCHAR *_path, uint32_t _permissions, const TCHAR *_owner, const TCHAR *_group) : guid(_guid)
   {
      path = MemCopyString(_path);
      permissions = _permissions;
      owner = ((_owner != nullptr) && (*_owner != 0)) ? MemCopyString(_owner) : nullptr;
      group = ((_group != nullptr) && (*_group != 0)) ? MemCopyString(_group) : nullptr;
   }

   ~FileInfo()
   {
      MemFree(path);
      MemFree(owner);
      MemFree(group);
   }
};

/**
 * Build file list from path element
 */
static void BuildFileList(ConfigEntry *currEntry, StringBuffer *currPath, ObjectArray<FileInfo> *files, bool updateGuid, bool includeDirectories)
{
   if (currEntry->getSubEntryValueAsBoolean(_T("pendingDelete")))
      return;

   ConfigEntry *children = currEntry->findEntry(_T("children"));
   if (children == nullptr)
      return;

   size_t pathPos = currPath->length();

   currPath->append(currEntry->getAttribute(_T("name")));

   if (includeDirectories)
   {
      files->add(new FileInfo(uuid::NULL_UUID, currPath->cstr(), currEntry->getSubEntryValueAsUInt(_T("permissions")),
               currEntry->getSubEntryValue(_T("owner")), currEntry->getSubEntryValue(_T("ownerGroup"))));
   }

   currPath->append(_T("/"));

   unique_ptr<ObjectArray<ConfigEntry>> elements = children->getSubEntries(_T("*"));
   if (elements != nullptr)
   {
      for(int i = 0; i < elements->size(); i++)
      {
         ConfigEntry *e = elements->get(i);
         if (e->getSubEntryValueAsBoolean(_T("pendingDelete")))
            continue;
         uuid guid = e->getSubEntryValueAsUUID(_T("guid"));
         if (!guid.isNull())
         {
            size_t pos = currPath->length();
            currPath->append(e->getAttribute(_T("name")));
            auto f = new FileInfo(guid, currPath->cstr(), e->getSubEntryValueAsUInt(_T("permissions")),
                     e->getSubEntryValue(_T("owner")), e->getSubEntryValue(_T("ownerGroup")));
            files->add(f);
            currPath->shrink(currPath->length() - pos);
            if (updateGuid)
            {
               f->newGuid = uuid::generate();
               e->getSubEntries(_T("guid"))->get(0)->setValue(f->newGuid.toString());
            }
         }
         else
         {
            BuildFileList(e, currPath, files, updateGuid, includeDirectories);
         }
      }
   }

   currPath->shrink(currPath->length() - pathPos);
}

/**
 * Get file list from file policy configuration
 */
static unique_ptr<ObjectArray<FileInfo>> GetFilesFromConfig(const char* content, bool updateGuid = true)
{
   auto files = make_unique<ObjectArray<FileInfo>>(64, 64, Ownership::True);
   if ((content == nullptr) || (*content == 0))
      return files;

   Config data;
   data.loadXmlConfigFromMemory(content, static_cast<int>(strlen(content)), nullptr, "FileDeliveryPolicy", false);
   unique_ptr<ObjectArray<ConfigEntry>> rootElements = data.getSubEntries(_T("/elements"), _T("*"));
   if (rootElements != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Found elements"));
      for(int i = 0; i < rootElements->size(); i++)
      {
         StringBuffer path;
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Building file list"));
         BuildFileList(rootElements->get(i), &path, files.get(), updateGuid, false);
      }
   }
   return files;
}

/**
 * Get list of files to delete from file delivery policy configuration
 */
static StringList GetFilesToDeleteFromConfig(const char *content)
{
   StringList paths;
   if ((content == nullptr) || (*content == 0))
      return paths;

   Config data;
   data.loadXmlConfigFromMemory(content, static_cast<int>(strlen(content)), nullptr, "FileDeliveryPolicy", false);
   unique_ptr<ObjectArray<ConfigEntry>> entries = data.getSubEntries(_T("/filesToDelete"), _T("path"));
   if (entries != nullptr)
   {
      for(int i = 0; i < entries->size(); i++)
      {
         const TCHAR *path = entries->get(i)->getValue();
         if ((path != nullptr) && (*path != 0))
            paths.add(path);
      }
   }
   return paths;
}

/**
 * Restore file of file delivery policy from imported configuration. File is accepted only if its name is in
 * "FileDelivery-<GUID>" form, GUID is referenced by policy content (accepted file is removed from configFiles),
 * and decoded content matches declared size and MD5 hash (expectedHash is null if hash is missing or malformed).
 * Problems are reported to import context.
 */
static void ImportPolicyFile(const wchar_t *fileName, const char *base64Data, uint64_t size, bool compressed, const BYTE *expectedHash,
   uint64_t maxFileSize, ObjectArray<FileInfo> *configFiles, ImportContext *context, const wchar_t *policyName)
{
   uuid guid = (wcsncmp(fileName, L"FileDelivery-", 13) == 0) ? uuid::parse(&fileName[13]) : uuid::NULL_UUID;
   if (guid.isNull())
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Invalid file name \"%s\" while importing policy %s", fileName, policyName);
      return;
   }

   int index = -1;
   for(int i = 0; i < configFiles->size(); i++)
   {
      if (configFiles->get(i)->guid.equals(guid))
      {
         index = i;
         break;
      }
   }
   if (index == -1)
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"File %s is not referenced by policy %s", fileName, policyName);
      return;
   }
   configFiles->remove(index);

   if (expectedHash == nullptr)
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Missing or invalid hash for file %s while importing policy %s", fileName, policyName);
      return;
   }

   if (size > maxFileSize)
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"File %s is too large (" UINT64_FMT L" bytes, limit is " UINT64_FMT L" bytes) while importing policy %s",
         fileName, size, maxFileSize, policyName);
      return;
   }

   char *content;
   size_t contentSize;
   if (!base64_decode_alloc(base64Data, strlen(base64Data), &content, &contentSize) || (content == nullptr))
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Cannot decode base64 data for file %s while importing policy %s", fileName, policyName);
      return;
   }

   if (compressed)
   {
      char *buffer = MemAllocArrayNoInit<char>(static_cast<size_t>(size));
      uLongf uncompressedSize = static_cast<uLongf>(size);
      int rc = uncompress(reinterpret_cast<BYTE*>(buffer), &uncompressedSize, reinterpret_cast<BYTE*>(content), static_cast<uLong>(contentSize));
      MemFree(content);
      if (rc != Z_OK)
      {
         MemFree(buffer);
         context->log(NXLOG_WARNING, L"ImportFileData()", L"Cannot decompress file %s while importing policy %s", fileName, policyName);
         return;
      }
      content = buffer;
      contentSize = uncompressedSize;
   }

   if (contentSize != size)
   {
      MemFree(content);
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Size mismatch for file %s while importing policy %s", fileName, policyName);
      return;
   }

   BYTE hash[MD5_DIGEST_SIZE];
   CalculateMD5Hash(content, contentSize, hash);
   if (memcmp(hash, expectedHash, MD5_DIGEST_SIZE))
   {
      MemFree(content);
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Hash mismatch for file %s while importing policy %s", fileName, policyName);
      return;
   }

   StringBuffer fullPath(g_netxmsdDataDir);
   fullPath.append(DDIR_FILES FS_PATH_SEPARATOR L"FileDelivery-");
   fullPath.append(guid.toString());
   int fd = _wopen(fullPath, O_CREAT | O_TRUNC | O_WRONLY | O_BINARY, S_IRUSR | S_IWUSR);
   if (fd != -1)
   {
      bool success = (_write(fd, content, static_cast<unsigned int>(contentSize)) == static_cast<ssize_t>(contentSize));
      int writeError = errno;
      _close(fd);
      if (!success)
      {
         context->log(NXLOG_WARNING, L"ImportFileData()", L"Cannot write to file %s while importing policy %s (%s)", fileName, policyName, _wcserror(writeError));
         _wremove(fullPath);
      }
   }
   else
   {
      context->log(NXLOG_WARNING, L"ImportFileData()", L"Cannot create file %s while importing policy %s (%s)", fileName, policyName, _wcserror(errno));
   }
   MemFree(content);
}

/**
 * Loads files in base64 coding from imported config
 */
void FileDeliveryPolicy::importAdditionalData(const ConfigEntry *config, ImportContext *context)
{
   unique_ptr<ObjectArray<FileInfo>> configFiles = GetFilesFromConfig(m_content, false);
   ConfigEntry *fileRoot = config->findEntry(L"files");
   if (fileRoot != nullptr)
   {
      uint64_t maxFileSize = ConfigReadULong(L"AgentPolicy.MaxFileSize", 128 * 1024 * 1024);
      unique_ptr<ObjectArray<ConfigEntry>> files = fileRoot->getSubEntries(L"file");
      for(int i = 0; i < files->size(); i++)
      {
         ConfigEntry *file = files->get(i);

         const wchar_t *hashText = file->getSubEntryValue(L"hash", 0, L"");
         BYTE hash[MD5_DIGEST_SIZE];
         bool validHash = (wcslen(hashText) == MD5_DIGEST_SIZE * 2) && (StrToBin(hashText, hash, MD5_DIGEST_SIZE) == MD5_DIGEST_SIZE);

         char *base64Data = MBStringFromWideString(file->getSubEntryValue(L"data", 0, L""));
         ImportPolicyFile(file->getSubEntryValue(L"name", 0, L""), base64Data, file->getSubEntryValueAsUInt64(L"size"),
            file->getSubEntryValueAsBoolean(L"compression"), validHash ? hash : nullptr, maxFileSize, configFiles.get(), context, m_name);
         MemFree(base64Data);
      }
   }
   for(int i = 0; i < configFiles->size(); i++)
      context->log(NXLOG_WARNING, L"ImportFileData()", L"File with GUID %s missing from policy %s", configFiles->get(i)->guid.toString().cstr(), m_name);
}

/**
 * Loads files in base64 coding from imported config
 */
void FileDeliveryPolicy::importAdditionalData(json_t *data, ImportContext *context)
{
   json_t *files = json_object_get(data, "files");
   if (!json_is_array(files))
      return;

   unique_ptr<ObjectArray<FileInfo>> configFiles = GetFilesFromConfig(m_content, false);
   uint64_t maxFileSize = ConfigReadULong(L"AgentPolicy.MaxFileSize", 128 * 1024 * 1024);
   size_t index;
   json_t *file;
   json_array_foreach(files, index, file)
   {
      if (!json_is_object(file))
         continue;

      // Hash is exported as base64 encoded MD5 digest (24 characters)
      const char *hashText = json_object_get_string_utf8(file, "hash", "");
      char hash[MD5_DIGEST_SIZE + 2];
      size_t hashSize = sizeof(hash);
      bool validHash = (strlen(hashText) == 24) && base64_decode(hashText, 24, hash, &hashSize) && (hashSize == MD5_DIGEST_SIZE);

      ImportPolicyFile(json_object_get_string(file, "name", L""), json_object_get_string_utf8(file, "data", ""), json_object_get_uint64(file, "size", 0),
         json_object_get_boolean(file, "compression", false), validHash ? reinterpret_cast<BYTE*>(hash) : nullptr, maxFileSize, configFiles.get(), context, m_name);
   }
   for(int i = 0; i < configFiles->size(); i++)
      context->log(NXLOG_WARNING, L"ImportFileData()", L"File with GUID %s missing from policy %s", configFiles->get(i)->guid.toString().cstr(), m_name);
}

/**
 * Report file of file delivery policy that cannot be exported
 */
static void ReportFileExportError(StringList *errors, uint32_t templateId, const wchar_t *policyName, const wchar_t *filePath, const wchar_t *reason)
{
   StringBuffer message(L"File \"");
   message.append(filePath);
   message.append(L"\" in policy \"");
   message.append(policyName);
   message.append(L"\" of template \"");
   message.append(GetObjectName(templateId, L"Unknown"));
   message.append(L"\" [");
   message.append(templateId);
   message.append(L"]: ");
   message.append(reason);
   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Configuration export: %s", message.cstr());
   errors->add(message);
}

/**
 * Export additional data for FileDeliveryPolicy (files). Files that cannot be exported are skipped and reported in errors.
 */
void FileDeliveryPolicy::exportAdditionalData(json_t *root, StringList *errors) const
{
   unique_ptr<ObjectArray<FileInfo>> configFiles = GetFilesFromConfig(m_content, false);
   if (configFiles->isEmpty())
      return;

   uint64_t maxFileSize = ConfigReadULong(L"AgentPolicy.MaxFileSize", 128 * 1024 * 1024);
   json_t *files = json_array();
   for (int i = 0; i < configFiles->size(); i++)
   {
      FileInfo *file = configFiles->get(i);

      StringBuffer fileName(L"FileDelivery-");
      fileName.append(file->guid.toString());

      StringBuffer fullPath(g_netxmsdDataDir);
      fullPath.append(DDIR_FILES FS_PATH_SEPARATOR);
      fullPath.append(fileName);

      int fd = _topen(fullPath.cstr(), O_RDONLY | O_BINARY);
      if (fd == -1)
      {
         if (errno == ENOENT)
            ReportFileExportError(errors, m_ownerId, m_name, file->path, L"file is missing from server file store");
         else
            ReportFileExportError(errors, m_ownerId, m_name, file->path, StringBuffer(L"cannot open file (").append(_wcserror(errno)).append(L")"));
         continue;
      }

      NX_STAT_STRUCT st;
      if (NX_FSTAT(fd, &st) != 0)
      {
         ReportFileExportError(errors, m_ownerId, m_name, file->path, StringBuffer(L"cannot get file size (").append(_wcserror(errno)).append(L")"));
         _close(fd);
         continue;
      }

      uint64_t fileSize = static_cast<uint64_t>(st.st_size);
      if (fileSize >= maxFileSize)
      {
         StringBuffer reason(L"file is too large (");
         reason.append(fileSize);
         reason.append(L" bytes, limit is ");
         reason.append(maxFileSize);
         reason.append(L" bytes)");
         ReportFileExportError(errors, m_ownerId, m_name, file->path, reason);
         _close(fd);
         continue;
      }

      BYTE *content = MemAllocArrayNoInit<BYTE>(static_cast<size_t>(fileSize));
      ssize_t bytesRead = (fileSize > 0) ? _read(fd, content, static_cast<unsigned int>(fileSize)) : 0;
      int readError = errno;
      _close(fd);
      if (bytesRead != static_cast<ssize_t>(fileSize))
      {
         ReportFileExportError(errors, m_ownerId, m_name, file->path,
            (bytesRead < 0) ? StringBuffer(L"cannot read file (").append(_wcserror(readError)).append(L")") : StringBuffer(L"file was truncated while reading"));
         MemFree(content);
         continue;
      }

      json_t *fileData = json_object();
      json_object_set_new(fileData, "name", json_string_t(fileName));
      json_object_set_new(fileData, "size", json_integer(fileSize));

      const BYTE *data = content;
      size_t dataSize = static_cast<size_t>(fileSize);
      BYTE *compressedContent = nullptr;
      if (fileSize > 0)
      {
         uLongf compressedSize = compressBound(static_cast<uLong>(fileSize));
         compressedContent = MemAllocArrayNoInit<BYTE>(compressedSize);
         if ((compress(compressedContent, &compressedSize, content, static_cast<uLong>(fileSize)) == Z_OK) && (compressedSize < fileSize))
         {
            json_object_set_new(fileData, "compression", json_true());
            data = compressedContent;
            dataSize = compressedSize;
         }
      }
      json_object_set_new(fileData, "data", json_base64_string(data, dataSize));

      BYTE hash[MD5_DIGEST_SIZE];
      CalculateMD5Hash(content, static_cast<size_t>(fileSize), hash);
      json_object_set_new(fileData, "hash", json_base64_string(hash, MD5_DIGEST_SIZE));

      json_array_append_new(files, fileData);
      MemFree(compressedContent);
      MemFree(content);
   }

   if (json_array_size(files) > 0)
      json_object_set_new(root, "files", files);
   else
      json_decref(files);
}

/**
 * Modify from message and in case of duplicate - duplicate all physical files and update GUID
 */
uint32_t FileDeliveryPolicy::modifyFromMessage(const NXCPMessage& request)
{
   uint32_t result = GenericAgentPolicy::modifyFromMessage(request);
   if (result != RCC_SUCCESS)
      return result;

   if (request.getFieldAsBoolean(VID_DUPLICATE))
   {
      ObjectArray<FileInfo> files(64, 64, Ownership::True);
      m_contentLock.lock();
      if ((m_content != nullptr) && (*m_content != 0))
      {
         Config data;
         data.loadXmlConfigFromMemory(m_content, static_cast<int>(strlen(m_content)), nullptr, "FileDeliveryPolicy", false);
         unique_ptr<ObjectArray<ConfigEntry>> rootElements = data.getSubEntries(_T("/elements"), _T("*"));
         if (rootElements != nullptr)
         {
            for (int i = 0; i < rootElements->size(); i++)
            {
               StringBuffer path;
               BuildFileList(rootElements->get(i), &path, &files, true, false);
            }
         }
         MemFree(m_content);
         data.setTopLevelTag(_T("FileDeliveryPolicy"));
         m_content = data.createXml().getUTF8String();
      }
      m_contentLock.unlock();

      for (int i = 0; i < files.size(); i++)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::modifyFromMessage(): copy file and update GUID from %s to %s"),
                  files.get(i)->guid.toString().cstr(), files.get(i)->newGuid.toString().cstr());

         StringBuffer sourceFile = g_netxmsdDataDir;
         sourceFile.append(DDIR_FILES FS_PATH_SEPARATOR _T("FileDelivery-"));
         sourceFile.append(files.get(i)->guid.toString());

         StringBuffer destinationFile = g_netxmsdDataDir;
         destinationFile.append(DDIR_FILES FS_PATH_SEPARATOR _T("FileDelivery-"));
         destinationFile.append(files.get(i)->newGuid.toString());

         CopyFileOrDirectory(sourceFile, destinationFile);
      }
   }
   return result;
}

/**
 * Modify file delivery policy from JSON document. Stored files that are no longer referenced by
 * the new content are deleted.
 */
void FileDeliveryPolicy::modifyFromJSON(json_t *data)
{
   if (!json_is_string(json_object_get(data, "content")))
   {
      GenericAgentPolicy::modifyFromJSON(data);
      return;
   }

   m_contentLock.lock();
   unique_ptr<ObjectArray<FileInfo>> oldFiles = GetFilesFromConfig(m_content, false);
   m_contentLock.unlock();

   GenericAgentPolicy::modifyFromJSON(data);

   m_contentLock.lock();
   unique_ptr<ObjectArray<FileInfo>> newFiles = GetFilesFromConfig(m_content, false);
   m_contentLock.unlock();

   for(int i = 0; i < oldFiles->size(); i++)
   {
      const uuid& guid = oldFiles->get(i)->guid;
      bool referenced = false;
      for(int j = 0; j < newFiles->size(); j++)
      {
         if (newFiles->get(j)->guid.equals(guid))
         {
            referenced = true;
            break;
         }
      }
      if (referenced)
         continue;

      StringBuffer fileName = g_netxmsdDataDir;
      fileName.append(DDIR_FILES FS_PATH_SEPARATOR L"FileDelivery-");
      fileName.append(guid.toString());
      nxlog_debug_tag(DEBUG_TAG, 4, L"FileDeliveryPolicy::modifyFromJSON(%s): deleting file %s that is no longer referenced", m_name, fileName.cstr());
      _wremove(fileName);
   }
}

/**
 * File delivery policy destructor
 * deletes all files on policy deletion
 */
bool FileDeliveryPolicy::deleteFromDatabase(DB_HANDLE hdb)
{
   unique_ptr<ObjectArray<FileInfo>> files = GetFilesFromConfig(m_content);
   for (int i = 0; i < files->size(); i++)
   {
      String guid = files->get(i)->guid.toString();
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deleteFromDatabase(): deleting file %s"), guid.cstr());

      StringBuffer sourceFile = g_netxmsdDataDir;
      sourceFile.append(DDIR_FILES FS_PATH_SEPARATOR _T("FileDelivery-"));
      sourceFile.append(guid);

      _tremove(sourceFile);
   }

   return GenericAgentPolicy::deleteFromDatabase(hdb);
}

/**
 * Policy validation
 */
void FileDeliveryPolicy::validate()
{
   m_contentLock.lock();
   if (m_content == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::validate(): empty content"));
      m_contentLock.unlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("FileDeliveryPolicy::validate(): preparing file list"));
   unique_ptr<ObjectArray<FileInfo>> files = GetFilesFromConfig(m_content);
   m_contentLock.unlock();

   for(int i = 0; i < files->size(); i++)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::validate(): processing file path %s"), files->get(i)->path);

      StringBuffer localFile = g_netxmsdDataDir;
      localFile.append(DDIR_FILES FS_PATH_SEPARATOR _T("FileDelivery-"));
      localFile.append(files->get(i)->guid.toString());

      // Check if the file exists
      if (_taccess(localFile, F_OK) != 0)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::validate(): failed to find file %s"), files->get(i)->path);
         TCHAR description[MAX_PATH] = _T("Missing policy file ");
         _tcslcat(description, localFile, MAX_PATH);
         EventBuilder(EVENT_POLICY_VALIDATION_ERROR, GetServerEventSourceId())
            .param(_T("templateName"), GetObjectName(m_ownerId, _T("UNKNOWN")))
            .param(_T("templateId"), m_ownerId)
            .param(_T("policyName"), m_name)
            .param(_T("policyType"), m_type)
            .param(_T("policyId"), m_guid)
            .param(_T("additionalInfo"), description)
            .post();
      }
   }
}

/**
 * Check if file with given GUID is referenced by this policy
 */
bool FileDeliveryPolicy::hasFile(const uuid& fileGuid)
{
   m_contentLock.lock();
   if (m_content == nullptr)
   {
      m_contentLock.unlock();
      return false;
   }
   unique_ptr<ObjectArray<FileInfo>> files = GetFilesFromConfig(m_content, false);
   m_contentLock.unlock();

   for(int i = 0; i < files->size(); i++)
   {
      if (files->get(i)->guid.equals(fileGuid))
         return true;
   }
   return false;
}

/**
 * File permission bit masks
 */
#define FILE_PERM_OWNER_MASK     0x0007
#define FILE_PERM_GROUP_MASK     0x0038
#define FILE_PERM_EXECUTE_MASK   0x0124

/**
 * Convert file permissions to text
 */
static wchar_t *FilePermissionsToText(uint32_t bits, wchar_t *buffer)
{
   memcpy(buffer, L"rwxrwxrwx", sizeof(wchar_t) * 10);
   for(int i = 0; i <= 8; i++)
      if ((bits & (1 << i)) == 0)
         buffer[i] = L'-';
   return buffer;
}

/**
 * Mask out permission bits that cannot be enforced on Windows agent. Windows agent does not
 * set execute bits, and creates owner and group access entries only when corresponding names
 * are provided in policy. Bits that are not enforced will always be read back with values
 * derived from inherited ACEs, so they should be excluded from comparison.
 */
static inline uint32_t MaskWindowsPermissions(uint32_t permissions, const FileInfo *file)
{
   uint32_t mask = ~FILE_PERM_EXECUTE_MASK;
   if (file->owner == nullptr)
      mask &= ~FILE_PERM_OWNER_MASK;
   if (file->group == nullptr)
      mask &= ~FILE_PERM_GROUP_MASK;
   return permissions & mask;
}

/**
 * Deploy file delivery policy
 */
void FileDeliveryPolicy::deploy(shared_ptr<AgentPolicyDeploymentData> data)
{
   if (IsShutdownInProgress())
      return;

   nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): start deployment"), data->debugId);

   if (!data->newTypeFormat)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): failed - file delivery policy not supported by agent"), data->debugId);
      return;
   }

   shared_ptr<AgentConnectionEx> conn = data->node->createAgentConnection();
   if (conn == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): failed - no connection to agent"), data->debugId);
      return;
   }

   m_contentLock.lock();
   if (m_content == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): empty content)"), data->debugId);
      m_contentLock.unlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("FileDeliveryPolicy::deploy(%s): preparing file list"), data->debugId);
   unique_ptr<ObjectArray<FileInfo>> files = GetFilesFromConfig(m_content);
   StringList filesToDelete = GetFilesToDeleteFromConfig(m_content);
   m_contentLock.unlock();

   bool windowsAgent = !wcsncmp(data->node->getPlatformName(), L"windows-", 8);

   // Delete files from agent before uploading new ones
   for(int i = 0; (i < filesToDelete.size()) && !IsShutdownInProgress(); i++)
   {
      const TCHAR *path = filesToDelete.get(i);
      nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): deleting file %s from agent"), data->debugId, path);
      NXCPMessage request(CMD_FILEMGR_DELETE_FILE, conn->generateRequestId(), conn->getProtocolVersion());
      request.setField(VID_FILE_NAME, path);
      request.setField(VID_ALLOW_PATH_EXPANSION, true);
      NXCPMessage *response = conn->customRequest(&request);
      if (response != nullptr)
      {
         uint32_t rcc = response->getFieldAsUInt32(VID_RCC);
         delete response;
         if (rcc == ERR_SUCCESS)
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): file %s deleted from agent"), data->debugId, path);
         else
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): cannot delete file %s from agent (%s)"), data->debugId, path, AgentErrorCodeToText(rcc));
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): timeout waiting for agent response while deleting file %s"), data->debugId, path);
      }
   }

   StringList fileRequest;
   for (int i = 0; i < files->size(); i++)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): processing file path %s"), data->debugId, files->get(i)->path);
      fileRequest.add(files->get(i)->path);
   }
   ObjectArray<RemoteFileInfo> *remoteFiles;
   uint32_t rcc = conn->getFileSetInfo(&fileRequest, true, &remoteFiles);
   if (rcc != RCC_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): call to AgentConnection::getFileSetInfo failed (%s)"), data->debugId, AgentErrorCodeToText(rcc));
      return;
   }
   if (remoteFiles->size() != files->size())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): inconsistent number of elements returned by AgentConnection::getFileSetInfo (expected %d, returned %d)"),
               data->debugId, files->size(), remoteFiles->size());
      delete remoteFiles;
      return;
   }

   int processedCount = 0, failedCount = 0;
   for (int i = 0; (i < remoteFiles->size()) && !IsShutdownInProgress(); i++)
   {
      processedCount++;
      RemoteFileInfo *remoteFile = remoteFiles->get(i);
      if ((remoteFile->status() != ERR_SUCCESS) && (remoteFile->status() != ERR_FILE_STAT_FAILED))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): file %s with status %d skipped"), data->debugId, remoteFile->name(), remoteFile->status());
         failedCount++;
         continue;
      }

      bool failed = false;
      FileInfo *localFile = files->get(i);
      if (!localFile->guid.isNull())
      {
         // Regular file, check if upload is needed
         StringBuffer localFilePath(g_netxmsdDataDir);
         localFilePath.append(DDIR_FILES FS_PATH_SEPARATOR _T("FileDelivery-"));
         localFilePath.append(localFile->guid.toString());

         BYTE localHash[MD5_DIGEST_SIZE];
         if (!CalculateFileMD5Hash(localFilePath, localHash))
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): cannot read local file %s, upload of %s skipped"), data->debugId, localFilePath.cstr(), localFile->path);
            rcc = ERR_FILE_OPEN_ERROR;
            failed = true;
         }
         else if ((remoteFile->status() == ERR_FILE_STAT_FAILED) || memcmp(localHash, remoteFile->hash(), MD5_DIGEST_SIZE))
         {
            uint32_t bwLimit = data->node->getCustomAttributeAsUInt32(L"SysConfig:Agent.UploadBandwidthLimit", g_agentUploadBandwidthLimit);
            uint32_t bandwidthLimit = (bwLimit > 0) ? bwLimit * 1024 : 0;
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): uploading %s"), data->debugId, localFile->path);
            rcc = conn->uploadFile(localFilePath, remoteFile->name(), true, nullptr, NXCP_STREAM_COMPRESSION_NONE, bandwidthLimit);
            if (rcc == ERR_SUCCESS)
               nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): upload completed"), data->debugId);
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): upload failed (%s)"), data->debugId, AgentErrorCodeToText(rcc));
               failed = true;
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): remote file %s and local file %s are the same, synchronization skipped"), data->debugId, remoteFile->name(), localFilePath.cstr());
         }
      }
      else if (remoteFile->status() == ERR_FILE_STAT_FAILED)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): creating remote directory %s"), data->debugId, localFile->path);
         NXCPMessage request(CMD_FILEMGR_CREATE_FOLDER, conn->generateRequestId(), conn->getProtocolVersion());
         request.setField(VID_FILE_NAME, remoteFile->name());
         request.setField(VID_ALLOW_PATH_EXPANSION, true);
         NXCPMessage *response = conn->customRequest(&request);
         if (response != nullptr)
         {
            rcc = response->getFieldAsUInt32(VID_RCC);
            delete response;
         }
         else
         {
            rcc = ERR_REQUEST_TIMEOUT;
         }
         if (rcc == ERR_SUCCESS)
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): remote directory created"), data->debugId);
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): cannot create remote directory (%s)"), data->debugId, AgentErrorCodeToText(rcc));
            failed = true;
         }
      }

      // Windows agent reports owner name in DOMAIN\name format and does not support group ownership,
      // so owner can be compared only if policy contains domain qualified name, and group is never compared
      const wchar_t *ownerToCompare = localFile->owner;
      const wchar_t *groupToCompare = localFile->group;
      if (windowsAgent)
      {
         if ((ownerToCompare != nullptr) && (wcschr(ownerToCompare, L'\\') == nullptr))
            ownerToCompare = nullptr;
         groupToCompare = nullptr;
      }

      // Account names are case insensitive on Windows
      bool ownerChangeNeeded = (ownerToCompare != nullptr) &&
               (windowsAgent ?
                  (wcsicmp(CHECK_NULL_EX(remoteFile->ownerUser()), ownerToCompare) != 0) :
                  (wcscmp(CHECK_NULL_EX(remoteFile->ownerUser()), ownerToCompare) != 0));

      if (((remoteFile->status() == ERR_FILE_STAT_FAILED) && (rcc == ERR_SUCCESS) && ((localFile->owner != nullptr) || (groupToCompare != nullptr))) ||
          ownerChangeNeeded ||
          ((groupToCompare != nullptr) && _tcscmp(CHECK_NULL_EX(remoteFile->ownerGroup()), groupToCompare)))
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): changing ownership for %s to %s:%s"),
                  data->debugId, localFile->path, CHECK_NULL(localFile->owner), CHECK_NULL(localFile->group));
         rcc = conn->changeFileOwner(remoteFile->name(), true, localFile->owner, localFile->group);
         if (rcc == ERR_SUCCESS)
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): ownership changed"), data->debugId);
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): cannot change file ownership (%s)"), data->debugId, AgentErrorCodeToText(rcc));
            failed = true;
         }
      }

      uint32_t requiredPermissions = localFile->permissions;
      uint32_t currentPermissions = remoteFile->permissions();
      if (windowsAgent)
      {
         requiredPermissions = MaskWindowsPermissions(requiredPermissions, localFile);
         currentPermissions = MaskWindowsPermissions(currentPermissions, localFile);
      }
      // Zero means that permissions are not set in policy, agent rejects request to set them
      if ((localFile->permissions != 0) && (requiredPermissions != currentPermissions))
      {
         TCHAR buffer[16];
         nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): changing permissions for %s to %s"),
                  data->debugId, localFile->path, FilePermissionsToText(localFile->permissions, buffer));
         rcc = conn->changeFilePermissions(remoteFile->name(), true, localFile->permissions, localFile->owner, localFile->group);
         if (rcc == ERR_SUCCESS)
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): permissions changed"), data->debugId);
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("FileDeliveryPolicy::deploy(%s): cannot change permissions (%s)"), data->debugId, AgentErrorCodeToText(rcc));
            failed = true;
         }
      }

      if (failed)
         failedCount++;
   }
   delete remoteFiles;

   // Failed deletion is not counted: agent reports the same error for a file that was already deleted by previous deployment
   if (failedCount > 0)
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"File delivery policy deployment to %s completed with errors (%d of %d files failed)", data->debugId, failedCount, files->size());
   else if (processedCount < files->size())
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): policy deployment interrupted by server shutdown"), data->debugId);
   else
      nxlog_debug_tag(DEBUG_TAG, 4, _T("FileDeliveryPolicy::deploy(%s): policy successfully deployed"), data->debugId);
}

/**
 * Get event list used by policy
 */
void LogParserPolicy::getEventList(HashSet<uint32_t> *eventList) const
{
   TCHAR error[1024];
   ObjectArray<LogParser> *parsers = LogParser::createFromXml((const char *)m_content, strlen(m_content), error, 1024, EventNameResolver);
   if (parsers != nullptr)
   {
      for (int i = 0; i < parsers->size(); i++)
      {
         LogParser *parser = parsers->get(i);
         parser->getEventList(eventList);
         delete parser;
      }
      delete parsers;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("LogParserPolicy::getEventList: Cannot create parser from %s configuration"), m_name);
   }
}

/**
 * Checks if any of this policy's LogParsers is using specified event
 */
bool LogParserPolicy::isUsingEvent(uint32_t eventCode) const
{
   TCHAR error[1024];
   unique_ptr<ObjectArray<LogParser>> parsers(LogParser::createFromXml((const char*)m_content, strlen(m_content), error, 1024, EventNameResolver));
   if (parsers != nullptr)
   {
      parsers->setOwner(Ownership::True);
      if (parsers->get(0)->isUsingEvent(eventCode))
      {
         return true;
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("LogParserPolicy::isUsingEvent: Cannot create parser from %s configuration"), m_name);
   }
   return false;
}

/**
 * Remove policy from agent. Will destroy provided removal data.
 */
void RemoveAgentPolicy(const shared_ptr<AgentPolicyRemovalData>& data)
{
   if (IsShutdownInProgress())
      return;

   shared_ptr<AgentConnectionEx> conn = data->node->getAgentConnection();
   if (conn != nullptr)
   {
      uint32_t rcc = conn->uninstallPolicy(data->guid, data->policyType, data->newTypeFormat);
      if (rcc == ERR_SUCCESS)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("RemoveAgentPolicy(%s): policy successfully removed"), data->debugId);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("RemoveAgentPolicy(%s): policy removal failed: %s"), data->debugId, AgentErrorCodeToText(rcc));
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("RemoveAgentPolicy(%s): policy removal failed: no connection to agent"), data->debugId);
   }
}
