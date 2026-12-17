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
** File: session_files.cpp
**
**/

#include "nxcore.h"
#include <sstream>
#include <nxstat.h>
#include <nms_pkg.h>

uint64_t StartFileUploadToAgent(const shared_ptr<Node>& node, const TCHAR *localFile, const TCHAR *remoteFile, uint32_t userId);

/**
 * Callback for sending image library delete notifications
 */
static void ImageLibraryDeleteCallback(ClientSession *pSession, void *context)
{
	pSession->onLibraryImageChange(*static_cast<const uuid*>(context), true);
}

/**
 * Finalize file transfer to agent
 */
void ClientSession::finalizeFileTransferToAgent(shared_ptr<AgentConnection> conn, uint32_t requestId)
{
   debugPrintf(6, L"Waiting for final file transfer confirmation from agent for request ID %u", requestId);
   uint32_t rcc = conn->waitForRCC(requestId, 60000); // Wait up to 60 seconds for final confirmation
   debugPrintf(6, L"File transfer request %u: %s", requestId, AgentErrorCodeToText(rcc));

   // Send final confirmation to client
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);
   response.setEndOfSequence();
   response.setField(VID_RCC, AgentErrorToRCC(rcc));
   sendMessage(response);
   decRefCount();
}

/**
 * Prepare for receiving a file that the client will send with ID of given request (to be called by handler
 * of that request before it sends the response, so that the client starts sending the file only after that).
 * File is written under given name. Completion handler is called with the file name when file is received
 * (second argument is true) or when transfer has failed or was cancelled (second argument is false, file is
 * already deleted); it is called by the thread that processes file transfer messages of this session.
 * Returns false if file cannot be opened for writing.
 */
bool ClientSession::receiveFile(uint32_t requestId, const wchar_t *fileName, std::function<void (const wchar_t*, bool)> completionHandler)
{
   auto fileInfo = new ServerDownloadFileInfo(fileName,
      [completionHandler] (const wchar_t *fileName, uint32_t uploadData, bool success) -> void
      {
         completionHandler(fileName, success);
      });
   if (!fileInfo->open())
   {
      delete fileInfo;
      return false;
   }
   m_downloadFileMap.set(requestId, fileInfo);
   return true;
}

/**
 * Process file transfer message
 */
void ClientSession::processFileTransferMessage(NXCPMessage *msg)
{
   ServerDownloadFileInfo *dInfo = m_downloadFileMap.get(msg->getId());
   if (dInfo != nullptr)
   {
      if (msg->getCode() == CMD_FILE_DATA)
      {
         if (dInfo->write(msg->getBinaryData(), msg->getBinaryDataSize(), msg->isCompressedStream()))
         {
            if (msg->isEndOfFile())
            {
               debugPrintf(6, _T("Got end of file marker"));

               NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
               response.setField(VID_RCC, RCC_SUCCESS);
               sendMessage(response);

               dInfo->close(true);
               m_downloadFileMap.remove(msg->getId());
            }
         }
         else
         {
            debugPrintf(6, _T("I/O error"));

            NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
            response.setField(VID_RCC, RCC_IO_ERROR);
            sendMessage(response);

            dInfo->close(false);
            m_downloadFileMap.remove(msg->getId());
         }
      }
      else
      {
         // Abort current file transfer because of client's problem
         dInfo->close(false);
         m_downloadFileMap.remove(msg->getId());
      }
   }
   else
   {
      shared_ptr<AgentFileTransfer> ft = m_agentFileTransfers.get(msg->getId());
      if (ft != nullptr)
      {
         if (msg->getCode() == CMD_FILE_DATA)
         {
            // Check if we should start caching file on file system - this could happen if connection to agent is much slower
            // than connection from client (32 requests is about 1MB of file data)
            if ((ft->fileName == nullptr) && (ThreadPoolGetSerializedRequestCount(g_clientThreadPool, ft->key) > 32))
            {
               debugPrintf(6, _T("Slow file send to agent (request ID %u), start caching on file system"), msg->getId());
               TCHAR fileName[MAX_PATH];
               GetNetXMSDirectory(nxDirData, fileName);
               _tcslcat(fileName, FS_PATH_SEPARATOR, MAX_PATH);
               _tcslcat(fileName, ft->key, MAX_PATH);
               ft->fileName = MemCopyString(fileName);
               incRefCount();
               ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::agentFileTransferFromFile, ft);
            }

            if (ft->fileName != nullptr)
            {
               bool success;
               ft->mutex.lock();
               int fd = _topen(ft->fileName, O_CREAT | O_APPEND | O_WRONLY | O_BINARY, S_IRUSR | S_IWUSR);
               if (fd != -1)
               {
                  NXCP_MESSAGE *data = msg->serialize(ft->connection->isCompressionAllowed());
                  int bytes = static_cast<int>(ntohl(data->size));
                  success = (_write(fd, data, bytes) == bytes);
                  _close(fd);
                  MemFree(data);
               }
               else
               {
                  success = false;
               }
               ft->mutex.unlock();
               if (success && msg->isEndOfFile())
               {
                  ft->active = false;
               }
               else if (!success)
               {
                  debugPrintf(6, _T("Error writing to file transfer cache file (request ID %u): %s"), msg->getId(), _tcserror(errno));

                  NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
                  response.setField(VID_RCC, RCC_COMM_FAILURE);
                  sendMessage(response);

                  ft->failure = true;
                  ft->active = false;
                  m_agentFileTransfers.remove(msg->getId());
               }
            }
            else
            {
               incRefCount();
               ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::sendAgentFileTransferMessage, ft, msg);
               msg = nullptr;
            }
         }
         else if (msg->getCode() == CMD_ABORT_FILE_TRANSFER)
         {
            // Resend abort message
            incRefCount();
            ft->failure = true;
            ft->active = false;
            ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::sendAgentFileTransferMessage, ft, msg);
            m_agentFileTransfers.remove(msg->getId());
            msg = nullptr;
         }
      }
      else
      {
         debugPrintf(4, _T("Out of state message (ID: %d)"), msg->getId());
      }
   }
   delete msg;
   decRefCount();
}

/**
 * Send agent file transfer message
 */
void ClientSession::sendAgentFileTransferMessage(shared_ptr<AgentFileTransfer> ft, NXCPMessage *msg)
{
   bool success = ft->connection->sendMessage(msg);
   if (msg->getCode() == CMD_FILE_DATA)
   {
      if (success)
      {
         if (msg->isEndOfFile())
         {
            debugPrintf(6, _T("Got end of file marker for request ID %u"), msg->getId());
            incRefCount();
            ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::finalizeFileTransferToAgent, ft->connection, msg->getId());
            m_agentFileTransfers.remove(msg->getId());
         }
         else if (ft->reportProgress)
         {
            // Update number of bytes transferred
            uint64_t bytes;
            if (msg->isCompressedStream())
            {
               const BYTE *payload = msg->getBinaryData();
               bytes = (static_cast<uint64_t>(payload[2]) << 8) | static_cast<uint64_t>(payload[3]);
            }
            else
            {
               bytes = msg->getBinaryDataSize();
            }
            ft->bytesTransferred += bytes;

            time_t now = time(nullptr);
            if (now - ft->lastReportTime >= 2)
            {
               NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_FILE_SIZE, ft->bytesTransferred);
               sendMessage(response);
               ft->lastReportTime = now;
            }
         }
      }
      else
      {
         debugPrintf(6, _T("Error while sending file to agent (request ID %u)"), msg->getId());
         m_agentFileTransfers.remove(msg->getId());

         NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
         response.setField(VID_RCC, RCC_COMM_FAILURE);
         sendMessage(response);
      }
   }
   delete msg;
   decRefCount();
}

