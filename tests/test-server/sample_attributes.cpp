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
** File: sample_attributes.cpp
**
** Tests for per-sample attributes of DCI history (write path, read path,
** deletion), for computation method registry, and for processing of values
** that are older than the last one.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <cmath>

/**
 * Create DCI with given origin on given object
 */
static shared_ptr<DCItem> CreateItem(const shared_ptr<Collector>& owner, const wchar_t *name, int origin)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, origin, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, name);
   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCObject> object = owner->getDCObjectById(dci->getId(), 0);
   AssertNotNull(object.get());
   return static_pointer_cast<DCItem>(object);
}

/**
 * Read attributed samples, waiting for background database writers to store expected number of samples
 */
static void ReadSamples(const DCItem& dci, Timestamp from, Timestamp to, size_t expectedCount, std::vector<AttributedSample>& samples)
{
   for(int i = 0; i < 100; i++)
   {
      AssertTrue(ReadAttributedSamples(dci, from, to, samples));
      if (samples.size() == expectedCount)
         return;
      ThreadSleepMs(100);
   }
   AssertEquals(static_cast<int>(samples.size()), static_cast<int>(expectedCount));
}

/**
 * Get number of stored attribute records for given DCI
 */
static int GetAttributeRecordCount(uint32_t dciId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM dci_sample_attributes WHERE item_id=%u", dciId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Execute SQL query that should succeed
 */
static void ExecuteQuery(const wchar_t *query)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBQuery(hdb, query);
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(success);
}

/**
 * Test sample attributes
 */
