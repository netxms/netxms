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
** File: objtools.cpp
**
**/

#include "nxcore.h"
#include <netxms-regex.h>
#include <nxtools.h>
#include <nms_users.h>
#include <pugixml.h>
#include <nms_localization.h>

/**
 * Translate object class to applicable tool mask bit.
 * Returns 0 if class does not support object tools.
 */
static uint32_t ObjectClassToToolMask(int objectClass)
{
   switch (objectClass)
   {
      case OBJECT_NODE:
         return TOOL_APPLICABLE_NODE;
      case OBJECT_INTERFACE:
         return TOOL_APPLICABLE_INTERFACE;
      case OBJECT_SENSOR:
         return TOOL_APPLICABLE_SENSOR;
      case OBJECT_ACCESSPOINT:
         return TOOL_APPLICABLE_ACCESS_POINT;
      default:
         return 0;
   }
}

/**
 * Resolve parent node for an object-tool target object.
 * The target may be a Node (returned as-is) or an Interface/Sensor/AccessPoint,
 * in which case the owning Node is looked up via the class-specific relation.
 * Returns null pointer if class does not support object tools or if the owning
 * node is not set (standalone access point, sensor without gateway).
 */
shared_ptr<Node> GetParentNodeForObjectTool(const shared_ptr<NetObj>& object)
{
   if (object == nullptr)
      return shared_ptr<Node>();
   switch (object->getObjectClass())
   {
      case OBJECT_NODE:
         return static_pointer_cast<Node>(object);
      case OBJECT_INTERFACE:
         return static_cast<Interface&>(*object).getParentNode();
      case OBJECT_SENSOR:
         return static_pointer_cast<Node>(FindObjectById(static_cast<Sensor&>(*object).getGatewayNodeId(), OBJECT_NODE));
      case OBJECT_ACCESSPOINT:
         return static_cast<AccessPoint&>(*object).getController();
      default:
         return shared_ptr<Node>();
   }
}

/**
 * Object tool acl entry
 */
struct OBJECT_TOOL_ACL
{
   uint32_t toolId;
   uint32_t userId;
};

/**
 * Tool startup info
 */
struct TableToolStartupInfo
{
   uint32_t toolId;
   uint32_t requestId;
   uint32_t flags;
   shared_ptr<Node> node;
   ClientSession *session;
   wchar_t *toolData;
   StringMap *inputFields;
   StringMap *maskedInputFields;

   ~TableToolStartupInfo()
   {
      session->decRefCount();
      MemFree(toolData);
      delete inputFields;
      delete maskedInputFields;
   }
};

/**
 * SNMP table enumerator arguments
 */
struct SNMP_ENUM_ARGS
{
   uint32_t dwNumCols;
   wchar_t **ppszOidList;
   int32_t *pnFormatList;
   uint32_t dwFlags;
   shared_ptr<Node> pNode;
	Table *table;
};

/**
 * Rollback all querys, release BD connection, free prepared statement if not nullptr and return RCC_DB_FAILURE code
 */
static uint32_t ReturnDBFailure(DB_HANDLE hdb, DB_STATEMENT hStmt)
{
   DBRollback(hdb);
   if (hStmt != nullptr)
      DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
   return RCC_DB_FAILURE;
}

/**
 * Build a copy of input field map with values of masked fields replaced by "******".
 * Returns nullptr if list of masked fields or input field map is empty.
 */
static StringMap *BuildMaskedInputFields(const StringMap *real, const StringList *maskedNames)
{
   if ((maskedNames == nullptr) || maskedNames->isEmpty())
      return nullptr;
   if ((real == nullptr) || real->isEmpty())
      return nullptr;
   StringMap *copy = new StringMap(*real);
   for(int i = 0; i < maskedNames->size(); i++)
   {
      if (copy->contains(maskedNames->get(i)))
         copy->set(maskedNames->get(i), L"******");
   }
   return copy;
}

/**
 * Sniff image MIME type from leading magic bytes
 */
static const wchar_t *SniffImageMimeType(const BYTE *data, size_t size)
{
   if ((size >= 8) && (memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0))
      return L"image/png";
   if ((size >= 6) && ((memcmp(data, "GIF87a", 6) == 0) || (memcmp(data, "GIF89a", 6) == 0)))
      return L"image/gif";
   if ((size >= 3) && (memcmp(data, "\xff\xd8\xff", 3) == 0))
      return L"image/jpeg";
   if ((size >= 2) && (memcmp(data, "BM", 2) == 0))
      return L"image/bmp";
   if ((size >= 1) && (data[0] == '<'))
      return L"image/svg+xml";
   return L"image/png";
}

/**
 * Look up the currently assigned icon UUID for an existing object tool.
 * Returns null UUID if the tool has no icon or the row does not exist.
 */
static uuid GetExistingObjectToolIcon(DB_HANDLE hdb, uint32_t toolId)
{
   uuid result;
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT icon FROM object_tools WHERE tool_id=?");
   if (hStmt == nullptr)
      return result;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hRes = DBSelectPrepared(hStmt);
   if ((hRes != nullptr) && (DBGetNumRows(hRes) > 0))
      result = DBGetFieldGUID(hRes, 0, 0);
   if (hRes != nullptr)
      DBFreeResult(hRes);
   DBFreeStatement(hStmt);
   return result;
}

/**
 * Copy object tool name with menu mnemonic markers removed ("&" stripped, "&&" collapsed to "&").
 */
static void RemoveToolNameMnemonics(const wchar_t *toolName, wchar_t *buffer, size_t size)
{
   size_t j = 0;
   for(size_t i = 0; (toolName[i] != 0) && (j < size - 1); i++)
   {
      if (toolName[i] == L'&')
      {
         if (toolName[i + 1] != L'&')
            continue;
         i++;
      }
      buffer[j++] = toolName[i];
   }
   buffer[j] = 0;
}

/**
 * Pick image library name for an imported object tool icon. Image library has
 * UNIQUE(name, category) and name varchar(63); on conflict append the tool ID.
 */
static void BuildObjectToolImageName(uint32_t toolId, const TCHAR *toolName, wchar_t *outName, size_t outSize, DB_HANDLE hdb)
{
   wchar_t cleanName[256];
   RemoveToolNameMnemonics(toolName, cleanName, 256);
   nx_swprintf(outName, outSize, L"Object tool: %.48ls", cleanName);
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT 1 FROM images WHERE name=? AND category='Object Tools'");
   if (hStmt == nullptr)
      return;
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, outName, DB_BIND_STATIC);
   DB_RESULT hRes = DBSelectPrepared(hStmt);
   bool conflict = (hRes != nullptr) && (DBGetNumRows(hRes) > 0);
   if (hRes != nullptr)
      DBFreeResult(hRes);
   DBFreeStatement(hStmt);
   if (conflict)
      nx_swprintf(outName, outSize, L"Object tool: %.36ls-%u", cleanName, toolId);
}

/**
 * Resolve mimetype: caller-supplied UTF-8 string (from export) wins; fall back
 * to magic-byte sniffing. Output goes into outBuf (64 wchars) when needed.
 */
static const wchar_t *ResolveIconMimeType(const char *mimeTypeUtf8, const BYTE *binData, size_t binSize, wchar_t *outBuf, size_t outSize)
{
   if ((mimeTypeUtf8 != nullptr) && (*mimeTypeUtf8 != 0))
   {
      utf8_to_wchar(mimeTypeUtf8, -1, outBuf, outSize);
      outBuf[outSize - 1] = 0;
      return outBuf;
   }
   return SniffImageMimeType(binData, binSize);
}

/**
 * Resolve an imported object tool icon into an image library row. New-format
 * exports carry an explicit iconId (UUID); legacy exports only carry the
 * hex-encoded bytes. Returns the GUID to bind into object_tools.icon, or
 * null UUID when neither input is usable.
 *
 * Decision summary:
 *   iconId present and row exists locally:
 *     - bytes match (or none in export)   -> reuse, no writes
 *     - category == "Object Tools"        -> UPDATE bytes+mimetype in place
 *     - other category (user repurposed)  -> reuse UUID, don't touch bytes
 *   iconId present but not in library:
 *     - bytes available                   -> INSERT with the source UUID (preserves identity)
 *     - no bytes                          -> null UUID (dangling reference)
 *   iconId absent (legacy export), bytes present:
 *     - existingIconGuid bytes match      -> reuse, no writes (idempotent re-import)
 *     - heuristic: same name pattern,
 *       category == "Object Tools", sole
 *       referrer of existingIconGuid      -> UPDATE in place
 *     - otherwise                         -> INSERT new row
 */
static uuid ImportObjectToolIcon(DB_HANDLE hdb, uint32_t toolId, const TCHAR *toolName,
      const TCHAR *iconIdStr, const TCHAR *hexBytes, const char *mimeTypeUtf8,
      const uuid& existingIconGuid)
{
   // Parse incoming icon identity from the export
   uuid incomingIconGuid;
   if ((iconIdStr != nullptr) && (iconIdStr[0] != 0))
   {
      uuid parsed = uuid::parse(iconIdStr);
      if (!parsed.isNull())
         incomingIconGuid = parsed;
   }

   // Decode incoming hex bytes
   BYTE *binData = nullptr;
   size_t binSize = 0;
   if ((hexBytes != nullptr) && (hexBytes[0] != 0))
   {
      binSize = _tcslen(hexBytes) / 2;
      if (binSize > 0)
      {
         binData = MemAllocArray<BYTE>(binSize);
         binSize = StrToBin(hexBytes, binData, binSize);
         if (binSize == 0)
         {
            MemFree(binData);
            binData = nullptr;
         }
      }
   }

   if (incomingIconGuid.isNull() && (binData == nullptr))
      return uuid::NULL_UUID;

   // ---- New-format path: iconId is authoritative ----
   if (!incomingIconGuid.isNull())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT category,image_data FROM images WHERE guid=?");
      if (hStmt == nullptr)
      {
         MemFree(binData);
         return uuid::NULL_UUID;
      }
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, incomingIconGuid);
      DB_RESULT hRes = DBSelectPrepared(hStmt);
      bool rowExists = (hRes != nullptr) && (DBGetNumRows(hRes) > 0);

      if (rowExists)
      {
         wchar_t category[64];
         DBGetField(hRes, 0, 0, category, 64);
         size_t existingSize = 0;
         BYTE *existingData = DBGetFieldBinary(hRes, 0, 1, &existingSize);
         DBFreeResult(hRes);
         DBFreeStatement(hStmt);

         bool bytesMatch = (binData == nullptr) ||
               ((existingData != nullptr) && (existingSize == binSize) && !memcmp(existingData, binData, binSize));
         MemFree(existingData);

         if (bytesMatch || wcscmp(category, L"Object Tools"))
         {
            // Reuse without writes: identical content, or user repurposed the row.
            MemFree(binData);
            return incomingIconGuid;
         }

         // UPDATE in place — matching UUID + Object Tools category is strong identity signal.
         wchar_t mimeBuf[64];
         const wchar_t *mimeType = ResolveIconMimeType(mimeTypeUtf8, binData, binSize, mimeBuf, 64);
         DB_STATEMENT hUpdate = DBPrepare(hdb, L"UPDATE images SET mimetype=?,image_data=? WHERE guid=?");
         if (hUpdate == nullptr)
         {
            MemFree(binData);
            return uuid::NULL_UUID;
         }
         DBBind(hUpdate, 1, DB_SQLTYPE_VARCHAR, mimeType, DB_BIND_STATIC);
         DBBind(hUpdate, 2, DB_SQLTYPE_TEXT, binData, binSize, DB_BIND_DYNAMIC);
         DBBind(hUpdate, 3, DB_SQLTYPE_VARCHAR, incomingIconGuid);
         bool ok = DBExecute(hUpdate);
         DBFreeStatement(hUpdate);
         return ok ? incomingIconGuid : uuid::NULL_UUID;
      }

      if (hRes != nullptr)
         DBFreeResult(hRes);
      DBFreeStatement(hStmt);

      // Row missing locally — can only materialize if bytes are in the export.
      if (binData == nullptr)
         return uuid::NULL_UUID;

      wchar_t mimeBuf[64];
      const wchar_t *mimeType = ResolveIconMimeType(mimeTypeUtf8, binData, binSize, mimeBuf, 64);
      wchar_t imageName[64];
      BuildObjectToolImageName(toolId, toolName, imageName, 64, hdb);

      DB_STATEMENT hInsert = DBPrepare(hdb,
            L"INSERT INTO images (guid,name,category,mimetype,protected,image_data) VALUES (?,?,'Object Tools',?,0,?)");
      if (hInsert == nullptr)
      {
         MemFree(binData);
         return uuid::NULL_UUID;
      }
      DBBind(hInsert, 1, DB_SQLTYPE_VARCHAR, incomingIconGuid);
      DBBind(hInsert, 2, DB_SQLTYPE_VARCHAR, imageName, DB_BIND_STATIC);
      DBBind(hInsert, 3, DB_SQLTYPE_VARCHAR, mimeType, DB_BIND_STATIC);
      DBBind(hInsert, 4, DB_SQLTYPE_TEXT, binData, binSize, DB_BIND_DYNAMIC);
      bool ok = DBExecute(hInsert);
      DBFreeStatement(hInsert);
      return ok ? incomingIconGuid : uuid::NULL_UUID;
   }

   // ---- Legacy-format path: only bytes available, fall back to heuristic ----
   if (!existingIconGuid.isNull())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT category,name,image_data FROM images WHERE guid=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, existingIconGuid);
         DB_RESULT hRes = DBSelectPrepared(hStmt);
         if ((hRes != nullptr) && (DBGetNumRows(hRes) > 0))
         {
            wchar_t category[64], imageName[64];
            DBGetField(hRes, 0, 0, category, 64);
            DBGetField(hRes, 0, 1, imageName, 64);
            size_t existingSize = 0;
            BYTE *existingData = DBGetFieldBinary(hRes, 0, 2, &existingSize);
            DBFreeResult(hRes);
            DBFreeStatement(hStmt);

            bool bytesMatch = (existingData != nullptr) && (existingSize == binSize) && !memcmp(existingData, binData, binSize);
            MemFree(existingData);
            if (bytesMatch)
            {
               MemFree(binData);
               return existingIconGuid;
            }

            wchar_t cleanName[256];
            RemoveToolNameMnemonics(toolName, cleanName, 256);
            wchar_t expectedPrimary[64], expectedSuffixed[64];
            nx_swprintf(expectedPrimary, 64, L"Object tool: %.48ls", cleanName);
            nx_swprintf(expectedSuffixed, 64, L"Object tool: %.36ls-%u", cleanName, toolId);
            bool nameAndCategoryMatch = !wcscmp(category, L"Object Tools") &&
                  (!wcscmp(imageName, expectedPrimary) || !wcscmp(imageName, expectedSuffixed));

            bool soleReferrer = false;
            if (nameAndCategoryMatch)
            {
               DB_STATEMENT hRef = DBPrepare(hdb, L"SELECT COUNT(*) FROM object_tools WHERE icon=? AND tool_id<>?");
               if (hRef != nullptr)
               {
                  DBBind(hRef, 1, DB_SQLTYPE_VARCHAR, existingIconGuid);
                  DBBind(hRef, 2, DB_SQLTYPE_INTEGER, toolId);
                  DB_RESULT hResRef = DBSelectPrepared(hRef);
                  soleReferrer = (hResRef != nullptr) && (DBGetNumRows(hResRef) > 0) && (DBGetFieldLong(hResRef, 0, 0) == 0);
                  if (hResRef != nullptr)
                     DBFreeResult(hResRef);
                  DBFreeStatement(hRef);
               }
            }

            if (nameAndCategoryMatch && soleReferrer)
            {
               wchar_t mimeBuf[64];
               const wchar_t *mimeType = ResolveIconMimeType(mimeTypeUtf8, binData, binSize, mimeBuf, 64);
               DB_STATEMENT hUpdate = DBPrepare(hdb, L"UPDATE images SET mimetype=?,image_data=? WHERE guid=?");
               if (hUpdate == nullptr)
               {
                  MemFree(binData);
                  return uuid::NULL_UUID;
               }
               DBBind(hUpdate, 1, DB_SQLTYPE_VARCHAR, mimeType, DB_BIND_STATIC);
               DBBind(hUpdate, 2, DB_SQLTYPE_TEXT, binData, binSize, DB_BIND_DYNAMIC);
               DBBind(hUpdate, 3, DB_SQLTYPE_VARCHAR, existingIconGuid);
               bool ok = DBExecute(hUpdate);
               DBFreeStatement(hUpdate);
               return ok ? existingIconGuid : uuid::NULL_UUID;
            }
         }
         else
         {
            if (hRes != nullptr)
               DBFreeResult(hRes);
            DBFreeStatement(hStmt);
         }
      }
   }

   // Fall through: INSERT fresh row with newly generated UUID
   wchar_t mimeBuf[64];
   const wchar_t *mimeType = ResolveIconMimeType(mimeTypeUtf8, binData, binSize, mimeBuf, 64);
   wchar_t imageName[64];
   BuildObjectToolImageName(toolId, toolName, imageName, 64, hdb);

   uuid imageGuid = uuid::generate();
   DB_STATEMENT hInsert = DBPrepare(hdb,
         L"INSERT INTO images (guid,name,category,mimetype,protected,image_data) VALUES (?,?,'Object Tools',?,0,?)");
   if (hInsert == nullptr)
   {
      MemFree(binData);
      return uuid::NULL_UUID;
   }
   DBBind(hInsert, 1, DB_SQLTYPE_VARCHAR, imageGuid);
   DBBind(hInsert, 2, DB_SQLTYPE_VARCHAR, imageName, DB_BIND_STATIC);
   DBBind(hInsert, 3, DB_SQLTYPE_VARCHAR, mimeType, DB_BIND_STATIC);
   DBBind(hInsert, 4, DB_SQLTYPE_TEXT, binData, binSize, DB_BIND_DYNAMIC);
   bool ok = DBExecute(hInsert);
   DBFreeStatement(hInsert);
   return ok ? imageGuid : uuid::NULL_UUID;
}

