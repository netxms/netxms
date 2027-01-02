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
** File: log_filter.cpp
**
** Tests for log filters
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <nxcore_logs.h>
#include <testtools.h>

/**
 * Count connection history records matching given MAC address pattern
 */
static int CountMatches(const char *pattern, bool negated = false, bool nested = false)
{
   json_t *columnFilter = json_pack("{s:s, s:s, s:s, s:b}", "column", "mac_address", "type", "like", "value", pattern, "negated", negated ? 1 : 0);
   if (nested)
      columnFilter = json_pack("{s:s, s:s, s:s, s:[o]}", "column", "mac_address", "type", "set", "operation", "or", "filters", columnFilter);
   json_t *json = json_pack("{s:[o]}", "filters", columnFilter);
   AssertNotNull(json);

   LogHandle log(FindLogDefinition(L"ConnectionHistory"));
   LogFilter *filter = new LogFilter(json, &log);
   json_decref(json);
   AssertTrue(filter->isValid());

   json_t *records = log.queryAsJson(filter, 0, 100, 0);
   delete filter;
   AssertNotNull(records);
   int count = static_cast<int>(json_array_size(records));
   json_decref(records);
   return count;
}

/**
 * Test that LIKE filter on MAC address column accepts any letter case and separators
 */
void TestLogFilterMacAddress()
{
   StartTest(L"Log filter - LIKE on MAC address column");

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(DBQuery(hdb, L"DELETE FROM connection_history"));
   static const wchar_t *addresses[] = { L"F4:B5:49:FD:41:5B", L"00:11:22:33:44:55" };
   for(int i = 0; i < 2; i++)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb,
         (g_dbSyntax == DB_SYNTAX_TSDB) ?
            L"INSERT INTO connection_history (record_id,event_timestamp,mac_address,node_id,switch_id,interface_id,vlan_id,event_type,old_switch_id,old_interface_id) VALUES (?,to_timestamp(1700000000),?,0,0,0,0,0,0,0)" :
            L"INSERT INTO connection_history (record_id,event_timestamp,mac_address,node_id,switch_id,interface_id,vlan_id,event_type,old_switch_id,old_interface_id) VALUES (?,1700000000,?,0,0,0,0,0,0,0)");
      AssertNotNull(hStmt);
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, i + 1);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, MacAddress::parse(addresses[i]));
      AssertTrue(DBExecute(hStmt));
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);

   AssertEquals(CountMatches("F4B549FD415B"), 1);
   AssertEquals(CountMatches("f4b549fd415b"), 1);
   AssertEquals(CountMatches("f4:b5:49:fd:41:5b"), 1);
   AssertEquals(CountMatches("F4-B5-49-FD-41-5B"), 1);
   AssertEquals(CountMatches("f4b5.49fd.415b"), 1);
   AssertEquals(CountMatches("f4:b5:49:fd:41:5b", false, true), 1);

   // Wildcards
   AssertEquals(CountMatches("f4:b5:%"), 1);
   AssertEquals(CountMatches("%fd:41%"), 1);
   AssertEquals(CountMatches("f4:b5:49:fd:41:5_"), 1);
   AssertEquals(CountMatches("%"), 2);

   // Negated and not matching
   AssertEquals(CountMatches("f4:b5:%", true), 1);
   AssertEquals(CountMatches("f4:b5:49"), 0);
   AssertEquals(CountMatches(":"), 0);

   hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(DBQuery(hdb, L"DELETE FROM connection_history"));
   DBConnectionPoolReleaseConnection(hdb);

   EndTest();
}
