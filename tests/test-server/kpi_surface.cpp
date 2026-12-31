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
   ExecuteKpiCommand(&console, L"kpi ledger add %u goo renewable 500 20260101 20261231 production=20260101-20261231 zone=same \"certificates\"", facility->getId());
   ExecuteKpiCommand(&console, L"kpi ledger add %u os_adj renewable -200 20260101 20261231 \"PV certificates sold\"", facility->getId());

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
   AssertEquals(static_cast<int>(entries.size()), 3);
   AssertEquals(entries[0].createdBy, 1u);
   AssertTrue((entries[1].kind == LedgerEntryKind::GOO) && entries[1].sameZone && (entries[1].productionTo == 20261231));
   AssertTrue((entries[2].kind == LedgerEntryKind::OS_ADJ) && (entries[2].quantity == -200));

   AssertEquals(CountAuditRecords(facility->getId(), 1, L"kpi-test-workstation", 6), 6);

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
   json_t *key = json_array_get(keys, 10);
   AssertEquals(json_string_value(json_object_get(key, "key")), "goGranularity");
   AssertEquals(json_string_value(json_object_get(key, "format")), "ENUM");
   AssertEquals(json_array_size(json_object_get(key, "values")), static_cast<size_t>(4));
   key = json_array_get(keys, 11);
   AssertEquals(json_string_value(json_object_get(key, "key")), "gridEmissionFactor");
   AssertEquals(json_string_value(json_object_get(key, "format")), "EMISSION_FACTOR");
   AssertTrue(json_is_null(json_object_get(key, "values")));
   key = json_array_get(keys, json_array_size(keys) - 1);
   AssertEquals(json_string_value(json_object_get(key, "key")), "emissionFactorBasis");
   AssertEquals(json_string_value(json_object_get(key, "format")), "TEXT");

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

/**
 * Parse JSON request text
 */
static json_t *Request(const char *text)
{
   json_t *json = json_loads(text, 0, nullptr);
   AssertNotNull(json);
   return json;
}

/**
 * Test KPI configuration requests (JSON parsers, specific reasons of rejected requests, configuration document)
 */
