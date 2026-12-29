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
** File: threshold_reload.cpp
**
** Tests for threshold state loaded from database on server start and on HA cluster node activation
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Save object to database
 */
static void SaveObject(const shared_ptr<Collector>& object)
{
   object->markAsModified(MODIFY_ALL);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(DBBegin(hdb));
   bool success = object->saveToDatabase(hdb);
   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(success);
   object->markAsSaved();
}

/**
 * Load copy of object from database in the same way as on server start
 */
static shared_ptr<Collector> LoadObject(uint32_t id)
{
   DB_STATEMENT preparedStatements[LSI_MAX_VALUE];
   memset(preparedStatements, 0, sizeof(preparedStatements));
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   shared_ptr<Collector> object = make_shared<Collector>();
   AssertTrue(object->loadFromDatabase(hdb, id, preparedStatements));
   for(int i = 0; i < LSI_MAX_VALUE; i++)
      if (preparedStatements[i] != nullptr)
         DBFreeStatement(preparedStatements[i]);
   DBConnectionPoolReleaseConnection(hdb);
   return object;
}

/**
 * Get first threshold of DCI
 */
static Threshold *GetItemThreshold(const shared_ptr<Collector>& owner, uint32_t dciId)
{
   shared_ptr<DCObject> dci = owner->getDCObjectById(dciId, 0);
   AssertNotNull(dci.get());
   Threshold *threshold = static_cast<DCItem&>(*dci).getThreshold(0);
   AssertNotNull(threshold);
   return threshold;
}

/**
 * Get first threshold of table DCI
 */
static DCTableThreshold *GetTableThreshold(const shared_ptr<Collector>& owner, uint32_t dciId)
{
   shared_ptr<DCObject> dci = owner->getDCObjectById(dciId, 0);
   AssertNotNull(dci.get());
   DCTableThreshold *threshold = static_cast<DCTable&>(*dci).getThreshold(0);
   AssertNotNull(threshold);
   return threshold;
}

/**
 * Check DCI threshold against matching or non-matching value given number of times, with the same result expected each time
 */
static void CheckItem(Threshold *threshold, bool match, int count, ThresholdCheckResult expectedResult)
{
   for(int i = 0; i < count; i++)
   {
      ItemValue value(match ? L"20" : L"5", Timestamp::now(), false), checkValue, thresholdValue;
      AssertTrue(threshold->check(value, nullptr, checkValue, thresholdValue, shared_ptr<NetObj>(), nullptr) == expectedResult);
      threshold->setLastCheckedValue(checkValue);
   }
}

/**
 * Check table threshold instance against matching or non-matching value given number of times, with the same result expected each time
 */
static void CheckInstance(DCTableThreshold *threshold, const wchar_t *instance, bool match, int count, ThresholdCheckResult expectedResult)
{
   Table table;
   table.addColumn(L"NAME", DCI_DT_STRING, L"Name", true);
   table.addColumn(L"VALUE", DCI_DT_INT);
   table.addRow();
   table.set(0, instance);
   table.set(1, match ? 20 : 5);
   for(int i = 0; i < count; i++)
      AssertTrue(threshold->check(&table, 0, instance) == expectedResult);
}

/**
 * Check that loaded threshold is the same as saved one, except for sample counters
 */
static void CompareThresholds(const Threshold *loaded, const Threshold *saved)
{
   json_t *loadedJson = loaded->toJson();
   json_t *savedJson = saved->toJson();
   AssertEquals(json_object_get_int32(loadedJson, "numMatches", -1), 0);
   AssertEquals(json_object_get_int32(loadedJson, "numClearMatches", -1), 0);
   json_object_del(loadedJson, "numMatches");
   json_object_del(loadedJson, "numClearMatches");
   json_object_del(savedJson, "numMatches");
   json_object_del(savedJson, "numClearMatches");
   AssertTrue(json_equal(loadedJson, savedJson));
   json_decref(loadedJson);
   json_decref(savedJson);
   AssertTrue(loaded->wasReachedBeforeMaintenance() == saved->wasReachedBeforeMaintenance());
   AssertEquals(loaded->getLastCheckValue().getString(), saved->getLastCheckValue().getString());
}

/**
 * Test DCI threshold
 */