void TestSampleAttributes()
{
   StartTest(L"Sample attributes - computation method registry");
   MethodDescriptor method;
   method.methodId = L"test-method";
   method.version = L"1.0";
   method.engine = L"test-server";
   method.displayName = L"Test method";
   method.tier = MethodTier::OPEN;
   method.coverageLevel = 0.95;
   uint32_t methodId = RegisterComputationMethod(method);
   AssertTrue(methodId != 0);
   AssertEquals(RegisterComputationMethod(method), methodId);
   method.version = L"1.1";
   uint32_t methodId2 = RegisterComputationMethod(method);
   AssertTrue(methodId2 != 0);
   AssertTrue(methodId2 != methodId);
   EndTest();

   shared_ptr<Collector> owner = make_shared<Collector>(L"sample-attributes-test");
   NetObjInsert(owner, true, false);

   StartTest(L"Sample attributes - producer restriction");
   shared_ptr<DCItem> pushItem = CreateItem(owner, L"Test.Push", DS_PUSH_AGENT);
   SampleAttributes estimated;
   estimated.quality = SampleQuality::ESTIMATED;
   estimated.bounded = true;
   estimated.lower = 9.5;
   estimated.upper = 11.25;
   estimated.completeness = 0.75;
   estimated.methodId = methodId;
   AssertFalse(pushItem->processNewValue(Timestamp::now(), 10.0, estimated));

   shared_ptr<DCItem> dci = CreateItem(owner, L"Test.Computed", DS_COMPUTED);
   SampleAttributes invalid = estimated;
   invalid.upper = INFINITY;
   AssertFalse(dci->processNewValue(Timestamp::now(), 10.0, invalid));
   AssertFalse(dci->processNewValue(Timestamp::now(), NAN, estimated));
   EndTest();

   StartTest(L"Sample attributes - write and read");
   Timestamp base = Timestamp::fromMilliseconds(Timestamp::now().asMilliseconds() - 3600000);
   Timestamp t1 = base;
   Timestamp t2 = Timestamp::fromMilliseconds(base.asMilliseconds() + 60000);
   Timestamp t3 = Timestamp::fromMilliseconds(base.asMilliseconds() + 120000);
   Timestamp t4 = Timestamp::fromMilliseconds(base.asMilliseconds() + 180000);

   SampleAttributes missing;
   missing.quality = SampleQuality::MISSING;
   missing.bounded = true;   // Bounds should be ignored for missing sample
   missing.lower = 1;
   missing.upper = 2;
   missing.completeness = 0;
   missing.methodId = methodId2;

   AssertTrue(dci->processNewValue(t1, 10.5, SampleAttributes()));   // Default attributes, no attribute record
   AssertTrue(dci->processNewValue(t2, 10.0, estimated));
   AssertTrue(dci->processNewValue(t3, 0, missing));
   SampleAttributes proxy;
   proxy.quality = SampleQuality::PROXY;
   AssertTrue(dci->processNewValue(t4, 12.0, proxy));   // Non-default, unbounded

   std::vector<AttributedSample> samples;
   ReadSamples(*dci, t1, t4, 4, samples);

   // Newest first
   AssertTrue(samples[0].timestamp == t4);
   AssertTrue(samples[0].value == 12.0);
   AssertTrue(samples[0].attributes.quality == SampleQuality::PROXY);
   AssertFalse(samples[0].attributes.bounded);
   AssertTrue(samples[0].attributes.completeness == 1.0);
   AssertEquals(samples[0].attributes.methodId, static_cast<uint32_t>(0));

   AssertTrue(samples[1].timestamp == t3);
   AssertTrue(std::isnan(samples[1].value));
   AssertTrue(samples[1].attributes.quality == SampleQuality::MISSING);
   AssertFalse(samples[1].attributes.bounded);
   AssertEquals(samples[1].attributes.methodId, methodId2);

   AssertTrue(samples[2].timestamp == t2);
   AssertTrue(samples[2].value == 10.0);
   AssertTrue(samples[2].attributes.quality == SampleQuality::ESTIMATED);
   AssertTrue(samples[2].attributes.bounded);
   AssertTrue(samples[2].attributes.lower == 9.5);
   AssertTrue(samples[2].attributes.upper == 11.25);
   AssertTrue(samples[2].attributes.completeness == 0.75);
   AssertEquals(samples[2].attributes.methodId, methodId);

   AssertTrue(samples[3].timestamp == t1);
   AssertTrue(samples[3].value == 10.5);
   AssertTrue(samples[3].attributes.isDefault());

   AssertEquals(GetAttributeRecordCount(dci->getId()), 3);

   // Time range is inclusive on both ends
   ReadSamples(*dci, t2, t3, 2, samples);
   AssertTrue(samples[0].timestamp == t3);
   AssertTrue(samples[1].timestamp == t2);
   EndTest();

   StartTest(L"Sample attributes - delete entry");
   AssertTrue(dci->deleteEntry(t2));
   ReadSamples(*dci, t1, t4, 3, samples);
   AssertEquals(GetAttributeRecordCount(dci->getId()), 2);
   EndTest();

   StartTest(L"Sample attributes - delete all data");
   AssertTrue(dci->deleteAllData());
   ReadSamples(*dci, t1, t4, 0, samples);
   AssertEquals(GetAttributeRecordCount(dci->getId()), 0);
   EndTest();

   StartTest(L"Sample attributes - replacement of sample");
   // Sample is in the database when it is accepted, so repeated writes for same timestamp are checked without waiting
   for(int i = 0; i < 20; i++)
      AssertTrue(dci->processNewValue(t1, 20.0 + i, ((i % 2) != 0) ? estimated : SampleAttributes()));
   AssertTrue(ReadAttributedSamples(*dci, t1, t4, samples));
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(samples[0].timestamp == t1);
   AssertTrue(samples[0].value == 39.0);
   AssertTrue(samples[0].attributes.quality == SampleQuality::ESTIMATED);
   AssertEquals(GetAttributeRecordCount(dci->getId()), 1);

   AssertTrue(dci->processNewValue(t1, 0, missing));
   AssertTrue(ReadAttributedSamples(*dci, t1, t4, samples));
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(std::isnan(samples[0].value));
   AssertTrue(samples[0].attributes.quality == SampleQuality::MISSING);
   AssertEquals(GetAttributeRecordCount(dci->getId()), 1);

   AssertTrue(dci->processNewValue(t1, 5.0, SampleAttributes()));
   AssertTrue(ReadAttributedSamples(*dci, t1, t4, samples));
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(samples[0].value == 5.0);
   AssertTrue(samples[0].attributes.isDefault());
   AssertEquals(GetAttributeRecordCount(dci->getId()), 0);
   EndTest();

   StartTest(L"Sample attributes - delta calculation is not applied to computed DCI");
   shared_ptr<DCItem> deltaItem = CreateItem(owner, L"Test.ComputedDelta", DS_COMPUTED);
   deltaItem->setDeltaCalculation(DCM_SIMPLE);
   AssertTrue(deltaItem->processNewValue(t1, 100.0, SampleAttributes()));
   AssertTrue(deltaItem->processNewValue(t2, 130.0, SampleAttributes()));
   ReadSamples(*deltaItem, t1, t2, 2, samples);
   AssertTrue(samples[0].value == 130.0);
   AssertTrue(samples[1].value == 100.0);
   EndTest();

   StartTest(L"Sample attributes - database write failure");
   shared_ptr<DCItem> failItem = CreateItem(owner, L"Test.ComputedWriteFailure", DS_COMPUTED);
   AssertTrue(failItem->processNewValue(t1, 100.0, estimated));
   AssertTrue(failItem->getLastValueTimestamp() == t1);
   String lastValue = failItem->getLastValue();
   AssertFalse(lastValue.isEmpty());

   // Without attribute table every direct write of a sample fails
   ExecuteQuery(L"ALTER TABLE dci_sample_attributes RENAME TO dci_sample_attributes_hidden");
   bool newAccepted = failItem->processNewValue(t2, 200.0, estimated);
   bool replacementAccepted = failItem->processNewValue(t1, 300.0, estimated);
   bool missingAccepted = failItem->processNewValue(t2, 0, missing);
   ExecuteQuery(L"ALTER TABLE dci_sample_attributes_hidden RENAME TO dci_sample_attributes");

   AssertFalse(newAccepted);
   AssertFalse(replacementAccepted);
   AssertFalse(missingAccepted);
   AssertTrue(failItem->getLastCollectionError() == DCE_COLLECTION_ERROR);
   AssertTrue(failItem->getLastValueTimestamp() == t1);
   AssertTrue(wcscmp(failItem->getLastValue(), lastValue) == 0);
   AssertTrue(ReadAttributedSamples(*failItem, t1, t4, samples));
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(samples[0].timestamp == t1);
   AssertTrue(samples[0].value == 100.0);

   // Same sample is accepted when database is writable again
   AssertTrue(failItem->processNewValue(t2, 200.0, estimated));
   AssertTrue(failItem->getLastCollectionError() == DCE_SUCCESS);
   AssertTrue(failItem->getLastValueTimestamp() == t2);
   AssertTrue(ReadAttributedSamples(*failItem, t1, t4, samples));
   AssertEquals(static_cast<int>(samples.size()), 2);
   AssertTrue(samples[0].value == 200.0);
   EndTest();

   owner->deleteObject();
}

