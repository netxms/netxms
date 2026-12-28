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
** File: retention_policies.cpp
**
** Tests for DCI retention policies: effective retention, storage class decision, policy change and deletion.
** Tests for retention of stored device configuration backups when backup registration is removed.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <device-backup.h>
#include <testtools.h>

/**
 * Create or modify retention policy and return its ID
 */
static uint32_t SetPolicy(uint32_t id, const wchar_t *name, int32_t retentionTime, int32_t hourlyRetention, int32_t dailyRetention)
{
   NXCPMessage msg;
   msg.setField(VID_RETENTION_POLICY_ID, id);
   msg.setField(VID_NAME, name);
   msg.setField(VID_RETENTION_TIME, retentionTime);
   msg.setField(VID_DCI_HOURLY_RETENTION, hourlyRetention);
   msg.setField(VID_DCI_DAILY_RETENTION, dailyRetention);
   uint32_t policyId = 0;
   AssertEquals(ModifyRetentionPolicy(RetentionPolicy(msg), &policyId, nullptr), RCC_SUCCESS);
   return policyId;
}

/**
 * Create DCI with given retention settings on given object
 */
static shared_ptr<DCItem> CreateItem(const shared_ptr<DataCollectionOwner>& owner, const wchar_t *name, BYTE retentionType, const wchar_t *retentionTime)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, DS_INTERNAL, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         retentionType, retentionTime, owner, name);
   AssertTrue(owner->addDCObject(dci));
   return static_pointer_cast<DCItem>(owner->getDCObjectById(dci->getId(), 0));
}

/**
 * Test DCI retention policies
 */