void TestKpiConfigurationRequests()
{
   StartTest(L"KPI configuration requests - metering profile");
   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-config-facility");
   NetObjInsert(facility, true, false);
   shared_ptr<Facility> otherFacility = make_shared<Facility>(L"kpi-config-other-facility");
   NetObjInsert(otherFacility, true, false);
   KpiTestSession session(1, L"admin");
   StringBuffer errorText;

   json_t *request = Request("{\"state\":\"METERED\",\"expectedBindings\":0}");
   AssertEquals(SetKpiProfileRecordFromJson(*facility, L"eed.eit", request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Metered slot requires expected number of bindings");
   json_decref(request);

   request = Request("{\"state\":\"METERED\",\"expectedBindings\":2,\"summingLevel\":{\"class\":\"Node\"}}");
   AssertEquals(SetKpiProfileRecordFromJson(*facility, L"eed.eit", request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertTrue(errorText.startsWith(L"Invalid summing level"));
   json_decref(request);

   request = Request("{\"state\":\"BROKEN\"}");
   AssertEquals(SetKpiProfileRecordFromJson(*facility, L"eed.eit", request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertTrue(errorText.startsWith(L"Invalid or missing slot state"));
   json_decref(request);

   request = Request("{\"state\":\"ABSENT\"}");
   AssertEquals(SetKpiProfileRecordFromJson(*facility, L"eed.nuc_os", request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Slot is not configurable (unknown, context, deferred or retired slot)");
   json_decref(request);

   request = Request("{\"slot\":\"ignored\",\"state\":\"metered\",\"expectedBindings\":2,\"summingLevel\":{\"class\":\"PowerDomain\",\"domainType\":\"PDU\"},\"comments\":\"two PDUs\"}");
   AssertEquals(SetKpiProfileRecordFromJson(*facility, L"eed.eit", request, &session, &errorText), RCC_SUCCESS);
   json_decref(request);

   std::vector<MeteringProfileRecord> profile;
   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 1);
   AssertEquals(profile[0].slotTag, L"eed.eit");
   AssertEquals(profile[0].expectedBindings, 2);
   AssertEquals(profile[0].summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(profile[0].summingDomainType, static_cast<int32_t>(POWER_DOMAIN_PDU));
   AssertEquals(profile[0].comments, L"two PDUs");

   // Serialized record is accepted back
   json_t *json = MeteringProfileRecordToJson(profile[0]);
   MeteringProfileRecord parsed;
   AssertEquals(MeteringProfileRecordFromJson(json, L"eed.eit", &parsed, &errorText), RCC_SUCCESS);
   AssertEquals(parsed.summingDomainType, profile[0].summingDomainType);
   json_decref(json);

   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.win", &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Facility has no metering profile record for the slot");
   EndTest();

   StartTest(L"KPI configuration requests - declarations");
   request = Request("{\"key\":\"dcType\",\"effectiveFrom\":\"2026-01-01\",\"value\":\"colocation\"}");
   AssertEquals(SetKpiDeclarationFromJson(*facility, request, &session, &errorText), RCC_SUCCESS);
   json_decref(request);
   request = Request("{\"key\":\"noSuchKey\",\"value\":\"x\"}");
   AssertEquals(SetKpiDeclarationFromJson(*facility, request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Unknown declaration key");
   json_decref(request);
   request = Request("{\"key\":\"wasteHeatReuseReady\",\"value\":\"maybe\"}");
   AssertEquals(SetKpiDeclarationFromJson(*facility, request, &session, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Declared value does not match format of the key");
   json_decref(request);
   request = Request("{\"key\":\"dcType\",\"effectiveFrom\":\"20260101\",\"value\":\"x\"}");
   AssertEquals(SetKpiDeclarationFromJson(*facility, request, &session, &errorText), RCC_INVALID_ARGUMENT);
   json_decref(request);
   EndTest();

   StartTest(L"KPI configuration requests - proxy declarations");
   uint32_t id, newId;
   request = Request("{\"slot\":\"eed.win\",\"kind\":\"ADD\",\"dailyQuantity\":12.5,\"validFrom\":\"2026-02-01\",\"validTo\":null,\"justification\":\" garden tap \"}");
   AssertEquals(AddKpiProxyFromJson(*facility, request, &session, &id, &errorText), RCC_SUCCESS);
   json_decref(request);

   request = Request("{\"slot\":\"eed.win\",\"kind\":\"DEDUCT\",\"dailyQuantity\":1,\"validFrom\":\"2026-02-01\",\"justification\":\"x\"}");
   AssertEquals(AddKpiProxyFromJson(*facility, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Deduction is allowed only for slot that is metered in metering profile");
   json_decref(request);

   request = Request("{\"slot\":\"eed.win\",\"kind\":\"ADD\",\"dailyQuantity\":\"many\",\"validFrom\":\"2026-02-01\",\"justification\":\"x\"}");
   AssertEquals(AddKpiProxyFromJson(*facility, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Daily quantity is missing or is not a number");
   json_decref(request);

   request = Request("{\"dailyQuantity\":14,\"validFrom\":\"2026-02-01\",\"justification\":\"measured\"}");
   AssertEquals(SupersedeKpiProxyFromJson(*otherFacility, id, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Facility has no proxy declaration with given ID");
   AssertEquals(SupersedeKpiProxyFromJson(*facility, id, request, &session, &newId, &errorText), RCC_SUCCESS);
   AssertEquals(SupersedeKpiProxyFromJson(*facility, id, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Proxy declaration is already superseded");
   json_decref(request);

   request = Request("{\"lastDay\":\"2026-06-30\"}");
   uint32_t endedId;
   AssertEquals(EndKpiProxyFromJson(*facility, newId, request, &session, &endedId, &errorText), RCC_SUCCESS);
   json_decref(request);

   json_t *document = nullptr;
   AssertEquals(GetKpiConfigurationDocument(*facility, &document), RCC_SUCCESS);
   AssertEquals(json_array_size(json_object_get(document, "profile")), static_cast<size_t>(1));
   json_t *declarations = json_object_get(document, "declarations");
   AssertEquals(json_array_size(declarations), static_cast<size_t>(1));
   AssertEquals(json_string_value(json_object_get(json_array_get(declarations, 0), "effectiveFrom")), "2026-01-01");
   AssertTrue(json_is_false(json_object_get(json_array_get(declarations, 0), "frozen")));
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(declarations, 0), "createdBy"))), 1u);
   json_t *proxies = json_object_get(document, "proxies");
   AssertEquals(json_array_size(proxies), static_cast<size_t>(3));
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(proxies, 0), "supersededBy"))), newId);
   AssertEquals(json_string_value(json_object_get(json_array_get(proxies, 0), "justification")), "garden tap");
   AssertEquals(json_string_value(json_object_get(json_array_get(proxies, 2), "validTo")), "2026-06-30");
   AssertTrue(json_is_null(json_object_get(json_array_get(proxies, 2), "supersededBy")));
   json_decref(document);
   EndTest();

   StartTest(L"KPI configuration requests - computation");
   document = nullptr;
   AssertEquals(StartKpiComputation(facility, 20260101, 20260131, &session, &document, &errorText), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(errorText.cstr(), L"KPI engine does not process the facility (ENGINE_DISABLED)");
   AssertNull(document);
   AssertEquals(StartKpiRecomputation(facility, 20260101, 20260131, L"  ", &session, &document, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Reason is mandatory");
   EndTest();
}