/**
 * Check if tool with given id exist and is a table tool
 */
bool NXCORE_EXPORTABLE IsTableTool(uint32_t toolId)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT tool_type FROM object_tools WHERE tool_id=?");
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return false;
   }

   bool bResult = false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         int type = DBGetFieldLong(hResult, 0, 0);
         bResult = ((type == TOOL_TYPE_SNMP_TABLE) || (type == TOOL_TYPE_AGENT_TABLE) || (type == TOOL_TYPE_AGENT_LIST));
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   DBFreeStatement(hStmt);
   return bResult;
}

/**
 * Check if user has access to the tool
 */
bool NXCORE_EXPORTABLE CheckObjectToolAccess(uint32_t toolId, uint32_t userId)
{
   if (userId == 0)
      return true;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT user_id FROM object_tools_acl WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return false;
   }

   bool result = false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
		int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
			uint32_t id = DBGetFieldULong(hResult, i, 0);
			if ((id == userId) || (id == GROUP_EVERYONE))
			{
				result = true;
				break;
			}
			if (id & GROUP_FLAG)
			{
				if (CheckUserMembership(userId, id))
				{
					result = true;
					break;
				}
			}
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
   return result;
}

/**
 * Agent table tool execution thread
 */
static void GetAgentTable(TableToolStartupInfo *toolData)
{
   NXCPMessage msg(CMD_TABLE_DATA, toolData->requestId);

   TCHAR *tableName = _tcschr(toolData->toolData, _T('\x7F'));
   if (tableName != nullptr)
   {
      *tableName = 0;
      tableName++;
      StringBuffer expandedTableName = toolData->node->expandText(tableName, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
            toolData->session->getLoginName(), nullptr, nullptr, toolData->inputFields, nullptr);
      shared_ptr<AgentConnectionEx> pConn = toolData->node->createAgentConnection();
      if (pConn != nullptr)
      {
         Table *table;
         UINT32 err = pConn->getTable(expandedTableName.cstr(), &table);
         if (err == ERR_SUCCESS)
         {
            // Convert data types returned by agent into table tool codes
            for(int i = 0; i < table->getNumColumns(); i++)
            {
               switch(table->getColumnDefinition(i)->getDataType())
               {
                  case DCI_DT_INT:
                  case DCI_DT_UINT:
                  case DCI_DT_INT64:
                  case DCI_DT_UINT64:
                  case DCI_DT_COUNTER32:
                  case DCI_DT_COUNTER64:
                     table->setColumnDataType(i, CFMT_INTEGER);
                     break;
                  case DCI_DT_FLOAT:
                     table->setColumnDataType(i, CFMT_FLOAT);
                     break;
                  default:
                     table->setColumnDataType(i, CFMT_STRING);
                     break;
               }
            }

            msg.setField(VID_RCC, RCC_SUCCESS);
            const StringMap *titleFields = (toolData->maskedInputFields != nullptr) ? toolData->maskedInputFields : toolData->inputFields;
            StringBuffer expandedTitle = toolData->node->expandText(toolData->toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                  toolData->session->getLoginName(), nullptr, nullptr, titleFields, nullptr);
            table->setTitle(expandedTitle.cstr());
            table->fillMessage(&msg, 0, -1);
            delete table;
         }
         else
         {
            msg.setField(VID_RCC, AgentErrorToRCC(err));
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_COMM_FAILURE);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   // Send response to client
   toolData->session->sendMessage(msg);
   delete toolData;
}

/**
 * Agent list tool execution thread
 */
static void GetAgentList(TableToolStartupInfo *toolData)
{
   NXCPMessage msg(CMD_TABLE_DATA, toolData->requestId);

   // Parse tool data. For agent table, it should have the following format:
   // table_title<separator>enum<separator>matching_regexp
   // where <separator> is a character with code 0x7F
   TCHAR *listName = _tcschr(toolData->toolData, _T('\x7F'));
   TCHAR *regex = nullptr;
   if (listName != nullptr)
   {
      *listName = 0;
      listName++;
      regex = _tcschr(listName, _T('\x7F'));
      if (regex != nullptr)
      {
         *regex = 0;
         regex++;
      }
   }

   Table table;
   const StringMap *titleFields = (toolData->maskedInputFields != nullptr) ? toolData->maskedInputFields : toolData->inputFields;
   StringBuffer expandedTitle = toolData->node->expandText(toolData->toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
         toolData->session->getLoginName(), nullptr, nullptr, titleFields, nullptr);
   table.setTitle(expandedTitle.cstr());

   if ((listName != nullptr) && (regex != nullptr))
   {
      // Load column information
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT col_name,col_format,col_substr FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolData->toolId);

         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int numCols = DBGetNumRows(hResult);
            if (numCols > 0)
            {
               TCHAR buffer[1024];

               int *pnSubstrPos = MemAllocArray<int>(numCols);
               for(int i = 0; i < numCols; i++)
               {
                  DBGetField(hResult, i, 0, buffer, 256);
                  table.addColumn(buffer, DBGetFieldULong(hResult, i, 1));
                  pnSubstrPos[i] = DBGetFieldLong(hResult, i, 2);
               }

               const char *eptr;
               int eoffset;
               PCRE *preg = _pcre_compile_t(reinterpret_cast<const PCRE_TCHAR*>(regex), PCRE_COMMON_FLAGS | PCRE_CASELESS, &eptr, &eoffset, nullptr);
               if (preg != nullptr)
               {
                  shared_ptr<AgentConnectionEx> pConn = toolData->node->createAgentConnection();
                  if (pConn != nullptr)
                  {
                     StringBuffer expandedListName = toolData->node->expandText(listName, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                           toolData->session->getLoginName(), nullptr, nullptr, toolData->inputFields, nullptr);
                     StringList *values;
                     uint32_t rcc = pConn->getList(expandedListName.cstr(), &values);
                     if (rcc == ERR_SUCCESS)
                     {
                        Buffer<int, 64> offsets((numCols + 1) * 3);
                        for(int i = 0; i < values->size(); i++)
                        {
                           const TCHAR *line = values->get(i);
                           if (_pcre_exec_t(preg, nullptr, reinterpret_cast<const PCRE_TCHAR*>(line), static_cast<int>(_tcslen(line)), 0, 0, offsets, (numCols + 1) * 3) >= 0)
                           {
                              table.addRow();

                              // Write data for current row into message
                              for(int j = 0; j < numCols; j++)
                              {
                                 int pos = pnSubstrPos[j];
                                 if (offsets[pos * 2] != -1)
                                 {
                                    size_t len = std::min(static_cast<size_t>(offsets[pos * 2 + 1] - offsets[pos * 2]), sizeof(buffer) / sizeof(TCHAR) - 1);
                                    memcpy(buffer, &line[offsets[pos * 2]], len * sizeof(TCHAR));
                                    buffer[len] = 0;
                                 }
                                 else
                                 {
                                    buffer[0] = 0;
                                 }
                                 table.set(j, buffer);
                              }
                           }
                        }
                        delete values;

                        msg.setField(VID_RCC, RCC_SUCCESS);
                        table.fillMessage(&msg, 0, -1);
                     }
                     else
                     {
                        msg.setField(VID_RCC, AgentErrorToRCC(rcc));
                     }
                  }
                  else
                  {
                     msg.setField(VID_RCC, RCC_COMM_FAILURE);
                  }
                  _pcre_free_t(preg);
               }
               else     // Regexp compilation failed
               {
                  msg.setField(VID_RCC, RCC_BAD_REGEXP);
               }
               MemFree(pnSubstrPos);
            }
            else  // No columns defined
            {
               msg.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
            DBFreeResult(hResult);
         }
         else     // Cannot load column info from DB
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
  }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   // Send response to client
   toolData->session->sendMessage(msg);
   delete toolData;
}

/**
 * Add SNMP variable value to results list
 */
static void AddSNMPResult(Table *table, int column, SNMP_Variable *pVar, LONG nFmt, const Node& pNode)
{
   TCHAR buffer[4096];
   if (pVar != nullptr)
   {
      switch(nFmt)
      {
         case CFMT_MAC_ADDR:
            pVar->getValueAsMACAddr().toString(buffer);
            break;
         case CFMT_IP_ADDR:
            pVar->getValueAsIPAddr(buffer);
            break;
         case CFMT_IFINDEX:   // Column is an interface index, convert to interface name
         {
            uint32_t dwIndex = pVar->getValueAsUInt();
            shared_ptr<Interface> pInterface = pNode.findInterfaceByIndex(dwIndex);
            if (pInterface != nullptr)
            {
               _tcslcpy(buffer, pInterface->getName(), 4096);
            }
            else
            {
               if (dwIndex == 0)    // Many devices uses index 0 for internal MAC, etc.
                  _tcscpy(buffer, _T("INTERNAL"));
               else
                  _sntprintf(buffer, 64, _T("%d"), dwIndex);
            }
            break;
         }
         default:
         {
            FormatSNMPValue(pVar, buffer, 4096);
            break;
         }
      }
   }
   else
   {
      buffer[0] = 0;
   }
	table->set(column, buffer);
}

/**
 * Handler for SNMP table enumeration
 */
static uint32_t TableHandler(SNMP_Variable *pVar, SNMP_Transport *pTransport, SNMP_ENUM_ARGS *args)
{
   TCHAR szOid[MAX_OID_LEN * 4], szSuffix[MAX_OID_LEN * 4];
   uint32_t result, varbindName[MAX_OID_LEN];
   size_t nameLen;

   // Create index (OID suffix) for columns
   if (args->dwFlags & TF_SNMP_INDEXED_BY_VALUE)
   {
      _sntprintf(szSuffix, MAX_OID_LEN * 4, _T(".%u"), pVar->getValueAsUInt());
   }
   else
   {
      nameLen = SnmpParseOID(args->ppszOidList[0], varbindName, MAX_OID_LEN);
      const SNMP_ObjectId& oid = pVar->getName();
      SnmpConvertOIDToText(oid.length() - nameLen, (UINT32 *)&(oid.value())[nameLen], szSuffix, MAX_OID_LEN * 4);
   }

   // Get values for other columns
   if (args->dwNumCols > 1)
   {
      SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), pTransport->getSnmpVersion());
      for(uint32_t i = 1; i < args->dwNumCols; i++)
      {
         _tcscpy(szOid, args->ppszOidList[i]);
         _tcscat(szOid, szSuffix);
         nameLen = SnmpParseOID(szOid, varbindName, MAX_OID_LEN);
         if (nameLen != 0)
         {
            request.bindVariable(new SNMP_Variable(varbindName, nameLen));
         }
      }

      SNMP_PDU *response;
      result = pTransport->doRequest(&request, &response);
      if (result == SNMP_ERR_SUCCESS)
      {
         if ((response->getNumVariables() > 0) && (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS))
         {
            args->table->addRow();

            // Add first column to results
            AddSNMPResult(args->table, 0, pVar, args->pnFormatList[0], *args->pNode);

            for(uint32_t i = 1; i < args->dwNumCols; i++)
               AddSNMPResult(args->table, i, response->getVariable(i - 1), args->pnFormatList[i], *args->pNode);
         }
         delete response;
      }
   }
   else  // single column
   {
      args->table->addRow();

      // Add first column to results
      AddSNMPResult(args->table, 0, pVar, args->pnFormatList[0], *args->pNode);
      result = SNMP_ERR_SUCCESS;
   }
   return result;
}

/**
 * SNMP table tool execution thread
 */
static void GetSNMPTable(TableToolStartupInfo *toolData)
{
   TCHAR buffer[256];
   SNMP_ENUM_ARGS args;
	Table table;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   NXCPMessage msg(CMD_TABLE_DATA, toolData->requestId);

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT col_name,col_oid,col_format FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolData->toolId);

      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int numColumns = DBGetNumRows(hResult);
         if (numColumns > 0)
         {
            args.dwNumCols = numColumns;
            args.ppszOidList = MemAllocArrayNoInit<TCHAR*>(numColumns);
            args.pnFormatList = MemAllocArrayNoInit<int32_t>(numColumns);
            args.dwFlags = toolData->flags;
            args.pNode = toolData->node;
            args.table = &table;
            for(int i = 0; i < numColumns; i++)
            {
               DBGetField(hResult, i, 0, buffer, 256);
               wchar_t *rawOid = DBGetField(hResult, i, 1, nullptr, 0);
               StringBuffer expandedOid = toolData->node->expandText(rawOid, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                     toolData->session->getLoginName(), nullptr, nullptr, toolData->inputFields, nullptr);
               MemFree(rawOid);
               args.ppszOidList[i] = MemCopyString(expandedOid.cstr());
               args.pnFormatList[i] = DBGetFieldLong(hResult, i, 2);
               table.addColumn(buffer, args.pnFormatList[i]);
            }

            // Enumerate
            if (toolData->node->callSnmpEnumerate(args.ppszOidList[0], TableHandler, &args) == SNMP_ERR_SUCCESS)
            {
               // Fill in message with results
               msg.setField(VID_RCC, RCC_SUCCESS);
               const StringMap *titleFields = (toolData->maskedInputFields != nullptr) ? toolData->maskedInputFields : toolData->inputFields;
               StringBuffer expandedTitle = toolData->node->expandText(toolData->toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                     toolData->session->getLoginName(), nullptr, nullptr, titleFields, nullptr);
               table.setTitle(expandedTitle.cstr());
               table.fillMessage(&msg, 0, -1);
            }
            else
            {
               msg.setField(VID_RCC, RCC_SNMP_ERROR);
            }

            // Cleanup
            for(int i = 0; i < numColumns; i++)
               MemFree(args.ppszOidList[i]);
            MemFree(args.ppszOidList);
            MemFree(args.pnFormatList);
         }
         else
         {
            msg.setField(VID_RCC, RCC_INTERNAL_ERROR);
         }
         DBFreeResult(hResult);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      msg.setField(VID_RCC, RCC_DB_FAILURE);
   }
   DBConnectionPoolReleaseConnection(hdb);

   // Send response to client
   toolData->session->sendMessage(msg);
   delete toolData;
}