/**
 * Send data from agent file transfer cache file
 */
bool ClientSession::sendDataFromCacheFile(AgentFileTransfer *ft)
{
   if (_taccess(ft->fileName, 0) != 0)
      return true;   // Assume cache file does not exist yet

   TCHAR tempFileName[MAX_PATH];
   _tcscpy(tempFileName, ft->fileName);
   _tcscat(tempFileName, _T(".out"));

   ft->mutex.lock();
   _trename(ft->fileName, tempFileName);
   ft->mutex.unlock();

   int fd = _topen(tempFileName, O_RDONLY | O_BINARY);
   if (fd == -1)
   {
      debugPrintf(6, _T("Cannot open file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
      _tremove(tempFileName);
      return false;
   }

   bool success = true;
   uint32_t msgCount = 0;
   time_t lastProbeTime = time(nullptr);
   size_t bufferSize = FILE_BUFFER_SIZE + 64;
   char *buffer = MemAllocArrayNoInit<char>(bufferSize);

   while(true)
   {
      int bytes = _read(fd, buffer, NXCP_HEADER_SIZE);
      if (bytes < 0)
      {
         debugPrintf(6, _T("Cannot read file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
         success = false;
         break;
      }

      if (bytes == 0)
         break;

      if (bytes < NXCP_HEADER_SIZE)
      {
         debugPrintf(6, _T("Corrupted file transfer cache file %s"), tempFileName);
         success = false;
         break;
      }

      int msgSize = ntohl(reinterpret_cast<NXCP_MESSAGE*>(buffer)->size);
      if (msgSize > bufferSize)
      {
         bufferSize = msgSize;
         buffer = MemRealloc(buffer, bufferSize);
      }

      bytes = _read(fd, buffer + NXCP_HEADER_SIZE, msgSize - NXCP_HEADER_SIZE);
      if (bytes != msgSize - NXCP_HEADER_SIZE)
      {
         if (bytes < 0)
            debugPrintf(6, _T("Cannot read file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
         else
            debugPrintf(6, _T("Corrupted file transfer cache file %s"), tempFileName);
         success = false;
         break;
      }

      success = ft->connection->sendRawMessage(reinterpret_cast<NXCP_MESSAGE*>(buffer));
      if (!success)
      {
         debugPrintf(6, _T("Cannot send data from file transfer cache file %s"), tempFileName);
         break;
      }
      msgCount++;

      // Call nop() method on agent connection to send keepalive request
      // This will throttle file transfer (because server will wait for agent response) and
      // prevent timeout in background poller on server side
      time_t now = time(nullptr);
      if ((now - lastProbeTime > 5) || (msgCount > 8))
      {
         uint32_t rcc = ft->connection->nop();
         if (rcc != ERR_SUCCESS)
         {
            debugPrintf(6, _T("Agent connection validation failed for file transfer %u (%s)"), ft->requestId, AgentErrorCodeToText(rcc));
            success = false;
            break;
         }
         lastProbeTime = now;
         msgCount = 0;
      }

      if (ft->reportProgress)
      {
         // Update number of bytes transferred
         uint16_t flags = ntohs(reinterpret_cast<NXCP_MESSAGE*>(buffer)->flags);
         uint64_t dataBytes;
         if ((flags & (MF_COMPRESSED | MF_STREAM)) == (MF_COMPRESSED | MF_STREAM))
         {
            dataBytes = ntohs(*reinterpret_cast<uint16_t*>(buffer + NXCP_HEADER_SIZE + 2));
         }
         else
         {
            dataBytes = ntohl(reinterpret_cast<NXCP_MESSAGE*>(buffer)->numFields);
         }
         ft->bytesTransferred += dataBytes;

         if (now - ft->lastReportTime >= 5)
         {
            NXCPMessage notification(CMD_REQUEST_COMPLETED, ft->requestId);
            notification.setField(VID_RCC, RCC_SUCCESS);
            notification.setField(VID_FILE_SIZE, ft->bytesTransferred);
            sendMessage(notification);
            ft->lastReportTime = now;
         }
      }
   }

   _close(fd);
   _tremove(tempFileName);
   MemFree(buffer);
   return success;
}

/**
 * Continue file transfer from file
 */
void ClientSession::agentFileTransferFromFile(shared_ptr<AgentFileTransfer> ft)
{
   // If server switched to cached file transfer mode it means that connection to agent is slow
   // Increase command timeout on agent connection so connection checks does not fail
   ft->connection->setCommandTimeout(60000);

   bool failure = false;
   while(ft->active)
   {
      if (!sendDataFromCacheFile(ft.get()))
      {
         failure = true;
         break;
      }
   }

   if (!failure && !ft->failure)
   {
      // Transfer from client complete, send rest of cache file to agent
      if (sendDataFromCacheFile(ft.get()))
      {
         debugPrintf(6, _T("Got end of file marker for request ID %u"), ft->requestId);
         incRefCount();
         ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::finalizeFileTransferToAgent, ft->connection, ft->requestId);
      }
      else
      {
         failure = true;
      }
   }

   if (failure || ft->failure)
   {
      NXCPMessage response(CMD_REQUEST_COMPLETED, ft->requestId);
      response.setField(VID_RCC, RCC_IO_ERROR);
      sendMessage(response);

      NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_FILE_DATA, ft->requestId, MF_STREAM | MF_END_OF_FILE, nullptr, 0, nullptr, false);
      ft->connection->sendRawMessage(msg);
      MemFree(msg);
   }

   m_agentFileTransfers.remove(ft->requestId);
   decRefCount();
}

/**
 * Send list of all installed packages to client
 */
void ClientSession::getInstalledPackages(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_UNBUFFERED_RESULT hResult = DBSelectUnbuffered(hdb, _T("SELECT pkg_id,version,platform,pkg_file,pkg_type,pkg_name,description,command FROM agent_pkg"));
      if (hResult != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         sendMessage(response);
         success = true;

         response.setCode(CMD_PACKAGE_INFO);
         response.deleteAllFields();

         TCHAR buffer[MAX_DB_STRING];
         while(DBFetch(hResult))
         {
            response.setField(VID_PACKAGE_ID, DBGetFieldULong(hResult, 0));
            response.setField(VID_PACKAGE_VERSION, DBGetField(hResult, 1, buffer, MAX_DB_STRING));
            response.setField(VID_PLATFORM_NAME, DBGetField(hResult, 2, buffer, MAX_DB_STRING));
            response.setField(VID_FILE_NAME, DBGetField(hResult, 3, buffer, MAX_DB_STRING));
            response.setField(VID_PACKAGE_TYPE, DBGetField(hResult, 4, buffer, MAX_DB_STRING));
            response.setField(VID_PACKAGE_NAME, DBGetField(hResult, 5, buffer, MAX_DB_STRING));
            response.setField(VID_DESCRIPTION, DBGetField(hResult, 6, buffer, MAX_DB_STRING));
            wchar_t *command = DBGetField(hResult, 7, nullptr, 0);
            response.setField(VID_COMMAND, command);
            MemFree(command);
            sendMessage(response);
            response.deleteAllFields();
         }

         response.setField(VID_PACKAGE_ID, (UINT32)0);
         sendMessage(response);

         DBFreeResult(hResult);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   if (!success)
      sendMessage(response);
}

/**
 * Install package to server
 */
void ClientSession::installPackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      wchar_t packageName[MAX_PACKAGE_NAME_LEN], description[MAX_DB_STRING];
      wchar_t packageVersion[MAX_AGENT_VERSION_LEN], packageType[16], fileName[MAX_DB_STRING];
      wchar_t platform[MAX_PLATFORM_NAME_LEN];

      request.getFieldAsString(VID_PACKAGE_NAME, packageName, MAX_PACKAGE_NAME_LEN);
      request.getFieldAsString(VID_DESCRIPTION, description, MAX_DB_STRING);
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_DB_STRING);
      request.getFieldAsString(VID_PACKAGE_VERSION, packageVersion, MAX_AGENT_VERSION_LEN);
      request.getFieldAsString(VID_PACKAGE_TYPE, packageType, 16);
      request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_PLATFORM_NAME_LEN);
      SharedString command = request.getFieldAsSharedString(VID_COMMAND);

      // Remove possible path specification from file name
      const wchar_t *cleanFileName = GetCleanFileName(fileName);

      if (IsValidObjectName(cleanFileName, true) && IsValidObjectName(packageName))
      {
         // Check if same package already exist
         if (!IsPackageInstalled(packageName, packageVersion, platform))
         {
            // Check for duplicate file name
            if (!IsDuplicatePackageFileName(cleanFileName))
            {
               wchar_t fullFileName[MAX_PATH];
               wcscpy(fullFileName, g_netxmsdDataDir);
               wcscat(fullFileName, DDIR_PACKAGES);
               wcscat(fullFileName, FS_PATH_SEPARATOR);
               wcscat(fullFileName, cleanFileName);

               ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(fullFileName,
                  [] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
                  {
                     if (!success)
                     {
                        DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
                        ExecuteQueryOnObject(hdb, uploadData, _T("DELETE FROM agent_pkg WHERE pkg_id=?"));
                        DBConnectionPoolReleaseConnection(hdb);
                     }
                  });
               if (fInfo->open())
               {
                  uint32_t packageId = CreateUniqueId(IDG_PACKAGE);
                  fInfo->setUploadData(packageId);
                  m_downloadFileMap.set(request.getId(), fInfo);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setField(VID_PACKAGE_ID, packageId);

                  // Create record in database
                  fInfo->updatePackageDBInfo(description, packageName, packageVersion, packageType, platform, cleanFileName, command);
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("New agent package \"%s\" [%u] version \"%s\" for platform \"%s\" installed"), packageName, packageId, packageVersion, platform);
               }
               else
               {
                  debugPrintf(5, _T("Cannot install agent package file \"%s\" (I/O error)"), cleanFileName);
                  delete fInfo;
                  response.setField(VID_RCC, RCC_IO_ERROR);
               }
            }
            else
            {
               debugPrintf(5, _T("Cannot install agent package file \"%s\" (same file name already used by another package)"), cleanFileName);
               response.setField(VID_RCC, RCC_PACKAGE_FILE_EXIST);
            }
         }
         else
         {
            debugPrintf(5, _T("Cannot install agent package file \"%s\" (pakage with same metadata already installed)"), cleanFileName);
            response.setField(VID_RCC, RCC_DUPLICATE_PACKAGE);
         }
      }
      else
      {
         debugPrintf(5, _T("Cannot install agent package file \"%s\" (unacceptable file name)"), cleanFileName);
         response.setField(VID_RCC, RCC_INVALID_OBJECT_NAME);
      }
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on agent package installation"));
   }

   sendMessage(response);
}

