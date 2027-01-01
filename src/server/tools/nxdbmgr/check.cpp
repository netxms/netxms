/*
** nxdbmgr - NetXMS database manager
** Copyright (C) 2004-2026 Victor Kirhenshtein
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
** File: check.cpp
**
**/

#include "nxdbmgr.h"
#include <dci_table_creation.h>
#include <nxevent.h>
#include <algorithm>
#include <map>
#include <vector>

/**
 * libnxdb failed query count when the check transaction started
 */
static uint64_t s_failedQueriesAtStart = 0;

/**
 * Set by failures the libnxdb failed query counter does not see (table existence checks, table
 * list, module checks). IsDataTableExist() and GetDataCollectionTargets() are shared with other
 * nxdbmgr commands and set it there too; only the check reads it.
 */
static bool s_uncountedFailure = false;

/**
 * Any failed query or table lookup since the check started fails the check. On PostgreSQL a failed
 * statement poisons the transaction, and elsewhere a stage that lost a query works on incomplete data,
 * so a "no errors" result would be false.
 */
static bool IsCheckFailed()
{
   if (s_uncountedFailure)
      return true;
   LIBNXDB_PERF_COUNTERS counters;
   DBGetPerfCounters(&counters);
   return counters.failedQueries != s_failedQueriesAtStart;
}

/**
 * In fail on fix mode (option -E) the check stops at first error found
 */
static bool IsCheckStopped()
{
   return IsDBMgrFailOnFixMode() && (g_dbCheckErrors > 0);
}

/**
 * Check is aborted when it fails or stops: no further stage starts and the check transaction is rolled
 * back. The data tables stage runs outside the transaction (see CheckDatabase), so changes it has
 * already made stay.
 */
static bool IsCheckAborted()
{
   return IsCheckFailed() || IsCheckStopped();
}

/**
 * SQLSelect that issues nothing once the check is aborted
 */
static DB_RESULT CheckSelect(const wchar_t *query)
{
   return IsCheckAborted() ? nullptr : SQLSelect(query);
}

/**
 * SQLQuery that issues nothing once the check is aborted
 */
static bool CheckQuery(const wchar_t *query)
{
   return !IsCheckAborted() && SQLQuery(query);
}

/**
 * Check data tables for given object class
 */
static void CollectObjectIdentifiers(const TCHAR *className, IntegerArray<uint32_t> *list, bool skipTableCheck = false)
{
   // This function is used by upgrade procedures for different versions,
   // and not all data collection target classes exists in older versions
   // Silently skip missing tables here
   if (!skipTableCheck)
   {
      int rc = DBIsTableExist(g_dbHandle, className);
      if (rc == DBIsTableExist_Failure)
         s_uncountedFailure = true;
      if (rc != DBIsTableExist_Found)
         return;
   }

   TCHAR query[1024];
   _sntprintf(query, 1024, _T("SELECT id FROM %s"), className);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         list->add(DBGetFieldULong(hResult, i, 0));
      }
      DBFreeResult(hResult);
   }
}

/**
 * Get all data collection targets
 */
IntegerArray<uint32_t> GetDataCollectionTargets()
{
   IntegerArray<uint32_t> list(128, 128);
   CollectObjectIdentifiers(L"nodes", &list);
   CollectObjectIdentifiers(L"clusters", &list);
   CollectObjectIdentifiers(L"mobile_devices", &list);
   CollectObjectIdentifiers(L"access_points", &list);
   CollectObjectIdentifiers(L"chassis", &list);
   CollectObjectIdentifiers(L"racks", &list);
   CollectObjectIdentifiers(L"sensors", &list);
   CollectObjectIdentifiers(L"resources", &list);
   CollectObjectIdentifiers(L"cloud_domains", &list);
   CollectObjectIdentifiers(L"traffic_observers", &list);
   CollectObjectIdentifiers(L"observation_points", &list);
   CollectObjectIdentifiers(L"facilities", &list);
   CollectObjectIdentifiers(L"power_domains", &list);
   CollectObjectIdentifiers(L"cooling_zones", &list);
   CollectObjectIdentifiers(L"rooms", &list);
   CollectObjectIdentifiers(L"object_containers WHERE object_class=" AS_STRING(OBJECT_COLLECTOR) L" OR object_class=" AS_STRING(OBJECT_CIRCUIT), &list, true);
   return list;
}

/**
 * Check business service checks
 */