/**
 * Execute table tool
 */
uint32_t ExecuteTableTool(uint32_t toolId, const shared_ptr<Node>& node, uint32_t requestId, ClientSession *session, const StringMap *inputFields, const StringList *maskedFields)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_type,tool_data,flags FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc = RCC_SUCCESS;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         int32_t toolType = DBGetFieldLong(hResult, 0, 0);
         if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
         {
            session->incRefCount();
            auto startupInfo = new TableToolStartupInfo();
            startupInfo->toolId = toolId;
            startupInfo->requestId = requestId;
            startupInfo->toolData = DBGetField(hResult, 0, 1, nullptr, 0);
            startupInfo->flags = DBGetFieldULong(hResult, 0, 2);
            startupInfo->node = node;
            startupInfo->session = session;
            startupInfo->inputFields = ((inputFields != nullptr) && !inputFields->isEmpty()) ? new StringMap(*inputFields) : nullptr;
            startupInfo->maskedInputFields = BuildMaskedInputFields(inputFields, maskedFields);
            ThreadPoolExecute(g_mainThreadPool, (toolType == TOOL_TYPE_SNMP_TABLE) ? GetSNMPTable : ((toolType == TOOL_TYPE_AGENT_LIST) ? GetAgentList : GetAgentTable), startupInfo);
         }
         else
         {
            rcc = RCC_INCOMPATIBLE_OPERATION;
         }
      }
      else
      {
         rcc = RCC_INVALID_TOOL_ID;
      }
      DBFreeResult(hResult);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }

   DBConnectionPoolReleaseConnection(hdb);
   DBFreeStatement(hStmt);
   return rcc;
}

/**
 * Execute SNMP table tool and collect result into Table object
 */
static uint32_t ExecuteSNMPTableTool(uint32_t toolId, uint32_t flags, TCHAR *toolData, const shared_ptr<Node>& node, Table *table, const StringMap *inputFields, const StringMap *maskedInputFields, const wchar_t *userName)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT col_name,col_oid,col_format FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int numColumns = DBGetNumRows(hResult);
      if (numColumns > 0)
      {
         TCHAR buffer[256];
         SNMP_ENUM_ARGS args;
         args.dwNumCols = numColumns;
         args.ppszOidList = MemAllocArrayNoInit<TCHAR*>(numColumns);
         args.pnFormatList = MemAllocArrayNoInit<int32_t>(numColumns);
         args.dwFlags = flags;
         args.pNode = node;
         args.table = table;
         for(int i = 0; i < numColumns; i++)
         {
            DBGetField(hResult, i, 0, buffer, 256);
            wchar_t *rawOid = DBGetField(hResult, i, 1, nullptr, 0);
            StringBuffer expandedOid = node->expandText(rawOid, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                  userName, nullptr, nullptr, inputFields, nullptr);
            MemFree(rawOid);
            args.ppszOidList[i] = MemCopyString(expandedOid.cstr());
            args.pnFormatList[i] = DBGetFieldLong(hResult, i, 2);
            table->addColumn(buffer, args.pnFormatList[i]);
         }

         if (node->callSnmpEnumerate(args.ppszOidList[0], TableHandler, &args) == SNMP_ERR_SUCCESS)
         {
            const StringMap *titleFields = (maskedInputFields != nullptr) ? maskedInputFields : inputFields;
            StringBuffer expandedTitle = node->expandText(toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                  userName, nullptr, nullptr, titleFields, nullptr);
            table->setTitle(expandedTitle.cstr());
            rcc = RCC_SUCCESS;
         }
         else
         {
            rcc = RCC_SNMP_ERROR;
         }

         for(int i = 0; i < numColumns; i++)
            MemFree(args.ppszOidList[i]);
         MemFree(args.ppszOidList);
         MemFree(args.pnFormatList);
      }
      else
      {
         rcc = RCC_INTERNAL_ERROR;
      }
      DBFreeResult(hResult);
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
 * Execute agent table tool and return result as Table
 */
static uint32_t ExecuteAgentTableTool(TCHAR *toolData, const shared_ptr<Node>& node, Table **result, const StringMap *inputFields, const StringMap *maskedInputFields, const wchar_t *userName)
{
   TCHAR *tableName = _tcschr(toolData, _T('\x7F'));
   if (tableName == nullptr)
      return RCC_INVALID_ARGUMENT;

   *tableName = 0;
   tableName++;

   StringBuffer expandedTableName = node->expandText(tableName, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
         userName, nullptr, nullptr, inputFields, nullptr);

   shared_ptr<AgentConnectionEx> pConn = node->createAgentConnection();
   if (pConn == nullptr)
      return RCC_COMM_FAILURE;

   Table *agentTable;
   uint32_t err = pConn->getTable(expandedTableName.cstr(), &agentTable);
   if (err != ERR_SUCCESS)
      return AgentErrorToRCC(err);

   for(int i = 0; i < agentTable->getNumColumns(); i++)
   {
      switch(agentTable->getColumnDefinition(i)->getDataType())
      {
         case DCI_DT_INT:
         case DCI_DT_UINT:
         case DCI_DT_INT64:
         case DCI_DT_UINT64:
         case DCI_DT_COUNTER32:
         case DCI_DT_COUNTER64:
            agentTable->setColumnDataType(i, CFMT_INTEGER);
            break;
         case DCI_DT_FLOAT:
            agentTable->setColumnDataType(i, CFMT_FLOAT);
            break;
         default:
            agentTable->setColumnDataType(i, CFMT_STRING);
            break;
      }
   }
   const StringMap *titleFields = (maskedInputFields != nullptr) ? maskedInputFields : inputFields;
   StringBuffer expandedTitle = node->expandText(toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
         userName, nullptr, nullptr, titleFields, nullptr);
   agentTable->setTitle(expandedTitle.cstr());
   *result = agentTable;
   return RCC_SUCCESS;
}

/**
 * Execute agent list tool and collect result into Table object
 */
static uint32_t ExecuteAgentListTool(uint32_t toolId, TCHAR *toolData, const shared_ptr<Node>& node, Table *table, const StringMap *inputFields, const StringMap *maskedInputFields, const wchar_t *userName)
{
   TCHAR *listName = _tcschr(toolData, _T('\x7F'));
   TCHAR *regex = nullptr;
   if (listName != nullptr)
   {
      *listName = 0;
      listName++;
      regex = _tcschr(listName, _T('\x7F'));
      if (regex != nullptr)
      {
         *regex = 0;
         regex++;
      }
   }

   const StringMap *titleFields = (maskedInputFields != nullptr) ? maskedInputFields : inputFields;
   StringBuffer expandedTitle = node->expandText(toolData, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
         userName, nullptr, nullptr, titleFields, nullptr);
   table->setTitle(expandedTitle.cstr());

   if ((listName == nullptr) || (regex == nullptr))
      return RCC_INVALID_ARGUMENT;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT col_name,col_format,col_substr FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int numCols = DBGetNumRows(hResult);
      if (numCols > 0)
      {
         TCHAR buffer[1024];
         int *pnSubstrPos = MemAllocArray<int>(numCols);
         for(int i = 0; i < numCols; i++)
         {
            DBGetField(hResult, i, 0, buffer, 256);
            table->addColumn(buffer, DBGetFieldULong(hResult, i, 1));
            pnSubstrPos[i] = DBGetFieldLong(hResult, i, 2);
         }

         const char *eptr;
         int eoffset;
         PCRE *preg = _pcre_compile_t(reinterpret_cast<const PCRE_TCHAR*>(regex), PCRE_COMMON_FLAGS | PCRE_CASELESS, &eptr, &eoffset, nullptr);
         if (preg != nullptr)
         {
            shared_ptr<AgentConnectionEx> pConn = node->createAgentConnection();
            if (pConn != nullptr)
            {
               StringBuffer expandedListName = node->expandText(listName, nullptr, nullptr, shared_ptr<DCObjectInfo>(),
                     userName, nullptr, nullptr, inputFields, nullptr);
               StringList *values;
               uint32_t agentRcc = pConn->getList(expandedListName.cstr(), &values);
               if (agentRcc == ERR_SUCCESS)
               {
                  Buffer<int, 64> offsets((numCols + 1) * 3);
                  for(int i = 0; i < values->size(); i++)
                  {
                     const TCHAR *line = values->get(i);
                     if (_pcre_exec_t(preg, nullptr, reinterpret_cast<const PCRE_TCHAR*>(line), static_cast<int>(_tcslen(line)), 0, 0, offsets, (numCols + 1) * 3) >= 0)
                     {
                        table->addRow();
                        for(int j = 0; j < numCols; j++)
                        {
                           int pos = pnSubstrPos[j];
                           if (offsets[pos * 2] != -1)
                           {
                              size_t len = std::min(static_cast<size_t>(offsets[pos * 2 + 1] - offsets[pos * 2]), sizeof(buffer) / sizeof(TCHAR) - 1);
                              memcpy(buffer, &line[offsets[pos * 2]], len * sizeof(TCHAR));
                              buffer[len] = 0;
                           }
                           else
                           {
                              buffer[0] = 0;
                           }
                           table->set(j, buffer);
                        }
                     }
                  }
                  delete values;
                  rcc = RCC_SUCCESS;
               }
               else
               {
                  rcc = AgentErrorToRCC(agentRcc);
               }
            }
            else
            {
               rcc = RCC_COMM_FAILURE;
            }
            _pcre_free_t(preg);
         }
         else
         {
            rcc = RCC_BAD_REGEXP;
         }
         MemFree(pnSubstrPos);
      }
      else
      {
         rcc = RCC_INTERNAL_ERROR;
      }
      DBFreeResult(hResult);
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
 * Execute table tool and return result as JSON (synchronous, for WebAPI).
 */
uint32_t NXCORE_EXPORTABLE ExecuteTableToolToJSON(uint32_t toolId, const shared_ptr<Node>& node, json_t **result,
      const StringMap *inputFields, const StringList *maskedFields, const wchar_t *userName)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_type,tool_data,flags FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         int32_t toolType = DBGetFieldLong(hResult, 0, 0);
         if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
         {
            TCHAR *toolData = DBGetField(hResult, 0, 1, nullptr, 0);
            uint32_t flags = DBGetFieldULong(hResult, 0, 2);

            DBFreeResult(hResult);
            DBFreeStatement(hStmt);
            DBConnectionPoolReleaseConnection(hdb);

            StringMap *maskedInputFields = BuildMaskedInputFields(inputFields, maskedFields);

            if (toolType == TOOL_TYPE_AGENT_TABLE)
            {
               Table *agentTable = nullptr;
               rcc = ExecuteAgentTableTool(toolData, node, &agentTable, inputFields, maskedInputFields, userName);
               if (rcc == RCC_SUCCESS)
               {
                  *result = agentTable->toJson();
                  delete agentTable;
               }
            }
            else
            {
               Table table;
               if (toolType == TOOL_TYPE_SNMP_TABLE)
                  rcc = ExecuteSNMPTableTool(toolId, flags, toolData, node, &table, inputFields, maskedInputFields, userName);
               else
                  rcc = ExecuteAgentListTool(toolId, toolData, node, &table, inputFields, maskedInputFields, userName);
               if (rcc == RCC_SUCCESS)
                  *result = table.toJson();
            }

            delete maskedInputFields;
            MemFree(toolData);
            return rcc;
         }
         else
         {
            rcc = RCC_INCOMPATIBLE_OPERATION;
         }
      }
      else
      {
         rcc = RCC_INVALID_TOOL_ID;
      }
      DBFreeResult(hResult);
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
 * Load object tool type and metadata from database
 */
uint32_t NXCORE_EXPORTABLE GetObjectToolType(uint32_t toolId, int *toolType, TCHAR **toolData, uint32_t *flags)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_type,tool_data,flags FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         *toolType = DBGetFieldLong(hResult, 0, 0);
         *toolData = DBGetField(hResult, 0, 1, nullptr, 0);
         *flags = DBGetFieldULong(hResult, 0, 2);
         rcc = RCC_SUCCESS;
      }
      else
      {
         rcc = RCC_INVALID_TOOL_ID;
      }
      DBFreeResult(hResult);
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
 * Get names of password type input fields defined for given object tool
 */
uint32_t NXCORE_EXPORTABLE GetObjectToolPasswordFields(uint32_t toolId, StringList *names)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   uint32_t rcc = RCC_DB_FAILURE;
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT name,input_type FROM input_fields WHERE category='T' AND owner_id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            if (DBGetFieldLong(hResult, i, 1) == INPUT_FIELD_TYPE_PASSWORD)
               names->addPreallocated(DBGetField(hResult, i, 0, nullptr, 0));
         }
         DBFreeResult(hResult);
         rcc = RCC_SUCCESS;
      }
      DBFreeStatement(hStmt);
   }

   DBConnectionPoolReleaseConnection(hdb);

   if (rcc != RCC_SUCCESS)
      nxlog_write(NXLOG_WARNING, L"Cannot load password input fields of object tool [%u]", toolId);
   return rcc;
}

/**
 * Delete object tool from database
 */