/**
 * Update metadata for already installed package
 */
void ClientSession::updatePackageMetadata(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      TCHAR packageName[MAX_PACKAGE_NAME_LEN], description[MAX_DB_STRING];
      TCHAR packageVersion[MAX_AGENT_VERSION_LEN], packageType[16];
      TCHAR platform[MAX_PLATFORM_NAME_LEN];

      request.getFieldAsString(VID_PACKAGE_NAME, packageName, MAX_PACKAGE_NAME_LEN);
      request.getFieldAsString(VID_DESCRIPTION, description, MAX_DB_STRING);
      request.getFieldAsString(VID_PACKAGE_VERSION, packageVersion, MAX_AGENT_VERSION_LEN);
      request.getFieldAsString(VID_PACKAGE_TYPE, packageType, 16);
      request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_PLATFORM_NAME_LEN);
      SharedString command = request.getFieldAsSharedString(VID_COMMAND);

      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);
      if (IsValidPackageId(packageId))
      {
         if (IsValidObjectName(packageName))
         {
            bool success = false;
            DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
            DB_STATEMENT hStmt = DBPrepare(hdb, _T("UPDATE agent_pkg SET pkg_name=?,version=?,description=?,platform=?,pkg_type=?,command=? WHERE pkg_id=?"));
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, packageName, DB_BIND_STATIC);
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, packageVersion, DB_BIND_STATIC);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, description, DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, platform, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, packageType, DB_BIND_STATIC);
               DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, command, DB_BIND_STATIC, 4000);
               DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, packageId);
               success = DBExecute(hStmt);
               DBFreeStatement(hStmt);

               if (success)
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Agent package \"%s\" [%u] version \"%s\" for platform \"%s\" updated"), packageName, packageId, packageVersion, platform);
            }
            DBConnectionPoolReleaseConnection(hdb);
            msg.setField(VID_RCC, success ? RCC_SUCCESS : RCC_DB_FAILURE);
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_OBJECT_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_PACKAGE_ID);
      }
   }
   else
   {
      // Current user has no rights for package management
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on agent package metadata update");
   }

   sendMessage(msg);
}

/**
 * Remove package from server
 */
void ClientSession::removePackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);
      uint32_t rcc = UninstallPackage(packageId);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Agent package [%u] removed", packageId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on agent package removal");
   }

   sendMessage(response);
}

/**
 * Deplay package to node(s)
 */
void ClientSession::deployPackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      // Get package ID
      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);

      SharedObjectArray<Node> nodeList;

      PackageDetails package;
      uint32_t rcc = GetPackageDetails(packageId, &package);
      if (rcc == RCC_SUCCESS)
      {
         // Create list of nodes for deployment
         IntegerArray<uint32_t> objectList;
         request.getFieldAsInt32Array(VID_OBJECT_LIST, &objectList);
         for(int i = 0; i < objectList.size(); i++)
         {
            shared_ptr<NetObj> object = FindObjectById(objectList.get(i));
            if (object != nullptr)
            {
               if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               {
                  if (object->getObjectClass() == OBJECT_NODE)
                  {
                     // Check if this node already in the list
                     if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_CONTROL | OBJECT_ACCESS_UPLOAD))
                     {
                        int j;
                        for(j = 0; j < nodeList.size(); j++)
                           if (nodeList.get(j)->getId() == objectList.get(i))
                              break;
                        if (j == nodeList.size())
                        {
                           nodeList.add(static_pointer_cast<Node>(object));
                        }
                     }
                     else
                     {
                        rcc = RCC_ACCESS_DENIED;
                        break;
                     }
                  }
                  else
                  {
                     object->addChildNodesToList(&nodeList, m_userId);
                  }
               }
               else
               {
                  rcc = RCC_ACCESS_DENIED;
                  break;
               }
            }
            else
            {
               rcc = RCC_INVALID_OBJECT_ID;
               break;
            }
         }
      }

      if ((rcc == RCC_SUCCESS) && !nodeList.isEmpty())
      {
         time_t now = time(nullptr);
         for(int i = 0; i < nodeList.size(); i++)
         {
            Node *node = nodeList.get(i);
            if (node->getStatus() == STATUS_UNMANAGED)
            {
               debugPrintf(5, L"Deployment of package [%u] skipped for unmanaged node \"%s\" [%u]", packageId, node->getName(), node->getId());
               continue;
            }
            auto job = make_shared<PackageDeploymentJob>(node->getId(), m_userId, now, package);
            if (job->createDatabaseRecord())
            {
               debugPrintf(5, L"Scheduled deployment of package [%u] on node \"%s\" [%u]", packageId, node->getName(), node->getId());
               writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Started deployment of package \"%s\" [%u]", package.name, packageId);
               RegisterPackageDeploymentJob(job);
            }
            else
            {
               debugPrintf(5, L"Cannot create database record for deployment job [%u] on node \"%s\" [%u]", job->getId(), node->getName(), node->getId());
               rcc = RCC_DB_FAILURE;
            }
         }
      }

      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on starting package deployment");
   }

   sendMessage(response);
}

