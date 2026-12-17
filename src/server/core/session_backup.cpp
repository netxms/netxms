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
** File: session_backup.cpp
**
**/

#include "nxcore.h"
#include <nxtask.h>
#include <device-backup.h>

/**
 * Convert device backup API status to RCC
 */
static uint32_t DeviceBackupApiStatusToRCC(DeviceBackupApiStatus status)
{
   switch(status)
   {
      case DeviceBackupApiStatus::SUCCESS:
         return RCC_SUCCESS;
      case DeviceBackupApiStatus::NOT_IMPLEMENTED:
         return RCC_NOT_IMPLEMENTED;
      case DeviceBackupApiStatus::JOB_IN_PROGRESS:
         return RCC_OPERATION_IN_PROGRESS;
      default:
         return RCC_INTERNAL_ERROR;
   }
}

/**
 * Fill NXCP message with backup data (full content)
 */
static void FillBackupMessage(NXCPMessage *msg, const BackupData& backup)
{
   msg->setField(VID_BACKUP_ID, backup.id);
   msg->setFieldFromTime(VID_TIMESTAMP, backup.timestamp);
   msg->setFieldFromTime(VID_LAST_CHECK_TIME, backup.lastCheckTime);
   msg->setField(VID_IS_BINARY, backup.isBinary);
   msg->setField(VID_RUNNING_CONFIG_SIZE, static_cast<uint64_t>(backup.runningConfigSize));
   msg->setField(VID_RUNNING_CONFIG_HASH, backup.runningConfigHash, SHA256_DIGEST_SIZE);
   if (backup.runningConfig != nullptr)
      msg->setField(VID_CONFIG_FILE_DATA, backup.runningConfig, backup.runningConfigSize);
   msg->setField(VID_STARTUP_CONFIG_SIZE, static_cast<uint64_t>(backup.startupConfigSize));
   msg->setField(VID_STARTUP_CONFIG_HASH, backup.startupConfigHash, SHA256_DIGEST_SIZE);
   if (backup.startupConfig != nullptr)
      msg->setField(VID_STARTUP_CONFIG, backup.startupConfig, backup.startupConfigSize);
}

/**
 * Start device config backup job
 */
void ClientSession::startDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
      {
         DeviceBackupApiStatus status = DevBackupStartJob(static_cast<Node&>(*object));
         response.setField(VID_RCC, DeviceBackupApiStatusToRCC(status));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get last device config backup (full content)
 */
void ClientSession::getLastDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_DEVICE_CONFIG))
      {
         auto result = DevBackupGetLatestBackup(static_cast<Node&>(*object));
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            FillBackupMessage(&response, result.second);
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading device configuration backup");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get device config backup list (metadata only)
 */
void ClientSession::getDeviceConfigBackups(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         auto result = DevBackupGetBackupList(static_cast<Node&>(*object));
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(result.second.size()));
            uint32_t fieldId = VID_ELEMENT_LIST_BASE;
            for (const auto& backup : result.second)
            {
               response.setField(fieldId++, backup.id);
               response.setFieldFromTime(fieldId++, backup.timestamp);
               response.setField(fieldId++, static_cast<uint64_t>(backup.runningConfigSize));
               response.setField(fieldId++, backup.runningConfigHash, SHA256_DIGEST_SIZE);
               response.setField(fieldId++, static_cast<uint64_t>(backup.startupConfigSize));
               response.setField(fieldId++, backup.startupConfigHash, SHA256_DIGEST_SIZE);
               response.setFieldFromTime(fieldId++, backup.lastCheckTime);
               fieldId += 3; // padding to 10-field stride
            }
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get single device config backup by ID (full content)
 */
void ClientSession::getDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE));
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ_DEVICE_CONFIG))
      {
         int64_t backupId = request.getFieldAsInt64(VID_BACKUP_ID);
         auto result = DevBackupGetBackupById(*node, backupId);
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            FillBackupMessage(&response, result.second);
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading device configuration backup");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Restore device configuration
 *
 * Called by:
 * CMD_RESTORE_DEVICE_CONFIG
 */
void ClientSession::restoreDeviceConfig(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE));
   if (node == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   DeviceConfigRestoreStatus status;
   shared_ptr<BackgroundTask> task;
   if (request.isFieldExist(VID_SOURCE_OBJECT_ID))
   {
      // Restore from stored backup, possibly taken from a different node
      shared_ptr<Node> sourceNode = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID), OBJECT_NODE));
      if (sourceNode == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(response);
         return;
      }
      status = StartDeviceConfigRestoreFromBackup(*this, node, sourceNode, request.getFieldAsInt64(VID_BACKUP_ID),
            request.getFieldAsBoolean(VID_USE_STARTUP_CONFIG), request.getFieldAsBoolean(VID_FORCE_APPLY), &task);
   }
   else
   {
      // Restore from client-supplied configuration text
      size_t size = 0;
      const BYTE *config = request.getBinaryFieldPtr(VID_CONFIG_FILE_DATA, &size);
      status = StartDeviceConfigRestoreFromText(*this, node, config, size, &task);
   }

   switch(status)
   {
      case DeviceConfigRestoreStatus::SUCCESS:
         response.setField(VID_TASK_ID, task->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
         break;
      case DeviceConfigRestoreStatus::ACCESS_DENIED:
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         break;
      case DeviceConfigRestoreStatus::NOT_SUPPORTED:
      case DeviceConfigRestoreStatus::BACKUP_NOT_SUPPORTED:
         response.setField(VID_RCC, RCC_NOT_IMPLEMENTED);
         break;
      case DeviceConfigRestoreStatus::NO_TRANSPORT:
      case DeviceConfigRestoreStatus::BINARY_BACKUP:
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         break;
      case DeviceConfigRestoreStatus::DRIVER_MISMATCH:
         response.setField(VID_RCC, RCC_DEVICE_DRIVER_MISMATCH);
         break;
      case DeviceConfigRestoreStatus::EMPTY_CONFIG:
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         break;
      default:
         response.setField(VID_RCC, RCC_INTERNAL_ERROR);
         break;
   }
   sendMessage(response);
}