uint32_t NXCORE_EXPORTABLE DeleteObjectToolFromDB(uint32_t toolId)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

	if (!DBBegin(hdb))
	{
		DBConnectionPoolReleaseConnection(hdb);
		return RCC_DB_FAILURE;
	}

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   if(!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_acl WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   if(!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_table_columns WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   if(!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, _T("DELETE FROM input_fields WHERE category='T' AND owner_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   if(!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, _T("DELETE FROM localized_strings WHERE entity_class=? AND entity_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   DBCommit(hdb);
	DBConnectionPoolReleaseConnection(hdb);
   NotifyClientSessions(NX_NOTIFY_OBJTOOL_DELETED, toolId);
   return RCC_SUCCESS;
}

/**
 * Change Object Tool Disable status to opposit
 */
uint32_t NXCORE_EXPORTABLE ChangeObjectToolStatus(uint32_t toolId, bool enabled)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT flags FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t rcc = RCC_SUCCESS;
   uint32_t flags = 0;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      flags = DBGetFieldULong(hResult, 0, 0);
      DBFreeResult(hResult);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }
   DBFreeStatement(hStmt);

   if (rcc == RCC_SUCCESS)
   {
      if (enabled)
      {
         flags &= ~TF_DISABLED;
      }
      else
      {
         flags |= TF_DISABLED;
      }
      rcc = RCC_DB_FAILURE;
      hStmt = DBPrepare(hdb, _T("UPDATE object_tools SET flags=? WHERE tool_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, flags);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolId);
         if (DBExecute(hStmt))
         {
            NotifyClientSessions(NX_NOTIFY_OBJTOOLS_CHANGED, toolId);
            rcc = RCC_SUCCESS;
         }
         DBFreeStatement(hStmt);
      }
   }

	DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Update/Insert object tool from NXCP message
 */
uint32_t UpdateObjectToolFromMessage(const NXCPMessage& msg)
{
   TCHAR buffer[MAX_DB_STRING];

   int toolType = msg.getFieldAsUInt16(VID_TOOL_TYPE);
   uint32_t toolId = msg.getFieldAsUInt32(VID_TOOL_ID);
   uint32_t applicableClasses = msg.getFieldAsUInt32(VID_TOOL_APPLICABLE_CLASSES);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
	if (!DBBegin(hdb))
	{
		DBConnectionPoolReleaseConnection(hdb);
		return RCC_DB_FAILURE;
	}

   // Insert or update common properties
   bool newTool = false;
   DB_STATEMENT hStmt;
   if (IsDatabaseRecordExist(hdb, _T("object_tools"), _T("tool_id"), toolId))
   {
      hStmt = DBPrepare(hdb, _T("UPDATE object_tools SET tool_name=?,tool_type=?,")
                             _T("tool_data=?,description=?,flags=?,")
                             _T("tool_filter=?,confirmation_text=?,command_name=?,")
                             _T("command_short_name=?,icon=?,remote_port=?,remote_host=?,")
                             _T("applicable_classes=? ")
                             _T("WHERE tool_id=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools (tool_name,tool_type,")
                             _T("tool_data,description,flags,tool_filter,")
                             _T("confirmation_text,command_name,command_short_name,")
                             _T("icon,remote_port,remote_host,applicable_classes,")
                             _T("tool_id,guid) VALUES ")
                             _T("(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
      newTool = true;
   }
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_NAME), DB_BIND_DYNAMIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolType);
   DBBind(hStmt, 3, DB_SQLTYPE_TEXT, msg.getFieldAsString(VID_TOOL_DATA), DB_BIND_DYNAMIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_DESCRIPTION), DB_BIND_DYNAMIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt32(VID_FLAGS));
   DBBind(hStmt, 6, DB_SQLTYPE_TEXT, msg.getFieldAsString(VID_TOOL_FILTER), DB_BIND_DYNAMIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_CONFIRMATION_TEXT), DB_BIND_DYNAMIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_COMMAND_NAME), DB_BIND_DYNAMIC);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_COMMAND_SHORT_NAME), DB_BIND_DYNAMIC);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, msg.getFieldAsGUID(VID_ICON));
   DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt32(VID_PORT));
   DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(VID_HOSTNAME), DB_BIND_DYNAMIC);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, applicableClasses);
   DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, toolId);
   if (newTool)
   {
      DBBind(hStmt, 15, DB_SQLTYPE_VARCHAR, uuid::generate());
   }

   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   // Update ACL
   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_acl WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   if(!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   int aclSize = msg.getFieldAsInt32(VID_ACL_SIZE);
   if (aclSize > 0)
   {
      Buffer<uint32_t, 256> acl(aclSize);
      msg.getFieldAsInt32Array(VID_ACL, aclSize, acl);
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_acl (tool_id,user_id) VALUES (?,?)"), aclSize > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
      for(int i = 0; i < aclSize; i++)
      {
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, acl[i]);
         if(!DBExecute(hStmt))
            return ReturnDBFailure(hdb, hStmt);
      }
      DBFreeStatement(hStmt);
   }

   // Update columns configuration
   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_table_columns WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
   {
      uint32_t numColumns = msg.getFieldAsUInt16(VID_NUM_COLUMNS);
      if (numColumns > 0)
      {
         hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_table_columns (tool_id,")
                                _T("col_number,col_name,col_oid,col_format,col_substr) ")
                                _T("VALUES (?,?,?,?,?,?)"), numColumns > 1);
         if (hStmt == nullptr)
            return ReturnDBFailure(hdb, hStmt);

         for(uint32_t i = 0, fieldId = VID_COLUMN_INFO_BASE; i < numColumns; i++)
         {
            msg.getFieldAsString(fieldId++, buffer, MAX_DB_STRING);

            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, buffer, DB_BIND_STATIC);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(fieldId++), DB_BIND_DYNAMIC);
            DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt16(fieldId++));
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt16(fieldId++));

            if (!DBExecute(hStmt))
               return ReturnDBFailure(hdb, hStmt);
         }
         DBFreeStatement(hStmt);
      }
   }

   hStmt = DBPrepare(hdb, _T("DELETE FROM input_fields WHERE category='T' AND owner_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   uint32_t numFields = msg.getFieldAsUInt16(VID_NUM_FIELDS);
   if (numFields > 0)
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO input_fields (category,owner_id,name,input_type,display_name,flags,sequence_num,default_value) VALUES ('T',?,?,?,?,?,?,?)"), numFields > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

      for(uint32_t i = 0, fieldId = VID_FIELD_LIST_BASE; i < numFields; i++)
      {
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(fieldId++), DB_BIND_DYNAMIC);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt16(fieldId++));
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(fieldId++), DB_BIND_DYNAMIC);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, msg.getFieldAsUInt32(fieldId++));
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, msg.getFieldAsInt16(fieldId++));
         DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, msg.getFieldAsString(fieldId++), DB_BIND_DYNAMIC);
         fieldId += 4;

         if (!DBExecute(hStmt))
            return ReturnDBFailure(hdb, hStmt);
      }
      DBFreeStatement(hStmt);
   }

   // Translations (replace-all)
   hStmt = DBPrepare(hdb, _T("DELETE FROM localized_strings WHERE entity_class=? AND entity_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   LocalizedStringSet translations;
   translations.loadFromMessage(msg, VID_NUM_TRANSLATIONS, VID_TRANSLATION_LIST_BASE);
   if (!translations.isEmpty())
   {
      hStmt = DBPrepare(hdb,
         _T("INSERT INTO localized_strings (entity_class,entity_id,field_tag,language,value) VALUES (?,?,?,?,?)"),
         translations.size() > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      bool ok = true;
      translations.forEach([&](const wchar_t *fieldTag, const wchar_t *language, const wchar_t *value)
      {
         if (!ok)
            return;
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolId);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, fieldTag, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, language, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_TEXT, value, DB_BIND_STATIC);
         if (!DBExecute(hStmt))
            ok = false;
      });
      DBFreeStatement(hStmt);
      if (!ok)
         return ReturnDBFailure(hdb, nullptr);
   }

   DBCommit(hdb);
	DBConnectionPoolReleaseConnection(hdb);
   NotifyClientSessions(NX_NOTIFY_OBJTOOLS_CHANGED, toolId);
   return RCC_SUCCESS;
}

/**
 * Import failure exit
 */
static inline bool ImportFailure(DB_HANDLE hdb, DB_STATEMENT hStmt, ImportContext *context)
{
   if (hStmt != nullptr)
      DBFreeStatement(hStmt);
   DBRollback(hdb);
   DBConnectionPoolReleaseConnection(hdb);
   context->log(NXLOG_ERROR, _T("ImportObjectTool()"), _T("Database failure"));
   return false;
}

/**
 * Import object tool
 */
bool ImportObjectTool(ConfigEntry *config, bool overwrite, ImportContext *context)
{
   const TCHAR *guid = config->getSubEntryValue(_T("guid"));
   if (guid == nullptr)
   {
      context->log(NXLOG_ERROR, _T("ImportObjectTool()"), _T("Missing object tool GUID"));
      return false;
   }

   uuid_t temp;
   if (_uuid_parse(guid, temp) == -1)
   {
      context->log(NXLOG_ERROR, _T("ImportObjectTool()"), _T("Object tool GUID %s is invalid"), guid);
      return false;
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Step 1: find existing tool ID by GUID
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_id FROM object_tools WHERE guid=?"));
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, guid, DB_BIND_STATIC);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return ImportFailure(hdb, hStmt, context);

   uint32_t toolId;
   if (DBGetNumRows(hResult) > 0)
   {
      toolId = DBGetFieldULong(hResult, 0, 0);
   }
   else
   {
      toolId = 0;
   }
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   if ((toolId != 0) && !overwrite)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return true;
   }

   // Step 2: create or update tool record
	if (!DBBegin(hdb))
      return ImportFailure(hdb, nullptr, context);

   int toolType = config->getSubEntryValueAsInt(_T("type"));

   // Applicable object classes: pre-6.2 exports have no applicableClasses entry.
   // URL tools default to any class; everything else to Node.
   uint32_t defaultClasses = (toolType == TOOL_TYPE_URL) ? TOOL_APPLICABLE_ALL_VALID : TOOL_APPLICABLE_NODE;
   uint32_t applicableClasses = config->getSubEntryValueAsUInt(_T("applicableClasses"), 0, defaultClasses);
   applicableClasses &= TOOL_APPLICABLE_ALL_VALID;
   if (applicableClasses == 0)
      applicableClasses = defaultClasses;
   if ((applicableClasses & ~TOOL_APPLICABLE_NODE) && (toolType != TOOL_TYPE_SERVER_SCRIPT) && (toolType != TOOL_TYPE_URL) && (toolType != TOOL_TYPE_SSH_COMMAND))
      applicableClasses = TOOL_APPLICABLE_NODE;

   if (toolId != 0)
   {
      hStmt = DBPrepare(hdb, _T("UPDATE object_tools SET tool_name=?,tool_type=?,")
                             _T("tool_data=?,description=?,flags=?,")
                             _T("tool_filter=?,confirmation_text=?,command_name=?,")
                             _T("command_short_name=?,icon=?,remote_port=?,remote_host=?,")
                             _T("applicable_classes=? ")
                             _T("WHERE tool_id=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools (tool_name,tool_type,")
                             _T("tool_data,description,flags,tool_filter,")
                             _T("confirmation_text,command_name,command_short_name,")
                             _T("icon,remote_port,remote_host,applicable_classes,")
                             _T("tool_id,guid) VALUES ")
                             _T("(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
   }
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);

   const TCHAR *toolNameStr = config->getSubEntryValue(_T("name"), 0, _T(""));
   bool newTool = (toolId == 0);
   uuid existingIconGuid;
   if (newTool)
      toolId = CreateUniqueId(IDG_OBJECT_TOOL);
   else
      existingIconGuid = GetExistingObjectToolIcon(hdb, toolId);

   uuid iconGuid = ImportObjectToolIcon(hdb, toolId, toolNameStr,
         config->getSubEntryValue(_T("iconId")), config->getSubEntryValue(_T("image")),
         nullptr, existingIconGuid);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, toolNameStr, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolType);
   DBBind(hStmt, 3, DB_SQLTYPE_TEXT, config->getSubEntryValue(_T("data")), DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, config->getSubEntryValue(_T("description")), DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, config->getSubEntryValueAsUInt(_T("flags")));
   DBBind(hStmt, 6, DB_SQLTYPE_TEXT, config->getSubEntryValue(_T("filter")), DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, config->getSubEntryValue(_T("confirmation")), DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, config->getSubEntryValue(_T("commandName")), DB_BIND_STATIC);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, config->getSubEntryValue(_T("commandShortName")), DB_BIND_STATIC);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, iconGuid);
   DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, config->getSubEntryValueAsInt(_T("remotePort")));
   DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, config->getSubEntryValue(_T("remoteHost")), DB_BIND_STATIC);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, applicableClasses);
   DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, toolId);
   if (newTool)
      DBBind(hStmt, 15, DB_SQLTYPE_VARCHAR, guid, DB_BIND_STATIC);

   if (!DBExecute(hStmt))
      return ImportFailure(hdb, hStmt, context);
   DBFreeStatement(hStmt);

   // Update ACL
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM object_tools_acl WHERE tool_id=?")))
      return ImportFailure(hdb, nullptr, context);

   // Default ACL for imported tools - accessible by everyone
   hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_acl (tool_id,user_id) VALUES (?,?)"));
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, GROUP_EVERYONE);
   if (!DBExecute(hStmt))
      return ImportFailure(hdb, hStmt, context);
   DBFreeStatement(hStmt);

   // Update columns configuration
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM object_tools_table_columns WHERE tool_id=?")))
      return ImportFailure(hdb, nullptr, context);

   if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
   {
   	ConfigEntry *root = config->findEntry(_T("columns"));
	   if (root != nullptr)
	   {
         unique_ptr<ObjectArray<ConfigEntry>> columns = root->getOrderedSubEntries(_T("column#*"));
         if (columns->size() > 0)
         {
            hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_table_columns (tool_id,")
                                   _T("col_number,col_name,col_oid,col_format,col_substr) ")
                                   _T("VALUES (?,?,?,?,?,?)"));
            if (hStmt == nullptr)
               return ImportFailure(hdb, hStmt, context);

            for(int i = 0; i < columns->size(); i++)
            {
               ConfigEntry *c = columns->get(i);
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, c->getSubEntryValue(_T("name")), DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, c->getSubEntryValue(_T("oid")), DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, c->getSubEntryValueAsInt(_T("format")));
               DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, c->getSubEntryValueAsInt(_T("captureGroup")));

               if (!DBExecute(hStmt))
                  return ImportFailure(hdb, hStmt, context);
            }
            DBFreeStatement(hStmt);
         }
      }
   }

   // Update input fields
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM input_fields WHERE category='T' AND owner_id=?")))
      return ImportFailure(hdb, nullptr, context);

	ConfigEntry *inputFieldsRoot = config->findEntry(_T("inputFields"));
   if (inputFieldsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> inputFields = inputFieldsRoot->getOrderedSubEntries(_T("inputField#*"));
      if (inputFields->size() > 0)
      {
         hStmt = DBPrepare(hdb, _T("INSERT INTO input_fields (category,owner_id,name,input_type,display_name,flags,sequence_num,default_value) VALUES ('T',?,?,?,?,?,?,?)"));
         if (hStmt == nullptr)
            return ImportFailure(hdb, nullptr, context);

         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
         for(int i = 0; i < inputFields->size(); i++)
         {
            ConfigEntry *c = inputFields->get(i);
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, c->getSubEntryValue(_T("name")), DB_BIND_STATIC);
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, c->getSubEntryValueAsInt(_T("type")));
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, c->getSubEntryValue(_T("displayName")), DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, c->getSubEntryValueAsInt(_T("flags")));
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, i + 1);
            DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, c->getSubEntryValue(_T("defaultValue")), DB_BIND_STATIC);

            if (!DBExecute(hStmt))
               return ImportFailure(hdb, hStmt, context);
         }
         DBFreeStatement(hStmt);
      }
   }

   DBCommit(hdb);
	DBConnectionPoolReleaseConnection(hdb);
   NotifyClientSessions(NX_NOTIFY_OBJTOOLS_CHANGED, toolId);
   return true;
}

/**
 * Import object tool from JSON
 */