/**
 * Get package deployment jobs
 */
void ClientSession::getPackageDeploymentJobs(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetPackageDeploymentJobs(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Cancel package deployment job
 */
void ClientSession::cancelPackageDeploymentJob(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t jobId = request.getFieldAsUInt32(VID_JOB_ID);
   uint32_t nodeId;
   uint32_t rcc = CancelPackageDeploymentJob(jobId, m_userId, &nodeId);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_OBJECTS, true, nodeId, L"Scheduled package deployment job [%u] cancelled", jobId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_OBJECTS, false, nodeId, L"Access denied on cancelling scheduled package deployment job [%u]", jobId);
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get file from server
 */
void ClientSession::getServerFile(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_PATH];
   request.getFieldAsString(VID_FILE_NAME, name, MAX_PATH);
   TCHAR *extension = _tcsrchr(name, _T('.'));
   bool soundFile = (extension != nullptr) && m_soundFileTypes.contains(extension);

	if ((m_systemAccessRights & SYSTEM_ACCESS_READ_SERVER_FILES) || soundFile)
	{
	   TCHAR fname[MAX_PATH];
      _tcslcpy(fname, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fname, DDIR_FILES, MAX_PATH);
      _tcslcat(fname, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fname, GetCleanFileName(name), MAX_PATH);
		debugPrintf(4, _T("getServerFile: Requested file: %s"), fname);
		if (_taccess(fname, 0) == 0)
		{
			debugPrintf(5, _T("getServerFile: Sending file %s"), fname);
			if (SendFileOverNXCP(m_socket, request.getId(), fname, getEncryptionContext().get(), 0, nullptr, nullptr, &m_mutexSocketWrite))
			{
				debugPrintf(5, _T("getServerFile: File %s was successfully sent"), fname);
		      msg.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				debugPrintf(5, _T("getServerFile: Unable to send file %s: SendFileOverNXCP() failed"), fname);
		      msg.setField(VID_RCC, RCC_IO_ERROR);
			}
		}
		else
		{
			debugPrintf(5, _T("getServerFile: Unable to send file %s: access() failed"), fname);
	      msg.setField(VID_RCC, RCC_IO_ERROR);
		}
	}
	else
	{
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   sendMessage(&msg);
}

/**
 * Send file referenced by file delivery policy back to client
 */
void ClientSession::getPolicyFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t templateId = request.getFieldAsUInt32(VID_TEMPLATE_ID);
   uuid policyGuid = request.getFieldAsGUID(VID_GUID);
   uuid fileGuid = request.getFieldAsGUID(VID_POLICY_FILE_GUID);

   shared_ptr<NetObj> templateObject = FindObjectById(templateId, OBJECT_TEMPLATE);
   if (templateObject == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   if (!templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, templateId,
            L"Access denied on download of file %s from policy %s",
            fileGuid.toString().cstr(), policyGuid.toString().cstr());
      sendMessage(response);
      return;
   }

   wchar_t storedName[64];
   uint32_t rcc = static_cast<Template&>(*templateObject).resolvePolicyFile(policyGuid, fileGuid, storedName, sizeof(storedName) / sizeof(wchar_t));
   if (rcc != RCC_SUCCESS)
   {
      response.setField(VID_RCC, rcc);
      sendMessage(response);
      return;
   }

   wchar_t fname[MAX_PATH];
   wcslcpy(fname, g_netxmsdDataDir, MAX_PATH);
   wcslcat(fname, DDIR_FILES, MAX_PATH);
   wcslcat(fname, FS_PATH_SEPARATOR, MAX_PATH);
   wcslcat(fname, storedName, MAX_PATH);

   debugPrintf(4, L"getPolicyFile: requested file %s", fname);
   if (_waccess(fname, 0) != 0)
   {
      debugPrintf(5, L"getPolicyFile: file %s not found on disk", fname);
      response.setField(VID_RCC, RCC_IO_ERROR);
      sendMessage(response);
      return;
   }

   if (SendFileOverNXCP(m_socket, request.getId(), fname, getEncryptionContext().get(), 0, nullptr, nullptr, &m_mutexSocketWrite))
   {
      debugPrintf(5, L"getPolicyFile: file %s sent successfully", fname);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      debugPrintf(5, L"getPolicyFile: SendFileOverNXCP() failed for %s", fname);
      response.setField(VID_RCC, RCC_IO_ERROR);
   }
   sendMessage(response);
}

/**
 * Get file from agent
 */
void ClientSession::getAgentFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	bool success = false;

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
			   TCHAR remoteFile[MAX_PATH];
				request.getFieldAsString(VID_FILE_NAME, remoteFile, MAX_PATH);
            bool monitor = request.getFieldAsBoolean(VID_FILE_FOLLOW);
            shared_ptr<FileDownloadTask> task;
            if (request.getFieldAsBoolean(VID_EXPAND_STRING))
            {
               StringMap inputFields;
               inputFields.addAllFromMessage(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
               Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
               if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
               {
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
               }
               else
               {
                  task = make_shared<FileDownloadTask>(static_pointer_cast<Node>(object), this, request.getId(),
                           object->expandText(remoteFile, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr),
                           true, request.getFieldAsUInt32(VID_FILE_SIZE_LIMIT), monitor);
                  success = true;
               }
               delete alarm;
            }
            else
            {
               task = make_shared<FileDownloadTask>(static_pointer_cast<Node>(object), this, request.getId(),
                        remoteFile, false, request.getFieldAsUInt32(VID_FILE_SIZE_LIMIT), monitor);
               success = true;
            }

				if (success)
				{
		         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Initiated download of file \"%s\" from node %s"), remoteFile, object->getName());
				   ThreadPoolExecute(g_clientThreadPool, task, &FileDownloadTask::run);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
		   writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on download file from node %s"), object->getName());
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (!success) // In case of success download task will send response message with all required information
	   sendMessage(response);
}

/**
 * Get agent's own log file (tail limited by VID_FILE_SIZE_LIMIT, 0 for whole file)
 */
