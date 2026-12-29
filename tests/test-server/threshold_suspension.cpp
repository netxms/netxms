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
** File: threshold_suspension.cpp
**
** Tests for suspension of DCI threshold processing on data collection errors
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create DCI with threshold that is activated by first data collection error
 */
static shared_ptr<DCItem> CreateItemWithErrorThreshold(const shared_ptr<Collector>& owner, const wchar_t *name)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, DS_PUSH_AGENT, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, name);

   json_t *json = json_object();
   json_object_set_new(json, "function", json_string("error"));
   json_object_set_new(json, "sampleCount", json_integer(1));
   Threshold *threshold = new Threshold(json, dci);
   json_decref(json);
   AssertEquals(threshold->getFunction(), F_ERROR);
   dci->addThreshold(threshold);

   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCObject> object = owner->getDCObjectById(dci->getId(), 0);
   AssertNotNull(object.get());
   return static_pointer_cast<DCItem>(object);
}

/**
 * Test suspension of threshold processing on data collection errors
 */
void TestThresholdSuspension()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"threshold-suspension-test");
   NetObjInsert(owner, true, false);

   StartTest(L"Threshold suspension - collection error, not suspended");
   shared_ptr<DCItem> dci = CreateItemWithErrorThreshold(owner, L"Test.NotSuspended");
   dci->processNewError(DCE_COLLECTION_ERROR, Timestamp::now());
   AssertTrue(dci->getThreshold(0)->isReached());
   EndTest();

   StartTest(L"Threshold suspension - collection error, suspended indefinitely");
   dci = CreateItemWithErrorThreshold(owner, L"Test.SuspendedIndefinitely");
   dci->setThresholdDisableEndTime(-1);
   dci->processNewError(DCE_COLLECTION_ERROR, Timestamp::now());
   dci->processNewError(DCE_NO_SUCH_INSTANCE, Timestamp::now());
   AssertFalse(dci->getThreshold(0)->isReached());
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(2));
   AssertEquals(static_cast<int>(dci->getLastCollectionError()), static_cast<int>(DCE_NO_SUCH_INSTANCE));

   // Threshold is checked again after suspension is removed
   dci->setThresholdDisableEndTime(0);
   dci->processNewError(DCE_COLLECTION_ERROR, Timestamp::now());
   AssertTrue(dci->getThreshold(0)->isReached());
   EndTest();

   StartTest(L"Threshold suspension - collection error, suspended until given time");
   dci = CreateItemWithErrorThreshold(owner, L"Test.SuspendedUntil");
   dci->setThresholdDisableEndTime(time(nullptr) + 3600);
   dci->processNewError(DCE_COLLECTION_ERROR, Timestamp::now());
   AssertFalse(dci->getThreshold(0)->isReached());
   AssertEquals(dci->getErrorCount(), static_cast<uint32_t>(1));

   // Suspension period is over
   dci->setThresholdDisableEndTime(time(nullptr) - 60);
   dci->processNewError(DCE_COLLECTION_ERROR, Timestamp::now());
   AssertTrue(dci->getThreshold(0)->isReached());
   EndTest();

   owner->deleteObject();
}