bool ImportObjectTool(json_t *config, bool overwrite, ImportContext *context)
{
   String guid = json_object_get_string(config, "guid", _T(""));
   if (guid.isEmpty())
   {
      context->log(NXLOG_ERROR, _T("ImportObjectTool()"), _T("Missing object tool GUID"));
      return false;
   }

   uuid_t temp;
   if (_uuid_parse(guid, temp) == -1)
   {
      context->log(NXLOG_ERROR, _T("ImportObjectTool()"), _T("Object tool GUID %s is invalid"), (const TCHAR *)guid);
      return false;
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Step 1: find existing tool ID by GUID
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_id FROM object_tools WHERE guid=?"));
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, guid, DB_BIND_STATIC);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return ImportFailure(hdb, hStmt, context);

   uint32_t toolId;
   if (DBGetNumRows(hResult) > 0)
   {
      toolId = DBGetFieldULong(hResult, 0, 0);
   }
   else
   {
      toolId = 0;
   }
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   if ((toolId != 0) && !overwrite)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return true;
   }

   // Step 2: create or update tool record
	if (!DBBegin(hdb))
      return ImportFailure(hdb, nullptr, context);

   int toolType = json_object_get_int32(config, "type", 0);

   // Applicable object classes: pre-6.2 exports have no applicableClasses entry.
   // URL tools default to any class; everything else to Node.
   uint32_t defaultClasses = (toolType == TOOL_TYPE_URL) ? TOOL_APPLICABLE_ALL_VALID : TOOL_APPLICABLE_NODE;
   uint32_t applicableClasses = json_object_get_uint32(config, "applicableClasses", defaultClasses);
   applicableClasses &= TOOL_APPLICABLE_ALL_VALID;
   if (applicableClasses == 0)
      applicableClasses = defaultClasses;
   if ((applicableClasses & ~TOOL_APPLICABLE_NODE) && (toolType != TOOL_TYPE_SERVER_SCRIPT) && (toolType != TOOL_TYPE_URL) && (toolType != TOOL_TYPE_SSH_COMMAND))
      applicableClasses = TOOL_APPLICABLE_NODE;

   if (toolId != 0)
   {
      hStmt = DBPrepare(hdb, _T("UPDATE object_tools SET tool_name=?,tool_type=?,")
                             _T("tool_data=?,description=?,flags=?,")
                             _T("tool_filter=?,confirmation_text=?,command_name=?,")
                             _T("command_short_name=?,icon=?,remote_port=?,remote_host=?,")
                             _T("applicable_classes=? ")
                             _T("WHERE tool_id=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools (tool_name,tool_type,")
                             _T("tool_data,description,flags,tool_filter,")
                             _T("confirmation_text,command_name,command_short_name,")
                             _T("icon,remote_port,remote_host,applicable_classes,")
                             _T("tool_id,guid) VALUES ")
                             _T("(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
   }
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);

   String name = json_object_get_string(config, "name", _T(""));
   String data = json_object_get_string(config, "data", _T(""));
   String description = json_object_get_string(config, "description", _T(""));
   String filter = json_object_get_string(config, "filter", _T(""));
   String confirmation = json_object_get_string(config, "confirmation", _T(""));
   String commandName = json_object_get_string(config, "commandName", _T(""));
   String commandShortName = json_object_get_string(config, "commandShortName", _T(""));
   String image = json_object_get_string(config, "image", _T(""));
   String remoteHost = json_object_get_string(config, "remoteHost", _T(""));

   bool newTool = (toolId == 0);
   uuid existingIconGuid;
   if (newTool)
      toolId = CreateUniqueId(IDG_OBJECT_TOOL);
   else
      existingIconGuid = GetExistingObjectToolIcon(hdb, toolId);

   String iconId = json_object_get_string(config, "iconId", _T(""));
   uuid iconGuid = ImportObjectToolIcon(hdb, toolId, name.cstr(),
         iconId.cstr(), image.cstr(),
         json_object_get_string_utf8(config, "iconMimetype", nullptr), existingIconGuid);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolType);
   DBBind(hStmt, 3, DB_SQLTYPE_TEXT, data, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, description, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, json_object_get_uint32(config, "flags", 0));
   DBBind(hStmt, 6, DB_SQLTYPE_TEXT, filter, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, confirmation, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, commandName, DB_BIND_STATIC);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, commandShortName, DB_BIND_STATIC);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, iconGuid);
   DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, json_object_get_int32(config, "remotePort", 0));
   DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, remoteHost, DB_BIND_STATIC);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, applicableClasses);
   DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, toolId);
   if (newTool)
      DBBind(hStmt, 15, DB_SQLTYPE_VARCHAR, guid, DB_BIND_STATIC);

   if (!DBExecute(hStmt))
      return ImportFailure(hdb, hStmt, context);
   DBFreeStatement(hStmt);

   // Update ACL
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM object_tools_acl WHERE tool_id=?")))
      return ImportFailure(hdb, nullptr, context);

   // Default ACL for imported tools - accessible by everyone
   hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_acl (tool_id,user_id) VALUES (?,?)"));
   if (hStmt == nullptr)
      return ImportFailure(hdb, nullptr, context);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, GROUP_EVERYONE);
   if (!DBExecute(hStmt))
      return ImportFailure(hdb, hStmt, context);
   DBFreeStatement(hStmt);

   // Update columns configuration
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM object_tools_table_columns WHERE tool_id=?")))
      return ImportFailure(hdb, nullptr, context);

   if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
   {
   	json_t *columns = json_object_get(config, "columns");
	   if (json_is_array(columns))
	   {
         if (json_array_size(columns) > 0)
         {
            hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_table_columns (tool_id,")
                                   _T("col_number,col_name,col_oid,col_format,col_substr) ")
                                   _T("VALUES (?,?,?,?,?,?)"));
            if (hStmt == nullptr)
               return ImportFailure(hdb, hStmt, context);

            size_t index;
            json_t *c;
            json_array_foreach(columns, index, c)
            {
               if (!json_is_object(c))
                  continue;

               String colName = json_object_get_string(c, "name", _T(""));
               String colOid = json_object_get_string(c, "oid", _T(""));

               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, (int32_t)index);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, colName, DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, colOid, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "format", 0));
               DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "captureGroup", 0));

               if (!DBExecute(hStmt))
                  return ImportFailure(hdb, hStmt, context);
            }
            DBFreeStatement(hStmt);
         }
      }
   }

   // Translations (replace-all)
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM localized_strings WHERE entity_class='object_tool' AND entity_id=?")))
      return ImportFailure(hdb, nullptr, context);

   json_t *translations = json_object_get(config, "translations");
   if (json_is_array(translations) && (json_array_size(translations) > 0))
   {
      hStmt = DBPrepare(hdb,
         _T("INSERT INTO localized_strings (entity_class,entity_id,field_tag,language,value) VALUES (?,?,?,?,?)"));
      if (hStmt == nullptr)
         return ImportFailure(hdb, nullptr, context);
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolId);
      size_t tIndex;
      json_t *t;
      json_array_foreach(translations, tIndex, t)
      {
         if (!json_is_object(t))
            continue;
         String fieldTag = json_object_get_string(t, "field", _T(""));
         StringBuffer language = json_object_get_string(t, "language", _T(""));
         String value = json_object_get_string(t, "value", _T(""));
         if (fieldTag.isEmpty() || language.isEmpty())
            continue;
         language.replace(_T("_"), _T("-"));   // configurations written by older versions may use Java locale form
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, fieldTag, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, language, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_TEXT, value, DB_BIND_STATIC);
         if (!DBExecute(hStmt))
            return ImportFailure(hdb, hStmt, context);
      }
      DBFreeStatement(hStmt);
   }

   // Update input fields
   if (!ExecuteQueryOnObject(hdb, toolId, _T("DELETE FROM input_fields WHERE category='T' AND owner_id=?")))
      return ImportFailure(hdb, nullptr, context);

	json_t *inputFields = json_object_get(config, "inputFields");
   if (json_is_array(inputFields))
   {
      if (json_array_size(inputFields) > 0)
      {
         hStmt = DBPrepare(hdb, _T("INSERT INTO input_fields (category,owner_id,name,input_type,display_name,flags,sequence_num,default_value) VALUES ('T',?,?,?,?,?,?,?)"));
         if (hStmt == nullptr)
            return ImportFailure(hdb, nullptr, context);

         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
         size_t index;
         json_t *c;
         json_array_foreach(inputFields, index, c)
         {
            if (!json_is_object(c))
               continue;

            String fieldName = json_object_get_string(c, "name", _T(""));
            String displayName = json_object_get_string(c, "displayName", _T(""));
            String defValue = json_object_get_string(c, "defaultValue", _T(""));

            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, fieldName, DB_BIND_STATIC);
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "type", 0));
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, displayName, DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "flags", 0));
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, (int32_t)(index + 1));
            DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, defValue, DB_BIND_STATIC);

            if (!DBExecute(hStmt))
               return ImportFailure(hdb, hStmt, context);
         }
         DBFreeStatement(hStmt);
      }
   }

   DBCommit(hdb);
	DBConnectionPoolReleaseConnection(hdb);
   NotifyClientSessions(NX_NOTIFY_OBJTOOLS_CHANGED, toolId);
   return true;
}

/**
 * Create export records for object tool columns as JSON array
 */
static json_t *CreateObjectToolColumnExportRecords(DB_HANDLE hdb, uint32_t id)
{
   json_t *columns = json_array();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT col_number,col_name,col_oid,col_format,col_substr FROM object_tools_table_columns WHERE tool_id=?"));
   if (hStmt == nullptr)
      return columns;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         json_t *column = json_object();
         json_object_set_new(column, "id", json_integer(DBGetFieldLong(hResult, i, 0) + 1));

         TCHAR *name = DBGetField(hResult, i, 1, nullptr, 0);
         json_object_set_new(column, "name", json_string_t(name));
         MemFree(name);

         TCHAR *oid = DBGetField(hResult, i, 2, nullptr, 0);
         json_object_set_new(column, "oid", json_string_t(oid));
         MemFree(oid);

         json_object_set_new(column, "format", json_integer(DBGetFieldLong(hResult, i, 3)));
         json_object_set_new(column, "captureGroup", json_integer(DBGetFieldLong(hResult, i, 4)));
         json_array_append_new(columns, column);
      }
      DBFreeResult(hResult);
   }

   DBFreeStatement(hStmt);
   return columns;
}

/**
 * Create export records for object tool input fields as JSON array
 */
static json_t *CreateObjectToolInputFieldExportRecords(DB_HANDLE hdb, uint32_t id)
{
   json_t *inputFields = json_array();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT name,input_type,display_name,flags,default_value FROM input_fields WHERE category='T' AND owner_id=?"));
   if (hStmt == nullptr)
      return inputFields;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         json_t *inputField = json_object();

         TCHAR *name = DBGetField(hResult, i, 0, nullptr, 0);
         json_object_set_new(inputField, "name", json_string_t(name));
         MemFree(name);

         json_object_set_new(inputField, "type", json_integer(DBGetFieldLong(hResult, i, 1)));

         TCHAR *displayName = DBGetField(hResult, i, 2, nullptr, 0);
         json_object_set_new(inputField, "displayName", json_string_t(displayName));
         MemFree(displayName);

         json_object_set_new(inputField, "flags", json_integer(DBGetFieldLong(hResult, i, 3)));

         TCHAR *defValue = DBGetField(hResult, i, 4, nullptr, 0);
         json_object_set_new(inputField, "defaultValue", json_string_t(CHECK_NULL_EX(defValue)));
         MemFree(defValue);

         json_array_append_new(inputFields, inputField);
      }
      DBFreeResult(hResult);
   }

   DBFreeStatement(hStmt);
   return inputFields;
}

/**
 * Create export record for given object tool as JSON object
 */
