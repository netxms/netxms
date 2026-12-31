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
** File: dci_source.cpp
**
** Tests for use of nodes and sensors as DCI source
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <nms_users.h>
#include <testtools.h>
#include "kpi_test_session.h"

/**
 * Provides access to instance list of data collection target (never instantiated)
 */
class InstanceListAccessor : public DataCollectionTarget
{
public:
   static StringMap *get(DataCollectionTarget *target, DCObject *dco) { return (target->*(&InstanceListAccessor::getInstanceList))(dco); }
};

/**
 * Create DCI with given origin and source
 */
static DCItem *CreateItem(const shared_ptr<DataCollectionOwner>& owner, const wchar_t *name, int origin, uint32_t sourceId)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, origin, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_NONE, nullptr, owner);
   dci->setSourceNode(sourceId);
   return dci;
}

/**
 * Get ID of the object that provides data for DCI with given origin and source (0 if source cannot be used)
 */
static uint32_t ResolveSource(const shared_ptr<DataCollectionTarget>& owner, int origin, uint32_t sourceId)
{
   DCItem *dci = CreateItem(owner, L"Dummy", origin, sourceId);
   shared_ptr<DataCollectionTarget> source = owner->resolveDataSource(dci);
   delete dci;
   return (source != nullptr) ? source->getId() : 0;
}

/**
 * Check that instance discovery script is executed on source sensor
 */
static void CheckInstanceDiscovery(const shared_ptr<DataCollectionTarget>& owner, uint32_t sensorId)
{
   DCItem *dci = CreateItem(owner, L"Dummy({instance})", DS_INTERNAL, sensorId);
   dci->setInstanceDiscoveryMethod(IDM_SCRIPT);
   dci->setInstanceDiscoveryData(L"DCISourceTest");
   StringMap *instances = InstanceListAccessor::get(owner.get(), dci);
   AssertNotNull(instances);
   AssertEquals(instances->size(), 1);
   AssertTrue(instances->contains(L"dci-source-sensor"));
   delete instances;
   delete dci;
}

/**
 * Check that source reference is preserved by export and import
 */
static void CheckExportImport(DCObject *dci, uint32_t sourceId, bool isNode)
{
   json_t *json = dci->createExportRecord();
   json_t *source = json_object_get(json, "sourceNode");
   AssertTrue(json_is_object(source));
   AssertEquals(json_object_get(source, "localManagement") != nullptr, isNode);

   shared_ptr<DataCollectionOwner> noOwner;
   DCItem byGuid(json, noOwner);
   AssertEquals(byGuid.getSourceNode(), sourceId);

   json_object_del(source, "guid");
   DCItem byName(json, noOwner);
   AssertEquals(byName.getSourceNode(), sourceId);
   json_decref(json);
}

/**
 * Test DCI sources
 */