void ClientSession::getAgentLogFile(const NXCPMessage& request)
{
   uint32_t rcc;
   bool abortForwarded = false;  // agent aborted transfer and its abort was already passed to client
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      rcc = RCC_INVALID_OBJECT_ID;
   }
   else if (object->getObjectClass() != OBJECT_NODE)
   {
      rcc = RCC_INCOMPATIBLE_OPERATION;
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD))
   {
      writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on download of agent log file from node %s", object->getName());
      rcc = RCC_ACCESS_DENIED;
   }
   else
   {
      writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Initiated download of agent log file from node %s", object->getName());
      shared_ptr<AgentConnectionEx> agentConnection = static_cast<Node&>(*object).createAgentConnection();
      if (agentConnection != nullptr)
      {
         agentConnection->setDeleteFileOnDownloadFailure(false);

         NXCPMessage msg(CMD_GET_AGENT_LOG_FILE, 0, agentConnection->getProtocolVersion());
         msg.setField(VID_FILE_SIZE_LIMIT, request.getFieldAsUInt64(VID_FILE_SIZE_LIMIT));
         msg.setField(VID_COMPRESSION_METHOD, static_cast<int16_t>(isCompressionEnabled() ? NXCP_STREAM_COMPRESSION_DEFLATE : NXCP_STREAM_COMPRESSION_NONE));

         // Forwarding callback may still run on agent connection thread pool after this handler returns;
         // it touches this session only under forwardingState mutex and while closed flag is not set
         struct ForwardingState
         {
            Mutex mutex;
            bool closed = false;
            bool abortForwarded = false;
         };
         auto forwardingState = make_shared<ForwardingState>();
         uint32_t requestId = request.getId();
         NXCPMessage *agentResponse = agentConnection->customRequest(&msg, L"agent.log", false, nullptr,
            [this, requestId, forwardingState] (NXCPMessage *agentMsg)
            {
               LockGuard lockGuard(forwardingState->mutex);
               if (!forwardingState->closed)
               {
                  if (agentMsg->getCode() == CMD_ABORT_FILE_TRANSFER)
                     forwardingState->abortForwarded = true;
                  agentMsg->setId(requestId);
                  sendMessage(agentMsg);
               }
            });

         uint32_t agentRcc;
         if (agentResponse != nullptr)
         {
            agentRcc = agentResponse->getFieldAsUInt32(VID_RCC);
            delete agentResponse;
         }
         else
         {
            agentRcc = agentConnection->isConnected() ? ERR_REQUEST_TIMEOUT : ERR_CONNECTION_BROKEN;
         }
         // Drop file download state so that late data from agent is not forwarded
         if (agentRcc != ERR_SUCCESS)
            agentConnection->disconnect();
         forwardingState->mutex.lock();
         forwardingState->closed = true;
         abortForwarded = forwardingState->abortForwarded;
         forwardingState->mutex.unlock();
         debugPrintf(5, L"getAgentLogFile: download from node %s [%u] completed with agent RCC=%u (%s)", object->getName(), object->getId(), agentRcc, AgentErrorCodeToText(agentRcc));
         rcc = AgentErrorToRCC(agentRcc);
      }
      else
      {
         rcc = RCC_NO_CONNECTION_TO_AGENT;
      }
   }

   if ((rcc != RCC_SUCCESS) && !abortForwarded)
   {
      NXCPMessage abortCmd(CMD_ABORT_FILE_TRANSFER, request.getId());
      abortCmd.setField(VID_JOB_CANCELLED, false);
      sendMessage(abortCmd);
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Cancel file monitoring
 */
void ClientSession::cancelFileMonitoring(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success;
   if (request.isFieldExist(VID_MONITOR_ID))
   {
      uuid clientId = request.getFieldAsGUID(VID_MONITOR_ID);
      success = RemoveFileMonitorByClientId(clientId, m_id);
      TCHAR buffer[64];
      debugPrintf(5, _T("Requested cancellation for file monitor with client ID %s (result=%s)"), clientId.toString(buffer), success ? _T("success") : _T("failure"));
   }
   else
   {
      // For compatibility with older clients that do cancel using agent file ID
      TCHAR agentFileId[64];
      request.getFieldAsString(VID_FILE_NAME, agentFileId, 64);
      success = RemoveFileMonitorsByAgentId(agentFileId, m_id);
      debugPrintf(5, _T("Requested cancellation for file monitor with agent file ID %s (result=%s)"), agentFileId, success ? _T("success") : _T("failure"));
   }
   response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_ARGUMENT);
   sendMessage(response);
}

/**
 * Send image from library to client
 */
void ClientSession::sendImage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t guidText[64];
   uint32_t rcc = RCC_SUCCESS;
   BYTE *imageData = nullptr;
   size_t imageSize = 0;

   uuid_t guid;
   request.getFieldAsBinary(VID_GUID, guid, UUID_LENGTH);
   _uuid_to_string(guid, guidText);
   debugPrintf(5, L"sendImage: guid=%s", guidText);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT name,category,mimetype,protected,image_data FROM images WHERE guid=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, guidText, DB_BIND_STATIC);
      DB_RESULT result = DBSelectPrepared(hStmt);
      if (result != nullptr)
      {
         if (DBGetNumRows(result) > 0)
         {
            wchar_t buffer[MAX_DB_STRING];

            response.setField(VID_GUID, guid, UUID_LENGTH);
            DBGetField(result, 0, 0, buffer, MAX_DB_STRING);
            response.setField(VID_NAME, buffer);
            DBGetField(result, 0, 1, buffer, MAX_DB_STRING);
            response.setField(VID_CATEGORY, buffer);
            DBGetField(result, 0, 2, buffer, MAX_DB_STRING);
            response.setField(VID_IMAGE_MIMETYPE, buffer);
            response.setField(VID_IMAGE_PROTECTED, static_cast<uint16_t>(DBGetFieldLong(result, 0, 3)));

            imageData = DBGetFieldBinary(result, 0, 4, &imageSize);
            if ((imageData == nullptr) || (imageSize == 0))
               rcc = RCC_IO_ERROR;
         }
         else
         {
            rcc = RCC_INVALID_OBJECT_ID;
         }
         DBFreeResult(result);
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
   DBConnectionPoolReleaseConnection(hdb);

   response.setField(VID_RCC, rcc);
   sendMessage(response);

   if (rcc == RCC_SUCCESS)
   {
      std::istringstream stream(std::string(reinterpret_cast<const char*>(imageData), imageSize));
      sendFile(stream, request.getId());
   }
   MemFree(imageData);
}

/**
 * Handle image library change
 */
void ClientSession::onLibraryImageChange(const uuid& guid, bool removed)
{
   if (guid.isNull() || !isAuthenticated())
      return;

   NXCPMessage msg(CMD_IMAGE_LIBRARY_UPDATE, 0);
   msg.setField(VID_GUID, guid);
   msg.setField(VID_FLAGS, (UINT32)(removed ? 1 : 0));
   postMessage(msg);
}

/**
 * Update library image from client
 */
