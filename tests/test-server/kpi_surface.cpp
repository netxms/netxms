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
** File: kpi_surface.cpp
**
** Tests for client access to KPI data: console attribution and JSON documents.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <server_console.h>
#include <testtools.h>
#include "kpi_test_session.h"

/**
 * Execute KPI console command and check that its output has no error
 */
static void ExecuteKpiCommand(ServerConsole *console, const wchar_t *format, ...)
{
   va_list args;
   va_start(args, format);
   StringBuffer command;
   command.appendFormattedStringV(format, args);
   va_end(args);
   ProcessConsoleCommand(command, console);
   const StringBuffer& output = static_cast<StringBufferConsole*>(console)->getOutput();
   AssertEx(output.find(L"ERROR") == String::npos, output.cstr());
}

/**
 * Count audit log records of given object written by given user from given workstation. Audit records are written
 * by background writer, so records are waited for up to 10 seconds until expected count is reached.
 */
static int CountAuditRecords(uint32_t objectId, uint32_t userId, const wchar_t *workstation, int expected)
{
   int count = 0;
   for(int i = 0; (i < 100) && (count < expected); i++)
   {
      if (i > 0)
         ThreadSleepMs(100);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT count(*) FROM audit_log WHERE object_id=? AND user_id=? AND workstation=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, userId);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, workstation, DB_BIND_STATIC);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            count = DBGetFieldLong(hResult, 0, 0);
            DBFreeResult(hResult);
         }
         DBFreeStatement(hStmt);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   return count;
}

/**
 * Test that KPI console commands record the user of the session the console runs in
 */
void TestKpiConsoleAttribution()
{
   StartTest(L"KPI console - user attribution");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-console-facility");
   NetObjInsert(facility, true, false);

   KpiTestSession session(1, L"admin");
   KpiTestConsole console(&session);
   ExecuteKpiCommand(&console, L"kpi profile set %u eed.eit metered expected=1", facility->getId());
   ExecuteKpiCommand(&console, L"kpi declare %u dcType colocation 20260101", facility->getId());
   ExecuteKpiCommand(&console, L"kpi proxy add %u eed.win add 10 20260101 \"unmetered tap\"", facility->getId());
   ExecuteKpiCommand(&console, L"kpi ledger add %u ppa renewable 1000 20260101 20261231 ref=PPA-1 \"supply contract\"", facility->getId());

   std::vector<FacilityDeclaration> declarations;
   AssertTrue(LoadFacilityDeclarations(facility->getId(), &declarations));
   AssertEquals(static_cast<int>(declarations.size()), 1);
   AssertEquals(declarations[0].createdBy, 1u);

   std::vector<ProxyDeclarationRecord> proxies;
   AssertTrue(LoadProxyDeclarations(facility->getId(), &proxies));
   AssertEquals(static_cast<int>(proxies.size()), 1);
   AssertEquals(proxies[0].createdBy, 1u);

   std::vector<LedgerEntry> entries;
   AssertTrue(LoadKpiLedgerEntries(facility->getId(), &entries));
   AssertEquals(static_cast<int>(entries.size()), 1);
   AssertEquals(entries[0].createdBy, 1u);

   AssertEquals(CountAuditRecords(facility->getId(), 1, L"kpi-test-workstation", 4), 4);

   // Local console has no session: system user
   StringBufferConsole localConsole;
   ExecuteKpiCommand(&localConsole, L"kpi proxy supersede %u 12 20260101 \"tap measured once\"", proxies[0].id);
   AssertTrue(LoadProxyDeclarations(facility->getId(), &proxies));
   AssertEquals(static_cast<int>(proxies.size()), 2);
   AssertEquals(proxies[1].createdBy, 0u);

   EndTest();
}

/**
 * Test KPI catalog document
 */
void TestKpiCatalog()
{
   StartTest(L"KPI catalog");

   json_t *catalog = GetKpiCatalog();
   AssertNotNull(catalog);

   json_t *slots = json_object_get(catalog, "slots");
   size_t catalogSize;
   GetSlotCatalog(&catalogSize);
   AssertEquals(json_array_size(slots), catalogSize);
   json_t *slot = json_array_get(slots, 0);
   AssertEquals(json_string_value(json_object_get(slot, "tag")), "eed.edc");
   AssertEquals(json_string_value(json_object_get(slot, "kind")), "ENERGY");
   AssertEquals(json_string_value(json_object_get(slot, "unit")), "kWh");
   AssertEquals(json_string_value(json_object_get(slot, "tier")), "FIRST_CLASS");
   AssertEquals(json_string_value(json_object_get(slot, "component")), "EDC_GROSS");
   AssertEquals(json_array_size(json_object_get(slot, "bindableAt")), static_cast<size_t>(2));

   json_t *providers = json_object_get(catalog, "providers");
   bool found = false;
   for(size_t i = 0; i < json_array_size(providers); i++)
      if (!strcmp(json_string_value(json_object_get(json_array_get(providers, i), "id")), "kpidirect"))
         found = true;
   AssertTrue(found);

   AssertEquals(json_string_value(json_object_get(json_array_get(json_object_get(catalog, "definitionSets"), 0), "id")), "EED-2026");

   json_t *keys = json_object_get(catalog, "declarationKeys");
   size_t keyCount;
   GetFacilityDeclarationKeys(&keyCount);
   AssertEquals(json_array_size(keys), keyCount);
   json_t *key = json_array_get(keys, json_array_size(keys) - 1);
   AssertEquals(json_string_value(json_object_get(key, "key")), "goGranularity");
   AssertEquals(json_string_value(json_object_get(key, "format")), "ENUM");
   AssertEquals(json_array_size(json_object_get(key, "values")), static_cast<size_t>(4));

   json_decref(catalog);

   // Facility-local days
   int32_t day;
   AssertTrue(ParseKpiDay("2024-02-29", &day));
   AssertEquals(day, 20240229);
   AssertFalse(ParseKpiDay("2023-02-29", &day));
   AssertFalse(ParseKpiDay("20240229", &day));
   AssertFalse(ParseKpiDay("2024-2-29", &day));
   AssertTrue(ParseKpiDay(L"1999-12-31", &day));
   AssertEquals(day, 19991231);
   json_t *json = KpiDayToJson(20260105);
   AssertEquals(json_string_value(json), "2026-01-05");
   json_decref(json);
   AssertTrue(json_is_null(KpiDayToJson(0)));

   EndTest();
}