void TestRetentionPolicies()
{
   StartTest(L"Retention policies - default policy");
   int32_t defaultRetention = GetRetentionPolicyValue(DEFAULT_RETENTION_POLICY_ID, RetentionPolicyValue::RAW_DATA);
   AssertEquals(defaultRetention, 40);
   AssertEquals(GetRetentionPolicyValue(DEFAULT_RETENTION_POLICY_ID, RetentionPolicyValue::HOURLY_AGGREGATES), 365);
   AssertEquals(GetRetentionPolicyValue(DEFAULT_RETENTION_POLICY_ID, RetentionPolicyValue::DAILY_AGGREGATES), 1825);
   AssertEquals(GetRetentionPolicyValue(999999, RetentionPolicyValue::RAW_DATA), 0);
   AssertFalse(IsRetentionPolicyExist(999999));

   shared_ptr<Collector> owner = make_shared<Collector>(L"retention-policies-test");
   NetObjInsert(owner, true, false);
   shared_ptr<Template> templateObject = make_shared<Template>(L"retention-policies-test-template", uuid::generate());
   NetObjInsert(templateObject, true, false);

   shared_ptr<DCItem> defaultItem = CreateItem(owner, L"Test.Default", DC_RETENTION_POLICY, nullptr);
   AssertEquals(defaultItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   AssertEquals(defaultItem->getEffectiveRetentionTime(), defaultRetention);
   AssertTrue(defaultItem->getStorageClass() == DCObjectStorageClass::DEFAULT);
   AssertEquals(defaultItem->getEffectiveHourlyRetention(), 365);
   AssertEquals(defaultItem->getAttribute(L"retentionPolicy").cstr(), L"default");
   EndTest();

   StartTest(L"Retention policies - custom and none");
   shared_ptr<DCItem> customItem = CreateItem(owner, L"Test.Custom", DC_RETENTION_CUSTOM, L"5");
   AssertEquals(customItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   AssertEquals(customItem->getEffectiveRetentionTime(), 5);
   AssertTrue(customItem->getStorageClass() == DCObjectStorageClass::BELOW_7);
   AssertEquals(customItem->getEffectiveDailyRetention(), 1825);
   AssertEquals(customItem->getAttribute(L"retentionPolicy").cstr(), L"");

   shared_ptr<DCItem> noneItem = CreateItem(owner, L"Test.None", DC_RETENTION_NONE, nullptr);
   AssertFalse(noneItem->isDataStorageEnabled());
   AssertTrue(noneItem->getStorageClass() == DCObjectStorageClass::DEFAULT);
   AssertEquals(noneItem->getAttribute(L"retentionPolicy").cstr(), L"");
   EndTest();

   StartTest(L"Retention policies - named policy");
   uint32_t policyId = SetPolicy(0, L"test-short", 20, 100, 200);
   AssertTrue(policyId > DEFAULT_RETENTION_POLICY_ID);
   AssertTrue(IsRetentionPolicyExist(policyId));

   shared_ptr<DCItem> policyItem = CreateItem(owner, L"Test.Policy", DC_RETENTION_POLICY, nullptr);
   policyItem->setRetentionPolicyId(policyId);
   AssertEquals(policyItem->getRetentionPolicyId(), policyId);
   AssertEquals(policyItem->getEffectiveRetentionTime(), 20);
   AssertTrue(policyItem->getStorageClass() == DCObjectStorageClass::BELOW_30);
   AssertEquals(policyItem->getEffectiveHourlyRetention(), 100);
   AssertEquals(policyItem->getEffectiveDailyRetention(), 200);
   AssertEquals(policyItem->getAttribute(L"retentionPolicy").cstr(), L"test-short");

   customItem->setRetentionPolicyId(policyId);
   AssertEquals(customItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   AssertEquals(customItem->getEffectiveRetentionTime(), 5);

   shared_ptr<DCItem> templateItem = CreateItem(templateObject, L"Test.Template", DC_RETENTION_POLICY, nullptr);
   templateItem->setRetentionPolicyId(policyId);
   AssertEquals(templateItem->getRetentionPolicyId(), policyId);
   EndTest();

   StartTest(L"Retention policies - unknown policy");
   shared_ptr<DCItem> unknownItem = CreateItem(owner, L"Test.Unknown", DC_RETENTION_POLICY, nullptr);
   unknownItem->setRetentionPolicyId(999999);
   AssertEquals(unknownItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   AssertEquals(unknownItem->getEffectiveRetentionTime(), defaultRetention);
   EndTest();

   StartTest(L"Retention policies - policy change");
   SetPolicy(policyId, L"test-short", 120, 100, 200);
   AssertEquals(policyItem->getEffectiveRetentionTime(), 120);
   AssertTrue(policyItem->getStorageClass() == DCObjectStorageClass::BELOW_180);
   AssertEquals(defaultItem->getEffectiveRetentionTime(), defaultRetention);

   SetPolicy(DEFAULT_RETENTION_POLICY_ID, L"default", 60, 365, 1825);
   AssertEquals(defaultItem->getEffectiveRetentionTime(), 60);
   AssertTrue(defaultItem->getStorageClass() == DCObjectStorageClass::DEFAULT);
   AssertEquals(noneItem->getEffectiveRetentionTime(), 60);
   AssertEquals(customItem->getEffectiveRetentionTime(), 5);
   SetPolicy(DEFAULT_RETENTION_POLICY_ID, L"default", defaultRetention, 365, 1825);
   AssertEquals(defaultItem->getEffectiveRetentionTime(), defaultRetention);
   EndTest();

   StartTest(L"Retention policies - policy deletion");
   AssertEquals(DeleteRetentionPolicy(DEFAULT_RETENTION_POLICY_ID, nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(DeleteRetentionPolicy(policyId, nullptr), RCC_SUCCESS);
   AssertFalse(IsRetentionPolicyExist(policyId));
   AssertEquals(policyItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   AssertEquals(policyItem->getEffectiveRetentionTime(), defaultRetention);
   AssertTrue(policyItem->getStorageClass() == DCObjectStorageClass::DEFAULT);
   AssertEquals(policyItem->getAttribute(L"retentionPolicy").cstr(), L"default");
   AssertEquals(templateItem->getRetentionPolicyId(), DEFAULT_RETENTION_POLICY_ID);
   EndTest();

   owner->deleteObject();
   templateObject->deleteObject();
}

/**
 * ID of stored device configuration backup used by test
 */
#define TEST_BACKUP_ID  5000

/**
 * Add stored backup for given node
 */
static void AddStoredBackup(uint32_t nodeId, time_t timestamp)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO device_configs (id,node_id,backup_time,last_check_time,running_config) VALUES (?,?,?,?,?)");
   AssertNotNull(hStmt);
   DBBind(hStmt, 1, DB_SQLTYPE_BIGINT, static_cast<int64_t>(TEST_BACKUP_ID));
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, nodeId);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(timestamp));
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(timestamp));
   DBBind(hStmt, 5, DB_SQLTYPE_TEXT, L"hostname test", DB_BIND_STATIC);
   AssertTrue(DBExecute(hStmt));
   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Check that stored backup of given node is available and was not changed
 */
static void CheckStoredBackup(const Node& node, time_t timestamp)
{
   auto list = DevBackupGetBackupList(node);
   AssertTrue(list.first == DeviceBackupApiStatus::SUCCESS);
   AssertEquals(static_cast<int32_t>(list.second.size()), 1);

   auto backup = DevBackupGetBackupById(node, TEST_BACKUP_ID);
   AssertTrue(backup.first == DeviceBackupApiStatus::SUCCESS);
   AssertEquals(static_cast<int64_t>(backup.second.lastCheckTime), static_cast<int64_t>(timestamp));
   AssertEquals(static_cast<int32_t>(backup.second.runningConfigSize), 13);
   AssertTrue(!memcmp(backup.second.runningConfig, "hostname test", 13));
}

/**
 * Test that stored backups are kept when hook script rejects registered node. Default hook script accepts only
 * nodes with SNMP support, so test node without SNMP is always rejected.
 */
void TestDeviceBackupUnregistration()
{
   StartTest(L"Device backup: stored backups are kept on unregistration");

   AssertTrue((g_flags & AF_DEVICE_BACKUP_API_ENABLED) != 0);

   NewNodeData data(InetAddress::parse(L"10.255.255.41"));
   data.creationFlags = NF_DISABLE_NXCP | NF_DISABLE_SNMP | NF_DISABLE_ICMP | NF_DISABLE_SSH | NF_DISABLE_NETCONF |
      NF_DISABLE_VNC | NF_DISABLE_ETHERNET_IP | NF_DISABLE_MODBUS_TCP;
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"Device Backup Test Node");
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);
   node->setMgmtStatus(true);

   time_t now = time(nullptr);
   node->setCustomAttribute(L"$devbackup.registered", L"true", StateChange::IGNORE);
   node->setCustomAttribute(L"$devbackup.lastBackupTime", static_cast<int64_t>(now));
   AddStoredBackup(node->getId(), now);
   AssertTrue(DevBackupIsDeviceRegistered(*node));
   CheckStoredBackup(*node, now);

   // Registration is removed with message in poller output
   PollOutputBuffer output;
   ExecuteForcedPoll(node, POLL_CONFIGURATION, &output);
   AssertFalse(DevBackupIsDeviceRegistered(*node));
   AssertFalse(node->isRegisteredForBackup());
   AssertTrue(wcsstr(output.snapshot().cstr(), L"Registration for device configuration backup removed because node was rejected by hook script") != nullptr);
   CheckStoredBackup(*node, now);
   AssertEquals(node->getCustomAttributeAsInt64(L"$devbackup.lastBackupTime", 0), static_cast<int64_t>(now));

   // Next poll does not report removal again and does not touch stored backups
   PollOutputBuffer nextOutput;
   ExecuteForcedPoll(node, POLL_CONFIGURATION, &nextOutput);
   AssertTrue(wcsstr(nextOutput.snapshot().cstr(), L"Registration for device configuration backup blocked by hook script") != nullptr);
   AssertTrue(wcsstr(nextOutput.snapshot().cstr(), L"backup removed") == nullptr);
   CheckStoredBackup(*node, now);

   node->deleteObject();
   EndTest();
}
