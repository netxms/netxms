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
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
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