void ClientSession::updateImage(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_IMAGE_LIB))
   {
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR name[MAX_OBJECT_NAME] = _T("");
	TCHAR category[MAX_OBJECT_NAME] = _T("");
	TCHAR mimetype[MAX_DB_STRING] = _T("");
	TCHAR absFileName[MAX_PATH] = _T("");

	uuid guid = request.getFieldAsGUID(VID_GUID);
	if (guid.isNull())
	   guid = uuid::generate();

	TCHAR guidText[64];
	guid.toString(guidText);

	request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
	request.getFieldAsString(VID_CATEGORY, category, MAX_OBJECT_NAME);
	request.getFieldAsString(VID_IMAGE_MIMETYPE, mimetype, MAX_DB_STRING);

	// Set default values for empty fields
	if (name[0] == 0)
		_tcscpy(name, guidText);
	if (category[0] == 0)
		_tcscpy(category, _T("Default"));
	if (mimetype[0] == 0)
		_tcscpy(mimetype, _T("image/unknown"));

	debugPrintf(5, _T("updateImage: guid=%s, name=%s, category=%s"), guidText, name, category);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

	uint32_t rcc = RCC_SUCCESS;
   TCHAR query[MAX_DB_STRING];
   _sntprintf(query, MAX_DB_STRING, _T("SELECT protected FROM images WHERE guid = '%s'"), guidText);
   DB_RESULT result = DBSelect(hdb, query);
   if (result != nullptr)
   {
      int count = DBGetNumRows(result);
      TCHAR query[MAX_DB_STRING] = {0};
      if (count > 0)
      {
         bool isProtected = DBGetFieldLong(result, 0, 0) != 0; // protected
         if (!isProtected)
         {
            _sntprintf(query, MAX_DB_STRING, _T("UPDATE images SET name = %s, category = %s, mimetype = %s WHERE guid = '%s'"),
                  (const TCHAR *)DBPrepareString(hdb, name),
                  (const TCHAR *)DBPrepareString(hdb, category),
                  (const TCHAR *)DBPrepareString(hdb, mimetype, 32),
                  guidText);
         }
         else
         {
            rcc = RCC_PROTECTED_IMAGE;
         }
      }
      else
      {
         // not found in DB, create
         _sntprintf(query, MAX_DB_STRING, _T("INSERT INTO images (guid, name, category, mimetype, protected, width, height) VALUES ('%s', %s, %s, %s, 0, 0, 0)"),
               guidText,
               (const TCHAR *)DBPrepareString(hdb, name),
               (const TCHAR *)DBPrepareString(hdb, category),
               (const TCHAR *)DBPrepareString(hdb, mimetype, 32));
      }

      if (query[0] != 0)
      {
         if (DBQuery(hdb, query))
         {
            // Stage uploaded bytes to a temp file under {datadir}/images; on
            // completion the lambda loads it into image_data column and unlinks.
            _sntprintf(absFileName, MAX_PATH, _T("%s%s%s%s"), g_netxmsdDataDir, DDIR_IMAGES, FS_PATH_SEPARATOR, guidText);
            debugPrintf(5, _T("updateImage: guid=%s, stagingFile=%s"), guidText, absFileName);

            bool isSVG = !_tcsicmp(mimetype, _T("image/svg+xml"));
            ServerDownloadFileInfo *dInfo = new ServerDownloadFileInfo(absFileName,
               [guid, isSVG] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
               {
                  if (success)
                  {
                     if (isSVG)
                        SanitizeSVGFile(fileName);

                     size_t fileSize = 0;
                     BYTE *data = LoadFile(fileName, &fileSize);
                     if (data != nullptr)
                     {
                        DB_HANDLE cbHdb = DBConnectionPoolAcquireConnection();
                        DB_STATEMENT cbStmt = DBPrepare(cbHdb, L"UPDATE images SET image_data=?,width=?,height=?,content_hash=? WHERE guid=?");
                        if (cbStmt != nullptr)
                        {
                           ImageDataAttributes attributes(data, fileSize);
                           DBBind(cbStmt, 1, DB_SQLTYPE_TEXT, data, fileSize, DB_BIND_DYNAMIC);
                           DBBind(cbStmt, 2, DB_SQLTYPE_INTEGER, attributes.width);
                           DBBind(cbStmt, 3, DB_SQLTYPE_INTEGER, attributes.height);
                           DBBind(cbStmt, 4, DB_SQLTYPE_VARCHAR, attributes.hash, DB_BIND_STATIC);
                           DBBind(cbStmt, 5, DB_SQLTYPE_VARCHAR, guid);
                           DBExecute(cbStmt);
                           DBFreeStatement(cbStmt);
                        }
                        else
                        {
                           MemFree(data);
                        }
                        DBConnectionPoolReleaseConnection(cbHdb);
                     }
                     EnumerateClientSessions([] (ClientSession *pSession, void *arg) { pSession->onLibraryImageChange(*((const uuid *)arg), false); }, (void *)&guid);
                  }
                  _tremove(fileName);
               });
            if (dInfo->open())
            {
               m_downloadFileMap.set(request.getId(), dInfo);
            }
            else
            {
               rcc = RCC_IO_ERROR;
            }
         }
         else
         {
            rcc = RCC_DB_FAILURE;
         }
      }

      DBFreeResult(result);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }

	if (rcc == RCC_SUCCESS)
	{
		response.setField(VID_GUID, guid);
	}

   DBConnectionPoolReleaseConnection(hdb);
	response.setField(VID_RCC, rcc);
	sendMessage(response);
}

/**
 * Delete image from library
 */
void ClientSession::deleteImage(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_IMAGE_LIB))
   {
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

	uuid guid = request.getFieldAsGUID(VID_GUID);
   TCHAR guidText[64];
	guid.toString(guidText);
	debugPrintf(5, _T("deleteImage: guid=%s"), guidText);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   uint32_t rcc = RCC_SUCCESS;
   TCHAR query[MAX_DB_STRING];
	_sntprintf(query, MAX_DB_STRING, _T("SELECT protected FROM images WHERE guid = '%s'"), guidText);
	DB_RESULT hResult = DBSelect(hdb, query);
	if (hResult != nullptr)
	{
		if (DBGetNumRows(hResult) > 0)
		{
			if (DBGetFieldLong(hResult, 0, 0) == 0)
			{
				_sntprintf(query, MAX_DB_STRING, _T("DELETE FROM images WHERE protected = 0 AND guid = '%s'"), guidText);
				if (!DBQuery(hdb, query))
				{
					rcc = RCC_DB_FAILURE;
				}
			}
			else
			{
            rcc = RCC_PROTECTED_IMAGE;
			}
		}
		else
		{
			rcc = RCC_INVALID_OBJECT_ID;
		}
		DBFreeResult(hResult);
	}
	else
	{
		rcc = RCC_DB_FAILURE;
	}

   DBConnectionPoolReleaseConnection(hdb);

	response.setField(VID_RCC, rcc);
	sendMessage(response);

	if (rcc == RCC_SUCCESS)
	{
		EnumerateClientSessions(ImageLibraryDeleteCallback, &guid);
	}
}

/**
 * Send list of available images (in category)
 */
