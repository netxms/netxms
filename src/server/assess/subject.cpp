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
** File: subject.cpp
**
**/

#include "assess.h"
#include <device-backup.h>

/**
 * Get firmware running on the object
 */
StructArray<FirmwareInfo> ObjectSubject::getFirmware() const
{
   return (m_object->getObjectClass() == OBJECT_NODE) ? static_cast<Node&>(*m_object).getFirmwareInformation() : StructArray<FirmwareInfo>();
}

/**
 * Report attribute kept as string: empty value means that it was not collected from the device
 */
static AttributeState StringAttribute(const wchar_t *v, StringBuffer *value)
{
   if (*v == 0)
      return AttributeState::UNKNOWN;
   value->append(v);
   return AttributeState::PRESENT;
}

/**
 * Get object attribute. Custom attribute that is not set and capability that node does not have are absent;
 * device properties are unknown when they were not collected or when object is not a node.
 */
AttributeState ObjectSubject::getAttribute(const wchar_t *name, StringBuffer *value) const
{
   if (!wcsncmp(name, L"customAttribute:", 16))
   {
      SharedString v = m_object->getCustomAttribute(&name[16]);
      if (v.isNull())
         return AttributeState::ABSENT;
      value->append(v.cstr());
      return AttributeState::PRESENT;
   }

   if (m_object->getObjectClass() != OBJECT_NODE)
      return AttributeState::UNKNOWN;
   const Node& node = static_cast<Node&>(*m_object);

   if (!wcsncmp(name, L"capability:", 11))
   {
      char capabilityName[64];
      wchar_to_ASCII(&name[11], -1, capabilityName, sizeof(capabilityName));
      capabilityName[sizeof(capabilityName) - 1] = 0;
      uint64_t flag = NodeCapabilityFromName(capabilityName);
      if (flag == 0)
         return AttributeState::UNKNOWN;
      if ((node.getCapabilities() & flag) == 0)
         return AttributeState::ABSENT;
      value->append(L"true");
      return AttributeState::PRESENT;
   }

   if (!wcscmp(name, L"productCode"))
      return StringAttribute(node.getProductCode(), value);

   if (!wcscmp(name, L"productName"))
      return StringAttribute(node.getProductName(), value);

   // EtherNet/IP identity. Product code of the identity is what node's product code is set from,
   // as four hexadecimal digits.
   if (!wcscmp(name, L"cipVendor") || !wcscmp(name, L"cipDeviceType") || !wcscmp(name, L"cipProductCode"))
   {
      if (!node.isEthernetIPSupported())
         return AttributeState::ABSENT;
      if (name[3] == L'V')
      {
         value->append(static_cast<uint32_t>(node.getCipVendorCode()));
      }
      else if (name[3] == L'D')
      {
         value->append(static_cast<uint32_t>(node.getCipDeviceType()));
      }
      else
      {
         SharedString productCode = node.getProductCode();
         wchar_t *eptr;
         unsigned long code = wcstoul(productCode.cstr(), &eptr, 16);
         if ((productCode.length() != 4) || (*eptr != 0))
            return AttributeState::UNKNOWN;
         value->append(static_cast<uint32_t>(code));
      }
      return AttributeState::PRESENT;
   }

   if (!wcscmp(name, L"snmpOID"))
   {
      if (!node.isSNMPSupported())
         return AttributeState::ABSENT;
      SNMP_ObjectId oid = node.getSNMPObjectId();
      if (!oid.isValid())
         return AttributeState::UNKNOWN;
      value->append(oid.toString());
      return AttributeState::PRESENT;
   }

   return AttributeState::UNKNOWN;
}

/**
 * Get latest stored configuration of the object
 */
ConfigState ObjectSubject::getConfiguration(ConfigSource source, ConfigSnapshot *snapshot) const
{
   if (m_object->getObjectClass() != OBJECT_NODE)
      return ConfigState::NO_BACKUP;

   std::pair<DeviceBackupApiStatus, BackupData> backup = DevBackupGetLatestBackup(static_cast<Node&>(*m_object));
   if ((backup.first != DeviceBackupApiStatus::SUCCESS) || (backup.second.id < 0))
      return ConfigState::NO_BACKUP;

   snapshot->backupId = backup.second.id;
   snapshot->timestamp = backup.second.timestamp;
   if (backup.second.isBinary)
      return ConfigState::BINARY;

   const BYTE *text = (source == ConfigSource::RUNNING) ? backup.second.runningConfig : backup.second.startupConfig;
   size_t size = (source == ConfigSource::RUNNING) ? backup.second.runningConfigSize : backup.second.startupConfigSize;
   if ((text == nullptr) || (size == 0))
      return ConfigState::NO_BACKUP;

   snapshot->text.appendUtf8String(reinterpret_cast<const char*>(text), size);
   return ConfigState::AVAILABLE;
}

/**
 * State shared between script execution and its timeout watchdog
 */
struct ScriptWatch
{
   Mutex mutex;
   NXSL_VM *vm;      // Set to nullptr when execution is completed
   bool expired;

   ScriptWatch(NXSL_VM *_vm) : mutex(MutexType::FAST)
   {
      vm = _vm;
      expired = false;
   }
};

/**
 * Stop script that runs longer than allowed
 */
static void ScriptTimeoutHandler(shared_ptr<ScriptWatch> *arg)
{
   ScriptWatch *watch = arg->get();
   watch->mutex.lock();
   if (watch->vm != nullptr)
   {
      watch->expired = true;
      watch->vm->stop();
   }
   watch->mutex.unlock();
   delete arg;
}

/**
 * Run library script with the object as $object
 */
ScriptOutcome ObjectSubject::runScript(const wchar_t *name, StringBuffer *errorText) const
{
   ScriptVMHandle vm = CreateServerScriptVM(name, m_object);
   if (!vm.isValid())
   {
      errorText->append(vm.failureReasonText());
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Cannot create VM for script \"%s\" on object %s [%u] (%s)", name, m_object->getName(), m_object->getId(), vm.failureReasonText());
      return ScriptOutcome::FAILED;
   }

   shared_ptr<ScriptWatch> watch = make_shared<ScriptWatch>(static_cast<NXSL_VM*>(vm));
   ThreadPoolScheduleRelative(g_mainThreadPool, ConfigReadULong(L"Assessment.ScriptTimeout", 10) * 1000, ScriptTimeoutHandler, new shared_ptr<ScriptWatch>(watch));

   bool success = vm->run();

   watch->mutex.lock();
   watch->vm = nullptr;
   bool expired = watch->expired;
   watch->mutex.unlock();

   if (expired)
   {
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Script \"%s\" on object %s [%u] stopped on timeout", name, m_object->getName(), m_object->getId());
      return ScriptOutcome::TIMEOUT;
   }
   if (!success)
   {
      errorText->append(vm->getErrorText());
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Script \"%s\" on object %s [%u] failed (%s)", name, m_object->getName(), m_object->getId(), vm->getErrorText());
      return ScriptOutcome::FAILED;
   }

   NXSL_Value *result = vm->getResult();
   if (result->isNull())
      return ScriptOutcome::NO_RESULT;
   return result->isTrue() ? ScriptOutcome::RETURNED_TRUE : ScriptOutcome::RETURNED_FALSE;
}