json_t *CreateObjectToolExportRecord(uint32_t id)
{
   json_t *tool = nullptr;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_name,guid,tool_type,tool_data,description,flags,tool_filter,confirmation_text,command_name,command_short_name,icon,remote_port,remote_host,applicable_classes FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return nullptr;
   }

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         wchar_t buffer[MAX_DB_STRING];

         tool = json_object();
         json_object_set_new(tool, "id", json_integer(id));

         // Get string fields and ensure proper memory cleanup
         json_object_set_new(tool, "name", json_string_t(DBGetField(hResult, 0, 0, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "guid", json_string_t(DBGetField(hResult, 0, 1, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "type", json_integer(DBGetFieldLong(hResult, 0, 2)));

         TCHAR *data = DBGetField(hResult, 0, 3, nullptr, 0);
         json_object_set_new(tool, "data", json_string_t(data));
         MemFree(data);

         json_object_set_new(tool, "description", json_string_t(DBGetField(hResult, 0, 4, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "flags", json_integer(DBGetFieldLong(hResult, 0, 5)));
         json_object_set_new(tool, "filter", json_string_t(DBGetField(hResult, 0, 6, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "confirmation", json_string_t(DBGetField(hResult, 0, 7, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "commandName", json_string_t(DBGetField(hResult, 0, 8, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "commandShortName", json_string_t(DBGetField(hResult, 0, 9, buffer, MAX_DB_STRING)));

         // Icon: emit image library UUID for identity-preserving re-imports, plus
         // mimetype and hex-encoded bytes so the export stays self-contained.
         uuid iconGuid = DBGetFieldGUID(hResult, 0, 10);
         if (!iconGuid.isNull())
         {
            json_object_set_new(tool, "iconId", iconGuid.toJson());
            DB_STATEMENT hIconStmt = DBPrepare(hdb, _T("SELECT mimetype,image_data FROM images WHERE guid=?"));
            if (hIconStmt != nullptr)
            {
               DBBind(hIconStmt, 1, DB_SQLTYPE_VARCHAR, iconGuid);
               DB_RESULT hIconResult = DBSelectPrepared(hIconStmt);
               if ((hIconResult != nullptr) && (DBGetNumRows(hIconResult) > 0))
               {
                  TCHAR mimeBuf[64];
                  DBGetField(hIconResult, 0, 0, mimeBuf, 64);
                  size_t iconSize = 0;
                  BYTE *iconData = DBGetFieldBinary(hIconResult, 0, 1, &iconSize);
                  if ((iconData != nullptr) && (iconSize > 0))
                  {
                     TCHAR *hex = MemAllocString(iconSize * 2 + 1);
                     BinToStr(iconData, iconSize, hex);
                     json_object_set_new(tool, "image", json_string_t(hex));
                     MemFree(hex);
                     json_object_set_new(tool, "iconMimetype", json_string_t(mimeBuf));
                  }
                  MemFree(iconData);
               }
               if (hIconResult != nullptr)
                  DBFreeResult(hIconResult);
               DBFreeStatement(hIconStmt);
            }
         }

         json_object_set_new(tool, "remotePort", json_integer(DBGetFieldLong(hResult, 0, 11)));
         json_object_set_new(tool, "remoteHost", json_string_t(DBGetField(hResult, 0, 12, buffer, MAX_DB_STRING)));
         json_object_set_new(tool, "applicableClasses", json_integer(DBGetFieldLong(hResult, 0, 13)));

         json_object_set_new(tool, "columns", CreateObjectToolColumnExportRecords(hdb, id));
         json_object_set_new(tool, "inputFields", CreateObjectToolInputFieldExportRecords(hdb, id));

         LocalizedStringSet translations;
         LoadLocalizedStrings(LOCSTR_CLASS_OBJECT_TOOL, id, &translations);
         if (!translations.isEmpty())
         {
            json_t *array = json_array();
            translations.forEach([&](const wchar_t *fieldTag, const wchar_t *language, const wchar_t *value)
            {
               json_t *entry = json_object();
               json_object_set_new(entry, "field", json_string_t(fieldTag));
               json_object_set_new(entry, "language", json_string_t(language));
               json_object_set_new(entry, "value", json_string_t(value));
               json_array_append_new(array, entry);
            });
            json_object_set_new(tool, "translations", array);
         }
      }
      DBFreeResult(hResult);
   }

   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);

   return tool;
}

/**
 * Load object tool's input field definitions
 */
static bool LoadInputFieldDefinitions(uint32_t toolId, DB_HANDLE hdb, NXCPMessage *msg, uint32_t countFieldId, uint32_t baseFieldId)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT name,input_type,display_name,flags,sequence_num,default_value FROM input_fields WHERE category='T' AND owner_id=? ORDER BY name"));
   if (hStmt == nullptr)
      return false;

   bool success = false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      msg->setField(countFieldId, (UINT16)count);
      uint32_t fieldId = baseFieldId;
      for(int i = 0; i < count; i++)
      {
         TCHAR buffer[256];

         DBGetField(hResult, i, 0, buffer, 128);
         msg->setField(fieldId++, buffer);

         msg->setField(fieldId++, static_cast<int16_t>(DBGetFieldLong(hResult, i, 1)));

         DBGetField(hResult, i, 2, buffer, 128);
         msg->setField(fieldId++, buffer);

         msg->setField(fieldId++, DBGetFieldLong(hResult, i, 3));

         int seq = DBGetFieldLong(hResult, i, 4);
         if (seq == -1)
            seq = i;
         msg->setField(fieldId++, static_cast<int16_t>(seq));

         DBGetField(hResult, i, 5, buffer, 256);
         msg->setField(fieldId++, buffer);

         fieldId += 4;
      }
      DBFreeResult(hResult);
      success = true;
   }

   DBFreeStatement(hStmt);
   return success;
}

/**
 * Get all object tools available for given user into NXCP message
 */
uint32_t GetObjectToolsIntoMessage(NXCPMessage *msg, uint32_t userId, bool fullAccess, const wchar_t *language)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT tool_id,user_id FROM object_tools_acl"));
   if (hResult == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   int aclSize = DBGetNumRows(hResult);
   Buffer<OBJECT_TOOL_ACL> acl(aclSize);
   for(int i = 0; i < aclSize; i++)
   {
      acl[i].toolId = DBGetFieldULong(hResult, i, 0);
      acl[i].userId = DBGetFieldULong(hResult, i, 1);
   }
   DBFreeResult(hResult);

   // Bulk-load translations for all tools so we can resolve per-tool without a second
   // query per row. Failure to load translations is non-fatal: clients get base strings.
   HashMap<uint32_t, LocalizedStringSet> translations(Ownership::True);
   if ((language != nullptr) && (*language != 0))
      LoadLocalizedStringsForClass(LOCSTR_CLASS_OBJECT_TOOL, &translations);

   hResult = DBSelect(hdb, _T("SELECT tool_id,tool_name,tool_type,tool_data,flags,description,tool_filter,confirmation_text,command_name,command_short_name,icon,remote_port,remote_host,applicable_classes FROM object_tools"));
   if (hResult == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   uint32_t recordCount = 0;
   uint32_t fieldId = VID_OBJECT_TOOLS_BASE;
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      uint32_t toolId = DBGetFieldULong(hResult, i, 0);
      bool hasAccess = fullAccess;
      if (!fullAccess)
      {
         for(int j = 0; j < aclSize; j++)
         {
            if (acl[j].toolId == toolId)
            {
               if ((acl[j].userId == userId) ||
                   (acl[j].userId == GROUP_EVERYONE) ||
                   ((acl[j].userId & GROUP_FLAG) && CheckUserMembership(userId, acl[j].userId)))
               {
                  hasAccess = true;
                  break;
               }
            }
         }
      }

      if (hasAccess)
      {
         wchar_t buffer[MAX_DB_STRING];
         const LocalizedStringSet *t = translations.get(toolId);

         msg->setField(fieldId, toolId);

         // name (localized)
         DBGetField(hResult, i, 1, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 1, (t != nullptr) ? t->resolve(LOCSTR_TAG_NAME, language, buffer) : buffer);

         msg->setField(fieldId + 2, (WORD)DBGetFieldLong(hResult, i, 2));

         // data
         TCHAR *data = DBGetField(hResult, i, 3, nullptr, 0);
         msg->setField(fieldId + 3, data);
         MemFree(data);

         msg->setField(fieldId + 4, DBGetFieldULong(hResult, i, 4));

         // description (localized)
         DBGetField(hResult, i, 5, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 5, (t != nullptr) ? t->resolve(LOCSTR_TAG_DESCRIPTION, language, buffer) : buffer);

         // filter
         DBGetField(hResult, i, 6, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 6, buffer);

         // confirmation text (localized)
         DBGetField(hResult, i, 7, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 7, (t != nullptr) ? t->resolve(LOCSTR_TAG_CONFIRMATION_TEXT, language, buffer) : buffer);

         // command name (localized)
         DBGetField(hResult, i, 8, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 8, (t != nullptr) ? t->resolve(LOCSTR_TAG_COMMAND_NAME, language, buffer) : buffer);

         // command short name (localized)
         DBGetField(hResult, i, 9, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 9, (t != nullptr) ? t->resolve(LOCSTR_TAG_COMMAND_SHORT_NAME, language, buffer) : buffer);

         // icon (image library UUID reference)
         msg->setField(fieldId + 10, DBGetFieldGUID(hResult, i, 10));

         msg->setField(fieldId + 11, DBGetFieldULong(hResult, i, 11));

         DBGetField(hResult, i, 12, buffer, MAX_DB_STRING);
         msg->setField(fieldId + 12, buffer);

         msg->setField(fieldId + 13, DBGetFieldULong(hResult, i, 13));

         LoadInputFieldDefinitions(toolId, hdb, msg, fieldId + 19, fieldId + 20);

         recordCount++;
         fieldId += 10000;
      }
   }
   msg->setField(VID_NUM_TOOLS, recordCount);

   DBFreeResult(hResult);

   DBConnectionPoolReleaseConnection(hdb);
   return RCC_SUCCESS;
}

/**
 * Convert tool type to string
 */
static const char *ToolTypeToString(int type)
{
   switch (type)
   {
      case TOOL_TYPE_ACTION:
         return "action";
      case TOOL_TYPE_AGENT_LIST:
         return "agent-list";
      case TOOL_TYPE_AGENT_TABLE:
         return "agent-table";
      case TOOL_TYPE_COMMAND:
         return "command";
      case TOOL_TYPE_FILE_DOWNLOAD:
         return "file-download";
      case TOOL_TYPE_INTERNAL:
         return "internal";
      case TOOL_TYPE_SERVER_COMMAND:
         return "server-command";
      case TOOL_TYPE_SERVER_SCRIPT:
         return "server-script";
      case TOOL_TYPE_SNMP_TABLE:
         return "snmp-table";
      case TOOL_TYPE_URL:
         return "url";
      case TOOL_TYPE_SSH_COMMAND:
         return "ssh-command";
      default:
         return "unknown";
   }
}

/**
 * Get tool type from string
 */
static const int ToolTypeFromString(const char *type)
{
   if (!strcmp(type, "action"))
      return TOOL_TYPE_ACTION;
   if (!strcmp(type, "agent-list"))
      return TOOL_TYPE_AGENT_LIST;
   if (!strcmp(type, "agent-table"))
      return TOOL_TYPE_AGENT_TABLE;
   if (!strcmp(type, "command"))
      return TOOL_TYPE_COMMAND;
   if (!strcmp(type, "file-download"))
      return TOOL_TYPE_FILE_DOWNLOAD;
   if (!strcmp(type, "internal"))
      return TOOL_TYPE_INTERNAL;
   if (!strcmp(type, "server-command"))
      return TOOL_TYPE_SERVER_COMMAND;
   if (!strcmp(type, "server-script"))
      return TOOL_TYPE_SERVER_SCRIPT;
   if (!strcmp(type, "snmp-table"))
      return TOOL_TYPE_SNMP_TABLE;
   if (!strcmp(type, "url"))
      return TOOL_TYPE_URL;
   if (!strcmp(type, "ssh-command"))
      return TOOL_TYPE_SSH_COMMAND;
   return -1;
}

/**
 * Object tool flag to JSON field name mapping
 */
static FlagNameMapping s_toolFlagMapping[] =
{
   { TF_ASK_CONFIRMATION, "askConfirmation" },
   { TF_GENERATES_OUTPUT, "generatesOutput" },
   { TF_DISABLED, "disabled" },
   { TF_SHOW_IN_COMMANDS, "showInCommands" },
   { TF_SNMP_INDEXED_BY_VALUE, "snmpIndexedByValue" },
   { TF_RUN_IN_CONTAINER_CONTEXT, "runInContainerContext" },
   { TF_SUPPRESS_SUCCESS_MESSAGE, "suppressSuccessMessage" },
   { TF_SETUP_TCP_TUNNEL, "setupTcpTunnel" },
   { 0, nullptr }
};

/**
 * Load object tool's input field definitions
 */
static bool LoadInputFieldDefinitions(uint32_t toolId, DB_HANDLE hdb, json_t *tool)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT name,input_type,display_name,flags,sequence_num,default_value FROM input_fields WHERE category='T' AND owner_id=? ORDER BY name"));
   if (hStmt == nullptr)
      return false;

   bool success = false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      json_t *fields = json_array();

      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         json_t *field = json_object();

         char buffer[256];
         DBGetFieldUTF8(hResult, i, 0, buffer, sizeof(buffer));
         json_object_set_new(field, "name", json_string(buffer));

         json_object_set_new(field, "type", json_integer(DBGetFieldLong(hResult, i, 1)));

         DBGetFieldUTF8(hResult, i, 2, buffer, sizeof(buffer));
         json_object_set_new(field, "displayName", json_string(buffer));

         json_object_set_new(field, "flags", json_integer(DBGetFieldLong(hResult, i, 3)));

         int seq = DBGetFieldLong(hResult, i, 4);
         if (seq == -1)
            seq = i;
         json_object_set_new(field, "sequence", json_integer(seq));

         DBGetFieldUTF8(hResult, i, 5, buffer, sizeof(buffer));
         json_object_set_new(field, "defaultValue", json_string(buffer));
         json_array_append_new(fields, field);
      }
      DBFreeResult(hResult);
      json_object_set_new(tool, "inputFields", fields);
      success = true;
   }

   DBFreeStatement(hStmt);
   return success;
}

/**
 * Filter flags for object menu filter
 */
#define MENU_FILTER_REQUIRES_SNMP                    0x01
#define MENU_FILTER_REQUIRES_AGENT                   0x02
#define MENU_FILTER_REQUIRES_OID_MATCH               0x04
#define MENU_FILTER_REQUIRES_NODE_OS_MATCH           0x08
#define MENU_FILTER_REQUIRES_TEMPLATE_MATCH          0x10
#define MENU_FILTER_REQUIRES_CUSTOM_ATTRIBUTE_MATCH  0x40
#define MENU_FILTER_REQUIRES_SSH                     0x80
#define MENU_FILTER_REQUIRES_ETHERNET_IP             0x100
#define MENU_FILTER_REQUIRES_MODBUS_TCP              0x200

/**
 * Check if object tool's menu filter is applicable for given object.
 * Filter XML has format:
 *   <objectMenuFilter>
 *     <flags>N</flags>
 *     <toolOS>pattern</toolOS>
 *     <snmpOid>pattern</snmpOid>
 *     <toolTemplate>pattern1,pattern2</toolTemplate>
 *     <toolCustomAttributes>pattern1,pattern2</toolCustomAttributes>
 *   </objectMenuFilter>
 *
 * For Interface objects, node-capability checks (SNMP, agent, SSH, OID,
 * node OS, template) are evaluated against the parent node. Sensor and
 * access point objects have no node-capability semantics, so any such
 * filter flag causes the tool to be reported as not applicable.
 */
static bool IsToolFilterApplicable(const char *filterXml, const shared_ptr<NetObj>& object)
{
   if (filterXml == nullptr || *filterXml == 0)
      return true;

   pugi::xml_document doc;
   if (!doc.load_string(filterXml))
      return true; // Cannot parse filter - treat as applicable

   pugi::xml_node root = doc.child("objectMenuFilter");
   if (!root)
      return true;

   int filterFlags = root.child("flags").text().as_int(0);
   if (filterFlags == 0)
      return true;

   // Resolve the node used for node-capability filter checks: either the object
   // itself, or (for an interface) its parent node.
   int objectClass = object->getObjectClass();
   shared_ptr<Node> node;
   if (objectClass == OBJECT_NODE)
      node = static_pointer_cast<Node>(object);
   else if (objectClass == OBJECT_INTERFACE)
      node = static_cast<Interface&>(*object).getParentNode();

   if (node != nullptr)
   {
      if ((filterFlags & MENU_FILTER_REQUIRES_SNMP) && !node->isSNMPSupported())
         return false;

      if ((filterFlags & MENU_FILTER_REQUIRES_AGENT) && !node->isNativeAgent())
         return false;

      if ((filterFlags & MENU_FILTER_REQUIRES_SSH) && !node->isSSHSupported())
         return false;

      if ((filterFlags & MENU_FILTER_REQUIRES_ETHERNET_IP) && !node->isEthernetIPSupported())
         return false;

      if ((filterFlags & MENU_FILTER_REQUIRES_MODBUS_TCP) && !node->isModbusTCPSupported())
         return false;

      if (filterFlags & MENU_FILTER_REQUIRES_OID_MATCH)
      {
         const char *oidPattern = root.child_value("snmpOid");
         if (oidPattern != nullptr && *oidPattern != 0)
         {
            WCHAR patternW[256];
            utf8_to_wchar(oidPattern, -1, patternW, 256);
            WCHAR oidStr[256];
            node->getSNMPObjectId().toStringW(oidStr, 256);
            if (!MatchStringW(patternW, oidStr, false))
               return false;
         }
      }

      if (filterFlags & MENU_FILTER_REQUIRES_NODE_OS_MATCH)
      {
         const char *osPatterns = root.child_value("toolOS");
         if (osPatterns != nullptr && *osPatterns != 0)
         {
            bool match = false;
            char *buf = MemCopyStringA(osPatterns);
            char *state;
            char *token = strtok_r(buf, ",", &state);
            while (token != nullptr)
            {
               WCHAR *patternW = WideStringFromUTF8String(token);
               if (RegexpMatchW(node->getPlatformName(), patternW, true))
               {
                  match = true;
                  MemFree(patternW);
                  break;
               }
               MemFree(patternW);
               token = strtok_r(nullptr, ",", &state);
            }
            MemFree(buf);
            if (!match)
               return false;
         }
      }
   }
   else
   {
      if (filterFlags & (MENU_FILTER_REQUIRES_SNMP | MENU_FILTER_REQUIRES_AGENT | MENU_FILTER_REQUIRES_SSH | MENU_FILTER_REQUIRES_ETHERNET_IP | MENU_FILTER_REQUIRES_MODBUS_TCP | MENU_FILTER_REQUIRES_OID_MATCH | MENU_FILTER_REQUIRES_NODE_OS_MATCH))
         return false;
   }

   if (filterFlags & MENU_FILTER_REQUIRES_TEMPLATE_MATCH)
   {
      // Template match: use parent node for interface, or the object itself for
      // other object types that can be bound to templates.
      NetObj *templateHolder;
      if (objectClass == OBJECT_INTERFACE)
      {
         if (node == nullptr)
            return false;
         templateHolder = node.get();
      }
      else if ((objectClass == OBJECT_NODE) || (objectClass == OBJECT_CLUSTER) ||
               (objectClass == OBJECT_SENSOR) || (objectClass == OBJECT_ACCESSPOINT))
      {
         templateHolder = object.get();
      }
      else
      {
         return false;
      }

      const char *templatePatterns = root.child_value("toolTemplate");
      if (templatePatterns != nullptr && *templatePatterns != 0)
      {
         bool match = false;
         unique_ptr<SharedObjectArray<NetObj>> parents = templateHolder->getParents(OBJECT_TEMPLATE);
         for(int p = 0; p < parents->size() && !match; p++)
         {
            char *buf = MemCopyStringA(templatePatterns);
            char *state;
            char *token = strtok_r(buf, ",", &state);
            while (token != nullptr)
            {
               TrimA(token);
               WCHAR *patternW = WideStringFromUTF8String(token);
               if (RegexpMatchW(parents->get(p)->getName(), patternW, true))
               {
                  match = true;
                  MemFree(patternW);
                  break;
               }
               MemFree(patternW);
               token = strtok_r(nullptr, ",", &state);
            }
            MemFree(buf);
         }
         if (!match)
            return false;
      }
   }

   if (filterFlags & MENU_FILTER_REQUIRES_CUSTOM_ATTRIBUTE_MATCH)
   {
      const char *attrPatterns = root.child_value("toolCustomAttributes");
      if (attrPatterns != nullptr && *attrPatterns != 0)
      {
         StringList patterns;
         char *buf = MemCopyStringA(attrPatterns);
         char *state;
         char *token = strtok_r(buf, ",", &state);
         while (token != nullptr)
         {
            TrimA(token);
            patterns.addPreallocated(WideStringFromUTF8String(token));
            token = strtok_r(nullptr, ",", &state);
         }
         MemFree(buf);

         bool match = false;
         object->forEachCustomAttribute(
            [&patterns, &match](const TCHAR *key, const CustomAttribute *value) -> EnumerationCallbackResult
            {
               for(int i = 0; i < patterns.size(); i++)
               {
                  if (RegexpMatch(key, patterns.get(i), true))
                  {
                     match = true;
                     return _STOP;
                  }
               }
               return _CONTINUE;
            }
         );

         if (!match)
            return false;
      }
   }

   return true;
}

/**
 * Save object tool record built from a JSON document. If toolId is 0 a new tool is created
 * and its assigned ID written back to *toolId; otherwise the existing record with that ID is
 * replaced (whole-record PUT semantics). The accepted JSON shape mirrors the GET response of
 * /v1/object-tools/:tool-id, so a fetched tool can be edited and put back without translation.
 */
static uint32_t SaveObjectToolFromJson(const json_t *config, uint32_t *toolId)
{
   // Validate name
   const char *nameUtf8 = json_object_get_string_utf8(const_cast<json_t*>(config), "name", nullptr);
   if ((nameUtf8 == nullptr) || (*nameUtf8 == 0))
      return RCC_INVALID_OBJECT_NAME;

   wchar_t name[MAX_DB_STRING];
   utf8_to_wchar(nameUtf8, -1, name, MAX_DB_STRING);
   name[MAX_DB_STRING - 1] = 0;

   // Validate type
   const char *typeStr = json_object_get_string_utf8(const_cast<json_t*>(config), "type", nullptr);
   if (typeStr == nullptr)
      return RCC_INVALID_REQUEST;
   int toolType = ToolTypeFromString(typeStr);
   if (toolType == -1)
      return RCC_INVALID_REQUEST;

   // Applicable classes: validate and clamp to legal mask for the tool type
   uint32_t defaultClasses = (toolType == TOOL_TYPE_URL) ? TOOL_APPLICABLE_ALL_VALID : TOOL_APPLICABLE_NODE;
   uint32_t applicableClasses = json_object_get_uint32(const_cast<json_t*>(config), "applicableClasses", defaultClasses);
   applicableClasses &= TOOL_APPLICABLE_ALL_VALID;
   if (applicableClasses == 0)
      applicableClasses = defaultClasses;
   if ((applicableClasses & ~TOOL_APPLICABLE_NODE) && (toolType != TOOL_TYPE_SERVER_SCRIPT) && (toolType != TOOL_TYPE_URL) && (toolType != TOOL_TYPE_SSH_COMMAND))
      applicableClasses = TOOL_APPLICABLE_NODE;

   // Compose flag bitmask from boolean object (matches GET response shape)
   uint32_t flags = static_cast<uint32_t>(json_object_get_flags(const_cast<json_t*>(json_object_get(const_cast<json_t*>(config), "flags")), s_toolFlagMapping));

   String data = json_object_get_string(const_cast<json_t*>(config), "data", _T(""));
   String description = json_object_get_string(const_cast<json_t*>(config), "description", _T(""));
   String filter = json_object_get_string(const_cast<json_t*>(config), "filter", _T(""));
   String confirmation = json_object_get_string(const_cast<json_t*>(config), "confirmationMessage", _T(""));
   String commandName = json_object_get_string(const_cast<json_t*>(config), "commandName", _T(""));
   String commandShortName = json_object_get_string(const_cast<json_t*>(config), "commandShortName", _T(""));
   String remoteHost = json_object_get_string(const_cast<json_t*>(config), "remoteHost", _T(""));
   uuid iconGuid = json_object_get_uuid(const_cast<json_t*>(config), "icon");
   int32_t remotePort = json_object_get_int32(const_cast<json_t*>(config), "remotePort", 0);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   if (!DBBegin(hdb))
   {
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_DB_FAILURE;
   }

   bool newTool = (*toolId == 0);
   if (!newTool && !IsDatabaseRecordExist(hdb, _T("object_tools"), _T("tool_id"), *toolId))
   {
      DBRollback(hdb);
      DBConnectionPoolReleaseConnection(hdb);
      return RCC_INVALID_TOOL_ID;
   }

   DB_STATEMENT hStmt;
   if (newTool)
   {
      *toolId = CreateUniqueId(IDG_OBJECT_TOOL);
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools (tool_name,tool_type,")
                             _T("tool_data,description,flags,tool_filter,")
                             _T("confirmation_text,command_name,command_short_name,")
                             _T("icon,remote_port,remote_host,applicable_classes,")
                             _T("tool_id,guid) VALUES ")
                             _T("(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("UPDATE object_tools SET tool_name=?,tool_type=?,")
                             _T("tool_data=?,description=?,flags=?,")
                             _T("tool_filter=?,confirmation_text=?,command_name=?,")
                             _T("command_short_name=?,icon=?,remote_port=?,remote_host=?,")
                             _T("applicable_classes=? ")
                             _T("WHERE tool_id=?"));
   }
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, toolType);
   DBBind(hStmt, 3, DB_SQLTYPE_TEXT, data, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, description, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, flags);
   DBBind(hStmt, 6, DB_SQLTYPE_TEXT, filter, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, confirmation, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, commandName, DB_BIND_STATIC);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, commandShortName, DB_BIND_STATIC);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, iconGuid);
   DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, remotePort);
   DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, remoteHost, DB_BIND_STATIC);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, applicableClasses);
   DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, *toolId);
   if (newTool)
      DBBind(hStmt, 15, DB_SQLTYPE_VARCHAR, uuid::generate());

   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   // Replace ACL
   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_acl WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   json_t *acl = json_object_get(const_cast<json_t*>(config), "acl");
   if (json_is_array(acl) && (json_array_size(acl) > 0))
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_acl (tool_id,user_id) VALUES (?,?)"), json_array_size(acl) > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);

      size_t index;
      json_t *entry;
      json_array_foreach(acl, index, entry)
      {
         if (!json_is_integer(entry))
            continue;
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(json_integer_value(entry)));
         if (!DBExecute(hStmt))
            return ReturnDBFailure(hdb, hStmt);
      }
      DBFreeStatement(hStmt);
   }

   // Replace table columns (only meaningful for SNMP_TABLE / AGENT_LIST tool types)
   hStmt = DBPrepare(hdb, _T("DELETE FROM object_tools_table_columns WHERE tool_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
   {
      json_t *columns = json_object_get(const_cast<json_t*>(config), "columns");
      if (json_is_array(columns) && (json_array_size(columns) > 0))
      {
         hStmt = DBPrepare(hdb, _T("INSERT INTO object_tools_table_columns (tool_id,")
                                _T("col_number,col_name,col_oid,col_format,col_substr) ")
                                _T("VALUES (?,?,?,?,?,?)"), json_array_size(columns) > 1);
         if (hStmt == nullptr)
            return ReturnDBFailure(hdb, hStmt);

         size_t index;
         json_t *c;
         json_array_foreach(columns, index, c)
         {
            if (!json_is_object(c))
               continue;
            String colName = json_object_get_string(c, "name", _T(""));
            String colOid = json_object_get_string(c, "oid", _T(""));

            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(index));
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, colName, DB_BIND_STATIC);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, colOid, DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "format", 0));
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, json_object_get_int32(c, "captureGroup", 0));

            if (!DBExecute(hStmt))
               return ReturnDBFailure(hdb, hStmt);
         }
         DBFreeStatement(hStmt);
      }
   }

   // Replace input field definitions
   hStmt = DBPrepare(hdb, _T("DELETE FROM input_fields WHERE category='T' AND owner_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   // Replace translations
   hStmt = DBPrepare(hdb, _T("DELETE FROM localized_strings WHERE entity_class=? AND entity_id=?"));
   if (hStmt == nullptr)
      return ReturnDBFailure(hdb, hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, *toolId);
   if (!DBExecute(hStmt))
      return ReturnDBFailure(hdb, hStmt);
   DBFreeStatement(hStmt);

   json_t *translations = json_object_get(const_cast<json_t*>(config), "translations");
   if (json_is_array(translations) && (json_array_size(translations) > 0))
   {
      hStmt = DBPrepare(hdb,
         _T("INSERT INTO localized_strings (entity_class,entity_id,field_tag,language,value) VALUES (?,?,?,?,?)"),
         json_array_size(translations) > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, LOCSTR_CLASS_OBJECT_TOOL, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, *toolId);

      size_t tIndex;
      json_t *t;
      json_array_foreach(translations, tIndex, t)
      {
         if (!json_is_object(t))
            continue;
         String fieldTag = json_object_get_string(t, "field", _T(""));
         StringBuffer language = json_object_get_string(t, "language", _T(""));
         String value = json_object_get_string(t, "value", _T(""));
         if (fieldTag.isEmpty() || language.isEmpty())
            continue;
         language.replace(_T("_"), _T("-"));   // requests written against older versions may use Java locale form
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, fieldTag, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, language, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_TEXT, value, DB_BIND_STATIC);
         if (!DBExecute(hStmt))
            return ReturnDBFailure(hdb, hStmt);
      }
      DBFreeStatement(hStmt);
   }

   json_t *inputFields = json_object_get(const_cast<json_t*>(config), "inputFields");
   if (json_is_array(inputFields) && (json_array_size(inputFields) > 0))
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO input_fields (category,owner_id,name,input_type,display_name,flags,sequence_num,default_value) VALUES ('T',?,?,?,?,?,?,?)"), json_array_size(inputFields) > 1);
      if (hStmt == nullptr)
         return ReturnDBFailure(hdb, hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, *toolId);

      size_t index;
      json_t *f;
      json_array_foreach(inputFields, index, f)
      {
         if (!json_is_object(f))
            continue;
         String fieldName = json_object_get_string(f, "name", _T(""));
         String displayName = json_object_get_string(f, "displayName", _T(""));
         String defValue = json_object_get_string(f, "defaultValue", _T(""));
         int32_t sequence = json_object_get_int32(f, "sequence", static_cast<int32_t>(index + 1));

         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, fieldName, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, json_object_get_int32(f, "type", 0));
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, displayName, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, json_object_get_int32(f, "flags", 0));
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, sequence);
         DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, defValue, DB_BIND_STATIC);

         if (!DBExecute(hStmt))
            return ReturnDBFailure(hdb, hStmt);
      }
      DBFreeStatement(hStmt);
   }

   DBCommit(hdb);
   DBConnectionPoolReleaseConnection(hdb);
   NotifyClientSessions(NX_NOTIFY_OBJTOOLS_CHANGED, *toolId);
   return RCC_SUCCESS;
}

