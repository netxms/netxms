/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: device-backup.h
**
**/

#ifndef _device_backup_h_
#define _device_backup_h_

/**
 * Status codes for device backup functions
 */
enum class DeviceBackupApiStatus
{
   SUCCESS = 0,
   PROVIDER_UNAVAILABLE = 1,
   NOT_IMPLEMENTED = 2,
   EXTERNAL_API_ERROR = 3,
   DEVICE_NOT_REGISTERED = 4,
   JOB_IN_PROGRESS = 5,
   DEVICE_NOT_SUPPORTED = 6
};

/**
 * Single backup data
 */
struct NXCORE_EXPORTABLE BackupData
{
   int64_t id;
   time_t timestamp;
   time_t lastCheckTime;
   BYTE *runningConfig;
   size_t runningConfigSize;
   BYTE runningConfigHash[SHA256_DIGEST_SIZE];
   BYTE *startupConfig;
   size_t startupConfigSize;
   BYTE startupConfigHash[SHA256_DIGEST_SIZE];
   bool isBinary;

   BackupData()
   {
      id = -1;
      timestamp = 0;
      lastCheckTime = 0;
      runningConfig = nullptr;
      runningConfigSize = 0;
      memset(runningConfigHash, 0, SHA256_DIGEST_SIZE);
      startupConfig = nullptr;
      startupConfigSize = 0;
      memset(startupConfigHash, 0, SHA256_DIGEST_SIZE);
      isBinary = false;
   }

   BackupData(const BackupData& src)
   {
      id = src.id;
      timestamp = src.timestamp;
      lastCheckTime = src.lastCheckTime;
      runningConfig = (src.runningConfig != nullptr) ? MemCopyBlock(src.runningConfig, src.runningConfigSize) : nullptr;
      runningConfigSize = src.runningConfigSize;
      memcpy(runningConfigHash, src.runningConfigHash, SHA256_DIGEST_SIZE);
      startupConfig = (src.startupConfig != nullptr) ? MemCopyBlock(src.startupConfig, src.startupConfigSize) : nullptr;
      startupConfigSize = src.startupConfigSize;
      memcpy(startupConfigHash, src.startupConfigHash, SHA256_DIGEST_SIZE);
      isBinary = src.isBinary;
   }

   BackupData(BackupData&& src)
   {
      id = src.id;
      timestamp = src.timestamp;
      lastCheckTime = src.lastCheckTime;
      runningConfig = src.runningConfig;
      runningConfigSize = src.runningConfigSize;
      memcpy(runningConfigHash, src.runningConfigHash, SHA256_DIGEST_SIZE);
      startupConfig = src.startupConfig;
      startupConfigSize = src.startupConfigSize;
      memcpy(startupConfigHash, src.startupConfigHash, SHA256_DIGEST_SIZE);
      isBinary = src.isBinary;

      src.runningConfig = nullptr;
      src.runningConfigSize = 0;
      src.startupConfig = nullptr;
      src.startupConfigSize = 0;
   }

   ~BackupData()
   {
      MemFree(runningConfig);
      MemFree(startupConfig);
   }

   BackupData& operator =(const BackupData& src)
   {
      if (this != &src)
      {
         MemFree(runningConfig);
         MemFree(startupConfig);

         id = src.id;
         timestamp = src.timestamp;
         lastCheckTime = src.lastCheckTime;
         runningConfig = (src.runningConfig != nullptr) ? MemCopyBlock(src.runningConfig, src.runningConfigSize) : nullptr;
         runningConfigSize = src.runningConfigSize;
         memcpy(runningConfigHash, src.runningConfigHash, SHA256_DIGEST_SIZE);
         startupConfig = (src.startupConfig != nullptr) ? MemCopyBlock(src.startupConfig, src.startupConfigSize) : nullptr;
         startupConfigSize = src.startupConfigSize;
         memcpy(startupConfigHash, src.startupConfigHash, SHA256_DIGEST_SIZE);
         isBinary = src.isBinary;
      }
      return *this;
   }

   BackupData& operator =(BackupData&& src)
   {
      if (this != &src)
      {
         MemFree(runningConfig);
         MemFree(startupConfig);

         id = src.id;
         timestamp = src.timestamp;
         lastCheckTime = src.lastCheckTime;
         runningConfig = src.runningConfig;
         runningConfigSize = src.runningConfigSize;
         memcpy(runningConfigHash, src.runningConfigHash, SHA256_DIGEST_SIZE);
         startupConfig = src.startupConfig;
         startupConfigSize = src.startupConfigSize;
         memcpy(startupConfigHash, src.startupConfigHash, SHA256_DIGEST_SIZE);
         isBinary = src.isBinary;

         src.runningConfig = nullptr;
         src.runningConfigSize = 0;
         src.startupConfig = nullptr;
         src.startupConfigSize = 0;
      }
      return *this;
   }
};

/**
 * Last backup job info
 */
struct NXCORE_EXPORTABLE DeviceBackupJobInfo
{
   DeviceBackupJobStatus status;
   time_t timestamp;
   TCHAR message[256];