/**
 * Create table with single cell
 */
static shared_ptr<Table> CreateTable(const wchar_t *value)
{
   shared_ptr<Table> table = make_shared<Table>();
   table->addColumn(L"VALUE");
   table->addRow();
   table->set(0, value);
   return table;
}

/**
 * Test that value older than the last one is skipped without being counted as data collection error
 */
void TestOldValues()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"old-values-test");
   NetObjInsert(owner, true, false);

   Timestamp last = Timestamp::now();
   Timestamp old = Timestamp::fromMilliseconds(last.asMilliseconds() - 60000);
   Timestamp next = Timestamp::fromMilliseconds(last.asMilliseconds() + 1000);

   StartTest(L"Old value of single-value DCI is not a collection error");
   DCItem *item = new DCItem(CreateUniqueId(IDG_ITEM), L"Test.OldValue", DS_PUSH_AGENT, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_NONE, nullptr, owner, L"Test.OldValue");
   json_t *json = json_pack("{s:s, s:i}", "function", "error", "sampleCount", 1);
   item->addThreshold(new Threshold(json, item));
   json_decref(json);
   AssertTrue(owner->addDCObject(item));
   shared_ptr<DCObject> dci = owner->getDCObjectById(item->getId(), 0);
   AssertNotNull(dci.get());

   AssertTrue(owner->processNewDCValue(dci, last, L"10", shared_ptr<Table>(), false));
   AssertTrue(dci->getLastValueTimestamp() == last);

   AssertFalse(owner->processNewDCValue(dci, old, L"5", shared_ptr<Table>(), false));
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(0));
   AssertTrue(dci->getLastCollectionError() == DCE_SUCCESS);
   AssertFalse(item->hasActiveThreshold());
   AssertTrue(dci->getLastValueTimestamp() == last);

   // Old value does not change state set by real error
   dci->processNewError(DCE_NO_SUCH_INSTANCE);
   AssertTrue(item->hasActiveThreshold());
   AssertFalse(owner->processNewDCValue(dci, old, L"5", shared_ptr<Table>(), false));
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(1));
   AssertTrue(dci->getLastCollectionError() == DCE_NO_SUCH_INSTANCE);

   AssertTrue(owner->processNewDCValue(dci, next, L"11", shared_ptr<Table>(), false));
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(0));
   EndTest();

   StartTest(L"Old value of table DCI is not a collection error");
   DCTable *table = new DCTable(CreateUniqueId(IDG_ITEM), L"Test.OldTable", DS_PUSH_AGENT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_NONE, nullptr, owner, L"Test.OldTable");
   AssertTrue(owner->addDCObject(table));
   dci = owner->getDCObjectById(table->getId(), 0);
   AssertNotNull(dci.get());

   AssertTrue(owner->processNewDCValue(dci, last, nullptr, CreateTable(L"10"), false));
   AssertTrue(dci->getLastValueTimestamp() == last);

   AssertFalse(owner->processNewDCValue(dci, old, nullptr, CreateTable(L"5"), false));
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(0));
   AssertTrue(dci->getLastCollectionError() == DCE_SUCCESS);
   AssertTrue(dci->getLastValueTimestamp() == last);
   EndTest();

   owner->deleteObject();
}
