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
** File: server_files.cpp
**
** Handlers for server file store:
**   GET                /v1/server-files
**   GET/PUT/DELETE     /v1/server-files/:file-name
**   POST               /v1/server-files/:file-name/rename
**
**/

#include "webapi.h"
#include <nxstat.h>

/**
 * Check that file name refers to a file directly within file store
 */
static bool IsValidFileName(const wchar_t *name)
{
   if ((name == nullptr) || (*name == 0) || !wcscmp(name, L".") || !wcscmp(name, L".."))
      return false;
   return (wcschr(name, L'/') == nullptr) && (wcschr(name, L'\\') == nullptr);
}

/**
 * Get file name from URL placeholder "file-name". Sets error response and returns nullptr if name is invalid.
 */
static const wchar_t *GetFileName(Context *context)
{
   const wchar_t *name = context->getPlaceholderValue(L"file-name");
   if (!IsValidFileName(name))
   {
      context->setErrorResponse("Invalid file name");
      return nullptr;
   }
   return name;
}

/**
 * Build full path to file in file store
 */
static StringBuffer GetFilePath(const wchar_t *name)
{
   StringBuffer path(g_netxmsdDataDir);
   path.append(DDIR_FILES FS_PATH_SEPARATOR);
   path.append(name);
   return path;
}

/**
 * Create JSON document describing file in file store. Returns nullptr if there is no such regular file.
 */
static json_t *CreateFileDocument(const wchar_t *name, const wchar_t *path)
{
   NX_STAT_STRUCT st;
   if ((CALL_STAT(path, &st) != 0) || !S_ISREG(st.st_mode))
      return nullptr;

   json_t *file = json_object();
   json_object_set_new(file, "name", json_string_w(name));
   json_object_set_new(file, "size", json_integer(st.st_size));
   json_object_set_new(file, "modificationTime", json_time_string(st.st_mtime));
   return file;
}

/**
 * Handler for GET /v1/server-files
 */
int H_ServerFiles(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_READ_SERVER_FILES))
      return 403;

   StringBuffer path(g_netxmsdDataDir);
   path.append(DDIR_FILES);
   DIRHANDLEW *dir = OpenDirW(path);
   if (dir == nullptr)
   {
      context->setErrorResponse("Cannot open file store directory");
      return 500;
   }

   json_t *output = json_array();
   DIRENTRYW *d;
   while((d = ReadDirW(dir)) != nullptr)
   {
      if (!wcscmp(d->d_name, L".") || !wcscmp(d->d_name, L".."))
         continue;
      json_t *file = CreateFileDocument(d->d_name, GetFilePath(d->d_name));
      if (file != nullptr)
         json_array_append_new(output, file);
   }
   CloseDirW(dir);

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/server-files/:file-name
 */
int H_ServerFileDownload(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_READ_SERVER_FILES))
      return 403;

   const wchar_t *name = GetFileName(context);
   if (name == nullptr)
      return 400;

   size_t size;
   BYTE *data = LoadFile(GetFilePath(name), &size);
   if (data == nullptr)
      return 404;

   context->setResponseData(data, size, "application/octet-stream");
   MemFree(data);
   return 200;
}

/**
 * Handler for PUT /v1/server-files/:file-name
 */
int H_ServerFileUpload(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SERVER_FILES))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on upload file to server");
      return 403;
   }

   const wchar_t *name = GetFileName(context);
   if (name == nullptr)
      return 400;

   StringBuffer path = GetFilePath(name);
   bool exists = (_waccess(path, 0) == 0);
   if (SaveFile(path, context->getRequestData(), context->getRequestDataSize()) != SaveFileStatus::SUCCESS)
   {
      context->setErrorResponse("Cannot save file");
      return 500;
   }
   NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, 0);
   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"File \"%s\" uploaded to server", name);

   json_t *output = CreateFileDocument(name, path);
   if (output == nullptr)
      return 404;  // Deleted concurrently
   context->setResponseData(output);
   json_decref(output);
   return exists ? 200 : 201;
}

/**
 * Handler for DELETE /v1/server-files/:file-name
 */
int H_ServerFileDelete(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SERVER_FILES))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on delete file from server");
      return 403;
   }

   const wchar_t *name = GetFileName(context);
   if (name == nullptr)
      return 400;

   if (_wremove(GetFilePath(name)) != 0)
   {
      if (errno == ENOENT)
         return 404;
      context->setErrorResponse("Cannot delete file");
      return 500;
   }
   NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, 0);
   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"File \"%s\" deleted from server", name);
   return 204;
}

/**
 * Handler for POST /v1/server-files/:file-name/rename
 */
int H_ServerFileRename(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SERVER_FILES))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on rename file on server");
      return 403;
   }

   const wchar_t *name = GetFileName(context);
   if (name == nullptr)
      return 400;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   String newName = json_object_get_string(request, "newName", L"");
   if (!IsValidFileName(newName))
   {
      context->setErrorResponse("Missing or invalid field (newName)");
      return 400;
   }

   StringBuffer oldPath = GetFilePath(name);
   StringBuffer newPath = GetFilePath(newName);
   if (_waccess(oldPath, 0) != 0)
      return 404;
   if (_waccess(newPath, 0) == 0)
   {
      context->setErrorResponse("File with given name already exists");
      return 409;
   }

   if (_wrename(oldPath, newPath) != 0)
   {
      context->setErrorResponse("Cannot rename file");
      return 500;
   }
   NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, 0);
   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"File \"%s\" on server renamed to \"%s\"", name, newName.cstr());

   json_t *output = CreateFileDocument(newName, newPath);
   if (output == nullptr)
      return 404;  // Deleted concurrently
   context->setResponseData(output);
   json_decref(output);
   return 200;
}
