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
** File: alarm_dbwriter.cpp
**
** Tests for alarm database writer
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <nms_alarm.h>
#include <testtools.h>

/**
 * Create alarm on given node with given key
 */
static uint32_t CreateTestAlarm(const shared_ptr<Node>& node, const wchar_t *key)
{
   ObjectQueue<Event> queue(16, Ownership::False);
   AssertTrue(EventBuilder(EVENT_NODE_DOWN, *node).post(&queue));
   Event *event = queue.get();
   AssertNotNull(event);
   event->setMessage(L"test event");
   uint32_t alarmId = CreateNewAlarm(uuid::generate(), L"test", L"test alarm", key, L"", SEVERITY_MAJOR, 0, 0, 0, L"", event, 0, IntegerArray<uint32_t>(), false, false, 0, 0);
   delete event;
   AssertTrue(alarmId != 0);
   return alarmId;
}

/**
 * Read key of alarm with given ID from database. Returns false if there is no such record.
 */
static bool ReadAlarmKeyFromDatabase(uint32_t alarmId, wchar_t *key)
{
   bool found = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT alarm_key FROM alarms WHERE alarm_id=%u", alarmId);
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         DBGetField(hResult, 0, 0, key, MAX_DB_STRING);
         found = true;
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return found;
}

/**
 * Wait until alarm with given ID is written to database
 */
static bool WaitForAlarmInDatabase(uint32_t alarmId, wchar_t *key)
{
   for(int i = 0; i < 300; i++)
   {
      if (ReadAlarmKeyFromDatabase(alarmId, key))
         return true;
      ThreadSleepMs(100);
   }
   return false;
}

/**
 * Test that alarm write request failing with permanent error (primary key violation) does not block requests behind it
 */
void TestAlarmDbWriter()
{
   StartTest(L"Alarm database writer: permanent write failure");

   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"Alarm DB Writer Test Node");
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   wchar_t key[MAX_DB_STRING];
   uint32_t firstAlarmId = CreateTestAlarm(node, L"alarm-dbwriter-1");
   AssertTrue(WaitForAlarmInDatabase(firstAlarmId, key));
   AssertEquals(key, L"alarm-dbwriter-1");

   // Occupy ID of next alarm, so that insert of that alarm fails on every attempt
   uint32_t occupiedId = firstAlarmId + 1;
   wchar_t query[1024];
   nx_swprintf(query, 1024,
      L"INSERT INTO alarms (alarm_id,parent_alarm_id,creation_time,last_change_time,source_object_id,zone_uin,"
      L"source_event_code,message,original_severity,current_severity,alarm_key,alarm_state,ack_by,resolved_by,"
      L"hd_state,hd_ref,repeat_count,term_by,timeout,timeout_event,source_event_id,ack_timeout,dci_id,"
      L"alarm_category_ids,rule_guid,rule_description,event_tags,rca_script_name,impact,last_state_change_time) "
      L"SELECT %u,parent_alarm_id,creation_time,last_change_time,source_object_id,zone_uin,"
      L"source_event_code,message,original_severity,current_severity,'alarm-dbwriter-occupied',alarm_state,ack_by,resolved_by,"
      L"hd_state,hd_ref,repeat_count,term_by,timeout,timeout_event,source_event_id,ack_timeout,dci_id,"
      L"alarm_category_ids,rule_guid,rule_description,event_tags,rca_script_name,impact,last_state_change_time "
      L"FROM alarms WHERE alarm_id=%u", occupiedId, firstAlarmId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBQuery(hdb, query);
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(success);

   // Another alarm could be created by the server in between, in that case its insert is the one that fails
   uint32_t failingAlarmId = CreateTestAlarm(node, L"alarm-dbwriter-2");
   AssertTrue(failingAlarmId >= occupiedId);
   uint32_t lastAlarmId = CreateTestAlarm(node, L"alarm-dbwriter-3");
   AssertTrue(lastAlarmId > occupiedId);

   // Alarm created after the failing one should reach database
   AssertTrue(WaitForAlarmInDatabase(lastAlarmId, key));
   AssertEquals(key, L"alarm-dbwriter-3");

   // Record with occupied ID should be left as is
   AssertTrue(ReadAlarmKeyFromDatabase(occupiedId, key));
   AssertEquals(key, L"alarm-dbwriter-occupied");

   ResolveAlarmByKey(L"alarm-dbwriter-[123]", true, true, nullptr);
   node->deleteObject();

   EndTest();
}