void ClientSession::listImages(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t rcc = RCC_SUCCESS;

   TCHAR category[MAX_DB_STRING];
	if (request.isFieldExist(VID_CATEGORY))
	{
		request.getFieldAsString(VID_CATEGORY, category, MAX_DB_STRING);
	}
	else
	{
		category[0] = 0;
	}
	debugPrintf(5, _T("listImages: category=%s"), category[0] == 0 ? _T("*ANY*") : category);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   StringBuffer query(_T("SELECT guid,name,category,mimetype,protected FROM images"));
	if (category[0] != 0)
	{
		query.append(_T(" WHERE category="));
      query.append(DBPrepareString(hdb, category));
	}

	DB_RESULT result = DBSelect(hdb, query);
	if (result != nullptr)
	{
		int count = DBGetNumRows(result);
		response.setField(VID_NUM_RECORDS, static_cast<uint32_t>(count));

		TCHAR buffer[MAX_DB_STRING];
		uint32_t varId = VID_IMAGE_LIST_BASE;
		for (int i = 0; i < count; i++)
		{
			uuid guid = DBGetFieldGUID(result, i, 0);	// guid
			response.setField(varId++, guid);

			DBGetField(result, i, 1, buffer, MAX_DB_STRING);	// image name
			response.setField(varId++, buffer);

			DBGetField(result, i, 2, buffer, MAX_DB_STRING);	// category
			response.setField(varId++, buffer);

			DBGetField(result, i, 3, buffer, MAX_DB_STRING);	// mime type
			response.setField(varId++, buffer);

			response.setField(varId++, static_cast<uint16_t>(DBGetFieldLong(result, i, 4))); // protected flag
		}

		DBFreeResult(result);
	}
	else
	{
		rcc = RCC_DB_FAILURE;
	}

   DBConnectionPoolReleaseConnection(hdb);
	response.setField(VID_RCC, rcc);
	sendMessage(response);
}

/**
 * Upload file from server to agent
 */
void ClientSession::uploadFileToAgent(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t nodeId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(nodeId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
				TCHAR *localFile = request.getFieldAsString(VID_FILE_NAME);
				TCHAR *remoteFile = request.getFieldAsString(VID_DESTINATION_FILE_NAME);
				if (localFile != nullptr)
				{
				   uint64_t taskId = StartFileUploadToAgent(static_pointer_cast<Node>(object), localFile, remoteFile, m_userId);
               writeAuditLog(AUDIT_OBJECTS, true, nodeId, _T("File upload to node %s initiated, local=\"%s\", remote=\"%s\""), object->getName(), CHECK_NULL(localFile), CHECK_NULL(remoteFile));
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_TASK_ID, taskId);
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
				}
				MemFree(localFile);
				MemFree(remoteFile);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, nodeId, _T("Access denied on upload file to node %s"), object->getName());
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Send to client list of files in server's file store
 */
void ClientSession::listServerFileStore(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int length = request.getFieldAsInt32(VID_EXTENSION_COUNT);
   debugPrintf(8, _T("ClientSession::listServerFileStore: length of filter type array is %d"), length);

   uint32_t varId = VID_EXTENSION_LIST_BASE;
   StringList extensionList;
   bool soundFiles = (length > 0);
   for(int i = 0; i < length; i++)
   {
      TCHAR ext[256];
      if (request.getFieldAsString(varId++, ext, 256) == nullptr)
      {
         soundFiles = false;
         break;
      }
      if (!m_soundFileTypes.contains(ext))
         soundFiles = false;
      extensionList.add(ext);
   }

   bool mibFiles = request.getFieldAsBoolean(VID_MIB_FILE);

   if ((m_systemAccessRights & SYSTEM_ACCESS_READ_SERVER_FILES) || soundFiles)
   {
      wchar_t path[MAX_PATH];
      wcslcpy(path, g_netxmsdDataDir, MAX_PATH);
      wcslcat(path, mibFiles ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      DIRHANDLEW *dir = OpenDirW(path);
      if (dir != nullptr)
      {
         wcscat(path, FS_PATH_SEPARATOR);
         int pos = (int)_tcslen(path);

         DIRENTRYW *d;
         NX_STAT_STRUCT st;
         uint32_t count = 0, fieldId = VID_INSTANCE_LIST_BASE;
         while((d = ReadDirW(dir)) != nullptr)
         {
            if (!wcscmp(d->d_name, L".") || !wcscmp(d->d_name, L".."))
               continue;

            if (length != 0)
            {
               bool correctType = false;
               wchar_t *extension = wcsrchr(d->d_name, L'.');
               if (extension != nullptr)
               {
                  extension++;
                  for(int j = 0; j < extensionList.size(); j++)
                  {
                     if (!wcscmp(extension, extensionList.get(j)))
                     {
                        correctType = true;
                        break;
                     }
                  }
               }
               if (!correctType)
               {
                  continue;
               }
            }
            wcslcpy(&path[pos], d->d_name, MAX_PATH - pos);
            if (CALL_STAT(path, &st) == 0)
            {
               if (S_ISREG(st.st_mode))
               {
                  response.setField(fieldId++, d->d_name);
                  response.setField(fieldId++, (uint64_t)st.st_size);
                  response.setField(fieldId++, (uint64_t)st.st_mtime);
                  fieldId += 7;
                  count++;
               }
            }
         }
         CloseDirW(dir);
         response.setField(VID_INSTANCE_COUNT, count);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Receive file from client
 */
void ClientSession::receiveFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
		TCHAR fileName[MAX_PATH];

      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
      const TCHAR *cleanFileName = GetCleanFileName(fileName);

      bool isMibFile = request.getFieldAsBoolean(VID_MIB_FILE);

      TCHAR fullPath[MAX_PATH];
      _tcslcpy(fullPath, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPath, isMibFile ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      _tcslcat(fullPath, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fullPath, cleanFileName, MAX_PATH);
      if (isMibFile)
      {
         // Make sure file extension is .mib
         size_t l = _tcslen(fullPath);
         if (_tcscmp(&fullPath[l - 4], _T(".mib")))
         {
            if (!_tcscmp(&fullPath[l - 4], _T(".MIB")))
            {
               _tcslwr(&fullPath[l - 3]);
            }
            else
            {
               _tcslcat(fullPath, _T(".mib"), MAX_PATH);
            }
         }
      }

      ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(fullPath,
         [isMibFile] (const TCHAR *name, uint32_t uploadData, bool success) -> void
         {
            if (success)
               NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, isMibFile ? 1 : 0);
         },
         request.getFieldAsTime(VID_MODIFICATION_TIME));
      if (fInfo->open())
      {
         m_downloadFileMap.set(request.getId(), fInfo);
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Started upload of file \"%s\" to server"), fileName);
      }
      else
      {
         delete fInfo;
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on upload file to server"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Rename file in store
 */
void ClientSession::renameFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
		TCHAR oldFileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, oldFileName, MAX_PATH);

      TCHAR newFileName[MAX_PATH];
      request.getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);

      TCHAR fullPathOld[MAX_PATH], fullPathNew[MAX_PATH];
      _tcslcpy(fullPathOld, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPathOld, DDIR_FILES, MAX_PATH);
      _tcslcat(fullPathOld, FS_PATH_SEPARATOR, MAX_PATH);
      _tcscpy(fullPathNew, fullPathOld);
      _tcslcat(fullPathOld, GetCleanFileName(oldFileName), MAX_PATH);
      _tcslcat(fullPathNew, GetCleanFileName(newFileName), MAX_PATH);

      if (_trename(fullPathOld, fullPathNew) == 0)
      {
         NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, 0);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete file in store
 */
void ClientSession::deleteFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
      TCHAR fileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);

      bool isMibFile = request.getFieldAsBoolean(VID_MIB_FILE);

      TCHAR fullPath[MAX_PATH];
      _tcslcpy(fullPath, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPath, isMibFile ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      _tcslcat(fullPath, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fullPath, GetCleanFileName(fileName), MAX_PATH);

      if (_tremove(fullPath) == 0)
      {
         NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, isMibFile ? 1 : 0);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * File manager control calls
 */
void ClientSession::fileManagerControl(NXCPMessage *request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request->getId());
   NXCPMessage *response = nullptr, *responseMessage = &msg;
   uint32_t rcc = RCC_INTERNAL_ERROR;

   TCHAR fileName[MAX_PATH];
   request->getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
   uint32_t objectId = request->getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
	   if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_FILES) ||
          ((request->getCode() == CMD_GET_FOLDER_CONTENT || request->getCode() == CMD_GET_FOLDER_SIZE) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ)) ||
          (request->getCode() == CMD_FILEMGR_GET_FILE_FINGERPRINT && object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD)))
		{
		   if (object->getObjectClass() == OBJECT_NODE)
		   {
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               request->setId(conn->generateRequestId());
               request->setProtocolVersion(conn->getProtocolVersion());
               if ((request->getCode() == CMD_GET_FOLDER_CONTENT) && request->getFieldAsBoolean(VID_ALLOW_MULTIPART))
               {
                  debugPrintf(5, _T("Processing multipart agent folder content request"));
                  if (conn->sendMessage(request))
                  {
                     while(true)
                     {
                        response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), g_agentCommandTimeout);
                        // old agent versions do not support multipart messages for folder content
                        // and will return single request completion message without VID_ALLOW_MULTIPART set
                        if ((response == nullptr) || !response->getFieldAsBoolean(VID_ALLOW_MULTIPART))
                        {
                           if (response != nullptr)
                              debugPrintf(5, _T("Received agent response without multipart flag set"));
                           break;
                        }
                        response->setId(msg.getId());
                        response->setProtocolVersion(NXCP_VERSION);
                        sendMessage(response);
                        if (response->isEndOfSequence())
                        {
                           delete response;
                           response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), g_agentCommandTimeout);
                           break;
                        }
                        delete response;
                     }
                  }
                  else
                  {
                     response = new NXCPMessage();
                     response->setField(VID_RCC, ERR_CONNECTION_BROKEN);
                  }
               }
               else
               {
                  response = conn->customRequest(request);
               }

               if (response != nullptr)
               {
                  rcc = response->getFieldAsUInt32(VID_RCC);
                  if (rcc == ERR_SUCCESS)
                  {
                     response->setId(msg.getId());
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setProtocolVersion(NXCP_VERSION);
                     responseMessage = response;

                     // Add line in audit log
                     switch(request->getCode())
                     {
                        case CMD_GET_FOLDER_SIZE:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get size of directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_GET_FOLDER_CONTENT:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get content of directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_FILEMGR_DELETE_FILE:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Delete file \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_FILEMGR_RENAME_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Rename file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_MOVE_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Move file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_CREATE_FOLDER:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Create directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_COPY_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Copy file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_GET_FILE_FINGERPRINT:
                        {
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get fingerprint for file \"%s\" on node %s"), fileName, object->getName());
                           break;
                        }
                     }
                  }
                  else
                  {
                     debugPrintf(6, _T("ClientSession::getAgentFolderContent: Error on agent: %d (%s)"), rcc, AgentErrorCodeToText(rcc));
                     rcc = AgentErrorToRCC(rcc);
                     msg.setField(VID_RCC, rcc);
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_TIMEOUT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			msg.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (rcc == RCC_ACCESS_DENIED)
	{
      TCHAR newFileName[MAX_PATH];
      switch(request->getCode())
      {
         case CMD_GET_FOLDER_SIZE:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on reading size of directory \"%s\" on node %s"),
                     fileName, object->getName());
            break;
         case CMD_GET_FOLDER_CONTENT:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on reading content of directory \"%s\" on node %s"),
                     fileName, object->getName());
            break;
         case CMD_FILEMGR_CREATE_FOLDER:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on create directory \"%s\" on node %s"), fileName,
                     object->getName());
            break;
         case CMD_FILEMGR_DELETE_FILE:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on delete file \"%s\" on node %s"), fileName,
                     object->getName());
            break;
         case CMD_FILEMGR_RENAME_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on rename file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
         case CMD_FILEMGR_MOVE_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on move file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
         case CMD_FILEMGR_COPY_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on copy file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
      }
	}

   sendMessage(responseMessage);
   delete response;
}