   DeviceBackupJobInfo()
   {
      status = DeviceBackupJobStatus::UNKNOWN;
      timestamp = 0;
      message[0] = 0;
   }
};

/**
 * Module interface for network device backup system
 */
struct DeviceBackupInterface
{
   DeviceBackupApiStatus (*Initialize)();
   DeviceBackupApiStatus (*RegisterDevice)(Node *node);
   DeviceBackupApiStatus (*DeleteDevice)(Node *node);
   bool (*IsDeviceRegistered)(const Node& node);
   DeviceBackupApiStatus (*ValidateDeviceRegistration)(Node *node);
   DeviceBackupApiStatus (*StartJob)(const Node& node);
   std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo> (*GetLastJobStatus)(const Node& node);
   std::pair<DeviceBackupApiStatus, BackupData> (*GetLatestBackup)(const Node& node);
   std::pair<DeviceBackupApiStatus, std::vector<BackupData>> (*GetBackupList)(const Node& node);
   std::pair<DeviceBackupApiStatus, BackupData> (*GetBackupById)(const Node& node, int64_t id);
};

/**
 * Get error message for given status
 */
const TCHAR NXCORE_EXPORTABLE *GetDeviceBackupApiErrorMessage(DeviceBackupApiStatus status);

/**
 * Register device for backup
 */
DeviceBackupApiStatus NXCORE_EXPORTABLE DevBackupRegisterDevice(Node *node);

/**
 * Delete device from backup service. Called when registration hook script rejects registered device, which can be
 * temporary, so provider should only remove registration and keep stored backups.
 */
DeviceBackupApiStatus NXCORE_EXPORTABLE DevBackupDeleteDevice(Node *node);

/**
 * Check if device is registered for backup
 */
bool NXCORE_EXPORTABLE DevBackupIsDeviceRegistered(const Node& node);

/**
 * Validate device registration
 */
DeviceBackupApiStatus NXCORE_EXPORTABLE DevBackupValidateDeviceRegistration(Node *node);

/**
 * Start backup job immediately
 */
DeviceBackupApiStatus NXCORE_EXPORTABLE DevBackupStartJob(const Node& node);

/**
 * Get status of last backup job
 */
std::pair<DeviceBackupApiStatus, DeviceBackupJobInfo> NXCORE_EXPORTABLE DevBackupGetLastJobStatus(const Node& node);

/**
 * Get latest device backup
 */
std::pair<DeviceBackupApiStatus, BackupData> NXCORE_EXPORTABLE DevBackupGetLatestBackup(const Node& node);

/**
 * Get list of device backups (metadata only, config content pointers will be NULL)
 */
std::pair<DeviceBackupApiStatus, std::vector<BackupData>> NXCORE_EXPORTABLE DevBackupGetBackupList(const Node& node);

/**
 * Get device backup by ID (with full config content)
 */
std::pair<DeviceBackupApiStatus, BackupData> NXCORE_EXPORTABLE DevBackupGetBackupById(const Node& node, int64_t id);

class BackgroundTask;
class GenericClientSession;

/**
 * Restore device configuration by feeding it to device via driver's restore hook.
 * Intended to be executed as background task body.
 */
bool NXCORE_EXPORTABLE RestoreDeviceConfig(const shared_ptr<Node>& node, const BYTE *config, size_t size,
      uint32_t sourceNodeId, const wchar_t *sourceNodeName, int64_t backupId, const wchar_t *userName, BackgroundTask *task);

/**
 * Result of device configuration restore request validation
 */
enum class DeviceConfigRestoreStatus
{
   SUCCESS = 0,
   ACCESS_DENIED = 1,         // Caller lacks upload right on target node or read-config right on source node
   NOT_SUPPORTED = 2,         // Target node's device driver does not support configuration restore
   NO_TRANSPORT = 3,          // Target node has neither interactive SSH nor NETCONF available
   DRIVER_MISMATCH = 4,       // Source and target nodes use different device drivers and override was not requested
   BACKUP_NOT_SUPPORTED = 5,  // Backup provider does not implement backup retrieval
   BACKUP_UNAVAILABLE = 6,    // Backup provider failed to return requested backup
   BINARY_BACKUP = 7,         // Requested backup holds binary configuration that cannot be replayed
   EMPTY_CONFIG = 8           // Requested configuration is empty
};

/**
 * Validate restore request for configuration taken from stored backup of source node (possibly a different
 * node than the target), write audit record, and start restore as background task on success.
 */
DeviceConfigRestoreStatus NXCORE_EXPORTABLE StartDeviceConfigRestoreFromBackup(const GenericClientSession& session,
      const shared_ptr<Node>& node, const shared_ptr<Node>& sourceNode, int64_t backupId, bool useStartupConfig,
      bool forceApply, shared_ptr<BackgroundTask> *task);

/**
 * Validate restore request for client-supplied configuration text, write audit record, and start restore
 * as background task on success.
 */
DeviceConfigRestoreStatus NXCORE_EXPORTABLE StartDeviceConfigRestoreFromText(const GenericClientSession& session,
      const shared_ptr<Node>& node, const BYTE *config, size_t size, shared_ptr<BackgroundTask> *task);

#endif   /* _device_backup_h_ */