static void CheckBusinessServiceCheckBindings()
{
   StartStage(_T("Business service checks - service bindings"));
   DB_RESULT hResult = SQLSelect(_T("SELECT c.id, c.service_id FROM business_service_checks c ")
                           _T("LEFT OUTER JOIN business_services s ON s.id = c.service_id ")
                           _T("LEFT OUTER JOIN business_service_prototypes p ON p.id = c.service_id ")
                           _T("WHERE s.id IS NULL AND p.id IS NULL"));
   if (hResult != nullptr)
   {
      int numChecks = DBGetNumRows(hResult);
      SetStageWorkTotal(numChecks);
      for(int i = 0; i < numChecks; i++)
      {
         g_dbCheckErrors++;
         uint32_t checkId = DBGetFieldULong(hResult, i, 0);
         if (GetYesNoEx(_T("Business service check %u refers to non-existing business service %u. Fix it?"),
                        checkId, DBGetFieldULong(hResult, i, 1)))
         {
            TCHAR query[1024];
            _sntprintf(query, 1024, _T("DELETE FROM business_service_checks WHERE id=%u"), checkId);
            if (SQLQuery(query))
               g_dbCheckFixes++;
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check business service tickets
 */
static void CheckBusinessServiceTicketServiceBindings()
{
   StartStage(_T("Business service tickets - service bindings"));

   IntegerArray<uint32_t> businessServices(64, 64);
   CollectObjectIdentifiers(_T("business_services"), &businessServices);

   DB_RESULT hResult = SQLSelect(_T("SELECT ticket_id,service_id,original_service_id,close_timestamp FROM business_service_tickets"));
   if (hResult != nullptr)
   {
      int numTickets = DBGetNumRows(hResult);
      SetStageWorkTotal(numTickets * 2);

      // Tickets of deleted business service are deleted
      for(int i = 0; i < numTickets; i++)
      {
         uint32_t serviceId = DBGetFieldULong(hResult, i, 1);
         if (!businessServices.contains(serviceId))
         {
            g_dbCheckErrors++;
            uint32_t ticketId = DBGetFieldULong(hResult, i, 0);
            if (GetYesNoEx(_T("Business service ticket %u refers to non-existing business service %u. Delete it?"), ticketId, serviceId))
            {
               if (DBMgrExecuteQueryOnObject(ticketId, _T("DELETE FROM business_service_tickets WHERE ticket_id=?")))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }

      // Open tickets of existing business service with deleted original business service are closed
      ResetBulkYesNo();
      for(int i = 0; i < numTickets; i++)
      {
         uint32_t originalServiceId = DBGetFieldULong(hResult, i, 2);
         if (businessServices.contains(DBGetFieldULong(hResult, i, 1)) && (originalServiceId != 0) &&
             !businessServices.contains(originalServiceId) && (DBGetFieldULong(hResult, i, 3) == 0))
         {
            g_dbCheckErrors++;
            uint32_t ticketId = DBGetFieldULong(hResult, i, 0);
            if (GetYesNoEx(_T("Open business service ticket %u refers to non-existing original business service %u. Close it?"), ticketId, originalServiceId))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("UPDATE business_service_tickets SET close_timestamp=%u WHERE ticket_id=%u"), static_cast<uint32_t>(time(nullptr)), ticketId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check business service tickets
 */
static void CheckBusinessServiceTicketCheckBindings()
{
   StartStage(_T("Business service tickets - check bindings"));

   IntegerArray<uint32_t> businessServiceChecks(64, 64);
   CollectObjectIdentifiers(_T("business_service_checks"), &businessServiceChecks);

   DB_RESULT hResult = SQLSelect(_T("SELECT ticket_id,check_id FROM business_service_tickets"));
   if (hResult != nullptr)
   {
      int numTickets = DBGetNumRows(hResult);
      SetStageWorkTotal(numTickets);
      for(int i = 0; i < numTickets; i++)
      {
         uint32_t checkId = DBGetFieldULong(hResult, i, 1);
         if (!businessServiceChecks.contains(checkId))
         {
            g_dbCheckErrors++;
            uint32_t ticketId = DBGetFieldULong(hResult, i, 0);
            if (GetYesNoEx(_T("Business service ticket %u refers to non-existing business service check %u. Fix it?"), ticketId, checkId))
            {
               if (DBMgrExecuteQueryOnObject(ticketId, _T("DELETE FROM business_service_tickets WHERE ticket_id=?")))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check business service tickets
 */
static void CheckBusinessServiceTicketHierarchy()
{
   StartStage(_T("Business service tickets - hierarchy"));
   BulkAnswer deleteAnswer, closeAnswer;

   DB_RESULT hResult = SQLSelect(_T("SELECT ticket_id,original_ticket_id,close_timestamp FROM business_service_tickets"));
   if (hResult != nullptr)
   {
      int numTickets = DBGetNumRows(hResult);
      SetStageWorkTotal(numTickets);
      for(int i = 0; i < numTickets; i++)
      {
         uint32_t originalTicketId = DBGetFieldULong(hResult, i, 1);
         if (originalTicketId == 0)
         {
            UpdateStageProgress(1);
            continue;
         }

         TCHAR query[512];
         _sntprintf(query, 512, _T("SELECT close_timestamp FROM business_service_tickets WHERE ticket_id=%u"), originalTicketId);
         DB_RESULT originalTicketResult = SQLSelect(query);
         if (originalTicketResult != nullptr)
         {
            if (DBGetNumRows(originalTicketResult) == 0)
            {
               g_dbCheckErrors++;
               uint32_t ticketId = DBGetFieldULong(hResult, i, 0);
               if (GetYesNoEx(deleteAnswer, _T("Business service ticket %u refers to non-existing parent business service ticket %u as original ticket. Fix it?"), ticketId, originalTicketId))
               {
                  if (DBMgrExecuteQueryOnObject(ticketId, _T("DELETE FROM business_service_tickets WHERE ticket_id=?")))
                     g_dbCheckFixes++;
               }
            }
            else if (DBGetFieldULong(hResult, i, 2) == 0 && DBGetFieldULong(originalTicketResult, 0, 0) != 0)
            {
               g_dbCheckErrors++;
               uint32_t ticketId = DBGetFieldULong(hResult, i, 0);
               if (GetYesNoEx(closeAnswer, _T("Opened business service ticket %u refers to closed parent business service ticket %u. Fix it?"), ticketId, originalTicketId))
               {
                  _sntprintf(query, 512, _T("UPDATE business_service_tickets SET close_timestamp=%d WHERE ticket_id=%d"), DBGetFieldULong(originalTicketResult, 0, 0), ticketId);
                  if (SQLQuery(query))
                     g_dbCheckFixes++;
               }
            }

            DBFreeResult(originalTicketResult);
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Update business service check status
 */
static void CheckBusinessServiceCheckState()
{
   StartStage(_T("Business service checks - state"));

   DB_RESULT ticketResult = SQLSelect(_T("SELECT ticket_id FROM business_service_tickets WHERE close_timestamp<>0"));
   if (ticketResult != nullptr)
   {
      int numTickets = DBGetNumRows(ticketResult);
      SetStageWorkTotal(numTickets);
      for(int i = 0; i < numTickets; i++)
      {
         uint32_t ticketId = DBGetFieldULong(ticketResult, i, 0);
         TCHAR query[512];
         _sntprintf(query, 512, _T("SELECT id FROM business_service_checks WHERE current_ticket=%u"), ticketId);
         DB_RESULT checkResult = SQLSelect(query);
         if (checkResult != nullptr)
         {
            if (DBGetNumRows(checkResult) > 0)
            {
               g_dbCheckErrors++;
               uint32_t checkId = DBGetFieldULong(checkResult, 0, 0);
               if (GetYesNoEx(_T("Business service check %u refers to closed business service ticket %u. Fix it?"), checkId, ticketId))
               {
                  if (DBMgrExecuteQueryOnObject(checkId, _T("UPDATE business_service_checks SET current_ticket=0,status=0 WHERE id=?")))
                     g_dbCheckFixes++;
               }
            }
            DBFreeResult(checkResult);
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(ticketResult);
   }
   EndStage();
}

/**
 * Check business service downtime
 */
static void CheckBusinessServiceDowntime()
{
   StartStage(_T("Business service downtime"));
   DB_RESULT businessServices = SQLSelect(_T("SELECT id FROM business_services s INNER JOIN business_service_downtime d ON s.id=d.service_id WHERE to_timestamp=0"));
   if (businessServices != nullptr)
   {
      int numServices = DBGetNumRows(businessServices);

      TCHAR query[1024];
      SetStageWorkTotal(numServices);
      for(int i = 0; i < numServices; i++)
      {
         uint32_t serviceId = DBGetFieldULong(businessServices, i, 0);
         _sntprintf(query, 1024, _T("SELECT count(*) FROM business_service_tickets WHERE service_id=%u AND close_timestamp=0"), serviceId);
         DB_RESULT result = SQLSelect(query);
         if (result != nullptr)
         {
            if (DBGetFieldLong(result, 0, 0) == 0)
            {
               g_dbCheckErrors++;
               if (GetYesNoEx(_T("Business service %u has no opened tickets and active downtime. Fix it?"), serviceId))
               {
                  _sntprintf(query, 1024, _T("UPDATE business_service_downtime SET to_timestamp=%u WHERE service_id=%u AND to_timestamp=0"),
                              static_cast<uint32_t>(time(nullptr)), serviceId);
                  if (SQLQuery(query))
                     g_dbCheckFixes++;
               }
            }
            DBFreeResult(result);
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(businessServices);
   }
   EndStage();
}

/**
 * Check that given node is inside at least one container or cluster
 */
static bool NodeInContainer(uint32_t id)
{
   bool result = false;

   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT container_id FROM container_members WHERE object_id=%d"), id);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      result = (DBGetNumRows(hResult) > 0);
      DBFreeResult(hResult);
   }

	if (!result)
	{
		_sntprintf(query, 256, _T("SELECT cluster_id FROM cluster_members WHERE node_id=%d"), id);
		hResult = SQLSelect(query);
		if (hResult != NULL)
		{
			result = (DBGetNumRows(hResult) > 0);
			DBFreeResult(hResult);
		}
	}

   return result;
}

/**
 * Find subnet for unlinked node
 */
static bool FindSubnetForNode(uint32_t id, const TCHAR *name)
{
	bool success = false;

	// Read list of interfaces of given node
   TCHAR query[256];
	_sntprintf(query, 256, _T("SELECT l.ip_addr,l.ip_netmask FROM interfaces i INNER JOIN interface_address_list l ON l.iface_id = i.id WHERE node_id=%u"), id);
	DB_RESULT hResult = SQLSelect(query);
	if (hResult != nullptr)
	{
		int count = DBGetNumRows(hResult);
		for(int i = 0; i < count; i++)
		{
			InetAddress addr = DBGetFieldInetAddr(hResult, i, 0);
         addr.setMaskBits(DBGetFieldLong(hResult, i, 1));
         InetAddress subnet = addr.getSubnetAddress();

         TCHAR buffer[32];
         _sntprintf(query, 256, _T("SELECT id FROM subnets WHERE ip_addr='%s'"), subnet.toString(buffer));
			DB_RESULT hResult2 = SQLSelect(query);
			if (hResult2 != nullptr)
			{
				if (DBGetNumRows(hResult2) > 0)
				{
					uint32_t subnetId = DBGetFieldULong(hResult2, 0, 0);
					g_dbCheckErrors++;
					if (GetYesNoEx(_T("Unlinked node object %d (\"%s\") can be linked to subnet %d (%s). Link?"), id, name, subnetId, buffer))
					{
						_sntprintf(query, 256, _T("INSERT INTO nsmap (subnet_id,node_id) VALUES (%d,%d)"), subnetId, id);
						if (SQLQuery(query))
						{
							success = true;
							g_dbCheckFixes++;
			            DBFreeResult(hResult2);
							break;
						}
						else
						{
							// Node remains unlinked, so error count will be
							// incremented again by node deletion code or next iteration
							g_dbCheckErrors--;
						}
					}
					else
					{
						// Node remains unlinked, so error count will be
						// incremented again by node deletion code
						g_dbCheckErrors--;
					}
				}
				DBFreeResult(hResult2);
			}
		}
		DBFreeResult(hResult);
	}
	return success;
}

/**
 * Object classes stored in object_containers that also have a row in their own table
 */
static const struct
{
   int objectClass;
   const wchar_t *table;
} s_containerExtensionTables[] =
{
   { OBJECT_BUSINESSSERVICEPROTO, L"business_service_prototypes" },
   { OBJECT_DASHBOARD, L"dashboards" },
   { OBJECT_DASHBOARDTEMPLATE, L"dashboard_templates" },
   { OBJECT_BUSINESSSERVICE, L"business_services" },
   { OBJECT_RACK, L"racks" },
   { OBJECT_FACILITY, L"facilities" },
   { OBJECT_POWERDOMAIN, L"power_domains" },
   { OBJECT_COOLINGZONE, L"cooling_zones" },
   { OBJECT_ROOM, L"rooms" },
   { OBJECT_WIRELESSDOMAIN, L"wireless_domains" }
};

/**
 * Check missing object properties
 */
static void CheckMissingObjectProperties(const wchar_t *table, const wchar_t *className, uint32_t builtinObjectId)
{
   StringBuffer select(L"SELECT o.id FROM ");
   select.append(table).append(L" o LEFT OUTER JOIN object_properties p ON p.object_id = o.id WHERE p.name IS NULL");
   if (!wcscmp(table, L"object_containers"))
   {
      // An object with its own extension table row is covered under that table's class name
      for(size_t i = 0; i < sizeof(s_containerExtensionTables) / sizeof(s_containerExtensionTables[0]); i++)
      {
         select.append(L" AND NOT (o.object_class=").append(s_containerExtensionTables[i].objectClass)
               .append(L" AND EXISTS (SELECT 1 FROM ").append(s_containerExtensionTables[i].table).append(L" e WHERE e.id=o.id))");
      }
   }
   DB_RESULT hResult = CheckSelect(select);
   if (hResult == nullptr)
      return;

   wchar_t query[1024];

   int count = DBGetNumRows(hResult);
   for(int i = 0; (i < count) && !IsCheckAborted(); i++)
   {
      uint32_t id = DBGetFieldULong(hResult, i, 0);
      if (id == builtinObjectId)
         continue;
      g_dbCheckErrors++;
      if (GetYesNoEx(_T("Missing %s object %d properties. Create?"), className, id))
      {
         uuid_t guid;
         _uuid_generate(guid);

         TCHAR guidText[128];
         _sntprintf(query, 1024,
               _T("INSERT INTO object_properties (object_id,guid,name,")
               _T("status,is_deleted,is_hidden,inherit_access_rights,")
               _T("last_modified,status_calc_alg,status_prop_alg,")
               _T("status_fixed_val,status_shift,status_translation,")
               _T("status_single_threshold,status_thresholds,location_type,")
               _T("latitude,longitude,location_accuracy,location_timestamp,")
               _T("map_image,drilldown_object_id,state_before_maint,maint_event_id,flags,")
               _T("state,category,creation_time,maint_initiator,asset_id) VALUES ")
               _T("(%u,'%s','lost_%s_%u',5,0,0,1,") TIME_T_FMT _T(",0,0,0,0,0,0,'00000000',0,")
               _T("'0.000000','0.000000',0,0,'00000000-0000-0000-0000-000000000000',0,'0',0,0,")
               _T("0,0,") TIME_T_FMT _T(",0,0)"),
               id, _uuid_to_string(guid, guidText), className, id,
               TIME_T_FCAST(time(nullptr)), TIME_T_FCAST(time(nullptr)));
         if (CheckQuery(query))
            g_dbCheckFixes++;
      }
   }
   DBFreeResult(hResult);
}

/**
 * Object class table of the loader (objects.cpp)
 */
struct ObjectClassTable
{
   const wchar_t *table;
   const wchar_t *className;
   uint32_t builtinId;     // built-in object of this class that has no properties row, 0 if none
};

/**
 * Class tables in loader order. Business services and prototypes are loaded from object_containers
 * (OBJECT_BUSINESSSERVICE and OBJECT_BUSINESSSERVICEPROTO), their own tables are extensions covered by s_containerExtensionTables.
 */
static const ObjectClassTable s_objectClassTables[] =
{
   { L"zones", L"zone", 4 },
   { L"conditions", L"condition", 0 },
   { L"subnets", L"subnet", 0 },
   { L"racks", L"rack", 0 },
   { L"chassis", L"chassis", 0 },
   { L"mobile_devices", L"mobile device", 0 },
   { L"sensors", L"sensor", 0 },
   { L"cloud_domains", L"cloud domain", 0 },
   { L"resources", L"resource", 0 },
   { L"traffic_observers", L"traffic observer", 0 },
   { L"observation_points", L"observation point", 0 },
   { L"nodes", L"node", 0 },
   { L"access_points", L"access point", 0 },
   { L"interfaces", L"interface", 0 },
   { L"network_services", L"network service", 0 },
   { L"vpn_connectors", L"VPN connector", 0 },
   { L"clusters", L"cluster", 0 },
   { L"facilities", L"facility", 0 },
   { L"power_domains", L"power domain", 0 },
   { L"cooling_zones", L"cooling zone", 0 },
   { L"rooms", L"room", 0 },
   { L"assets", L"asset", 0 },
   { L"templates", L"template", 0 },
   { L"network_maps", L"network map", 0 },
   { L"dashboards", L"dashboard", 0 },
   { L"dashboard_templates", L"dashboard template", 0 },
   { L"business_services", L"business service", 0 },
   { L"business_service_prototypes", L"business service prototype", 0 },
   { L"wireless_domains", L"wireless domain", 0 },
   { L"object_containers", L"container", 0 }
};

/**
 * Built-in objects valid as references even without a properties row in older databases
 */
static const uint32_t s_builtinObjectIds[] =
{
   BUILTIN_OID_NETWORK,
   BUILTIN_OID_SERVICEROOT,
   BUILTIN_OID_TEMPLATEROOT,
   BUILTIN_OID_ZONE0,
   BUILTIN_OID_ASSETROOT,
   BUILTIN_OID_NETWORKMAPROOT,
   BUILTIN_OID_DASHBOARDROOT,
   BUILTIN_OID_BUSINESSSERVICEROOT
};

/**
 * Check if object ID belongs to a built-in object
 */
static bool IsBuiltinObjectId(uint32_t id)
{
   for(size_t i = 0; i < sizeof(s_builtinObjectIds) / sizeof(uint32_t); i++)
      if (s_builtinObjectIds[i] == id)
         return true;
   return false;
}

/**
 * Build a union over all class tables, optionally including table names and their order
 */
static StringBuffer BuildClassTableUnion(bool withTableName)
{
   StringBuffer sb(L"(");
   for(size_t i = 0; i < sizeof(s_objectClassTables) / sizeof(ObjectClassTable); i++)
   {
      if (i > 0)
         sb.append(L" UNION ALL ");
      sb.append(L"SELECT id");
      if (withTableName)
         sb.append(L",'").append(s_objectClassTables[i].table).append(L"' AS t,").append(static_cast<uint32_t>(i)).append(L" AS table_order");
      sb.append(L" FROM ").append(s_objectClassTables[i].table);
   }
   sb.append(L")");
   return sb;
}

/**
 * Every row of every class table must have an object_properties row
 */
static void CheckObjectClassCoverage()
{
   StartStage(L"Object class coverage", sizeof(s_objectClassTables) / sizeof(ObjectClassTable));
   for(size_t i = 0; (i < sizeof(s_objectClassTables) / sizeof(ObjectClassTable)) && !IsCheckAborted(); i++)
   {
      const ObjectClassTable& c = s_objectClassTables[i];
      ResetBulkYesNo();
      CheckMissingObjectProperties(c.table, c.className, c.builtinId);
      UpdateStageProgress(1);
   }
   EndStage();
}

/**
 * Properties rows without a row in any class table. Report only: a module may own the object class.
 */
static void CheckGhostObjectProperties()
{
   StartStage(L"Object properties without object");
   StringBuffer query(L"SELECT p.object_id,p.name FROM object_properties p LEFT OUTER JOIN ");
   query.append(BuildClassTableUnion(false)).append(L" u ON u.id=p.object_id WHERE u.id IS NULL ORDER BY p.object_id");
   DB_RESULT hResult = CheckSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         if (IsBuiltinObjectId(id))
            continue;
         g_dbCheckErrors++;
         wchar_t name[MAX_OBJECT_NAME];
         WriteToTerminalEx(L"\nObject properties [%u] (\"%s\") have no object of any known class\n", id, DBGetField(hResult, i, 1, name, MAX_OBJECT_NAME));
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Same ID in two class tables. An object_containers row next to the matching extension table is
 * one object, anything else is a duplicate. Report only.
 */
static void CheckDuplicateObjectIds()
{
   StartStage(L"Duplicate object IDs");
   StringBuffer query(L"SELECT u.id,u.t,c.object_class FROM ");
   query.append(BuildClassTableUnion(true))
        .append(L" u LEFT OUTER JOIN object_containers c ON c.id=u.id WHERE u.id IN (SELECT d.id FROM ")
        .append(BuildClassTableUnion(false)).append(L" d GROUP BY d.id HAVING count(*) > 1) ORDER BY u.id,u.table_order");
   DB_RESULT hResult = CheckSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); )
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         StringList tables;
         int containerClass = -1;
         do
         {
            wchar_t *table = DBGetField(hResult, i, 1, nullptr, 0);
            if (!wcscmp(table, L"object_containers"))
               containerClass = DBGetFieldLong(hResult, i, 2);
            tables.addPreallocated(table);
            i++;
         }
         while((i < count) && (DBGetFieldULong(hResult, i, 0) == id));

         bool extension = false;
         if ((tables.size() == 2) && (containerClass != -1))
         {
            for(size_t j = 0; j < sizeof(s_containerExtensionTables) / sizeof(s_containerExtensionTables[0]); j++)
               if ((s_containerExtensionTables[j].objectClass == containerClass) && tables.contains(s_containerExtensionTables[j].table))
                  extension = true;
         }
         if (extension)
            continue;

         g_dbCheckErrors++;
         StringBuffer list;
         for(int j = 0; j < tables.size(); j++)
         {
            if (j > 0)
               list.append(L", ");
            list.append(tables.get(j));
            if ((containerClass != -1) && !wcscmp(tables.get(j), L"object_containers"))
               list.append(L" (class ").append(containerClass).append(L")");
         }
         WriteToTerminalEx(L"\nObject ID %u is used by %s\n", id, list.cstr());
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Format the IDs returned by a single-column query as "a, b, c"
 */
static bool ListIds(const wchar_t *query, StringBuffer *list)
{
   DB_RESULT hResult = CheckSelect(query);
   if (hResult == nullptr)
      return false;
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      if (i > 0)
         list->append(L", ");
      list->append(DBGetFieldULong(hResult, i, 0));
   }
   DBFreeResult(hResult);
   return true;
}

/**
 * Same GUID on more than one object. Report only.
 */
static void CheckDuplicateObjectGuids()
{
   StartStage(L"Duplicate object GUIDs");
   DB_RESULT hResult = CheckSelect(L"SELECT guid FROM object_properties GROUP BY guid HAVING count(*) > 1 ORDER BY guid");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         wchar_t guid[64];
         DBGetField(hResult, i, 0, guid, 64);
         StringBuffer query(L"SELECT object_id FROM object_properties WHERE guid=");
         query.append(DBPrepareString(g_dbHandle, guid)).append(L" ORDER BY object_id");
         StringBuffer ids;
         if (!ListIds(query, &ids))
            break;
         g_dbCheckErrors++;
         WriteToTerminalEx(L"\nObject GUID %s is shared by objects %s\n", guid, ids.cstr());
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Container membership cycles. Report only: which membership to break is the operator's call.
 * Every strongly connected component of the membership graph with more than one object, or with a
 * self-membership, is one finding listing all its objects and all memberships between them, so
 * overlapping cycles are shown completely in one run. Enumerating elementary cycles individually
 * would be exponential; Tarjan's algorithm is linear.
 */
static void CheckContainerCycles()
{
   StartStage(L"Container membership cycles");
   DB_RESULT hResult = CheckSelect(L"SELECT container_id,object_id FROM container_members ORDER BY container_id,object_id");
   if (hResult == nullptr)
   {
      EndStage();
      return;
   }

   std::map<uint32_t, std::vector<uint32_t>> members;
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
      members[DBGetFieldULong(hResult, i, 0)].push_back(DBGetFieldULong(hResult, i, 1));
   DBFreeResult(hResult);

   struct NodeState
   {
      int index;
      int lowlink;
      bool onStack;
   };
   std::map<uint32_t, NodeState> state;
   std::vector<uint32_t> stack;
   int nextIndex = 0;

   struct Frame
   {
      uint32_t id;
      size_t next;
   };
   std::vector<Frame> path;

   for(auto root = members.begin(); root != members.end(); ++root)
   {
      if (state.find(root->first) != state.end())
         continue;
      state[root->first] = { nextIndex, nextIndex, true };
      nextIndex++;
      stack.push_back(root->first);
      path.push_back({ root->first, 0 });
      while(!path.empty())
      {
         Frame& frame = path.back();
         auto it = members.find(frame.id);
         if ((it != members.end()) && (frame.next < it->second.size()))
         {
            uint32_t member = it->second[frame.next++];
            auto ms = state.find(member);
            if (ms == state.end())
            {
               state[member] = { nextIndex, nextIndex, true };
               nextIndex++;
               stack.push_back(member);
               path.push_back({ member, 0 });
            }
            else if (ms->second.onStack)
            {
               NodeState& fs = state[frame.id];
               if (ms->second.index < fs.lowlink)
                  fs.lowlink = ms->second.index;
            }
            continue;
         }

         uint32_t id = frame.id;
         path.pop_back();
         NodeState& ns = state[id];
         if (!path.empty())
         {
            NodeState& parent = state[path.back().id];
            if (ns.lowlink < parent.lowlink)
               parent.lowlink = ns.lowlink;
         }
         if (ns.lowlink != ns.index)
            continue;

         // id is the root of a strongly connected component
         std::vector<uint32_t> component;
         uint32_t member;
         do
         {
            member = stack.back();
            stack.pop_back();
            state[member].onStack = false;
            component.push_back(member);
         } while(member != id);

         bool selfLoop = false;
         if (component.size() == 1)
         {
            auto edges = members.find(id);
            if (edges != members.end())
               for(size_t j = 0; j < edges->second.size(); j++)
                  if (edges->second[j] == id)
                     selfLoop = true;
         }
         if ((component.size() < 2) && !selfLoop)
            continue;

         std::sort(component.begin(), component.end());
         g_dbCheckErrors++;
         StringBuffer objects, memberships;
         for(size_t j = 0; j < component.size(); j++)
         {
            if (j > 0)
               objects.append(L", ");
            objects.append(component[j]);
            auto edges = members.find(component[j]);
            if (edges == members.end())
               continue;
            for(size_t k = 0; k < edges->second.size(); k++)
            {
               if (!std::binary_search(component.begin(), component.end(), edges->second[k]))
                  continue;
               if (!memberships.isEmpty())
                  memberships.append(L", ");
               memberships.append(component[j]).append(L" -> ").append(edges->second[k]);
            }
         }
         WriteToTerminalEx(L"\nContainer membership cycle among objects %s (%s)\n", objects.cstr(), memberships.cstr());
      }
   }
   EndStage();
}

/**
 * Read IDs of nodes linked to given subnet
 */
static bool ReadSubnetNodes(uint32_t subnetId, IntegerArray<uint32_t> *nodes)
{
   DB_RESULT hResult = CheckSelect(StringBuffer(L"SELECT node_id FROM nsmap WHERE subnet_id=").append(subnetId));
   if (hResult == nullptr)
      return false;
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
      nodes->add(DBGetFieldULong(hResult, i, 0));
   DBFreeResult(hResult);
   return true;
}

/**
 * Move node links of duplicate subnets to the kept subnet and mark duplicates as deleted. The server
 * removes subnet objects marked as deleted together with all their data when it saves objects.
 */
static bool MergeDuplicateSubnets(uint32_t keptId, const IntegerArray<uint32_t>& subnets)
{
   IntegerArray<uint32_t> linkedNodes;
   if (!ReadSubnetNodes(keptId, &linkedNodes))
      return false;

   for(int i = 0; i < subnets.size(); i++)
   {
      uint32_t subnetId = subnets.get(i);
      if (subnetId == keptId)
         continue;

      IntegerArray<uint32_t> nodes;
      if (!ReadSubnetNodes(subnetId, &nodes))
         return false;
      for(int j = 0; j < nodes.size(); j++)
      {
         uint32_t nodeId = nodes.get(j);
         if (linkedNodes.contains(nodeId))
            continue;
         if (!CheckQuery(StringBuffer(L"INSERT INTO nsmap (subnet_id,node_id) VALUES (").append(keptId).append(L",").append(nodeId).append(L")")))
            return false;
         linkedNodes.add(nodeId);
      }

      if (!CheckQuery(StringBuffer(L"DELETE FROM nsmap WHERE subnet_id=").append(subnetId)) ||
          !CheckQuery(StringBuffer(L"UPDATE object_properties SET is_deleted=1 WHERE object_id=").append(subnetId)))
         return false;
   }
   return true;
}

/**
 * Same subnet address and mask more than once in a zone. The same address with another mask is a
 * different subnet, and subnets already marked as deleted are not counted. The server indexes subnets
 * by address, so it uses only one of the duplicates and never deletes the others when they become
 * empty. The fix keeps the manually created subnet (the one with lowest ID if there is no such subnet
 * or more than one), moves node links of the other subnets to it and marks the other subnets as deleted.
 */
static void CheckDuplicateSubnets()
{
   StartStage(L"Duplicate subnets");
   DB_RESULT hResult = CheckSelect(L"SELECT s.ip_addr,s.ip_netmask,s.zone_guid FROM subnets s INNER JOIN object_properties p ON p.object_id=s.id WHERE p.is_deleted=0 GROUP BY s.ip_addr,s.ip_netmask,s.zone_guid HAVING count(*) > 1 ORDER BY s.zone_guid,s.ip_addr,s.ip_netmask");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         wchar_t addr[64];
         DBGetField(hResult, i, 0, addr, 64);
         int maskBits = DBGetFieldLong(hResult, i, 1);
         uint32_t zoneUIN = DBGetFieldULong(hResult, i, 2);

         StringBuffer query(L"SELECT s.id,p.flags FROM subnets s INNER JOIN object_properties p ON p.object_id=s.id WHERE p.is_deleted=0 AND s.ip_addr=");
         query.append(DBPrepareString(g_dbHandle, addr)).append(L" AND s.ip_netmask=").append(maskBits).append(L" AND s.zone_guid=").append(zoneUIN).append(L" ORDER BY s.id");
         DB_RESULT hSubnets = CheckSelect(query);
         if (hSubnets == nullptr)
            break;
         IntegerArray<uint32_t> subnets;
         StringBuffer ids;
         uint32_t keptId = 0;
         int numSubnets = DBGetNumRows(hSubnets);
         for(int j = 0; j < numSubnets; j++)
         {
            uint32_t id = DBGetFieldULong(hSubnets, j, 0);
            if ((keptId == 0) && (DBGetFieldULong(hSubnets, j, 1) & SF_MANUALLY_CREATED))
               keptId = id;
            subnets.add(id);
            if (j > 0)
               ids.append(L", ");
            ids.append(id);
         }
         DBFreeResult(hSubnets);
         if (keptId == 0)
            keptId = subnets.get(0);

         g_dbCheckErrors++;
         if (GetYesNoEx(L"Subnet %s/%d in zone %u is defined by objects %s. Move node links to subnet [%u] and mark other subnet objects as deleted?",
                  addr, maskBits, zoneUIN, ids.cstr(), keptId))
         {
            if (MergeDuplicateSubnets(keptId, subnets))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check node objects. Unlinked nodes are first offered for linking to a subnet, and only nodes that remain
 * unlinked are offered for deletion in a separate pass, so a bulk answer to one kind of prompt does not answer the other.
 */
static void CheckNodes()
{
   StartStage(_T("Node to subnet bindings"));
   DB_RESULT hResult = SQLSelect(_T("SELECT n.id,p.name FROM nodes n INNER JOIN object_properties p ON p.object_id = n.id WHERE p.is_deleted=0"));
   int count = DBGetNumRows(hResult);
   SetStageWorkTotal(count);
   IntegerArray<int> unlinkedNodes;  // Row numbers of nodes that remain unlinked
   for(int i = 0; (i < count) && !IsCheckAborted(); i++)
   {
      uint32_t nodeId = DBGetFieldULong(hResult, i, 0);

      DB_RESULT hResult2 = SQLSelect(StringBuffer(_T("SELECT subnet_id FROM nsmap WHERE node_id=")).append(nodeId));
      if (hResult2 != nullptr)
      {
         if ((DBGetNumRows(hResult2) == 0) && (!NodeInContainer(nodeId)))
         {
            TCHAR nodeName[MAX_OBJECT_NAME];
            DBGetField(hResult, i, 1, nodeName, MAX_OBJECT_NAME);
            if (!FindSubnetForNode(nodeId, nodeName))
               unlinkedNodes.add(i);
         }
         DBFreeResult(hResult2);
      }
      UpdateStageProgress(1);
   }

   // A failed query in the linking pass could make a linked node look unlinked
   if (!IsCheckAborted())
   {
      ResetBulkYesNo();
      for(int i = 0; i < unlinkedNodes.size(); i++)
      {
         int row = unlinkedNodes.get(i);
         uint32_t nodeId = DBGetFieldULong(hResult, row, 0);
         TCHAR nodeName[MAX_OBJECT_NAME];
         DBGetField(hResult, row, 1, nodeName, MAX_OBJECT_NAME);
         g_dbCheckErrors++;
         if (GetYesNoEx(_T("Unlinked node object \"%s\" [%u]. Delete it?"), nodeName, nodeId))
         {
            bool success = SQLQuery(StringBuffer(_T("DELETE FROM nodes WHERE id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM acl WHERE object_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM icmp_statistics WHERE object_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM icmp_target_address_list WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM software_inventory WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM hardware_inventory WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(L"DELETE FROM object_firmware WHERE object_id=").append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM node_components WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM ospf_areas WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM ospf_neighbors WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(L"DELETE FROM link_layer_observations WHERE node_id=").append(nodeId));
            success = success && SQLQuery(StringBuffer(L"DELETE FROM link_layer_neighbors WHERE node_id=").append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM node_snmp_agents WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM agent_config_cache WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM device_configs WHERE node_id=")).append(nodeId));
            success = success && SQLQuery(StringBuffer(_T("DELETE FROM radios WHERE owner_id=")).append(nodeId));
            if (success && SQLQuery(StringBuffer(_T("DELETE FROM object_properties WHERE object_id=")).append(nodeId)))
               g_dbCheckFixes++;
         }
      }
   }
   DBFreeResult(hResult);
   EndStage();
}

/**
 * Check node component objects
 */
static void CheckComponents(const TCHAR *pszDisplayName, const TCHAR *pszTable)
{
   TCHAR stageName[256];
   _sntprintf(stageName, 256, _T("%s bindings"), pszDisplayName);
   StartStage(stageName);

   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT id,node_id FROM %s"), pszTable);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t objectId = DBGetFieldULong(hResult, i, 0);

         // Check if referred node exists
         _sntprintf(query, 256, _T("SELECT name FROM object_properties WHERE object_id=%u AND is_deleted=0"), DBGetFieldULong(hResult, i, 1));
         DB_RESULT hResult2 = SQLSelect(query);
         if (hResult2 != nullptr)
         {
            if (DBGetNumRows(hResult2) == 0)
            {
               g_dbCheckErrors++;
               TCHAR objectName[MAX_OBJECT_NAME];
               if (GetYesNoEx(_T("Unlinked %s object \"%s\" [%u]. Delete it?"), pszDisplayName, DBMgrGetObjectName(objectId, objectName), objectId))
               {
                  _sntprintf(query, 256, _T("DELETE FROM %s WHERE id=%u"), pszTable, objectId);
                  if (SQLQuery(query))
                  {
                     _sntprintf(query, 256, _T("DELETE FROM object_properties WHERE object_id=%u"), objectId);
                     SQLQuery(query);
                     g_dbCheckFixes++;
                  }
               }
            }
            DBFreeResult(hResult2);
         }
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check common object properties
 */
static void CheckObjectProperties()
{
   StartStage(_T("Object properties"));
   DB_RESULT hResult = SQLSelect(_T("SELECT object_id,name,last_modified FROM object_properties"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t objectId = DBGetFieldULong(hResult, i, 0);

         // Check last change time
         if (DBGetFieldULong(hResult, i, 2) == 0)
         {
            g_dbCheckErrors++;
            TCHAR objectName[MAX_OBJECT_NAME];
            if (GetYesNoEx(_T("Object %d [%s] has invalid timestamp. Fix it?"),
				                objectId, DBGetField(hResult, i, 1, objectName, MAX_OBJECT_NAME)))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("UPDATE object_properties SET last_modified=") TIME_T_FMT _T(" WHERE object_id=%d"),
                          TIME_T_FCAST(time(nullptr)), (int)objectId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check container membership
 */
static void CheckContainerMembership()
{
   StartStage(_T("Container membership"));
   DB_RESULT containerList = SQLSelect(_T("SELECT object_id,container_id FROM container_members"));
   DB_RESULT objectList = SQLSelect(_T("SELECT object_id FROM object_properties ORDER BY object_id"));
   if (containerList != nullptr && objectList != nullptr)
   {
      int numObjects = DBGetNumRows(objectList);
      uint32_t *objects = MemAllocArrayNoInit<uint32_t>(numObjects);
      for(int i = 0; i < numObjects; i++)
         objects[i] = DBGetFieldULong(objectList, i, 0);

      int numContainers = DBGetNumRows(containerList);
      SetStageWorkTotal(numContainers);
      for(int i = 0; i < numContainers; i++)
      {
         uint32_t objectId = DBGetFieldULong(containerList, i, 0);
         void *match = bsearch(&objectId, objects, numObjects, sizeof(uint32_t),
            [] (const void *key, const void *element) -> int
            {
               uint32_t k = *static_cast<const uint32_t*>(key);
               uint32_t e = *static_cast<const uint32_t*>(element);
               return (k < e) ? -1 : ((k > e) ? 1 : 0);
            });
         if (match == nullptr)
         {
            g_dbCheckErrors++;
            uint32_t containerId = DBGetFieldULong(containerList, i, 1);
            if (GetYesNoEx(_T("Container %u contains non-existing child %u. Fix it?"), containerId, objectId))
            {
               TCHAR query[1024];
               _sntprintf(query, 1024, _T("DELETE FROM container_members WHERE object_id=%u AND container_id=%u"), objectId, containerId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }

      MemFree(objects);
   }
   DBFreeResult(containerList);
   DBFreeResult(objectList);
   EndStage();
}

/**
 * Check cluster objects
 */
static void CheckClusters()
{
   StartStage(_T("Cluster member nodes"));
   DB_RESULT hResult = SQLSelect(_T("SELECT cluster_id,node_id FROM cluster_members"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t nodeId = DBGetFieldULong(hResult, i, 1);
			if (!IsDatabaseRecordExist(g_dbHandle, _T("nodes"), _T("id"), nodeId))
			{
            g_dbCheckErrors++;
            uint32_t clusterId = DBGetFieldULong(hResult, i, 0);
            TCHAR name[MAX_OBJECT_NAME];
            if (GetYesNoEx(_T("Cluster object \"%s\" [%u] refers to non-existing node [%u]. Dereference?"),
				               DBMgrGetObjectName(clusterId, name), clusterId, nodeId))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("DELETE FROM cluster_members WHERE cluster_id=%u AND node_id=%u"), clusterId, nodeId);
               if (SQLQuery(query))
               {
                  g_dbCheckFixes++;
               }
            }
			}
			UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Observation points must belong to an existing traffic observer. Deleting a point removes the
 * object, so its properties row goes with it; host rows are left to the orphan relation stage.
 */
static void CheckObservationPointOwners()
{
   StartStage(L"Observation point owners");
   DB_RESULT hResult = CheckSelect(L"SELECT p.id,p.observer_id FROM observation_points p LEFT OUTER JOIN traffic_observers o ON o.id=p.observer_id WHERE o.id IS NULL");
   if (hResult != nullptr)
   {
      wchar_t name[MAX_OBJECT_NAME], query[256];
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t pointId = DBGetFieldULong(hResult, i, 0);
         uint32_t observerId = DBGetFieldULong(hResult, i, 1);
         g_dbCheckErrors++;
         if (GetYesNoEx(L"Observation point \"%s\" [%u] refers to non-existing traffic observer [%u]. Delete it?",
                  DBMgrGetObjectName(pointId, name), pointId, observerId))
         {
            nx_swprintf(query, 256, L"DELETE FROM observation_points WHERE id=%u", pointId);
            if (!CheckQuery(query))
               break;
            nx_swprintf(query, 256, L"DELETE FROM object_properties WHERE object_id=%u", pointId);
            if (!CheckQuery(query))
               break;
            g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Returns TRUE if SELECT returns non-empty set
 */
static bool CheckResultSet(TCHAR *query)
{
   bool result = false;
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      result = (DBGetNumRows(hResult) > 0);
      DBFreeResult(hResult);
   }
   return result;
}

/**
 * Check event processing policy
 */
static void CheckEPP()
{
   TCHAR query[1024];

   StartStage(_T("Event processing policy"));

   // Source object references. Deleting a rule's last inclusion would make it match every source
   // (epp.cpp: empty inclusion list means match-all), and deleting the last exclusion of a rule
   // without inclusions empties its filter (EPRule::isFilterEmpty counts exclusions). Both cases are
   // reported only; everything else is deleted by its full key, never by object ID alone.
   DB_RESULT hResult = CheckSelect(L"SELECT s.chain_id,s.rule_id,s.object_id,s.exclusion FROM policy_source_list s LEFT OUTER JOIN object_properties p ON p.object_id=s.object_id WHERE p.object_id IS NULL ORDER BY s.chain_id,s.rule_id,s.object_id");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t chainId = DBGetFieldULong(hResult, i, 0);
         uint32_t ruleId = DBGetFieldULong(hResult, i, 1);
         uint32_t objectId = DBGetFieldULong(hResult, i, 2);
         if (IsBuiltinObjectId(objectId))
            continue;   // network, service and template roots and zone 0 are valid sources without a properties row
         wchar_t exclusion[2];
         DBGetField(hResult, i, 3, exclusion, 2);
         bool isExclusion = (exclusion[0] == L'1');

         // Counted live: an earlier deletion in this loop may have changed the rule's lists
         nx_swprintf(query, 1024, L"SELECT count(*) FROM policy_source_list WHERE chain_id=%u AND rule_id=%u AND exclusion='0'", chainId, ruleId);
         DB_RESULT hCount = CheckSelect(query);
         if (hCount == nullptr)
            break;
         int inclusions = DBGetFieldLong(hCount, 0, 0);
         DBFreeResult(hCount);
         nx_swprintf(query, 1024, L"SELECT count(*) FROM policy_source_list WHERE chain_id=%u AND rule_id=%u AND exclusion='1'", chainId, ruleId);
         hCount = CheckSelect(query);
         if (hCount == nullptr)
            break;
         int exclusions = DBGetFieldLong(hCount, 0, 0);
         DBFreeResult(hCount);

         g_dbCheckErrors++;
         if (!isExclusion && (inclusions <= 1))
         {
            WriteToTerminalEx(L"\nInvalid object ID %u is the last source inclusion of policy rule [chain %u, rule %u], deleting it would make the rule match all sources\n", objectId, chainId, ruleId);
         }
         else if (isExclusion && (inclusions == 0) && (exclusions <= 1))
         {
            WriteToTerminalEx(L"\nInvalid object ID %u is the only source filter of policy rule [chain %u, rule %u], deleting it would change how the rule matches sources\n", objectId, chainId, ruleId);
         }
         else if (GetYesNoEx(L"Invalid object ID %u used in policy rule [chain %u, rule %u]. Delete it from this rule?", objectId, chainId, ruleId))
         {
            nx_swprintf(query, 1024, L"DELETE FROM policy_source_list WHERE chain_id=%u AND rule_id=%u AND object_id=%u AND exclusion='%s'", chainId, ruleId, objectId, isExclusion ? L"1" : L"0");
            if (CheckQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
   if (IsCheckAborted())
   {
      EndStage();
      return;
   }

   // Event references: a rule's last event is reported only, the rule would otherwise match all events
   ResetBulkYesNo();
   hResult = CheckSelect(L"SELECT e.chain_id,e.rule_id,e.event_code FROM policy_event_list e LEFT OUTER JOIN event_cfg c ON c.event_code=e.event_code WHERE c.event_code IS NULL ORDER BY e.chain_id,e.rule_id,e.event_code");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t chainId = DBGetFieldULong(hResult, i, 0);
         uint32_t ruleId = DBGetFieldULong(hResult, i, 1);
         uint32_t eventCode = DBGetFieldULong(hResult, i, 2);

         nx_swprintf(query, 1024, L"SELECT count(*) FROM policy_event_list WHERE chain_id=%u AND rule_id=%u", chainId, ruleId);
         DB_RESULT hCount = CheckSelect(query);
         if (hCount == nullptr)
            break;
         int events = DBGetFieldLong(hCount, 0, 0);
         DBFreeResult(hCount);

         g_dbCheckErrors++;
         if (events <= 1)
         {
            WriteToTerminalEx(L"\nInvalid event code 0x%08X is the last event of policy rule [chain %u, rule %u], deleting it would make the rule match all events\n", eventCode, chainId, ruleId);
         }
         else if (GetYesNoEx(L"Invalid event code 0x%08X referenced in policy rule [chain %u, rule %u]. Delete this reference?", eventCode, chainId, ruleId))
         {
            nx_swprintf(query, 1024, L"DELETE FROM policy_event_list WHERE chain_id=%u AND rule_id=%u AND event_code=%u", chainId, ruleId, eventCode);
            if (CheckQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
   if (IsCheckAborted())
   {
      EndStage();
      return;
   }

   // Check action ID's
   ResetBulkYesNo();
   hResult = SQLSelect(_T("SELECT action_id FROM policy_action_list"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t actionId = DBGetFieldULong(hResult, i, 0);
         _sntprintf(query, 1024, _T("SELECT action_id FROM actions WHERE action_id=%u"), actionId);
         if (!CheckResultSet(query))
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Invalid action ID %d referenced in policy. Delete this reference?"), actionId))
            {
               _sntprintf(query, 1024, _T("DELETE FROM policy_action_list WHERE action_id=%u"), actionId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Create idata_xx table
 */
bool CreateIDataTable(uint32_t objectId)
{
   wchar_t query[512];
   for(int i = 0; i < DCI_TABLE_CREATION_SLOT_COUNT; i++)
   {
      if (BuildIDataCreationQuery(g_dbSyntax, objectId, i, query, 512))
      {
         if (!SQLQuery(query))
            return false;
      }
   }
   return true;
}

/**
 * Create tdata_xx table
 */
bool CreateTDataTable(uint32_t objectId)
{
   wchar_t query[512];
   for(int i = 0; i < DCI_TABLE_CREATION_SLOT_COUNT; i++)
   {
      if (BuildTDataCreationQuery(g_dbSyntax, objectId, i, query, 512))
      {
         if (!SQLQuery(query))
            return false;
      }
   }
   return true;
}

/**
 * Create idata_1h_xx / idata_1d_xx aggregate table (issue #419).
 */
bool CreateIDataAggregateTable(uint32_t objectId, bool hourly)
{
   wchar_t query[512];
   for(int i = 0; i < DCI_TABLE_CREATION_SLOT_COUNT; i++)
   {
      if (BuildIDataAggregateCreationQuery(g_dbSyntax, hourly, objectId, i, query, 512))
      {
         if (!SQLQuery(query))
            return false;
      }
   }
   return true;
}

/**
 * DCI information
 */
struct DciInfo
{
   uint32_t id;
   uint32_t nodeId;
};

/**
 * Cached DCI information
 */
static DciInfo* s_dciCache = nullptr;
static size_t s_dciCacheSize = 0;
static DciInfo* s_tableDciCache = nullptr;
static size_t s_tableDciCacheSize = 0;

/**
 * Check if DCI exists
 */
static bool IsDciExists(uint32_t dciId, uint32_t nodeId, bool isTable)
{
   DciInfo* cache = isTable ? s_tableDciCache : s_dciCache;
   if (cache == nullptr)
   {
      TCHAR query[256];
      _sntprintf(query, 256, _T("SELECT item_id,node_id FROM %s ORDER BY item_id"), isTable ? _T("dc_tables") : _T("items"));
      DB_RESULT hResult = SQLSelect(query);
      if (hResult == nullptr)
         return false;

      int count = DBGetNumRows(hResult);
      if (isTable)
      {
         s_tableDciCache = MemAllocArrayNoInit<DciInfo>(count);
         s_tableDciCacheSize = count;
         cache = s_tableDciCache;
      }
      else
      {
         s_dciCache = MemAllocArrayNoInit<DciInfo>(count);
         s_dciCacheSize = count;
         cache = s_dciCache;
      }

      for(int i = 0; i < count; i++)
      {
         cache[i].id = DBGetFieldULong(hResult, i, 0);
         cache[i].nodeId = DBGetFieldULong(hResult, i, 1);
      }
      DBFreeResult(hResult);
   }
   size_t cacheSize = isTable ? s_tableDciCacheSize : s_dciCacheSize;

   DciInfo *dci = static_cast<DciInfo*>(bsearch(&dciId, cache, cacheSize, sizeof(DciInfo), [](const void *key, const void *e) -> int
      {
         uint32_t id = static_cast<const DciInfo*>(e)->id;
         uint32_t k = *static_cast<const uint32_t*>(key);
         return (k < id) ? -1 : ((k > id) ? 1 : 0);
      }));
   return (dci != nullptr) && ((nodeId == 0) || (nodeId == dci->nodeId));
}

/**
 * Check if DCI is in deleted DCI list
 */
static bool isDciInDeleteList(uint32_t nodeId, uint32_t dciId)
{
   DB_STATEMENT hStmt = DBPrepare(g_dbHandle, _T("SELECT type FROM dci_delete_list WHERE node_id=? AND dci_id=?"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, dciId);

   DB_RESULT hResult = DBSelectPrepared(hStmt);
   bool inList = (hResult != nullptr) && (DBGetNumRows(hResult) > 0);
   DBFreeResult(hResult);

   DBFreeStatement(hStmt);
   return inList;
}

/**
 * Check collected data
 */
static void CheckCollectedData(bool isTable)
{
   StartStage(isTable ? _T("Table DCI history records") : _T("DCI history records"));

	int64_t now = GetCurrentTimeMs();
	IntegerArray<uint32_t> targets = GetDataCollectionTargets();
   // A missing data table was reported by the data tables stage; the operator may have declined to create it
   for(int i = 0; (i < targets.size()) && !IsCheckAborted(); )
   {
      if (IsDataTableExist(isTable ? L"tdata_%u" : L"idata_%u", targets.get(i)))
         i++;
      else
         targets.remove(i);
   }
   // An incomplete target list or a failed table lookup leaves nothing reliable to check
   if (IsCheckAborted())
   {
      EndStage();
      return;
   }
	SetStageWorkTotal(targets.size());
	for(int i = 0; (i < targets.size()) && !IsCheckAborted(); i++)
   {
      uint32_t objectId = targets.get(i);
      TCHAR query[1024];
      _sntprintf(query, 1024, _T("SELECT count(*) FROM %s_%d WHERE %s_timestamp>") INT64_FMT,
               isTable ? _T("tdata") : _T("idata"), objectId, isTable ? _T("tdata") : _T("idata"), now);
      DB_RESULT hResult = CheckSelect(query);
      if (hResult != nullptr)
      {
         if (DBGetFieldLong(hResult, 0, 0) > 0)
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found collected data for node [%u] with timestamp in the future. Delete invalid records?"), objectId))
            {
               _sntprintf(query, 1024, _T("DELETE FROM %s_%d WHERE %s_timestamp>") INT64_FMT,
                        isTable ? _T("tdata") : _T("idata"), objectId, isTable ? _T("tdata") : _T("idata"), now);
               if (CheckQuery(query))
                  g_dbCheckFixes++;
            }
         }
         DBFreeResult(hResult);
      }
   }

	ResetBulkYesNo();

   for(int i = 0; (i < targets.size()) && !IsCheckAborted(); i++)
   {
      uint32_t objectId = targets.get(i);
      wchar_t query[1024];
      _sntprintf(query, 1024, _T("SELECT distinct(item_id) FROM %s_%d"), isTable ? _T("tdata") : _T("idata"), objectId);
      DB_RESULT hResult = CheckSelect(query);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; (i < count) && !IsCheckAborted(); i++)
         {
            uint32_t id = DBGetFieldLong(hResult, i, 0);
            // A failed DCI lookup reports the DCI as non-existing
            if (!IsDciExists(id, objectId, isTable) && !isDciInDeleteList(objectId, id) && !IsCheckAborted())
            {
               g_dbCheckErrors++;
               if (GetYesNoEx(_T("Found collected data for non-existing DCI [%u] on node [%u]. Delete invalid records?"), id, objectId))
               {
                  _sntprintf(query, 1024, _T("DELETE FROM %s_%d WHERE item_id=%u"), isTable ? _T("tdata") : _T("idata"), objectId, id);
                  if (CheckQuery(query))
                     g_dbCheckFixes++;
               }
            }
         }
         DBFreeResult(hResult);
      }

      UpdateStageProgress(1);
   }

	EndStage();
}

/**
 * Check collected data - single table version
 */
static void CheckCollectedDataSingleTable(bool isTable)
{
   StartStage(isTable ? _T("Table DCI history records") : _T("DCI history records"), 2);

   int64_t now = GetCurrentTimeMs();
   TCHAR query[1024];
   _sntprintf(query, 1024, _T("SELECT count(*) FROM %s WHERE %s_timestamp>") INT64_FMT,
            isTable ? _T("tdata") : _T("idata"), isTable ? _T("tdata") : _T("idata"), now);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      if (DBGetFieldLong(hResult, 0, 0) > 0)
      {
         g_dbCheckErrors++;
         if (GetYesNoEx(_T("Found collected data with timestamp in the future. Delete invalid records?")))
         {
            _sntprintf(query, 1024, _T("DELETE FROM %s WHERE %s_timestamp>") INT64_FMT,
                     isTable ? _T("tdata") : _T("idata"), isTable ? _T("tdata") : _T("idata"), now);
            if (SQLQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }

   UpdateStageProgress(1);
   ResetBulkYesNo();

   _sntprintf(query, 1024, _T("SELECT distinct(item_id) FROM %s"), isTable ? _T("tdata") : _T("idata"));
   hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t id = DBGetFieldLong(hResult, i, 0);
         // A failed DCI lookup reports the DCI as non-existing
         if (!IsDciExists(id, 0, isTable) && !IsCheckAborted())
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found collected data for non-existing DCI [%u]. Delete invalid records?"), id))
            {
               _sntprintf(query, 1024, _T("DELETE FROM %s WHERE item_id=%d"), isTable ? _T("tdata") : _T("idata"), id);
               if (CheckQuery(query))
                  g_dbCheckFixes++;
            }
         }
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check collected data - single table TSDB version
 */
static void CheckCollectedDataSingleTable_TSDB(bool isTable)
{
   static const TCHAR *sclasses[] = { _T("default"), _T("7"), _T("30"), _T("90"), _T("180"), _T("other") };

   StartStage(isTable ? _T("Table DCI history records") : _T("DCI history records"), 6);
   time_t now = time(NULL);

   for(int sc = 0; sc < 6; sc++)
   {
      TCHAR query[1024];
      _sntprintf(query, 1024, _T("SELECT count(*) FROM %s_sc_%s WHERE %s_timestamp > to_timestamp(") TIME_T_FMT _T(")"),
               isTable ? _T("tdata") : _T("idata"), sclasses[sc], isTable ? _T("tdata") : _T("idata"), TIME_T_FCAST(now));
      DB_RESULT hResult = SQLSelect(query);
      if (hResult != NULL)
      {
         if (DBGetFieldLong(hResult, 0, 0) > 0)
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found collected data with timestamp in the future. Delete invalid records?")))
            {
               _sntprintf(query, 1024, _T("DELETE FROM %s_sc_%s WHERE %s_timestamp > to_timestamp(") TIME_T_FMT _T(")"),
                        isTable ? _T("tdata") : _T("idata"), sclasses[sc], isTable ? _T("tdata") : _T("idata"), TIME_T_FCAST(now));
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         DBFreeResult(hResult);
      }

      UpdateStageProgress(1);
   }
   EndStage();
}

/**
 * Check sample attributes of collected DCI data
 */
static void CheckSampleAttributes()
{
   StartStage(L"DCI sample attributes", 3);

   wchar_t query[1024];
   int64_t now = GetCurrentTimeMs();
   nx_swprintf(query, 1024, L"SELECT count(*) FROM dci_sample_attributes WHERE sample_timestamp>" INT64_FMT, now);
   DB_RESULT hResult = SQLSelect(query);
   if (hResult != nullptr)
   {
      if (DBGetFieldLong(hResult, 0, 0) > 0)
      {
         g_dbCheckErrors++;
         if (GetYesNoEx(L"Found DCI sample attributes with timestamp in the future. Delete invalid records?"))
         {
            nx_swprintf(query, 1024, L"DELETE FROM dci_sample_attributes WHERE sample_timestamp>" INT64_FMT, now);
            if (SQLQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }

   UpdateStageProgress(1);
   ResetBulkYesNo();

   hResult = SQLSelect(L"SELECT distinct(item_id) FROM dci_sample_attributes");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         if (!IsDciExists(id, 0, false))
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(L"Found sample attributes for non-existing DCI [%u]. Delete invalid records?", id))
            {
               nx_swprintf(query, 1024, L"DELETE FROM dci_sample_attributes WHERE item_id=%u", id);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
      }
      DBFreeResult(hResult);
   }

   UpdateStageProgress(1);
   ResetBulkYesNo();

   // Computation method records are never deleted, so reference to missing method cannot be repaired by deleting sample attributes
   hResult = SQLSelect(L"SELECT distinct(method_id) FROM dci_sample_attributes WHERE method_id<>0 AND method_id NOT IN (SELECT id FROM kpi_methods)");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         g_dbCheckErrors++;
         if (GetYesNoEx(L"Found sample attributes referencing non-existing computation method [%u]. Reset method reference in those records?", id))
         {
            nx_swprintf(query, 1024, L"UPDATE dci_sample_attributes SET method_id=0 WHERE method_id=%u", id);
            if (SQLQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check raw DCI values
 */
static void CheckRawDciValues()
{
   StartStage(_T("Raw DCI values table"));

   int64_t now = GetCurrentTimeMs();

   DB_RESULT hResult = SQLSelect(_T("SELECT item_id FROM raw_dci_values"));
   if (hResult != NULL)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count + 1);
      for(int i = 0; i < count; i++)
      {
         UINT32 id = DBGetFieldLong(hResult, i, 0);
         if (!IsDciExists(id, 0, false))
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found raw value record for non-existing DCI [%u]. Delete it?"), id))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("DELETE FROM raw_dci_values WHERE item_id=%d"), id);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }

   ResetBulkYesNo();
   TCHAR query[1024];
   _sntprintf(query, 1024, _T("SELECT count(*) FROM raw_dci_values WHERE last_poll_time>") INT64_FMT, now);
   hResult = SQLSelect(query);
   if (hResult != NULL)
   {
      if (DBGetFieldLong(hResult, 0, 0) > 0)
      {
         g_dbCheckErrors++;
         if (GetYesNoEx(_T("Found DCIs with last poll timestamp in the future. Fix it?")))
         {
            _sntprintf(query, 1024, _T("UPDATE raw_dci_values SET last_poll_time=") INT64_FMT _T(" WHERE last_poll_time>") INT64_FMT, now, now);
            if (SQLQuery(query))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
   UpdateStageProgress(1);

   EndStage();
}

/**
 * Check thresholds
 */
static void CheckThresholds()
{
   StartStage(_T("DCI thresholds"));

   DB_RESULT hResult = SQLSelect(_T("SELECT threshold_id,item_id FROM thresholds"));
   if (hResult != NULL)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t dciId = DBGetFieldULong(hResult, i, 1);
         if (!IsDciExists(dciId, 0, false))
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found threshold configuration for non-existing DCI [%d]. Delete?"), dciId))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("DELETE FROM thresholds WHERE threshold_id=%d AND item_id=%d"), DBGetFieldLong(hResult, i, 0), dciId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check thresholds
 */
static void CheckTableThresholds()
{
   StartStage(_T("Table DCI thresholds"));

   DB_RESULT hResult = SQLSelect(_T("SELECT id,table_id FROM dct_thresholds"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t dciId = DBGetFieldULong(hResult, i, 1);
         if (!IsDciExists(dciId, 0, true))
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(_T("Found threshold configuration for non-existing table DCI [%d]. Delete?"), dciId))
            {
               uint32_t id = DBGetFieldLong(hResult, i, 0);

               TCHAR query[256];
               _sntprintf(query, 256, _T("DELETE FROM dct_threshold_instances WHERE threshold_id=%d"), id);
               if (SQLQuery(query))
               {
                  _sntprintf(query, 256, _T("DELETE FROM dct_threshold_conditions WHERE threshold_id=%d"), id);
                  if (SQLQuery(query))
                  {
                     _sntprintf(query, 256, _T("DELETE FROM dct_thresholds WHERE id=%d"), id);
                     if (SQLQuery(query))
                        g_dbCheckFixes++;
                  }
               }
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check data collection items
 */
static void CheckDataCollectionItems()
{
   StartStage(_T("DCI configuration"));

   DB_RESULT hResult = SQLSelect(_T("SELECT item_id,node_id FROM items WHERE node_id NOT IN (SELECT object_id FROM object_properties)"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         g_dbCheckErrors++;
         uint32_t dciId = DBGetFieldLong(hResult, i, 0);
         uint32_t objectId = DBGetFieldLong(hResult, i, 1);
         if (GetYesNoEx(_T("DCI [%u] belongs to non-existing object [%u]. Delete?"), dciId, objectId))
         {
            TCHAR query[256];
            _sntprintf(query, 256, _T("DELETE FROM items WHERE item_id=%u"), dciId);
            if (SQLQuery(query))
            {
               _sntprintf(query, 256, _T("DELETE FROM thresholds WHERE item_id=%u"), dciId);
               if (SQLQuery(query))
               {
                  _sntprintf(query, 256, _T("DELETE FROM raw_dci_values WHERE item_id=%u"), dciId);
                  if (SQLQuery(query))
                     g_dbCheckFixes++;
               }
            }
         }
      }
      DBFreeResult(hResult);
   }

   ResetBulkYesNo();
   hResult = SQLSelect(_T("SELECT item_id,node_id FROM dc_tables WHERE node_id NOT IN (SELECT object_id FROM object_properties)"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         g_dbCheckErrors++;
         uint32_t dciId = DBGetFieldLong(hResult, i, 0);
         uint32_t objectId = DBGetFieldLong(hResult, i, 1);
         if (GetYesNoEx(_T("Table DCI [%u] belongs to non-existing object [%u]. Delete?"), dciId, objectId))
         {
            TCHAR query[256];
            _sntprintf(query, 256, _T("DELETE FROM dc_tables WHERE item_id=%u"), dciId);
            if (SQLQuery(query))
            {
               _sntprintf(query, 256, _T("DELETE FROM dc_table_columns WHERE table_id=%u"), dciId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check DCI source nodes (proxy_node field, can refer to node or sensor)
 */
static void CheckDCISourceNodes()
{
   StartStage(_T("DCI source nodes"));

   // Check items table
   DB_RESULT hResult = SQLSelect(_T("SELECT item_id,node_id,proxy_node FROM items WHERE proxy_node<>0"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; i < count; i++)
      {
         uint32_t proxyNodeId = DBGetFieldULong(hResult, i, 2);
         if (!IsDatabaseRecordExist(g_dbHandle, _T("nodes"), _T("id"), proxyNodeId) &&
             !IsDatabaseRecordExist(g_dbHandle, _T("sensors"), _T("id"), proxyNodeId))
         {
            g_dbCheckErrors++;
            uint32_t dciId = DBGetFieldULong(hResult, i, 0);
            uint32_t nodeId = DBGetFieldULong(hResult, i, 1);
            if (GetYesNoEx(_T("DCI [%u] on node [%u] refers to non-existing source node or sensor [%u]. Reset source to none?"),
                           dciId, nodeId, proxyNodeId))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("UPDATE items SET proxy_node=0 WHERE item_id=%u"), dciId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }

   // Check dc_tables table
   ResetBulkYesNo();
   hResult = SQLSelect(_T("SELECT item_id,node_id,proxy_node FROM dc_tables WHERE proxy_node<>0"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t proxyNodeId = DBGetFieldULong(hResult, i, 2);
         if (!IsDatabaseRecordExist(g_dbHandle, _T("nodes"), _T("id"), proxyNodeId) &&
             !IsDatabaseRecordExist(g_dbHandle, _T("sensors"), _T("id"), proxyNodeId))
         {
            g_dbCheckErrors++;
            uint32_t dciId = DBGetFieldULong(hResult, i, 0);
            uint32_t nodeId = DBGetFieldULong(hResult, i, 1);
            if (GetYesNoEx(_T("Table DCI [%u] on node [%u] refers to non-existing source node or sensor [%u]. Reset source to none?"),
                           dciId, nodeId, proxyNodeId))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("UPDATE dc_tables SET proxy_node=0 WHERE item_id=%u"), dciId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
      }
      DBFreeResult(hResult);
   }

   EndStage();
}

/**
 * Check if given data table exist
 */
bool IsDataTableExist(const wchar_t *format, uint32_t id)
{
   wchar_t table[256];
   nx_swprintf(table, 256, format, id);
   int rc = DBIsTableExist(g_dbHandle, table);
   if (rc == DBIsTableExist_Failure)
   {
      WriteToTerminalEx(L"WARNING: call to DBIsTableExist(\"%s\") failed\n", table);
      s_uncountedFailure = true;
   }
   return rc != DBIsTableExist_NotFound;
}

/**
 * Check data tables
 */
static void CheckDataTables()
{
   if (DBMgrMetaDataReadInt32(_T("SingleTablePerfData"), 0) || IsCheckAborted())
      return;  // Single table mode, or the mode is unknown

   StartStage(_T("Data tables"));
	IntegerArray<uint32_t> targets = GetDataCollectionTargets();
   // An incomplete target list would make data tables of existing objects look orphaned
   if (IsCheckAborted())
   {
      EndStage();
      return;
   }
   SetStageWorkTotal(targets.size() * 2);
   for(int i = 0; (i < targets.size()) && !IsCheckAborted(); i++)
   {
      uint32_t objectId = targets.get(i);
      if (!IsDataTableExist(L"idata_%u", objectId))
      {
         g_dbCheckErrors++;
         wchar_t objectName[MAX_OBJECT_NAME];
         DBMgrGetObjectName(objectId, objectName);
         if (!IsCheckAborted() && GetYesNoEx(L"Data collection table (IDATA) for object %s [%u] not found. Create?", objectName, objectId))
         {
            if (CreateIDataTable(objectId))
               g_dbCheckFixes++;
         }
      }
      UpdateStageProgress(1);
   }

   ResetBulkYesNo();
   for(int i = 0; (i < targets.size()) && !IsCheckAborted(); i++)
   {
      uint32_t objectId = targets.get(i);
      if (!IsDataTableExist(L"tdata_%u", objectId))
      {
         g_dbCheckErrors++;
         wchar_t objectName[MAX_OBJECT_NAME];
         DBMgrGetObjectName(objectId, objectName);
         if (!IsCheckAborted() && GetYesNoEx(L"Data collection table (TDATA) for object %s [%u] not found. Create?", objectName, objectId))
         {
            if (CreateTDataTable(objectId))
               g_dbCheckFixes++;
         }
      }
      UpdateStageProgress(1);
   }
	EndStage();
   if (IsCheckAborted())
      return;

   StartStage(_T("Orphaned data tables"));
   StringList *tables = DBGetTableList(g_dbHandle);
   if (tables != nullptr)
   {
      SetStageWorkTotal(tables->size());
      for(int i = 0; (i < tables->size()) && !IsCheckAborted(); i++)
      {
         const wchar_t *table = tables->get(i);
         if (!wcsncmp(table, L"idata_", 6) || !wcsncmp(table, L"tdata_", 6))
         {
            // Could be also idata_1h_NNN or idata_1d_NNN
            const wchar_t *oid = &table[6];
            if (!wcsncmp(oid, L"1h_", 3) || !wcsncmp(oid, L"1d_", 3))
               oid = &table[9];

            wchar_t *eptr;
            uint32_t objectId = wcstoul(oid, &eptr, 10);
            if ((*eptr == 0) && !targets.contains(objectId))
            {
               g_dbCheckErrors++;
               if (GetYesNoEx(_T("Data collection table %s belongs to deleted object and no longer in use. Delete it? (Y/N) "), table))
               {
                  wchar_t query[256];
                  if (!wcsncmp(table, L"tdata_", 6))
                  {
                     // Check for tdata_rows_NNN and tdata_records_NNN from older versions
                     if (IsDataTableExist(_T("tdata_rows_%u"), objectId))
                     {
                        _sntprintf(query, 256, _T("DROP TABLE tdata_rows_%u"), objectId);
                        CheckQuery(query);
                     }
                     if (IsDataTableExist(_T("tdata_records_%u"), objectId))
                     {
                        _sntprintf(query, 256, _T("DROP TABLE tdata_records_%u"), objectId);
                        CheckQuery(query);
                     }
                  }
                  _sntprintf(query, 256, _T("DROP TABLE %s"), table);
                  if (CheckQuery(query))
                     g_dbCheckFixes++;
               }
            }
         }
         UpdateStageProgress(1);
      }
      delete tables;
   }
   else
   {
      s_uncountedFailure = true;
   }
   EndStage();
}

/**
 * Check template to data collection target mapping
 */
static void CheckTemplateToTargetMapping()
{
   TCHAR name[256], query[256];
   StartStage(_T("Template mapping"));
   BulkAnswer fixAnswer, deleteAnswer;
   DB_RESULT hResult = SQLSelect(_T("SELECT template_id,node_id FROM dct_node_map ORDER BY template_id"));
   if (hResult != nullptr)
   {
      HashSet<uint32_t> targets;
      IntegerArray<uint32_t> targetList = GetDataCollectionTargets();
      for(int i = 0; i < targetList.size(); i++)
         targets.put(targetList.get(i));

      int numRows = DBGetNumRows(hResult);
      SetStageWorkTotal(numRows);
      for(int i = 0; i < numRows; i++)
      {
         uint32_t templateId = DBGetFieldULong(hResult, i, 0);
         uint32_t targetId = DBGetFieldULong(hResult, i, 1);

         if (!targets.contains(targetId))
         {
            if (IsDatabaseRecordExist(g_dbHandle, _T("object_containers"), _T("id"), templateId))
            {
               g_dbCheckErrors++;
               if (GetYesNoEx(fixAnswer, _T("Found possibly misplaced object binding %u to %u. Fix it?"), templateId, targetId))
               {
                  _sntprintf(query, 256, _T("DELETE FROM dct_node_map WHERE template_id=%u AND node_id=%u"), templateId, targetId);
                  if (SQLQuery(query))
                  {
                     _sntprintf(query, 256, _T("SELECT * FROM container_members WHERE container_id=%u AND object_id=%u"), templateId, targetId);
                     DB_RESULT containerMemberResult = SQLSelect(query);
                     if (containerMemberResult != NULL)
                     {
                        if (DBGetNumRows(containerMemberResult) == 0)
                        {
                           _sntprintf(query, 256, _T("INSERT INTO container_members (container_id,object_id) VALUES (%u,%u)"), templateId, targetId);
                           SQLQuery(query);
                        }

                        DBFreeResult(containerMemberResult);
                     }
                     g_dbCheckFixes++;
                  }
               }
            }
            else
            {
               g_dbCheckErrors++;
               DBMgrGetObjectName(templateId, name);
               if (GetYesNoEx(deleteAnswer, _T("Template %u [%s] mapped to non-existent object %u. Delete this mapping?"), templateId, name, targetId))
               {
                  _sntprintf(query, 256, _T("DELETE FROM dct_node_map WHERE template_id=%u AND node_id=%u"), templateId, targetId);
                  if (SQLQuery(query))
                     g_dbCheckFixes++;
               }
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Check network map links
 */
static void CheckMapLinks()
{
   StartStage(_T("Network map links"));

   for(int pass = 1; pass <= 2; pass++)
   {
      TCHAR query[1024];
      _sntprintf(query, 1024,
         _T("SELECT network_map_links.map_id,network_map_links.element1,network_map_links.element2 ")
         _T("FROM network_map_links ")
         _T("LEFT OUTER JOIN network_map_elements ON ")
         _T("   network_map_links.map_id = network_map_elements.map_id AND ")
         _T("   network_map_links.element%d = network_map_elements.element_id ")
         _T("WHERE network_map_elements.element_id IS NULL"), pass);

      DB_RESULT hResult = SQLSelect(query);
      if (hResult != NULL)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            g_dbCheckErrors++;
            DWORD mapId = DBGetFieldULong(hResult, i, 0);
            TCHAR name[MAX_OBJECT_NAME];
				DBMgrGetObjectName(mapId, name);
            if (GetYesNoEx(_T("Invalid link on network map %s [%d]. Delete?"), name, mapId))
            {
               _sntprintf(query, 256, _T("DELETE FROM network_map_links WHERE map_id=%d AND element1=%d AND element2=%d"),
                          mapId, DBGetFieldLong(hResult, i, 1), DBGetFieldLong(hResult, i, 2));
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         DBFreeResult(hResult);
      }
   }
   EndStage();
}

/**
 * Check asset to node and node to asset linking
 */
static void CheckAssetNodeLinks()
{
   TCHAR name[256], query[512];
   StartStage(_T("Asset to node links"));
   BulkAnswer componentAnswer, misplacedAnswer, deleteAnswer;
   DB_RESULT hResult = SQLSelect(_T("SELECT id,linked_object_id,component_serial FROM assets WHERE linked_object_id!=0"));
   if (hResult != nullptr)
   {
      int numRows = DBGetNumRows(hResult);
      SetStageWorkTotal(numRows);
      for(int i = 0; i < numRows; i++)
      {
         uint32_t assetId = DBGetFieldULong(hResult, i, 0);
         uint32_t nodeId = DBGetFieldULong(hResult, i, 1);
         TCHAR componentSerial[64];
         DBGetField(hResult, i, 2, componentSerial, 64);
         bool isComponent = (componentSerial[0] != 0);

         // Check node existence
         if (IsDatabaseRecordExist(g_dbHandle, _T("object_properties"), _T("object_id"), nodeId))
         {
            if (isComponent)
            {
               // Asset represents component of a node: linked object must be a node, node's own asset_id does not reference component asset
               if (!IsDatabaseRecordExist(g_dbHandle, _T("nodes"), _T("id"), nodeId))
               {
                  g_dbCheckErrors++;
                  DBMgrGetObjectName(assetId, name);
                  if (GetYesNoEx(componentAnswer, _T("Asset %u [%s] linked to component \"%s\" of object %u which is not a node. Fix it?"), assetId, name, componentSerial, nodeId))
                  {
                     _sntprintf(query, 512, _T("UPDATE assets SET linked_object_id=0,component_serial=NULL WHERE id=%u"), assetId);
                     if (SQLQuery(query))
                        g_dbCheckFixes++;
                  }
               }
            }
            else
            {
               _sntprintf(query, 512, _T("SELECT object_id FROM object_properties WHERE asset_id=%u and object_id=%u"), assetId, nodeId);
               DB_RESULT checkResult = SQLSelect(query);
               if (checkResult != nullptr)
               {
                  if (DBGetNumRows(checkResult) == 0)
                  {
                     g_dbCheckErrors++;
                     if (GetYesNoEx(misplacedAnswer, _T("Found possibly misplaced asset linking %u to object %u. Fix it?"), assetId, nodeId))
                     {
                        _sntprintf(query, 512, _T("UPDATE assets SET linked_object_id=0,component_serial=NULL WHERE id=%u"), assetId);
                        if (SQLQuery(query))
                        {
                           g_dbCheckFixes++;
                        }
                     }
                  }
                  DBFreeResult(checkResult);
               }
            }
         }
         else
         {
            g_dbCheckErrors++;
            DBMgrGetObjectName(assetId, name);
            if (GetYesNoEx(deleteAnswer, _T("Asset %u [%s] linked to non-existent node %d. Delete this mapping?"), assetId, name, nodeId))
            {
               _sntprintf(query, 512, _T("UPDATE assets SET linked_object_id=0,component_serial=NULL WHERE id=%u"), assetId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();

   StartStage(_T("Node to asset links"));
   BulkAnswer nodeMisplacedAnswer, nodeDeleteAnswer;
   hResult = SQLSelect(_T("SELECT object_id,asset_id FROM object_properties WHERE asset_id!=0"));
   if (hResult != nullptr)
   {
      int numRows = DBGetNumRows(hResult);
      SetStageWorkTotal(numRows);
      for(int i = 0; i < numRows; i++)
      {
         uint32_t nodeId = DBGetFieldULong(hResult, i, 0);
         uint32_t assetId = DBGetFieldULong(hResult, i, 1);

         // Check asset existence
         if (IsDatabaseRecordExist(g_dbHandle, _T("assets"), _T("id"), assetId))
         {
            _sntprintf(query, 512, _T("SELECT id FROM assets WHERE id=%u and linked_object_id=%u"), assetId, nodeId);
            DB_RESULT checkResult = SQLSelect(query);
            if (checkResult != nullptr)
            {
               if (DBGetNumRows(checkResult) == 0)
               {
                  g_dbCheckErrors++;
                  if (GetYesNoEx(nodeMisplacedAnswer, _T("Found possibly misplaced object linking %u to asset %u. Fix it?"), nodeId, assetId))
                  {
                     _sntprintf(query, 512, _T("UPDATE object_properties SET asset_id=0 WHERE object_id=%u"), nodeId);
                     if (SQLQuery(query))
                     {
                        g_dbCheckFixes++;
                     }
                  }
               }
               DBFreeResult(checkResult);
            }
         }
         else
         {
            g_dbCheckErrors++;
            DBMgrGetObjectName(nodeId, name);
            if (GetYesNoEx(nodeDeleteAnswer, _T("Node %u [%s] linked to non-existent asset %d. Delete this mapping?"), nodeId, name, assetId))
            {
               _sntprintf(query, 512, _T("UPDATE object_properties SET asset_id=0 WHERE object_id=%u"), nodeId);
               if (SQLQuery(query))
                  g_dbCheckFixes++;
            }
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Lock database
 */
static bool LockDatabase()
{
   TCHAR buffer[MAX_DB_STRING], bufferInfo[MAX_DB_STRING];
   bool result = false;

   DBMgrConfigReadStr(_T("DBLockStatus"), buffer, MAX_DB_STRING, _T("ERROR"));
   if (_tcscmp(buffer, _T("ERROR")))
   {
      int32_t lockFlag = DBMgrConfigReadInt32(_T("DBLockFlag"), 0);
      bool locked = _tcscmp(buffer, _T("UNLOCKED")) || (lockFlag != 0);

      if (locked)
      {
         DBMgrConfigReadStr(_T("DBLockInfo"), bufferInfo, MAX_DB_STRING, _T("<error>"));
         if (GetYesNo(_T("Database is locked by server %s [%s]\nDo you wish to force database unlock?"), buffer, bufferInfo))
         {
            locked = false;
            _tprintf(_T("Database lock removed\n"));
         }
      }
      if (!locked)
      {
         CreateConfigParam(_T("DBLockStatus"), _T("NXDBMGR Check"), false, true, true);
         CreateConfigParam(_T("DBLockFlag"), _T("0"), false, true, true);
         GetLocalHostName(buffer, MAX_DB_STRING, false);
         CreateConfigParam(_T("DBLockInfo"), buffer, false, false, true);
         _sntprintf(buffer, 64, _T("%u"), GetCurrentProcessId());
         CreateConfigParam(_T("DBLockPID"), buffer, false, false, true);
         result = true;
      }

      return result;
   }
   else
   {
      _tprintf(_T("Unable to get database lock status\n"));
      return result;
   }
}

/**
 * Unlock database
 */
static void RemoveDatabaseLock()
{
   CreateConfigParam(_T("DBLockStatus"), _T("UNLOCKED"), false, true, true);
   CreateConfigParam(_T("DBLockInfo"), _T(""),  false, false, true);
   CreateConfigParam(_T("DBLockPID"), _T("0"), false, false, true);
}

/**
 * Unbind DCI or table DCI from template
 */
static void UnbindDCIFromTemplate(const wchar_t *table, uint32_t dciId)
{
   StringBuffer query(L"UPDATE ");
   query.append(table).append(L" SET template_id=0,template_item_id=0 WHERE item_id=").append(dciId);
   if (CheckQuery(query))
      g_dbCheckFixes++;
}

/**
 * Template bindings of one DCI table. template_id is polymorphic: the owner itself for instance
 * discovered DCIs, a cluster for cluster-applied DCIs, or a template. A binding to an object that
 * no longer exists or to a template not applied to the owner is repaired by unbinding the DCI
 * (the latter is what the server does when a template is removed with "keep DCIs"); the other
 * findings need the operator.
 */
static void CheckTemplateBindingsOfTable(const wchar_t *table, const wchar_t *kind)
{
   BulkAnswer notAppliedAnswer, missingTemplateAnswer;
   StringBuffer query(L"SELECT d.item_id,d.node_id,d.template_id,d.template_item_id,r.item_id,c.id,t.id,p.object_id,cm.node_id,nm.node_id FROM ");
   query.append(table).append(L" d LEFT OUTER JOIN ").append(table).append(L" r ON r.item_id=d.template_item_id AND r.node_id=d.node_id")
        .append(L" LEFT OUTER JOIN clusters c ON c.id=d.template_id")
        .append(L" LEFT OUTER JOIN templates t ON t.id=d.template_id")
        .append(L" LEFT OUTER JOIN object_properties p ON p.object_id=d.template_id")
        .append(L" LEFT OUTER JOIN cluster_members cm ON cm.cluster_id=d.template_id AND cm.node_id=d.node_id")
        .append(L" LEFT OUTER JOIN dct_node_map nm ON nm.template_id=d.template_id AND nm.node_id=d.node_id")
        .append(L" WHERE d.template_id<>0 ORDER BY d.item_id");
   DB_RESULT hResult = CheckSelect(query);
   if (hResult == nullptr)
      return;

   int count = DBGetNumRows(hResult);
   SetStageWorkTotal(count);
   for(int i = 0; (i < count) && !IsCheckAborted(); i++)
   {
      uint32_t dciId = DBGetFieldULong(hResult, i, 0);
      uint32_t ownerId = DBGetFieldULong(hResult, i, 1);
      uint32_t templateId = DBGetFieldULong(hResult, i, 2);
      uint32_t rootId = DBGetFieldULong(hResult, i, 3);
      bool rootExists = DBGetFieldULong(hResult, i, 4) != 0;
      bool isCluster = DBGetFieldULong(hResult, i, 5) != 0;
      bool isTemplate = DBGetFieldULong(hResult, i, 6) != 0;
      bool ownerExists = DBGetFieldULong(hResult, i, 7) != 0;
      bool isMember = DBGetFieldULong(hResult, i, 8) != 0;
      bool isApplied = DBGetFieldULong(hResult, i, 9) != 0;

      if (templateId == ownerId)
      {
         if (!rootExists)
         {
            g_dbCheckErrors++;
            WriteToTerminalEx(L"\n%s [%u] on object [%u] has instance discovery root [%u] which does not exist on that object\n", kind, dciId, ownerId, rootId);
         }
      }
      else if (isCluster)
      {
         if (!isMember)
         {
            g_dbCheckErrors++;
            WriteToTerminalEx(L"\n%s [%u] on object [%u] is bound to cluster [%u] but the object is not a member of that cluster\n", kind, dciId, ownerId, templateId);
         }
      }
      else if (isTemplate)
      {
         if (!isApplied)
         {
            g_dbCheckErrors++;
            if (GetYesNoEx(notAppliedAnswer, L"%s [%u] on object [%u] is bound to template [%u] which is not applied to that object. Unbind?", kind, dciId, ownerId, templateId))
               UnbindDCIFromTemplate(table, dciId);
         }
      }
      else if (!ownerExists)
      {
         g_dbCheckErrors++;
         if (GetYesNoEx(missingTemplateAnswer, L"%s [%u] on object [%u] is bound to non-existing template [%u]. Unbind?", kind, dciId, ownerId, templateId))
            UnbindDCIFromTemplate(table, dciId);
      }
      else
      {
         g_dbCheckErrors++;
         WriteToTerminalEx(L"\n%s [%u] on object [%u] is bound to object [%u] which is neither a template nor a cluster\n", kind, dciId, ownerId, templateId);
      }
      UpdateStageProgress(1);
   }
   DBFreeResult(hResult);
}

/**
 * Check template, cluster and instance bindings of DCIs and table DCIs
 */
static void CheckTemplateBindings()
{
   StartStage(L"DCI template bindings");
   CheckTemplateBindingsOfTable(L"items", L"DCI");
   EndStage();
   if (IsCheckAborted())
      return;

   StartStage(L"Table DCI template bindings");
   CheckTemplateBindingsOfTable(L"dc_tables", L"Table DCI");
   EndStage();
}

/**
 * Coupled reference pair (an object ID and an interface ID) where each non-zero half must exist in
 * object_properties and the whole group of columns is reset together. Peers may be access points
 * (the AP ID is stored in both columns), so object_properties is the only usable parent.
 */
static void CheckCoupledReferences(const wchar_t *stage, const wchar_t *table, const wchar_t *objectColumn, const wchar_t *ifaceColumn,
      const wchar_t *kind, const wchar_t *what, const wchar_t *resetClause)
{
   StartStage(stage);
   StringBuffer query(L"SELECT t.id,t.");
   query.append(objectColumn).append(L",t.").append(ifaceColumn).append(L",po.object_id,pi.object_id FROM ").append(table)
        .append(L" t LEFT OUTER JOIN object_properties po ON po.object_id=t.").append(objectColumn)
        .append(L" LEFT OUTER JOIN object_properties pi ON pi.object_id=t.").append(ifaceColumn)
        .append(L" WHERE (t.").append(objectColumn).append(L"<>0 AND po.object_id IS NULL) OR (t.").append(ifaceColumn).append(L"<>0 AND pi.object_id IS NULL) ORDER BY t.id");
   DB_RESULT hResult = CheckSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      SetStageWorkTotal(count);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         uint32_t objectId = DBGetFieldULong(hResult, i, 1);
         uint32_t ifaceId = DBGetFieldULong(hResult, i, 2);
         bool objectMissing = (objectId != 0) && (DBGetFieldULong(hResult, i, 3) == 0);
         bool ifaceMissing = (ifaceId != 0) && (DBGetFieldULong(hResult, i, 4) == 0);

         StringBuffer missing;
         if (objectMissing)
            missing.append(L"object [").append(objectId).append(L"]");
         if (ifaceMissing)
         {
            if (objectMissing)
               missing.append(L" and ");
            missing.append(L"interface [").append(ifaceId).append(L"]");
         }

         g_dbCheckErrors++;
         if (GetYesNoEx(L"%s [%u] %s refers to non-existing %s. Reset it?", kind, id, what, missing.cstr()))
         {
            StringBuffer fix(L"UPDATE ");
            fix.append(table).append(L" SET ").append(resetClause).append(L" WHERE id=").append(id);
            if (CheckQuery(fix))
               g_dbCheckFixes++;
         }
         UpdateStageProgress(1);
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * Interface peer information: node, interface, protocol and timestamp are cleared together
 */
static void CheckInterfacePeers()
{
   CheckCoupledReferences(L"Interface peers", L"interfaces", L"peer_node_id", L"peer_if_id", L"Interface", L"peer",
         L"peer_node_id=0,peer_if_id=0,peer_proto=0,peer_last_updated=0");
}

/**
 * Node path check results: reason, node and interface are reset together
 */
static void CheckNodePathCheckResults()
{
   CheckCoupledReferences(L"Node path check results", L"nodes", L"path_check_node_id", L"path_check_iface_id", L"Node", L"path check result",
         L"path_check_reason=0,path_check_node_id=0,path_check_iface_id=0");
}

/**
 * Column holding an event code, with the event the server would use by default
 */
struct EventCodeReference
{
   const wchar_t *description;   // plural noun phrase for the operator
   const wchar_t *table;
   const wchar_t *column;
   uint32_t defaultCode;
   bool zeroAllowed;    // zero means "no event"
};

static const EventCodeReference s_eventCodeReferences[] =
{
   { L"threshold activation events", L"thresholds", L"event_code", EVENT_THRESHOLD_REACHED, false },
   { L"threshold rearm events", L"thresholds", L"rearm_event_code", EVENT_THRESHOLD_REARMED, false },
   { L"table threshold activation events", L"dct_thresholds", L"activation_event", EVENT_TABLE_THRESHOLD_ACTIVATED, false },
   { L"table threshold deactivation events", L"dct_thresholds", L"deactivation_event", EVENT_TABLE_THRESHOLD_DEACTIVATED, false },
   { L"condition activation events", L"conditions", L"activation_event", EVENT_CONDITION_ACTIVATED, false },
   { L"condition deactivation events", L"conditions", L"deactivation_event", EVENT_CONDITION_DEACTIVATED, false },
   { L"SNMP trap mappings", L"snmp_trap_cfg", L"event_code", EVENT_SNMP_UNMATCHED_TRAP, false },
   { L"rule alarm timeout events", L"event_policy", L"alarm_timeout_event", EVENT_ALARM_TIMEOUT, true }
};

/**
 * Event codes that no longer exist in event_cfg, grouped per code. The fix resets them to the
 * default event of that column, which is only offered when the default itself exists.
 */
static void CheckEventCodeReferences()
{
   StartStage(L"Event code references", sizeof(s_eventCodeReferences) / sizeof(EventCodeReference));
   for(size_t i = 0; (i < sizeof(s_eventCodeReferences) / sizeof(EventCodeReference)) && !IsCheckAborted(); i++)
   {
      const EventCodeReference& r = s_eventCodeReferences[i];
      ResetBulkYesNo();

      StringBuffer query(L"SELECT t.");
      query.append(r.column).append(L",count(*) FROM ").append(r.table).append(L" t LEFT OUTER JOIN event_cfg e ON e.event_code=t.").append(r.column).append(L" WHERE ");
      if (r.zeroAllowed)
         query.append(L"t.").append(r.column).append(L"<>0 AND ");
      query.append(L"e.event_code IS NULL GROUP BY t.").append(r.column);
      DB_RESULT hResult = CheckSelect(query);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         // A failed lookup aborts the check through CheckSelect; only an empty result means the default is missing
         bool defaultExists = false;
         if (count > 0)
         {
            StringBuffer defaultQuery(L"SELECT event_code FROM event_cfg WHERE event_code=");
            defaultQuery.append(r.defaultCode);
            DB_RESULT hDefault = CheckSelect(defaultQuery);
            if (hDefault != nullptr)
            {
               defaultExists = DBGetNumRows(hDefault) > 0;
               DBFreeResult(hDefault);
            }
         }
         for(int j = 0; (j < count) && !IsCheckAborted(); j++)
         {
            uint32_t code = DBGetFieldULong(hResult, j, 0);
            int rows = DBGetFieldLong(hResult, j, 1);
            g_dbCheckErrors++;
            if (!defaultExists)
            {
               WriteToTerminalEx(L"\n%d %s refer to non-existing event code %u (%s.%s) and default event %u does not exist either\n", rows, r.description, code, r.table, r.column, r.defaultCode);
            }
            else if (GetYesNoEx(L"%d %s refer to non-existing event code %u (%s.%s). Reset to default event %u (EPP behavior may change)?", rows, r.description, code, r.table, r.column, r.defaultCode))
            {
               StringBuffer fix(L"UPDATE ");
               fix.append(r.table).append(L" SET ").append(r.column).append(L"=").append(r.defaultCode).append(L" WHERE ").append(r.column).append(L"=").append(code);
               if (CheckQuery(fix))
                  g_dbCheckFixes++;
            }
         }
         DBFreeResult(hResult);
      }
      UpdateStageProgress(1);
   }
   EndStage();
}

/**
 * Notification actions whose channel does not exist. Report only: the operator picks the channel.
 * FORWARD_EVENT actions store the forwarder name in the same column and are not channel references.
 */
static void CheckNotificationChannelReferences()
{
   StartStage(L"Notification channel references");
   StringBuffer query(L"SELECT a.action_id,a.action_name,a.channel_name FROM actions a LEFT OUTER JOIN notification_channels c ON c.name=a.channel_name WHERE a.action_type=");
   // LIKE '_%' is "at least one character" on every supported database; <>'' is never true on Oracle where '' is NULL
   query.append(static_cast<int>(ServerActionType::NOTIFICATION)).append(L" AND a.channel_name LIKE '_%' AND c.name IS NULL ORDER BY a.action_id");
   DB_RESULT hResult = CheckSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         g_dbCheckErrors++;
         wchar_t name[MAX_OBJECT_NAME], channel[MAX_OBJECT_NAME];
         WriteToTerminalEx(L"\nNotification action [%u] (\"%s\") uses non-existing notification channel \"%s\"\n", DBGetFieldULong(hResult, i, 0),
               DBGetField(hResult, i, 1, name, MAX_OBJECT_NAME), DBGetField(hResult, i, 2, channel, MAX_OBJECT_NAME));
      }
      DBFreeResult(hResult);
   }
   EndStage();
}

/**
 * What to do with child rows whose parent does not exist
 */
enum class OrphanFix
{
   DeleteRow,     // DELETE FROM child WHERE key=X
   ResetToZero,   // UPDATE child SET key=0 WHERE key=X
   ResetToOne,    // UPDATE child SET key=1 WHERE key=X, for references whose built-in default entry has ID 1
   ReportOnly
};

/**
 * Stage a relation is reported under; each stage is one progress line for the operator
 */
enum class OrphanStage
{
   Membership,       // parents of container, subnet and cluster memberships, checked before node linkage
   Object,           // references to objects
   DataCollection,   // references to DCIs and thresholds
   EventPolicy,      // event processing policy chains and categories
   ReportOnly        // findings without an automatic repair
};

/**
 * Child-to-parent relation checked by CheckOrphanRelation()
 */
struct OrphanRelation
{
   OrphanStage stage;
   const wchar_t *description;   // plural noun phrase for the operator, e.g. "access control entries"
   const wchar_t *childTable;
   const wchar_t *childKey;
   const wchar_t *parentSource;  // table name or parenthesized subquery, aliased as p
   const wchar_t *parentKey;
   const wchar_t *parentName;    // "object", "DCI", "template", ... for messages
   OrphanFix fix;
   bool zeroAllowed;             // true: zero means "not set" and is skipped
   const wchar_t *warning;       // appended to the prompt, may be nullptr
   const wchar_t *childFilter;   // single child column condition without table alias, e.g. "scope_type='2'", may be nullptr
};

/**
 * Relations checked by CheckOrphanRelations(), in dependency order: a parent's own orphan check
 * runs before checks of its dependents. Zero is skipped unless the column is a required ownership
 * link, because a false positive on a legitimately unset reference would delete valid rows while a
 * skipped garbage row with key zero is harmless.
 */
static const OrphanRelation s_orphanRelations[] =
{
   // A node counts as linked when it has a membership row, so these parents are checked before CheckNodes
   { OrphanStage::Membership, L"container memberships", L"container_members", L"container_id", L"object_properties", L"object_id", L"container", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Membership, L"node to subnet links", L"nsmap", L"subnet_id", L"object_properties", L"object_id", L"subnet", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Membership, L"cluster memberships", L"cluster_members", L"cluster_id", L"object_properties", L"object_id", L"cluster", OrphanFix::DeleteRow, false, nullptr },

   { OrphanStage::Object, L"access control entries", L"acl", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"custom attributes", L"object_custom_attributes", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"object URLs", L"object_urls", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"trusted object lists", L"trusted_objects", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"trusted object entries", L"trusted_objects", L"trusted_object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"responsible user assignments", L"responsible_users", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"access snapshot entries", L"object_access_snapshot", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"polling state records", L"pollable_objects", L"id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"data collection target records", L"dc_targets", L"id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"automatic binding settings", L"auto_bind_target", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"object version records", L"versionable_object", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"maintenance journal entries", L"maintenance_journal", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"active downtime records", L"active_downtimes", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"metering profile entries", L"kpi_metering_profiles", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"coverage edges", L"kpi_coverage_edges", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"daily component records", L"kpi_daily_records", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"daily computation diagnostics", L"kpi_daily_diagnostics", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"downtime log entries", L"downtime_log", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"subnet to node links", L"nsmap", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"zone proxy assignments", L"zone_proxies", L"object_id", L"object_properties", L"object_id", L"zone", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"zone proxy node references", L"zone_proxies", L"proxy_node", L"object_properties", L"object_id", L"proxy node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"ICMP statistics records", L"icmp_statistics", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"ICMP target addresses", L"icmp_target_address_list", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"software inventory records", L"software_inventory", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"hardware inventory records", L"hardware_inventory", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"firmware records", L"object_firmware", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"assessment findings", L"assess_findings", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"assessment finding suppressions", L"assess_suppressions", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"assessment state records", L"assess_object_state", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"node component records", L"node_components", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"OSPF area records", L"ospf_areas", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"OSPF neighbor records", L"ospf_neighbors", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"link layer neighbor records", L"link_layer_observations", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"link layer neighbors", L"link_layer_neighbors", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"SNMP agent records", L"node_snmp_agents", L"node_id", L"object_properties", L"object_id", L"node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"interface IP addresses", L"interface_address_list", L"iface_id", L"object_properties", L"object_id", L"interface", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"interface VLAN assignments", L"interface_vlan_list", L"iface_id", L"object_properties", L"object_id", L"interface", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"cluster sync subnets", L"cluster_sync_subnets", L"cluster_id", L"object_properties", L"object_id", L"cluster", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"rack passive elements", L"rack_passive_elements", L"rack_id", L"object_properties", L"object_id", L"rack", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"room passive elements", L"room_passive_elements", L"room_id", L"object_properties", L"object_id", L"room", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"physical links (left side)", L"physical_links", L"left_object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"physical links (right side)", L"physical_links", L"right_object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"network map elements", L"network_map_elements", L"map_id", L"object_properties", L"object_id", L"network map", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"network map links", L"network_map_links", L"map_id", L"object_properties", L"object_id", L"network map", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"network map seed node entries", L"network_map_seed_nodes", L"map_id", L"object_properties", L"object_id", L"network map", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"network map seed node references", L"network_map_seed_nodes", L"seed_node_id", L"object_properties", L"object_id", L"seed node", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"network map deleted node records", L"network_map_deleted_nodes", L"map_id", L"object_properties", L"object_id", L"network map", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"dashboard elements", L"dashboard_elements", L"dashboard_id", L"object_properties", L"object_id", L"dashboard", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"dashboard template instances", L"dashboard_template_instances", L"dashboard_template_id", L"object_properties", L"object_id", L"dashboard template", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"dashboard associations", L"dashboard_associations", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"dashboard associations", L"dashboard_associations", L"dashboard_id", L"object_properties", L"object_id", L"dashboard or network map", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"business service downtime records", L"business_service_downtime", L"service_id", L"object_properties", L"object_id", L"business service", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"asset properties", L"asset_properties", L"asset_id", L"object_properties", L"object_id", L"asset", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"VPN connector networks", L"vpn_connector_networks", L"vpn_id", L"object_properties", L"object_id", L"VPN connector", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"resource tags", L"resource_tags", L"resource_id", L"object_properties", L"object_id", L"resource", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"agent policies", L"ap_common", L"owner_id", L"object_properties", L"object_id", L"template", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"condition input mappings", L"cond_dci_map", L"condition_id", L"object_properties", L"object_id", L"condition", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"port stop list entries", L"port_stop_list", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"object AI memory entries", L"ai_memory", L"scope_id", L"object_properties", L"object_id", L"object", OrphanFix::DeleteRow, true, nullptr, L"scope_type='2'" },

   // Class table parents
   { OrphanStage::Object, L"observation point hosts", L"observation_point_hosts", L"point_id", L"observation_points", L"id", L"observation point", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"radio interface records", L"radios", L"owner_id", L"(SELECT id FROM nodes UNION SELECT id FROM access_points)", L"id", L"node or access point", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"cluster resources", L"cluster_resources", L"cluster_id", L"clusters", L"id", L"cluster", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::Object, L"device configuration backups", L"device_configs", L"node_id", L"nodes", L"id", L"node", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::Object, L"cached agent configurations", L"agent_config_cache", L"node_id", L"nodes", L"id", L"node", OrphanFix::DeleteRow, false, nullptr },

   // DCI parents, then table threshold satellites
   { OrphanStage::DataCollection, L"DCI custom schedules", L"dci_schedules", L"item_id", L"(SELECT item_id FROM items UNION SELECT item_id FROM dc_tables)", L"item_id", L"DCI", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::DataCollection, L"DCI access entries", L"dci_access", L"dci_id", L"(SELECT item_id FROM items UNION SELECT item_id FROM dc_tables)", L"item_id", L"DCI", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::DataCollection, L"table DCI columns", L"dc_table_columns", L"table_id", L"dc_tables", L"item_id", L"table DCI", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::DataCollection, L"table threshold conditions", L"dct_threshold_conditions", L"threshold_id", L"dct_thresholds", L"id", L"table threshold", OrphanFix::DeleteRow, true, nullptr },
   { OrphanStage::DataCollection, L"table threshold instances", L"dct_threshold_instances", L"threshold_id", L"dct_thresholds", L"id", L"table threshold", OrphanFix::DeleteRow, true, nullptr },

   // Optional references reset to "not set", as Node::onObjectDelete does for a deleted object
   { OrphanStage::Object, L"poller node assignments", L"nodes", L"poller_node_id", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"agent proxy assignments", L"nodes", L"proxy_node", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"SNMP proxy assignments", L"nodes", L"snmp_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"EtherNet/IP proxy assignments", L"nodes", L"eip_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"ICMP proxy assignments", L"nodes", L"icmp_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"SSH proxy assignments", L"nodes", L"ssh_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"NETCONF proxy assignments", L"nodes", L"netconf_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"VNC proxy assignments", L"nodes", L"vnc_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"MQTT proxy assignments", L"nodes", L"mqtt_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"Modbus proxy assignments", L"nodes", L"modbus_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"BACnet proxy assignments", L"nodes", L"bacnet_proxy", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, L"polling routing may change" },
   { OrphanStage::Object, L"physical container assignments of nodes", L"nodes", L"physical_container_id", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"traffic observer analyzer node references", L"traffic_observers", L"node_id", L"nodes", L"id", L"node", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"observation point host node links", L"observation_point_hosts", L"node_id", L"nodes", L"id", L"node", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"parent interface references", L"interfaces", L"parent_iface", L"object_properties", L"object_id", L"interface", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"drill-down object references", L"object_properties", L"drilldown_object_id", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"condition source object references", L"conditions", L"source_object", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::Object, L"dashboard context object references", L"dashboards", L"forced_context_object_id", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::DataCollection, L"related object references of DCIs", L"items", L"related_object", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::DataCollection, L"related object references of table DCIs", L"dc_tables", L"related_object", L"object_properties", L"object_id", L"object", OrphanFix::ResetToZero, true, nullptr },
   { OrphanStage::DataCollection, L"retention policy references of DCIs", L"items", L"retention_policy_id", L"dci_retention_policies", L"id", L"retention policy", OrphanFix::ResetToOne, false, L"history retention may change" },
   { OrphanStage::DataCollection, L"retention policy references of table DCIs", L"dc_tables", L"retention_policy_id", L"dci_retention_policies", L"id", L"retention policy", OrphanFix::ResetToOne, false, L"history retention may change" },
   { OrphanStage::DataCollection, L"model parameter values", L"kpi_model_parameter_values", L"set_id", L"kpi_model_parameter_sets", L"id", L"model parameter set", OrphanFix::DeleteRow, false, nullptr },

   // Report only: no repair is safe without knowing the operator's intent
   { OrphanStage::ReportOnly, L"zone assignments of nodes", L"nodes", L"zone_guid", L"zones", L"zone_guid", L"zone", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"zone assignments of subnets", L"subnets", L"zone_guid", L"zones", L"zone_guid", L"zone", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"deleted DCI list entries", L"dci_delete_list", L"node_id", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"business service check object references", L"business_service_checks", L"related_object", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"business service check prototype references", L"business_service_checks", L"prototype_service_id", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"business service check DCI references", L"business_service_checks", L"related_dci", L"(SELECT item_id FROM items UNION SELECT item_id FROM dc_tables)", L"item_id", L"DCI", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"condition input node references", L"cond_dci_map", L"node_id", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"condition input DCI references", L"cond_dci_map", L"dci_id", L"(SELECT item_id FROM items UNION SELECT item_id FROM dc_tables)", L"item_id", L"DCI", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"scheduled task object references", L"scheduled_tasks", L"object_id", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   { OrphanStage::ReportOnly, L"dashboard template instance object references", L"dashboard_template_instances", L"instance_object_id", L"object_properties", L"object_id", L"object", OrphanFix::ReportOnly, true, nullptr },
   // Insert-only records: kept after facility is deleted
   { OrphanStage::ReportOnly, L"facility declarations", L"kpi_facility_declarations", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::ReportOnly, false, nullptr },
   { OrphanStage::ReportOnly, L"proxy declarations", L"kpi_proxy_declarations", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::ReportOnly, false, nullptr },
   { OrphanStage::ReportOnly, L"model parameter sets", L"kpi_model_parameter_sets", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::ReportOnly, false, nullptr },
   { OrphanStage::ReportOnly, L"energy attribute ledger entries", L"kpi_ledger_entries", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::ReportOnly, false, nullptr },
   { OrphanStage::ReportOnly, L"annual snapshots", L"kpi_annual_snapshots", L"facility_id", L"facilities", L"id", L"facility", OrphanFix::ReportOnly, false, nullptr },

   // Event processing policy chains: chain 0 is the main chain and has its own row, so zero is not "not set"
   { OrphanStage::EventPolicy, L"event processing rules", L"event_policy", L"chain_id", L"event_policy_chain", L"chain_id", L"chain", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::EventPolicy, L"rule chain access entries", L"policy_chain_acl", L"chain_id", L"event_policy_chain", L"chain_id", L"chain", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::EventPolicy, L"rule chain calls", L"policy_chain_call_list", L"target_chain_id", L"event_policy_chain", L"chain_id", L"chain", OrphanFix::DeleteRow, false, nullptr },
   { OrphanStage::EventPolicy, L"rule alarm category mappings", L"alarm_category_map", L"category_id", L"alarm_categories", L"id", L"alarm category", OrphanFix::DeleteRow, true, nullptr }
};

/**
 * Event processing policy tables keyed by (chain_id, rule_id)
 */
static const struct
{
   const wchar_t *table;
   const wchar_t *description;
} s_eppRuleTables[] =
{
   { L"policy_action_list", L"rule actions" },
   { L"policy_timer_cancellation_list", L"rule timer cancellations" },
   { L"policy_event_list", L"rule event filters" },
   { L"policy_time_frame_list", L"rule time frames" },
   { L"policy_source_list", L"rule source filters" },
   { L"policy_pstorage_actions", L"rule persistent storage actions" },
   { L"policy_cattr_actions", L"rule custom attribute actions" },
   { L"alarm_category_map", L"rule alarm category mappings" },
   { L"policy_chain_call_list", L"rule chain calls" }
};

/**
 * Check event processing policy tables for rows whose (chain_id, rule_id) has no rule
 */
static void CheckEppRelations()
{
   StartStage(L"Event processing policy rule references", sizeof(s_eppRuleTables) / sizeof(s_eppRuleTables[0]));
   for(size_t i = 0; (i < sizeof(s_eppRuleTables) / sizeof(s_eppRuleTables[0])) && !IsCheckAborted(); i++)
   {
      const wchar_t *table = s_eppRuleTables[i].table;
      ResetBulkYesNo();

      StringBuffer query(L"SELECT c.chain_id,c.rule_id,count(*) FROM ");
      query.append(table).append(L" c LEFT OUTER JOIN event_policy p ON p.chain_id=c.chain_id AND p.rule_id=c.rule_id WHERE p.rule_id IS NULL GROUP BY c.chain_id,c.rule_id");
      DB_RESULT hResult = CheckSelect(query);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int j = 0; (j < count) && !IsCheckAborted(); j++)
         {
            uint32_t chainId = DBGetFieldULong(hResult, j, 0);
            uint32_t ruleId = DBGetFieldULong(hResult, j, 1);
            g_dbCheckErrors++;
            if (GetYesNoEx(L"%d %s refer to non-existing rule [chain %u, rule %u] (%s). Delete them?", DBGetFieldLong(hResult, j, 2), s_eppRuleTables[i].description, chainId, ruleId, table))
            {
               StringBuffer fix(L"DELETE FROM ");
               fix.append(table).append(L" WHERE chain_id=").append(chainId).append(L" AND rule_id=").append(ruleId);
               if (CheckQuery(fix))
                  g_dbCheckFixes++;
            }
         }
         DBFreeResult(hResult);
      }
      UpdateStageProgress(1);
   }
   EndStage();
}

/**
 * Check one child-to-parent relation: one grouped query, one prompt per missing parent
 */
static void CheckOrphanRelation(const OrphanRelation& r)
{
   StringBuffer query(L"SELECT c.");
   query.append(r.childKey).append(L",count(*) FROM ").append(r.childTable).append(L" c LEFT OUTER JOIN ")
        .append(r.parentSource).append(L" p ON p.").append(r.parentKey).append(L"=c.").append(r.childKey)
        .append(L" WHERE ");
   if (r.zeroAllowed)
      query.append(L"c.").append(r.childKey).append(L"<>0 AND ");
   if (r.childFilter != nullptr)
      query.append(L"c.").append(r.childFilter).append(L" AND ");
   query.append(L"p.").append(r.parentKey).append(L" IS NULL GROUP BY c.").append(r.childKey);

   DB_RESULT hResult = CheckSelect(query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; (i < count) && !IsCheckAborted(); i++)
      {
         uint32_t id = DBGetFieldULong(hResult, i, 0);
         int rows = DBGetFieldLong(hResult, i, 1);

         // Built-in objects (network root, template root, zone 0, ...) exist in the server without a
         // properties row in older databases, so references to them are valid
         if (!wcscmp(r.parentSource, L"object_properties") && IsBuiltinObjectId(id))
            continue;
         g_dbCheckErrors++;

         StringBuffer message;
         message.appendFormattedString(L"%d %s refer to non-existing %s [%u] (%s.%s", rows, r.description, r.parentName, id, r.childTable, r.childKey);
         if (r.warning != nullptr)
            message.append(L", ").append(r.warning);
         message.append(L")");

         StringBuffer fix;
         switch(r.fix)
         {
            case OrphanFix::DeleteRow:
               message.append(L". Delete them?");
               fix.append(L"DELETE FROM ").append(r.childTable).append(L" WHERE ").append(r.childKey).append(L"=").append(id);
               if (r.childFilter != nullptr)
                  fix.append(L" AND ").append(r.childFilter);
               break;
            case OrphanFix::ResetToZero:
               message.append(L". Reset them?");
               fix.append(L"UPDATE ").append(r.childTable).append(L" SET ").append(r.childKey).append(L"=0 WHERE ").append(r.childKey).append(L"=").append(id);
               if (r.childFilter != nullptr)
                  fix.append(L" AND ").append(r.childFilter);
               break;
            case OrphanFix::ResetToOne:
               message.append(L". Reset them to [1]?");
               fix.append(L"UPDATE ").append(r.childTable).append(L" SET ").append(r.childKey).append(L"=1 WHERE ").append(r.childKey).append(L"=").append(id);
               if (r.childFilter != nullptr)
                  fix.append(L" AND ").append(r.childFilter);
               break;
            case OrphanFix::ReportOnly:
               WriteToTerminalEx(L"\n%s\n", message.cstr());
               break;
         }

         if (!fix.isEmpty() && GetYesNoEx(L"%s", message.cstr()))
         {
            if (CheckQuery(fix))
               g_dbCheckFixes++;
         }
      }
      DBFreeResult(hResult);
   }
}

/**
 * Check relations of one group from s_orphanRelations as one stage, in array order
 */
static void CheckOrphanRelations(OrphanStage stage, const wchar_t *name)
{
   int total = 0;
   for(size_t i = 0; i < sizeof(s_orphanRelations) / sizeof(OrphanRelation); i++)
      if (s_orphanRelations[i].stage == stage)
         total++;
   StartStage(name, total);
   for(size_t i = 0; (i < sizeof(s_orphanRelations) / sizeof(OrphanRelation)) && !IsCheckAborted(); i++)
   {
      if (s_orphanRelations[i].stage != stage)
         continue;
      ResetBulkYesNo();
      CheckOrphanRelation(s_orphanRelations[i]);
      UpdateStageProgress(1);
   }
   EndStage();
}

/**
 * Check stages in execution order. No stage starts after the check is aborted.
 */
static void (*s_checkStages[])() =
{
   CheckObjectClassCoverage,
   CheckGhostObjectProperties,
   CheckDuplicateObjectIds,
   CheckDuplicateObjectGuids,
   []() { CheckOrphanRelations(OrphanStage::Membership, L"Membership references"); },
   CheckNodes,
   []() { CheckComponents(L"Interface", L"interfaces"); },
   []() { CheckComponents(L"Network service", L"network_services"); },
   CheckClusters,
   CheckObservationPointOwners,
   CheckContainerCycles,
   CheckDuplicateSubnets,
   CheckTemplateToTargetMapping,
   CheckObjectProperties,
   CheckContainerMembership,
   []() { CheckOrphanRelations(OrphanStage::EventPolicy, L"Event processing policy references"); },
   CheckEppRelations,
   CheckEPP,
   CheckMapLinks,
   CheckDataCollectionItems,
   CheckDCISourceNodes,
   CheckTemplateBindings,
   CheckInterfacePeers,
   CheckNodePathCheckResults,
   CheckEventCodeReferences,
   CheckNotificationChannelReferences,
   CheckRawDciValues,
   CheckThresholds,
   CheckTableThresholds,
   CheckBusinessServiceCheckBindings,
   CheckBusinessServiceTicketServiceBindings,
   CheckBusinessServiceTicketCheckBindings,
   CheckBusinessServiceTicketHierarchy,
   CheckBusinessServiceCheckState,
   CheckBusinessServiceDowntime,
   CheckAssetNodeLinks,
   []() { CheckOrphanRelations(OrphanStage::Object, L"Object references"); },
   []() { CheckOrphanRelations(OrphanStage::DataCollection, L"Data collection references"); },
   []() { CheckOrphanRelations(OrphanStage::ReportOnly, L"References reported only"); }
};

/**
 * Run all checks except data tables in one transaction and commit or roll it back. Returns true if the
 * check can continue.
 */
static bool RunTransactionalChecks()
{
   // A reconnect would continue outside the check transaction without counting a failure
   DBEnableReconnect(g_dbHandle, false);
   if (!DBBegin(g_dbHandle))
   {
      WriteToTerminal(L"Cannot start transaction\n");
      DBEnableReconnect(g_dbHandle, true);
      return false;
   }

   for(size_t i = 0; (i < sizeof(s_checkStages) / sizeof(s_checkStages[0])) && !IsCheckAborted(); i++)
      s_checkStages[i]();
   if (g_checkData && !IsCheckAborted())
   {
      void (*collectedDataCheck)(bool);
      if (DBMgrMetaDataReadInt32(_T("SingleTablePerfData"), 0))
         collectedDataCheck = (g_dbSyntax == DB_SYNTAX_TSDB) ? CheckCollectedDataSingleTable_TSDB : CheckCollectedDataSingleTable;
      else
         collectedDataCheck = CheckCollectedData;
      if (!IsCheckAborted())
         collectedDataCheck(false);
      if (!IsCheckAborted())
         collectedDataCheck(true);
      if (!IsCheckAborted())
         CheckSampleAttributes();
   }
   if (!IsCheckAborted() && !CheckModuleSchemas())
      s_uncountedFailure = true;

   bool success = true;
   if (IsCheckFailed())
   {
      WriteToTerminal(L"Error during check, rolling back changes...\n");
      DBRollback(g_dbHandle);
      success = false;
   }
   else if (IsCheckStopped())
   {
      WriteToTerminal(L"Check stopped at first error found\n");
      DBRollback(g_dbHandle);
      success = false;
   }
   else if (g_dbCheckErrors == 0)
   {
      if (!DBCommit(g_dbHandle))
      {
         WriteToTerminal(L"Cannot commit transaction\n");
         success = false;
      }
   }
   else if (g_dbCheckFixes > 0)
   {
      if (GetYesNo(_T("%d errors was found, %d errors was corrected. Commit changes?"), g_dbCheckErrors, g_dbCheckFixes))
      {
         _tprintf(_T("Committing changes...\n"));
         if (DBCommit(g_dbHandle))
         {
            _tprintf(_T("Changes was successfully committed to database\n"));
         }
         else
         {
            WriteToTerminal(L"Cannot commit transaction\n");
            success = false;
         }
      }
      else
      {
         _tprintf(_T("Rolling back changes...\n"));
         if (DBRollback(g_dbHandle))
            _tprintf(_T("All changes made to database was cancelled\n"));
         g_dbCheckFixes = 0;
      }
   }
   else
   {
      DBRollback(g_dbHandle);
   }

   DBEnableReconnect(g_dbHandle, true);
   return success;
}

/**
 * Check database for errors. Returns true if check was completed and database contains no unfixed errors.
 */
bool CheckDatabase()
{
   if (g_checkDataTablesOnly)
	   _tprintf(_T("Checking database (data tables only):\n"));
   else
	   _tprintf(_T("Checking database (%s collected data):\n"), g_checkData ? _T("including") : _T("excluding"));

   // Stale TimescaleDB extension registration breaks DDL statements with error that does not indicate real cause
   if (!ValidateTimescaleDBExtension() && !g_ignoreErrors)
   {
      _tprintf(_T("Database check aborted\n"));
      return false;
   }

   // Get database format version
   int32_t major, minor;
   if (!DBGetSchemaVersion(g_dbHandle, &major, &minor))
   {
      _tprintf(_T("Unable to determine database schema version\n"));
      _tprintf(_T("Database check aborted\n"));
      return false;
   }
   if ((major > DB_SCHEMA_VERSION_MAJOR) || ((major == DB_SCHEMA_VERSION_MAJOR) && (minor > DB_SCHEMA_VERSION_MINOR)))
   {
       _tprintf(_T("Your database has format version %d.%d, this tool is compiled for version %d.%d.\n")
                   _T("You need to upgrade your server before using this database.\n"),
                major, minor, DB_SCHEMA_VERSION_MAJOR, DB_SCHEMA_VERSION_MINOR);
       _tprintf(_T("Database check aborted\n"));
       return false;
   }
   if ((major < DB_SCHEMA_VERSION_MAJOR) || ((major == DB_SCHEMA_VERSION_MAJOR) && (minor < DB_SCHEMA_VERSION_MINOR)))
   {
      _tprintf(_T("Your database has format version %d.%d, this tool is compiled for version %d.%d.\nUse \"upgrade\" command to upgrade your database first.\n"),
               major, minor, DB_SCHEMA_VERSION_MAJOR, DB_SCHEMA_VERSION_MINOR);
      _tprintf(_T("Database check aborted\n"));
      return false;
   }
   if (!CheckModuleSchemaVersions())
   {
      _tprintf(_T("Database schema extensions version check failed\n"));
      _tprintf(_T("Database check aborted\n"));
      return false;
   }

   bool completed = false;

   // Check if database is locked
   if (LockDatabase())
   {
      LIBNXDB_PERF_COUNTERS counters;
      DBGetPerfCounters(&counters);
      s_failedQueriesAtStart = counters.failedQueries;

      // Data tables are created and dropped with DDL statements, which commit an open transaction implicitly
      // on MySQL and Oracle (MySQL also returns to autocommit mode), so this stage runs after the check
      // transaction is closed. The operator confirms each statement and it takes effect immediately.
      if (g_checkDataTablesOnly || RunTransactionalChecks())
      {
         CheckDataTables();
         if (IsCheckFailed())
         {
            WriteToTerminal(L"Error during data tables check\n");
         }
         else if (IsCheckStopped())
         {
            WriteToTerminal(L"Check stopped at first error found\n");
         }
         else if (g_dbCheckErrors == 0)
         {
            _tprintf(_T("Database doesn't contain any errors\n"));
            completed = true;
         }
         else
         {
            _tprintf(_T("%d errors was found, %d errors was corrected\n"), g_dbCheckErrors, g_dbCheckFixes);
            if (g_dbCheckFixes == g_dbCheckErrors)
               _tprintf(_T("All errors in database was fixed\n"));
            else
               _tprintf(_T("Database still contain errors\n"));
            completed = true;
         }
      }

      RemoveDatabaseLock();

      MemFree(s_dciCache);
      MemFree(s_tableDciCache);
   }

   _tprintf(_T("Database check %s\n"), completed ? _T("completed") : _T("aborted"));
   return completed && (g_dbCheckFixes == g_dbCheckErrors);
}