/**
 * Upload file provided by user directly to agent
 */
void ClientSession::uploadUserFileToAgent(NXCPMessage *request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request->getId());
   NXCPMessage *response = nullptr, *responseMessage = &msg;
	uint32_t rcc = RCC_INTERNAL_ERROR;

   TCHAR fileName[MAX_PATH];
   request->getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
   uint32_t objectId = request->getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPLOAD))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               request->setField(VID_ALLOW_PATH_EXPANSION, false);   // explicitly disable path expansion
               request->setProtocolVersion(conn->getProtocolVersion());

               conn->sendMessage(request);
               response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), 10000);
               if (response != nullptr)
               {
                  rcc = response->getFieldAsUInt32(VID_RCC);
                  if (rcc == ERR_SUCCESS)
                  {
                     writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Started direct upload of file \"%s\" to node %s"), fileName, object->getName());
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setField(VID_ENABLE_COMPRESSION, conn->isCompressionAllowed());
                     response->setField(VID_REPORT_PROGRESS, true);    // Indicate that server will report transfer progress to client
                     responseMessage = response;
                     m_agentFileTransfers.put(request->getId(), make_shared<AgentFileTransfer>(m_id, request->getId(), conn, request->getFieldAsBoolean(VID_REPORT_PROGRESS)));
                  }
                  else if (rcc == ERR_FILE_APPEND_POSSIBLE)
                  {
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setField(VID_ENABLE_COMPRESSION, conn->isCompressionAllowed());
                     response->setField(VID_RCC, RCC_FILE_APPEND_POSSIBLE);
                     responseMessage = response;
                  }
                  else
                  {
                     msg.setField(VID_RCC, AgentErrorToRCC(rcc));
                     debugPrintf(6, _T("ClientSession::getAgentFolderContent: Error on agent: %d"), rcc);
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_TIMEOUT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			msg.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (rcc == RCC_ACCESS_DENIED)
	{
      writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied for direct upload of file \"%s\" to node %s"), fileName, object->getName());
	}

   sendMessage(responseMessage);
   if (response != nullptr)
      delete response;
}

/**
 * Get screenshot of object
 */
void ClientSession::getScreenshot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR sessionName[256] = _T("");
   request.getFieldAsString(VID_NAME, sessionName, 256);
   if (sessionName[0] == 0)
      _tcscpy(sessionName, _T("Console"));

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_SCREENSHOT))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               // Screenshot transfer can take significant amount of time on slow links
               conn->setCommandTimeout(60000);

               BYTE *data = nullptr;
               size_t size;
               uint32_t rc = conn->takeScreenshot(sessionName, &data, &size);
               if (rc == ERR_SUCCESS)
               {
                  // Avoid writing screenshot audit records for same object too fast
                  if ((m_lastScreenshotObject != objectId) || (time(nullptr) - m_lastScreenshotTime > 3600))
                  {
                     writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Screenshot taken for session \"%s\""), sessionName);
                     m_lastScreenshotObject = objectId;
                     m_lastScreenshotTime = time(nullptr);
                  }
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setField(VID_FILE_DATA, data, size);
               }
               else
               {
                  response.setField(VID_RCC, AgentErrorToRCC(rc));
               }
               MemFree(data);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
		   writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on screenshot for session \"%s\""), sessionName);
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(response);
}