/**
 * Create new object tool from JSON document. On success *newToolId is set to the assigned ID.
 */
uint32_t NXCORE_EXPORTABLE CreateObjectToolFromJson(const json_t *config, uint32_t *newToolId)
{
   uint32_t toolId = 0;
   uint32_t rcc = SaveObjectToolFromJson(config, &toolId);
   if (rcc == RCC_SUCCESS)
      *newToolId = toolId;
   return rcc;
}

/**
 * Update existing object tool from JSON document. Whole-record replace semantics.
 */
uint32_t NXCORE_EXPORTABLE UpdateObjectToolFromJson(uint32_t toolId, const json_t *config)
{
   if (toolId == 0)
      return RCC_INVALID_TOOL_ID;
   return SaveObjectToolFromJson(config, &toolId);
}

/**
 * Get object tools available for given user into JSON document.
 * If objectId is non-zero, only tools applicable to that object are returned.
 */
json_t NXCORE_EXPORTABLE *GetObjectToolsIntoJSON(uint32_t userId, bool fullAccess, const char *typesFilter, uint32_t objectId)
{
   shared_ptr<NetObj> object;
   if (objectId != 0)
   {
      object = FindObjectById(objectId);
      if (object == nullptr)
         return json_array();
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT tool_id,user_id FROM object_tools_acl"));
   if (hResult == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return nullptr;
   }

   int aclSize = DBGetNumRows(hResult);
   Buffer<OBJECT_TOOL_ACL> acl(aclSize);
   for(int i = 0; i < aclSize; i++)
   {
      acl[i].toolId = DBGetFieldULong(hResult, i, 0);
      acl[i].userId = DBGetFieldULong(hResult, i, 1);
   }
   DBFreeResult(hResult);

   hResult = DBSelect(hdb, _T("SELECT tool_id,tool_name,tool_type,tool_data,flags,description,tool_filter,confirmation_text,command_name,command_short_name,icon,remote_port,remote_host,applicable_classes FROM object_tools"));
   if (hResult == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return nullptr;
   }

   HashSet<int> typeSet;
   if (typesFilter != nullptr)
   {
      char buffer[256], *state;
      strlcpy(buffer, typesFilter, 256);
      char *token = strtok_r(buffer, ",", &state);
      while (token != nullptr)
      {
         TrimA(token);
         int type = ToolTypeFromString(token);
         if (type != -1)
            typeSet.put(type);
         token = strtok_r(nullptr, ",", &state);
      }
   }

   json_t *tools = json_array();

   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      uint32_t toolId = DBGetFieldULong(hResult, i, 0);

      int toolType = DBGetFieldLong(hResult, i, 2);
      if (!typeSet.isEmpty() && !typeSet.contains(toolType))
         continue;

      uint32_t flags = DBGetFieldULong(hResult, i, 4);
      uint32_t applicableClasses = DBGetFieldULong(hResult, i, 13);

      if (object != nullptr)
      {
         // Skip disabled tools when filtering for a specific object
         if (flags & TF_DISABLED)
            continue;

         // Container context check: tool with RUN_IN_CONTAINER_CONTEXT must match container objects and vice versa
         if ((flags & TF_RUN_IN_CONTAINER_CONTEXT) ? !object->isContainerObject() : object->isContainerObject())
            continue;

         // Applicable classes check: tool must allow selected object's class
         uint32_t classBit = ObjectClassToToolMask(object->getObjectClass());
         if (classBit != 0)
         {
            if (!(applicableClasses & classBit))
               continue;
         }
      }

      // Check ACL
      bool hasAccess = fullAccess;
      if (!fullAccess)
      {
         for(int j = 0; j < aclSize; j++)
         {
            if (acl[j].toolId == toolId)
            {
               if ((acl[j].userId == userId) ||
                   (acl[j].userId == GROUP_EVERYONE) ||
                   ((acl[j].userId & GROUP_FLAG) && CheckUserMembership(userId, acl[j].userId)))
               {
                  hasAccess = true;
                  break;
               }
            }
         }
      }

      if (!hasAccess)
         continue;

      // Apply object menu filter when filtering for a specific object
      if (object != nullptr)
      {
         TCHAR *filterTChar = DBGetField(hResult, i, 6, nullptr, 0);
         if (filterTChar != nullptr)
         {
            char *filterUtf8 = UTF8StringFromWideString(filterTChar);
            MemFree(filterTChar);
            bool applicable = IsToolFilterApplicable(filterUtf8, object);
            MemFree(filterUtf8);
            if (!applicable)
               continue;
         }
      }

      json_t *tool = json_object();
      json_object_set_new(tool, "id", json_integer(toolId));

      char buffer[1024];
      DBGetFieldUTF8(hResult, i, 1, buffer, sizeof(buffer));
      json_object_set_new(tool, "name", json_string(buffer));

      json_object_set_new(tool, "type", json_string(ToolTypeToString(toolType)));

      json_object_set_new(tool, "flags", json_boolean_object(flags, s_toolFlagMapping));

      DBGetFieldUTF8(hResult, i, 7, buffer, sizeof(buffer));
      json_object_set_new(tool, "confirmationMessage", json_string(buffer));

      DBGetFieldUTF8(hResult, i, 8, buffer, sizeof(buffer));
      json_object_set_new(tool, "commandName", json_string(buffer));

      DBGetFieldUTF8(hResult, i, 9, buffer, sizeof(buffer));
      json_object_set_new(tool, "commandShortName", json_string(buffer));

      json_object_set_new(tool, "remotePort", json_integer(DBGetFieldULong(hResult, i, 11)));

      DBGetFieldUTF8(hResult, i, 12, buffer, sizeof(buffer));
      json_object_set_new(tool, "remoteHost", json_string(buffer));

      json_object_set_new(tool, "applicableClasses", json_integer(applicableClasses));

      LoadInputFieldDefinitions(toolId, hdb, tool);

      json_array_append_new(tools, tool);
   }

   DBFreeResult(hResult);

   DBConnectionPoolReleaseConnection(hdb);
   return tools;
}

/**
 * Get single object tool by ID into JSON document (full details)
 */