static void TestItemThreshold(const shared_ptr<Collector>& owner)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), L"Test.Item", DS_PUSH_AGENT, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, L"Test.Item");
   json_t *json = json_pack("{s:s, s:s, s:s, s:i, s:i, s:b}", "function", "last", "condition", "greater", "value", "10",
         "sampleCount", 3, "deactivationSampleCount", 4, "regenerateOnValueChange", 1);
   dci->addThreshold(new Threshold(json, dci));
   json_decref(json);
   uint32_t dciId = dci->getId();
   AssertTrue(owner->addDCObject(dci));
   Threshold *threshold = GetItemThreshold(owner, dciId);

   StartTest(L"Threshold reload - DCI threshold with activation in progress");
   CheckItem(threshold, true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   SaveObject(owner);
   shared_ptr<Collector> copy = LoadObject(owner->getId());
   Threshold *loaded = GetItemThreshold(copy, dciId);
   CompareThresholds(loaded, threshold);
   AssertTrue(ReloadThresholdStates());
   CompareThresholds(threshold, loaded);
   CheckItem(threshold, true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckItem(threshold, true, 1, ThresholdCheckResult::ACTIVATED);
   EndTest();

   // Last event and state before maintenance are set to have non-default values in all fields
   StartTest(L"Threshold reload - DCI threshold with deactivation in progress");
   threshold->markLastEvent(SEVERITY_MAJOR, L"Test message");
   threshold->saveStateBeforeMaintenance();
   CheckItem(threshold, false, 1, ThresholdCheckResult::VALUE_CHANGED);
   CheckItem(threshold, false, 2, ThresholdCheckResult::ALREADY_ACTIVE);
   SaveObject(owner);
   copy = LoadObject(owner->getId());
   loaded = GetItemThreshold(copy, dciId);
   AssertTrue(loaded->isReached());
   CompareThresholds(loaded, threshold);
   AssertTrue(ReloadThresholdStates());
   AssertTrue(threshold->isReached());
   CompareThresholds(threshold, loaded);
   CheckItem(threshold, false, 3, ThresholdCheckResult::ALREADY_ACTIVE);
   CheckItem(threshold, false, 1, ThresholdCheckResult::DEACTIVATED);
   EndTest();

   // State changes are saved without object save
   StartTest(L"Threshold reload - DCI threshold state changed after save");
   CheckItem(threshold, true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckItem(threshold, true, 1, ThresholdCheckResult::ACTIVATED);
   SaveObject(owner);
   CheckItem(threshold, false, 1, ThresholdCheckResult::VALUE_CHANGED);
   CheckItem(threshold, false, 2, ThresholdCheckResult::ALREADY_ACTIVE);
   CheckItem(threshold, false, 1, ThresholdCheckResult::DEACTIVATED);
   copy = LoadObject(owner->getId());
   loaded = GetItemThreshold(copy, dciId);
   AssertFalse(loaded->isReached());
   AssertTrue(ReloadThresholdStates());
   AssertFalse(threshold->isReached());
   CompareThresholds(threshold, loaded);
   CheckItem(threshold, true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckItem(threshold, true, 1, ThresholdCheckResult::ACTIVATED);

   CheckItem(threshold, false, 1, ThresholdCheckResult::VALUE_CHANGED);
   CheckItem(threshold, false, 2, ThresholdCheckResult::ALREADY_ACTIVE);
   CheckItem(threshold, false, 1, ThresholdCheckResult::DEACTIVATED);
   SaveObject(owner);
   CheckItem(threshold, true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckItem(threshold, true, 1, ThresholdCheckResult::ACTIVATED);
   copy = LoadObject(owner->getId());
   loaded = GetItemThreshold(copy, dciId);
   AssertTrue(loaded->isReached());
   AssertTrue(ReloadThresholdStates());
   AssertTrue(threshold->isReached());
   CompareThresholds(threshold, loaded);
   CheckItem(threshold, false, 3, ThresholdCheckResult::ALREADY_ACTIVE);   // Value in database is from the time of last object save
   CheckItem(threshold, false, 1, ThresholdCheckResult::DEACTIVATED);
   EndTest();
}

/**
 * Test table DCI threshold
 */
static void TestTableThreshold(const shared_ptr<Collector>& owner)
{
   json_t *json = json_pack("{s:s, s:i, s:[{s:i, s:i, s:[{s:[{s:s, s:i, s:s}]}]}]}", "name", "Test.Table", "origin", DS_PUSH_AGENT,
         "thresholds", "sampleCount", 3, "deactivationSampleCount", 4,
         "groups", "conditions", "column", "VALUE", "operation", OP_GT, "value", "10");
   AssertNotNull(json);
   DCTable *dci = new DCTable(json, owner);
   json_decref(json);
   uint32_t dciId = dci->getId();
   AssertTrue(owner->addDCObject(dci));
   DCTableThreshold *threshold = GetTableThreshold(owner, dciId);

   // Instance B activation saves all instances, including A with activation in progress
   StartTest(L"Threshold reload - table threshold with activation in progress");
   SaveObject(owner);
   CheckInstance(threshold, L"A", true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckInstance(threshold, L"B", true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
   CheckInstance(threshold, L"B", true, 1, ThresholdCheckResult::ACTIVATED);
   AssertTrue(threshold->saveInstanceState());
   shared_ptr<Collector> copy = LoadObject(owner->getId());
   DCTableThreshold *loaded = GetTableThreshold(copy, dciId);
   AssertTrue(ReloadThresholdStates());
   DCTableThreshold *thresholds[] = { loaded, threshold };
   for(DCTableThreshold *t : thresholds)
   {
      AssertTrue(t->isActive());
      CheckInstance(t, L"B", true, 1, ThresholdCheckResult::ALREADY_ACTIVE);
      CheckInstance(t, L"A", true, 2, ThresholdCheckResult::ALREADY_INACTIVE);
      CheckInstance(t, L"A", true, 1, ThresholdCheckResult::ACTIVATED);
   }
   EndTest();

   StartTest(L"Threshold reload - table threshold with deactivation in progress");
   CheckInstance(threshold, L"A", false, 3, ThresholdCheckResult::ALREADY_ACTIVE);
   AssertTrue(threshold->saveInstanceState());
   copy = LoadObject(owner->getId());
   thresholds[0] = GetTableThreshold(copy, dciId);
   AssertTrue(ReloadThresholdStates());
   for(DCTableThreshold *t : thresholds)
   {
      CheckInstance(t, L"A", false, 3, ThresholdCheckResult::ALREADY_ACTIVE);
      CheckInstance(t, L"A", false, 1, ThresholdCheckResult::DEACTIVATED);
   }
   EndTest();
}

/**
 * Test loading of threshold state from database. Counting of consecutive samples should start from zero.
 */
void TestThresholdReload()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"threshold-reload-test");
   NetObjInsert(owner, true, false);
   TestItemThreshold(owner);
   TestTableThreshold(owner);
   owner->deleteObject();
}