void TestDCISource()
{
   NewNodeData data((InetAddress()));
   shared_ptr<Node> gateway = make_shared<Node>(&data, 0);
   gateway->setName(L"dci-source-gateway");
   gateway->unpublish();   // Keep poll manager away from this node
   NetObjInsert(gateway, true, false);

   shared_ptr<Sensor> sensor = make_shared<Sensor>(L"dci-source-sensor", SENSOR_OTHER, gateway->getId(), static_cast<uint16_t>(1), 100u);
   NetObjInsert(sensor, true, false);
   sensor->setMgmtStatus(false);

   shared_ptr<Facility> facility = make_shared<Facility>(L"dci-source-facility");
   NetObjInsert(facility, true, false);

   StartTest(L"DCI source: resolution");
   AssertEquals(ResolveSource(facility, DS_INTERNAL, 0), facility->getId());
   AssertEquals(ResolveSource(facility, DS_NATIVE_AGENT, gateway->getId()), gateway->getId());
   static const int sensorOrigins[] = { DS_INTERNAL, DS_SCRIPT, DS_MODBUS, DS_BACNET };
   for(int origin : sensorOrigins)
      AssertEquals(ResolveSource(facility, origin, sensor->getId()), sensor->getId());
   static const int gatewayOrigins[] = { DS_NATIVE_AGENT, DS_SNMP_AGENT, DS_WEB_SERVICE, DS_MQTT };
   for(int origin : gatewayOrigins)
      AssertEquals(ResolveSource(facility, origin, sensor->getId()), gateway->getId());
   AssertEquals(ResolveSource(facility, DS_INTERNAL, facility->getId()), 0u);   // Not a node or sensor
   AssertEquals(ResolveSource(facility, DS_INTERNAL, 0x7FFFFFFF), 0u);
   EndTest();

   StartTest(L"DCI source: trusted objects");
   uint64_t trustFlag = g_flags & AF_CHECK_TRUSTED_OBJECTS;
   g_flags |= AF_CHECK_TRUSTED_OBJECTS;
   IntegerArray<uint32_t> trusted;
   AssertEquals(ResolveSource(facility, DS_MODBUS, sensor->getId()), 0u);
   trusted.add(facility->getId());
   sensor->setTrustedObjects(trusted);
   AssertEquals(ResolveSource(facility, DS_MODBUS, sensor->getId()), sensor->getId());
   AssertEquals(ResolveSource(facility, DS_NATIVE_AGENT, sensor->getId()), 0u);   // Gateway does not trust sensor
   trusted.clear();
   trusted.add(sensor->getId());
   gateway->setTrustedObjects(trusted);
   AssertEquals(ResolveSource(facility, DS_NATIVE_AGENT, sensor->getId()), gateway->getId());
   if (trustFlag == 0)
      g_flags &= ~AF_CHECK_TRUSTED_OBJECTS;
   EndTest();

   StartTest(L"DCI source: access check");
   uint32_t userId;
   AssertEquals(CreateNewUser(L"dci-source-user", false, &userId), static_cast<uint32_t>(RCC_SUCCESS));
   AssertEquals(CheckDataSourceAccess(sensor->getId(), userId), static_cast<uint32_t>(RCC_ACCESS_DENIED));
   sensor->setUserAccess(userId, OBJECT_ACCESS_READ);
   AssertEquals(CheckDataSourceAccess(sensor->getId(), userId), static_cast<uint32_t>(RCC_ACCESS_DENIED));   // No access to gateway
   gateway->setUserAccess(userId, OBJECT_ACCESS_READ);
   AssertEquals(CheckDataSourceAccess(sensor->getId(), userId), static_cast<uint32_t>(RCC_SUCCESS));
   AssertEquals(CheckDataSourceAccess(gateway->getId(), userId), static_cast<uint32_t>(RCC_SUCCESS));
   AssertEquals(CheckDataSourceAccess(facility->getId(), 0), static_cast<uint32_t>(RCC_INVALID_OBJECT_ID));
   AssertEquals(CheckSourceNodeAccess(sensor->getId(), 0), static_cast<uint32_t>(RCC_INVALID_OBJECT_ID));   // Used for chassis controller
   AssertEquals(DeleteUserDatabaseObject(userId), static_cast<uint32_t>(RCC_SUCCESS));
   EndTest();

   StartTest(L"DCI source: export and import");
   DCItem *item = CreateItem(facility, L"Dummy", DS_INTERNAL, sensor->getId());
   CheckExportImport(item, sensor->getId(), false);
   item->setSourceNode(gateway->getId());
   CheckExportImport(item, gateway->getId(), true);
   delete item;
   DCTable *table = new DCTable(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_NONE, nullptr, facility);
   table->setSourceNode(sensor->getId());
   CheckExportImport(table, sensor->getId(), false);
   delete table;
   EndTest();

   StartTest(L"DCI source: instance discovery");
   KpiTestSession session(0, L"system");
   uint32_t scriptId;
   AssertEquals(UpdateScript(L"DCISourceTest", "return [$object.name];", &scriptId, &session), static_cast<uint32_t>(RCC_SUCCESS));
   CheckInstanceDiscovery(facility, sensor->getId());
   CheckInstanceDiscovery(gateway, sensor->getId());
   shared_ptr<Sensor> sensor2 = make_shared<Sensor>(L"dci-source-sensor-2", SENSOR_OTHER, gateway->getId(), static_cast<uint16_t>(2), 101u);
   NetObjInsert(sensor2, true, false);
   CheckInstanceDiscovery(sensor2, sensor->getId());
   sensor2->deleteObject();
   EndTest();

   StartTest(L"DCI source: data collection");
   item = CreateItem(facility, L"Status", DS_INTERNAL, sensor->getId());
   uint32_t itemId = item->getId();
   AssertTrue(facility->addDCObject(item));
   shared_ptr<DCObject> dci = facility->getDCObjectById(itemId, 0);
   AssertNotNull(dci.get());
   for(int i = 0; (i < 100) && (dci->getLastValueTimestamp().asMilliseconds() == 0); i++)
   {
      facility->queueItemsForPolling();
      ThreadSleepMs(100);
   }
   AssertEquals(dci->getStatus(), ITEM_STATUS_ACTIVE);
   AssertTrue(facility->getStatus() != STATUS_UNMANAGED);
   AssertEquals(static_cast<int>(wcstol(static_cast<DCItem&>(*dci).getLastValue(), nullptr, 10)), STATUS_UNMANAGED);
   EndTest();

   dci.reset();
   facility->deleteObject();
   sensor->deleteObject();
   gateway->deleteObject();
}