json_t NXCORE_EXPORTABLE *GetObjectToolIntoJSON(uint32_t toolId, uint32_t userId, bool fullAccess)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Check ACL if not full access
   if (!fullAccess)
   {
      DB_STATEMENT hStmtAcl = DBPrepare(hdb, _T("SELECT user_id FROM object_tools_acl WHERE tool_id=?"));
      if (hStmtAcl == nullptr)
      {
         DBConnectionPoolReleaseConnection(hdb);
         return nullptr;
      }

      DBBind(hStmtAcl, 1, DB_SQLTYPE_INTEGER, toolId);
      DB_RESULT hResultAcl = DBSelectPrepared(hStmtAcl);
      if (hResultAcl == nullptr)
      {
         DBFreeStatement(hStmtAcl);
         DBConnectionPoolReleaseConnection(hdb);
         return nullptr;
      }

      bool hasAccess = false;
      int aclCount = DBGetNumRows(hResultAcl);
      for(int i = 0; i < aclCount && !hasAccess; i++)
      {
         uint32_t aclUserId = DBGetFieldULong(hResultAcl, i, 0);
         if ((aclUserId == userId) ||
             (aclUserId == GROUP_EVERYONE) ||
             ((aclUserId & GROUP_FLAG) && CheckUserMembership(userId, aclUserId)))
         {
            hasAccess = true;
         }
      }
      DBFreeResult(hResultAcl);
      DBFreeStatement(hStmtAcl);

      if (!hasAccess)
      {
         DBConnectionPoolReleaseConnection(hdb);
         return json_null();  // Signal access denied
      }
   }

   // Get tool details
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_name,tool_type,tool_data,flags,description,tool_filter,confirmation_text,command_name,command_short_name,icon,remote_port,remote_host,applicable_classes FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return nullptr;
   }

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
   {
      DBFreeStatement(hStmt);
      DBConnectionPoolReleaseConnection(hdb);
      return nullptr;
   }

   json_t *tool = nullptr;

   if (DBGetNumRows(hResult) > 0)
   {
      tool = json_object();
      json_object_set_new(tool, "id", json_integer(toolId));

      TCHAR buffer[MAX_DB_STRING];

      DBGetField(hResult, 0, 0, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "name", json_string_t(buffer));

      int toolType = DBGetFieldLong(hResult, 0, 1);
      json_object_set_new(tool, "type", json_string(ToolTypeToString(toolType)));

      TCHAR *data = DBGetField(hResult, 0, 2, nullptr, 0);
      json_object_set_new(tool, "data", json_string_t(data));
      MemFree(data);

      uint32_t flags = DBGetFieldULong(hResult, 0, 3);
      json_object_set_new(tool, "flags", json_boolean_object(flags, s_toolFlagMapping));

      DBGetField(hResult, 0, 4, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "description", json_string_t(buffer));

      DBGetField(hResult, 0, 5, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "filter", json_string_t(buffer));

      DBGetField(hResult, 0, 6, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "confirmationMessage", json_string_t(buffer));

      DBGetField(hResult, 0, 7, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "commandName", json_string_t(buffer));

      DBGetField(hResult, 0, 8, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "commandShortName", json_string_t(buffer));

      uuid iconGuid = DBGetFieldGUID(hResult, 0, 9);
      if (!iconGuid.isNull())
         json_object_set_new(tool, "icon", iconGuid.toJson());

      json_object_set_new(tool, "remotePort", json_integer(DBGetFieldULong(hResult, 0, 10)));

      DBGetField(hResult, 0, 11, buffer, MAX_DB_STRING);
      json_object_set_new(tool, "remoteHost", json_string_t(buffer));

      json_object_set_new(tool, "applicableClasses", json_integer(DBGetFieldULong(hResult, 0, 12)));

      LoadInputFieldDefinitions(toolId, hdb, tool);

      if (fullAccess)
      {
         LocalizedStringSet translations;
         LoadLocalizedStrings(LOCSTR_CLASS_OBJECT_TOOL, toolId, &translations);
         if (!translations.isEmpty())
         {
            json_t *array = json_array();
            translations.forEach([&](const wchar_t *fieldTag, const wchar_t *language, const wchar_t *value)
            {
               json_t *entry = json_object();
               json_object_set_new(entry, "field", json_string_t(fieldTag));
               json_object_set_new(entry, "language", json_string_t(language));
               json_object_set_new(entry, "value", json_string_t(value));
               json_array_append_new(array, entry);
            });
            json_object_set_new(tool, "translations", array);
         }
      }

      // ACL and table columns are sensitive and only exposed to callers with MANAGE_TOOLS rights,
      // so that GET → edit → PUT round-trips work for admin clients without leaking the ACL or
      // SNMP/agent column configuration to ordinary tool-execution callers.
      if (fullAccess)
      {
         DB_STATEMENT hStmtAcl = DBPrepare(hdb, _T("SELECT user_id FROM object_tools_acl WHERE tool_id=?"));
         if (hStmtAcl != nullptr)
         {
            DBBind(hStmtAcl, 1, DB_SQLTYPE_INTEGER, toolId);
            DB_RESULT hResultAcl = DBSelectPrepared(hStmtAcl);
            if (hResultAcl != nullptr)
            {
               json_t *acl = json_array();
               int aclCount = DBGetNumRows(hResultAcl);
               for(int i = 0; i < aclCount; i++)
                  json_array_append_new(acl, json_integer(DBGetFieldULong(hResultAcl, i, 0)));
               json_object_set_new(tool, "acl", acl);
               DBFreeResult(hResultAcl);
            }
            DBFreeStatement(hStmtAcl);
         }

         if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
         {
            DB_STATEMENT hStmtCol = DBPrepare(hdb, _T("SELECT col_name,col_oid,col_format,col_substr FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
            if (hStmtCol != nullptr)
            {
               DBBind(hStmtCol, 1, DB_SQLTYPE_INTEGER, toolId);
               DB_RESULT hResultCol = DBSelectPrepared(hStmtCol);
               if (hResultCol != nullptr)
               {
                  json_t *columns = json_array();
                  int colCount = DBGetNumRows(hResultCol);
                  for(int i = 0; i < colCount; i++)
                  {
                     json_t *col = json_object();

                     TCHAR colBuffer[MAX_DB_STRING];
                     DBGetField(hResultCol, i, 0, colBuffer, MAX_DB_STRING);
                     json_object_set_new(col, "name", json_string_t(colBuffer));

                     DBGetField(hResultCol, i, 1, colBuffer, MAX_DB_STRING);
                     json_object_set_new(col, "oid", json_string_t(colBuffer));

                     json_object_set_new(col, "format", json_integer(DBGetFieldLong(hResultCol, i, 2)));
                     json_object_set_new(col, "captureGroup", json_integer(DBGetFieldLong(hResultCol, i, 3)));
                     json_array_append_new(columns, col);
                  }
                  json_object_set_new(tool, "columns", columns);
                  DBFreeResult(hResultCol);
               }
               DBFreeStatement(hStmtCol);
            }
         }
      }
   }

   DBFreeResult(hResult);
   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);

   return tool;  // nullptr if not found
}

/**
 * Get object tool details into NXCP message
 */
uint32_t GetObjectToolDetailsIntoMessage(uint32_t toolId, NXCPMessage *msg)
{
   uint32_t rcc = RCC_DB_FAILURE;
   DB_RESULT hResult = nullptr;
   TCHAR buffer[MAX_DB_STRING], *data;
   int aclSize, toolType;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT tool_name,tool_type,tool_data,description,flags,tool_filter,confirmation_text,command_name,command_short_name,icon,remote_port,remote_host,applicable_classes FROM object_tools WHERE tool_id=?"));
   if (hStmt == nullptr)
      goto cleanup;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

   hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      goto cleanup;

   if (DBGetNumRows(hResult) == 0)
   {
      rcc = RCC_INVALID_TOOL_ID;
      goto cleanup;
   }

	msg->setField(VID_TOOL_ID, toolId);
   msg->setField(VID_NAME, DBGetField(hResult, 0, 0, buffer, MAX_DB_STRING));

   toolType = DBGetFieldLong(hResult, 0, 1);
   msg->setField(VID_TOOL_TYPE, (INT16)toolType);

   data = DBGetField(hResult, 0, 2, nullptr, 0);
   msg->setField(VID_TOOL_DATA, data);
   MemFree(data);

   msg->setField(VID_DESCRIPTION, DBGetField(hResult, 0, 3, buffer, MAX_DB_STRING));
   msg->setField(VID_FLAGS, DBGetFieldULong(hResult, 0, 4));

   data = DBGetField(hResult, 0, 5, nullptr, 0);
   msg->setField(VID_TOOL_FILTER, data);
   MemFree(data);

   msg->setField(VID_CONFIRMATION_TEXT, DBGetField(hResult, 0, 6, buffer, MAX_DB_STRING));
   msg->setField(VID_COMMAND_NAME, DBGetField(hResult, 0, 7, buffer, MAX_DB_STRING));
   msg->setField(VID_COMMAND_SHORT_NAME, DBGetField(hResult, 0, 8, buffer, MAX_DB_STRING));
   msg->setField(VID_ICON, DBGetFieldGUID(hResult, 0, 9));
   msg->setField(VID_PORT, DBGetFieldULong(hResult, 0, 10));
   msg->setField(VID_HOSTNAME, DBGetField(hResult, 0, 11, buffer, MAX_DB_STRING));
   msg->setField(VID_TOOL_APPLICABLE_CLASSES, DBGetFieldULong(hResult, 0, 12));

   DBFreeResult(hResult);
   hResult = nullptr;
   DBFreeStatement(hStmt);

   // Access list
   hStmt = DBPrepare(hdb, _T("SELECT user_id FROM object_tools_acl WHERE tool_id=?"));
   if (hStmt == nullptr)
      goto cleanup;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

   hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      goto cleanup;

   aclSize = DBGetNumRows(hResult);
   msg->setField(VID_ACL_SIZE, (UINT32)aclSize);
   if (aclSize > 0)
   {
      Buffer<uint32_t, 256> acl(aclSize);
      for(int i = 0; i < aclSize; i++)
         acl[i] = DBGetFieldULong(hResult, i, 0);
      msg->setFieldFromInt32Array(VID_ACL, aclSize, acl);
   }
   DBFreeResult(hResult);
   hResult = nullptr;

   // Column information for table tools
   if ((toolType == TOOL_TYPE_SNMP_TABLE) || (toolType == TOOL_TYPE_AGENT_LIST))
   {
      DBFreeStatement(hStmt);
      hStmt = DBPrepare(hdb, _T("SELECT col_name,col_oid,col_format,col_substr FROM object_tools_table_columns WHERE tool_id=? ORDER BY col_number"));
      if (hStmt == nullptr)
         goto cleanup;
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, toolId);

      hResult = DBSelectPrepared(hStmt);
      if (hResult == nullptr)
         goto cleanup;

      int count = DBGetNumRows(hResult);
      msg->setField(VID_NUM_COLUMNS, (INT16)count);
      uint32_t fieldId = VID_COLUMN_INFO_BASE;
      for(int i = 0; i < count; i++)
      {
         DBGetField(hResult, i, 0, buffer, MAX_DB_STRING);
         msg->setField(fieldId++, buffer);
         msg->setField(fieldId++, DBGetField(hResult, i, 1, buffer, MAX_DB_STRING));
         msg->setField(fieldId++, (UINT16)DBGetFieldLong(hResult, i, 2));
         msg->setField(fieldId++, (UINT16)DBGetFieldLong(hResult, i, 3));
      }
      DBFreeResult(hResult);
      hResult = nullptr;
   }

   if (!LoadInputFieldDefinitions(toolId, hdb, msg, VID_NUM_FIELDS, VID_FIELD_LIST_BASE))
      goto cleanup;

   {
      LocalizedStringSet translations;
      LoadLocalizedStrings(LOCSTR_CLASS_OBJECT_TOOL, toolId, &translations);
      translations.fillMessage(msg, VID_NUM_TRANSLATIONS, VID_TRANSLATION_LIST_BASE);
   }

   rcc = RCC_SUCCESS;

cleanup:
   if (hResult != nullptr)
      DBFreeResult(hResult);
   if (hStmt != nullptr)
      DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);

   if (rcc != RCC_SUCCESS)
      msg->deleteAllFields();
   return rcc;
}

/**
 * Create command executor from message
 */
shared_ptr<ServerCommandExecutor> ServerCommandExecutor::createFromMessage(const NXCPMessage& request, Alarm *alarm, ClientSession *session)
{
   StringBuffer command, maskedCommand;

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      int count = request.getFieldAsInt16(VID_NUM_FIELDS);
      StringMap *inputFields = (count > 0) ? new StringMap(request, VID_FIELD_LIST_BASE, VID_NUM_FIELDS) : nullptr;

      wchar_t *cmd = request.getFieldAsString(VID_COMMAND);
      command = object->expandText(cmd, alarm, nullptr, shared_ptr<DCObjectInfo>(), session->getLoginName(), nullptr, nullptr, inputFields, nullptr);

      if (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0)
      {
         StringList list(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
         for (int i = 0; i < list.size(); i++)
         {
            inputFields->set(list.get(i), _T("******"));
         }
         maskedCommand = object->expandText(cmd, nullptr, nullptr, shared_ptr<DCObjectInfo>(), session->getLoginName(), nullptr, nullptr, inputFields, nullptr);
      }
      else
      {
         maskedCommand = command;
      }
      delete inputFields;
      MemFree(cmd);
   }

   return shared_ptr<ServerCommandExecutor>(new ServerCommandExecutor(command, maskedCommand, request.getFieldAsBoolean(VID_RECEIVE_OUTPUT), session, request.getId()));
}

/**
 * Command execution constructor
 */
ServerCommandExecutor::ServerCommandExecutor(const TCHAR *command, const TCHAR *maskedCommand, bool sendOutput, ClientSession *session, uint32_t requestId) : ProcessExecutor(command), m_maskedCommand(maskedCommand)
{
   m_sendOutput = sendOutput;
   if (m_sendOutput)
   {
      m_requestId = requestId;
      m_session = session;
      m_session->incRefCount();
   }
   else
   {
      m_requestId = 0;
      m_session = nullptr;
   }
}

/**
 * Command execution destructor
 */
ServerCommandExecutor::~ServerCommandExecutor()
{
   if (m_session != nullptr)
      m_session->decRefCount();
}

/**
 * Send output to console
 */
void ServerCommandExecutor::onOutput(const char *text, size_t length)
{
   NXCPMessage msg(CMD_COMMAND_OUTPUT, m_requestId);
   wchar_t *buffer = WideStringFromMBStringSysLocale(text);
   msg.setField(VID_MESSAGE, buffer);
   m_session->sendMessage(msg);
   MemFree(buffer);
}

/**
 * Send message to make console stop listening to output
 */
void ServerCommandExecutor::endOfOutput()
{
   NXCPMessage msg(CMD_COMMAND_OUTPUT, m_requestId);
   msg.setEndOfSequence();
   m_session->sendMessage(msg);
   m_session->unregisterServerCommand(getId());
}

/**
 * Build a human-readable representation of object tool input fields for audit log.
 * Returns an empty string when there are no input fields, otherwise a string of the
 * form `; input fields: name1="value1", name2="******"`. Values for keys listed in
 * maskedFields (typically password-type fields) are replaced with `******`, and those
 * keys are shown in the spelling used in maskedFields. The leading separator is included
 * so the result can be unconditionally appended to an existing audit message.
 */
String BuildAuditInputFieldsString(const StringMap& inputFields, const StringList *maskedFields)
{
   if (inputFields.size() == 0)
      return String();

   unique_ptr<StringMap> maskedInputFields(BuildMaskedInputFields(&inputFields, maskedFields));

   StringBuffer sb(L"; input fields: ");
   bool first = true;
   for(const KeyValuePair<const TCHAR> *kv : (maskedInputFields != nullptr) ? *maskedInputFields : inputFields)
   {
      if (!first)
         sb.append(L", ");
      first = false;
      sb.append(kv->key);
      sb.append(L"=\"");
      if (kv->value != nullptr)
      {
         for(const TCHAR *p = kv->value; *p != 0; p++)
         {
            if ((*p == L'"') || (*p == L'\\'))
               sb.append(L'\\');
            sb.append(*p);
         }
      }
      sb.append(L'"');
   }
   return sb;
}
