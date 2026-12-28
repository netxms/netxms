/*
** NetXMS native device configuration backup module
** Copyright (C) 2025-2026 Raden Solutions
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
** File: devices.cpp
**/

#include "devbackup.h"

/**
 * Check if device is registered for native backup
 */
bool NxDevBackupIsDeviceRegistered(const Node& node)
{
   return node.getCustomAttributeAsBoolean(L"$devbackup.registered", false);
}

/**
 * Register device for native backup
 */
DeviceBackupApiStatus NxDevBackupRegisterDevice(Node *node)
{
   NodeDeviceContext ctx(static_pointer_cast<Node>(node->self()));
   if (!node->getDriver()->isConfigBackupSupported(&ctx))
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"NxDevBackupRegisterDevice(%s [%u]): driver does not support config backup", node->getName(), node->getId());
      return DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED;
   }

   node->setCustomAttribute(L"$devbackup.registered", L"true", StateChange::IGNORE);
   nxlog_debug_tag(DEBUG_TAG, 4, L"NxDevBackupRegisterDevice(%s [%u]): device registered", node->getName(), node->getId());
   SignalScheduler();
   return DeviceBackupApiStatus::SUCCESS;
}

/**
 * Delete device from native backup. Only registration is removed: stored backups are kept and deleted by housekeeper
 * after retention time, and time of last backup is kept to determine when next backup is due if device is registered again.
 */
DeviceBackupApiStatus NxDevBackupDeleteDevice(Node *node)
{
   node->deleteCustomAttribute(L"$devbackup.registered");
   nxlog_debug_tag(DEBUG_TAG, 4, L"NxDevBackupDeleteDevice(%s [%u]): device unregistered", node->getName(), node->getId());
   return DeviceBackupApiStatus::SUCCESS;
}

/**
 * Validate device registration
 */
DeviceBackupApiStatus NxDevBackupValidateDeviceRegistration(Node *node)
{
   if (!node->getCustomAttributeAsBoolean(L"$devbackup.registered", false))
      return DeviceBackupApiStatus::DEVICE_NOT_REGISTERED;

   NodeDeviceContext ctx(static_pointer_cast<Node>(node->self()));
   if (!node->getDriver()->isConfigBackupSupported(&ctx))
   {
      node->deleteCustomAttribute(L"$devbackup.registered");
      nxlog_debug_tag(DEBUG_TAG, 4, L"NxDevBackupValidateDeviceRegistration(%s [%u]): driver no longer supports config backup, registration removed", node->getName(), node->getId());
      return DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED;
   }

   return DeviceBackupApiStatus::SUCCESS;
}
