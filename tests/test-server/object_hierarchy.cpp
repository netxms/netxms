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
** File: object_hierarchy.cpp
**
** Tests for object-specific binding rules (ValidateObjectBinding / NetObj::validateParent)
** of the data center spatial model classes.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create object of given class with given name and insert it into object indexes
 */
template<typename T> static shared_ptr<T> CreateObject(const TCHAR *name)
{
   shared_ptr<T> object = make_shared<T>();
   object->setName(name);
   NetObjInsert(object, true, false);
   return object;
}

/**
 * Rack may have at most one cooling zone parent
 */
static void TestRackCoolingZoneRule()
{
   StartTest(_T("Rack may have at most one cooling zone parent"));

   shared_ptr<CoolingZone> zone1 = CreateObject<CoolingZone>(_T("cz-1"));
   shared_ptr<CoolingZone> zone2 = CreateObject<CoolingZone>(_T("cz-2"));
   shared_ptr<Rack> rack = make_shared<Rack>(_T("rack-1"), 42);
   NetObjInsert(rack, true, false);

   AssertEquals(ValidateObjectBinding(*rack, *zone1), RCC_SUCCESS);
   NetObj::linkObjects(zone1, rack);
   AssertEquals(ValidateObjectBinding(*rack, *zone1), RCC_SUCCESS);   // Same zone again is not a violation
   AssertEquals(ValidateObjectBinding(*rack, *zone2), RCC_OBJECT_HIERARCHY_VIOLATION);

   zone1->deleteObject();
   zone2->deleteObject();

   EndTest();
}

/**
 * Maintenance mode entered on rack or on container above it covers equipment installed in the rack
 */
static void TestRackMaintenancePropagation()
{
   StartTest(_T("Rack maintenance mode propagates to installed equipment"));

   shared_ptr<Container> container = CreateObject<Container>(_T("maint-container"));
   shared_ptr<Rack> rack = make_shared<Rack>(_T("maint-rack"), 42);
   NetObjInsert(rack, true, false);
   shared_ptr<Chassis> chassis = CreateObject<Chassis>(_T("maint-chassis"));
   NetObj::linkObjects(container, rack);
   NetObj::linkObjects(rack, chassis);

   rack->enterMaintenanceMode(0, _T("test"));
   AssertTrue(rack->isInMaintenanceMode());
   AssertTrue(chassis->isInMaintenanceMode());
   rack->leaveMaintenanceMode(0);
   AssertFalse(rack->isInMaintenanceMode());
   AssertFalse(chassis->isInMaintenanceMode());

   container->enterMaintenanceMode(0, _T("test"));
   AssertTrue(rack->isInMaintenanceMode());
   AssertTrue(chassis->isInMaintenanceMode());
   container->leaveMaintenanceMode(0);
   AssertFalse(rack->isInMaintenanceMode());
   AssertFalse(chassis->isInMaintenanceMode());

   chassis->deleteObject();
   rack->deleteObject();
   container->deleteObject();

   EndTest();
}

/**
 * Binding that would create a loop is rejected by common binding validation (used by all bind paths including auto-bind)
 */
static void TestBindingLoopRejected()
{
   StartTest(_T("Binding that would create a loop is rejected"));

   shared_ptr<PowerDomain> domain1 = CreateObject<PowerDomain>(_T("loop-pd-1"));
   shared_ptr<PowerDomain> domain2 = CreateObject<PowerDomain>(_T("loop-pd-2"));
   shared_ptr<PowerDomain> domain3 = CreateObject<PowerDomain>(_T("loop-pd-3"));

   AssertEquals(ValidateObjectBinding(*domain1, *domain1), RCC_OBJECT_LOOP);
   AssertEquals(ValidateObjectBinding(*domain2, *domain1), RCC_SUCCESS);
   NetObj::linkObjects(domain1, domain2);
   AssertEquals(ValidateObjectBinding(*domain3, *domain2), RCC_SUCCESS);
   NetObj::linkObjects(domain2, domain3);

   AssertEquals(ValidateObjectBinding(*domain1, *domain2), RCC_OBJECT_LOOP);
   AssertEquals(ValidateObjectBinding(*domain1, *domain3), RCC_OBJECT_LOOP);
   AssertEquals(ValidateObjectBinding(*domain3, *domain1), RCC_SUCCESS);   // Second path to the same descendant is not a loop

   shared_ptr<Collector> collector1 = CreateObject<Collector>(_T("loop-collector-1"));
   shared_ptr<Collector> collector2 = CreateObject<Collector>(_T("loop-collector-2"));
   NetObj::linkObjects(collector1, collector2);
   AssertEquals(ValidateObjectBinding(*collector1, *collector2), RCC_OBJECT_LOOP);

   domain3->deleteObject();
   domain2->deleteObject();
   domain1->deleteObject();
   collector2->deleteObject();
   collector1->deleteObject();

   EndTest();
}

/**
 * Check validation result for attributes given as JSON document
 */
template<typename T> static bool ValidateJson(const char *text)
{
   json_error_t error;
   json_t *json = json_loads(text, 0, &error);
   AssertNotNull(json);
   bool valid = T::validateAttributes(json);
   json_decref(json);
   return valid;
}

/**
 * Modify object from JSON document given as text
 */
static uint32_t ModifyFromJson(NetObj *object, const char *text)
{
   json_error_t error;
   json_t *json = json_loads(text, 0, &error);
   AssertNotNull(json);
   uint32_t rcc = object->modifyFromJSON(json, nullptr);
   json_decref(json);
   return rcc;
}

/**
 * Validation of class-specific attributes of facility, power domain and cooling zone
 */
static void TestEnergyClassAttributeValidation()
{
   StartTest(_T("Facility, power domain and cooling zone attribute validation"));

   AssertTrue(ValidateJson<PowerDomain>("{}"));
   AssertTrue(ValidateJson<PowerDomain>("{ \"domainType\": \"UPS\", \"feedTag\": \"A\", \"ratedPower\": 5000 }"));
   AssertTrue(ValidateJson<PowerDomain>("{ \"domainType\": 2, \"ratedPower\": 2147483647 }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"domainType\": \"UPSS\" }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"domainType\": 99 }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"ratedPower\": -500 }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"ratedPower\": 3000000000 }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"ratedPower\": \"500\" }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"feedTag\": 1 }"));
   AssertTrue(ValidateJson<PowerDomain>("{ \"domainType\": \"GENERATOR\", \"sourceKind\": \"RENEWABLE\" }"));
   AssertTrue(ValidateJson<PowerDomain>("{ \"sourceKind\": 3 }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"sourceKind\": \"DIESEL\" }"));
   AssertFalse(ValidateJson<PowerDomain>("{ \"sourceKind\": 4 }"));

   AssertTrue(ValidateJson<CoolingZone>("{ \"zoneType\": \"PLANT\", \"ratedCapacity\": 100000 }"));
   AssertFalse(ValidateJson<CoolingZone>("{ \"zoneType\": \"ROOM\" }"));
   AssertFalse(ValidateJson<CoolingZone>("{ \"ratedCapacity\": -1 }"));
   AssertFalse(ValidateJson<CoolingZone>("{ \"ratedCapacity\": 4294967295 }"));

   AssertTrue(ValidateJson<Facility>("{ \"settlementLag\": 10, \"providerId\": \"kpidirect\" }"));
   AssertFalse(ValidateJson<Facility>("{ \"settlementLag\": -1 }"));
   AssertFalse(ValidateJson<Facility>("{ \"settlementLag\": 4294967295 }"));
   AssertFalse(ValidateJson<Facility>("{ \"providerId\": 5 }"));

   NXCPMessage msg(CMD_CREATE_OBJECT, 1);
   AssertTrue(PowerDomain::validateAttributes(msg));
   AssertTrue(CoolingZone::validateAttributes(msg));
   AssertTrue(Facility::validateAttributes(msg));
   msg.setField(VID_DOMAIN_TYPE, static_cast<int16_t>(POWER_DOMAIN_UPS));
   msg.setField(VID_RATED_POWER, static_cast<int32_t>(5000));
   AssertTrue(PowerDomain::validateAttributes(msg));
   msg.setField(VID_RATED_POWER, static_cast<int32_t>(-5));
   AssertFalse(PowerDomain::validateAttributes(msg));
   msg.setField(VID_RATED_POWER, static_cast<int32_t>(5000));
   msg.setField(VID_DOMAIN_TYPE, static_cast<int16_t>(99));
   AssertFalse(PowerDomain::validateAttributes(msg));
   msg.setField(VID_DOMAIN_TYPE, static_cast<int16_t>(POWER_DOMAIN_GENERATOR));
   msg.setField(VID_SOURCE_KIND, static_cast<int16_t>(POWER_SOURCE_NUCLEAR));
   AssertTrue(PowerDomain::validateAttributes(msg));
   msg.setField(VID_SOURCE_KIND, static_cast<int16_t>(4));
   AssertFalse(PowerDomain::validateAttributes(msg));
   msg.setField(VID_ZONE_TYPE, static_cast<int16_t>(7));
   AssertFalse(CoolingZone::validateAttributes(msg));
   msg.setField(VID_ZONE_TYPE, static_cast<int16_t>(COOLING_ZONE_ZONE));
   msg.setField(VID_RATED_CAPACITY, static_cast<int32_t>(-1));
   AssertFalse(CoolingZone::validateAttributes(msg));
   msg.setField(VID_SETTLEMENT_LAG, static_cast<int32_t>(-1));
   AssertFalse(Facility::validateAttributes(msg));

   EndTest();

   StartTest(_T("Rejected JSON modification leaves power domain, cooling zone and facility unchanged"));

   shared_ptr<PowerDomain> domain = CreateObject<PowerDomain>(_T("validation-pd"));
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"domainType\": \"UPS\", \"feedTag\": \"A\", \"ratedPower\": 5000 } }"), RCC_SUCCESS);
   AssertEquals(static_cast<int>(domain->getDomainType()), static_cast<int>(POWER_DOMAIN_UPS));
   AssertEquals(domain->getRatedPower(), 5000);
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"domainType\": \"PDU\", \"feedTag\": \"B\", \"ratedPower\": -1 } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"domainType\": \"PDU\", \"ratedPower\": 3000000000 } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"domainType\": \"PDU\" }, \"name\": 5 }"), RCC_INVALID_ARGUMENT);
   AssertEquals(static_cast<int>(domain->getDomainType()), static_cast<int>(POWER_DOMAIN_UPS));
   AssertTrue(domain->getFeedTag().equals(L"A"));
   AssertEquals(domain->getRatedPower(), 5000);
   AssertEquals(static_cast<int>(domain->getSourceKind()), static_cast<int>(POWER_SOURCE_UNDECLARED));
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"domainType\": \"GENERATOR\", \"sourceKind\": \"NON_LOW_EMISSION\" } }"), RCC_SUCCESS);
   AssertEquals(static_cast<int>(domain->getSourceKind()), static_cast<int>(POWER_SOURCE_NON_LOW_EMISSION));
   AssertEquals(ModifyFromJson(domain.get(), "{ \"powerDomain\": { \"sourceKind\": \"COAL\" } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(static_cast<int>(domain->getSourceKind()), static_cast<int>(POWER_SOURCE_NON_LOW_EMISSION));

   shared_ptr<CoolingZone> zone = CreateObject<CoolingZone>(_T("validation-cz"));
   AssertEquals(ModifyFromJson(zone.get(), "{ \"coolingZone\": { \"zoneType\": \"PLANT\", \"ratedCapacity\": -1 } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(static_cast<int>(zone->getZoneType()), static_cast<int>(COOLING_ZONE_OTHER));
   AssertEquals(zone->getRatedCapacity(), 0);

   shared_ptr<Facility> facility = CreateObject<Facility>(_T("validation-facility"));
   AssertEquals(ModifyFromJson(facility.get(), "{ \"facility\": { \"settlementLag\": 10, \"providerId\": 5 } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(ModifyFromJson(facility.get(), "{ \"facility\": { \"settlementLag\": 4294967295 } }"), RCC_INVALID_ARGUMENT);
   AssertEquals(facility->getSettlementLag(), 5);
   AssertEquals(ModifyFromJson(facility.get(), "{ \"facility\": { \"settlementLag\": 10, \"providerId\": \"kpidirect\" } }"), RCC_SUCCESS);
   AssertEquals(facility->getSettlementLag(), 10);
   AssertTrue(facility->isEngineEnabled());

   domain->deleteObject();
   zone->deleteObject();
   facility->deleteObject();

   EndTest();
}

/**
 * Power domain may not have facility parent and power domain parent from a different facility
 */
static void TestPowerDomainFacilityRule()
{
   StartTest(_T("Power domain with facility and power domain parent inconcictency"));

   shared_ptr<Facility> facility1 = CreateObject<Facility>(_T("facility-1"));
   shared_ptr<Facility> facility2 = CreateObject<Facility>(_T("facility-2"));
   shared_ptr<PowerDomain> domain = CreateObject<PowerDomain>(_T("pd-x"));
   shared_ptr<PowerDomain> parent1 = CreateObject<PowerDomain>(_T("pd-parent-1"));
   shared_ptr<PowerDomain> parent2 = CreateObject<PowerDomain>(_T("pd-parent-2"));
   NetObj::linkObjects(facility1, domain);
   NetObj::linkObjects(facility1, parent1);
   NetObj::linkObjects(facility2, parent2);

   AssertEquals(ValidateObjectBinding(*domain, *parent1), RCC_SUCCESS);   // Same facility
   AssertEquals(ValidateObjectBinding(*domain, *parent2), RCC_OBJECT_HIERARCHY_VIOLATION);

   // Facility parent added to domain that already has power domain parent from other facility
   shared_ptr<PowerDomain> domain2 = CreateObject<PowerDomain>(_T("pd-y"));
   NetObj::linkObjects(parent2, domain2);
   AssertEquals(ValidateObjectBinding(*domain2, *facility2), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*domain2, *facility1), RCC_OBJECT_HIERARCHY_VIOLATION);

   facility1->deleteObject();
   facility2->deleteObject();

   EndTest();
}

/**
 * Direct membership in two facilities is not a bind-time error
 */
static void TestPowerDomainTwoFacilitiesAllowed()
{
   StartTest(_T("Power domain directly under two facilities is allowed"));

   shared_ptr<Facility> facility1 = CreateObject<Facility>(_T("facility-3"));
   shared_ptr<Facility> facility2 = CreateObject<Facility>(_T("facility-4"));
   shared_ptr<PowerDomain> domain = CreateObject<PowerDomain>(_T("pd-z"));
   NetObj::linkObjects(facility1, domain);

   AssertEquals(ValidateObjectBinding(*domain, *facility2), RCC_SUCCESS);

   // Power domain parent that is itself in both facilities is not a conflict for a domain in both facilities
   shared_ptr<PowerDomain> parent = CreateObject<PowerDomain>(_T("pd-parent-3"));
   NetObj::linkObjects(facility1, parent);
   NetObj::linkObjects(facility2, parent);
   NetObj::linkObjects(facility2, domain);
   AssertEquals(ValidateObjectBinding(*domain, *parent), RCC_SUCCESS);

   facility1->deleteObject();
   facility2->deleteObject();

   EndTest();
}

/**
 * Rule is evaluated through chains of power domains and for descendants of the bound object
 */
static void TestPowerDomainChainAndDescendants()
{
   StartTest(_T("Power domain rule through chains and for descendants"));

   shared_ptr<Facility> facility1 = CreateObject<Facility>(_T("facility-5"));
   shared_ptr<Facility> facility2 = CreateObject<Facility>(_T("facility-6"));
   shared_ptr<PowerDomain> top = CreateObject<PowerDomain>(_T("pd-top"));
   shared_ptr<PowerDomain> middle = CreateObject<PowerDomain>(_T("pd-middle"));
   shared_ptr<PowerDomain> leaf = CreateObject<PowerDomain>(_T("pd-leaf"));
   NetObj::linkObjects(top, middle);
   NetObj::linkObjects(middle, leaf);
   NetObj::linkObjects(facility1, leaf);

   // Nothing above leaf is in a facility yet
   AssertEquals(ValidateObjectBinding(*top, *facility1), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*middle, *facility1), RCC_SUCCESS);

   // Binding an ancestor to another facility would put leaf under facility-5 with a chain from facility-6
   AssertEquals(ValidateObjectBinding(*top, *facility2), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertEquals(ValidateObjectBinding(*middle, *facility2), RCC_OBJECT_HIERARCHY_VIOLATION);

   // Same through a new power domain parent that belongs to another facility
   shared_ptr<PowerDomain> other = CreateObject<PowerDomain>(_T("pd-other"));
   NetObj::linkObjects(facility2, other);
   AssertEquals(ValidateObjectBinding(*top, *other), RCC_OBJECT_HIERARCHY_VIOLATION);

   // Ancestor without facility lineage is fine as a new parent
   shared_ptr<PowerDomain> neutral = CreateObject<PowerDomain>(_T("pd-neutral"));
   AssertEquals(ValidateObjectBinding(*top, *neutral), RCC_SUCCESS);

   // Once top is in facility-5 the chain is consistent
   NetObj::linkObjects(facility1, top);
   AssertEquals(ValidateObjectBinding(*leaf, *facility1), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*leaf, *facility2), RCC_SUCCESS);   // Direct second facility is only a warning

   facility1->deleteObject();
   facility2->deleteObject();
   neutral->deleteObject();

   EndTest();
}

/**
 * Room containment rules: rack may have at most one room parent, rooms do not nest
 */
static void TestRoomContainmentRules()
{
   StartTest(_T("Room containment rules"));

   shared_ptr<Room> room1 = CreateObject<Room>(_T("room-1"));
   shared_ptr<Room> room2 = CreateObject<Room>(_T("room-2"));
   shared_ptr<Facility> facility = CreateObject<Facility>(_T("facility-room"));
   shared_ptr<Container> container = make_shared<Container>(_T("container-room"));
   NetObjInsert(container, true, false);
   shared_ptr<CoolingZone> zone = CreateObject<CoolingZone>(_T("cz-room"));
   shared_ptr<PowerDomain> domain = CreateObject<PowerDomain>(_T("pd-room"));
   shared_ptr<Rack> rack = make_shared<Rack>(_T("rack-room"), 42);
   NetObjInsert(rack, true, false);

   AssertEquals(ValidateObjectBinding(*room1, *facility), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*room1, *container), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*room1, *room2), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(ValidateObjectBinding(*room1, *zone), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(ValidateObjectBinding(*room1, *domain), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(ValidateObjectBinding(*container, *room1), RCC_INCOMPATIBLE_OPERATION);

   AssertEquals(ValidateObjectBinding(*rack, *room1), RCC_SUCCESS);
   NetObj::linkObjects(room1, rack);
   AssertEquals(ValidateObjectBinding(*rack, *room1), RCC_SUCCESS);   // Same room again is not a violation
   AssertEquals(ValidateObjectBinding(*rack, *room2), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertEquals(ValidateObjectBinding(*rack, *zone), RCC_SUCCESS);    // Spatial and thermal parents are independent

   room1->deleteObject();
   room2->deleteObject();
   facility->deleteObject();
   container->deleteObject();
   zone->deleteObject();
   domain->deleteObject();

   EndTest();
}

/**
 * Rack footprint defaults and floor plan placement flag handling
 */
static void TestRackRoomPlacement()
{
   StartTest(_T("Rack footprint defaults and room placement flag"));

   shared_ptr<Room> room = CreateObject<Room>(_T("room-3"));
   shared_ptr<Rack> rack = make_shared<Rack>(_T("rack-placement"), 0);
   NetObjInsert(rack, true, false);
   AssertEquals(rack->getHeight(), 42);
   AssertEquals(rack->getWidth(), DEFAULT_RACK_WIDTH);
   AssertEquals(rack->getDepth(), DEFAULT_RACK_DEPTH);
   AssertFalse(rack->isPlacedInRoom());

   shared_ptr<Rack> wideRack = make_shared<Rack>(_T("rack-wide"), 47, 800, 1200);
   AssertEquals(wideRack->getWidth(), 800);
   AssertEquals(wideRack->getDepth(), 1200);

   NetObj::linkObjects(room, rack);
   json_t *json = json_pack("{s:{s:b,s:i,s:i,s:i}}", "roomPlacement", "placed", 1, "x", 1200, "y", 2400, "rotation", 450);
   AssertEquals(rack->modifyFromJSON(json, nullptr), RCC_SUCCESS);
   json_decref(json);
   AssertTrue(rack->isPlacedInRoom());
   AssertEquals(rack->getRoomX(), 1200);
   AssertEquals(rack->getRoomY(), 2400);
   AssertEquals(rack->getRoomRotation(), 90);

   json = json_pack("{s:{s:i}}", "roomPlacement", "rotation", -90);
   AssertEquals(rack->modifyFromJSON(json, nullptr), RCC_SUCCESS);
   json_decref(json);
   AssertEquals(rack->getRoomRotation(), 270);

   json = json_pack("{s:i}", "width", 0);
   AssertEquals(rack->modifyFromJSON(json, nullptr), RCC_INVALID_ARGUMENT);
   json_decref(json);
   AssertEquals(rack->getWidth(), DEFAULT_RACK_WIDTH);

   // Placement is only valid for the room it was made in
   NetObj::unlinkObjects(room.get(), rack.get());
   AssertFalse(rack->isPlacedInRoom());

   EndTest();
}

/**
 * Room outline handling and floor area calculation
 */
static void TestRoomOutline()
{
   StartTest(_T("Room outline and floor area"));

   // Rectangular outline generated from width and depth
   json_t *json = json_pack("{s:s,s:i,s:i}", "roomType", "COMPUTER_ROOM", "width", 12000, "depth", 8000);
   shared_ptr<Room> room = make_shared<Room>(_T("room-rect"), json);
   json_decref(json);
   AssertEquals(static_cast<int32_t>(room->getRoomType()), static_cast<int32_t>(ROOM_COMPUTER_ROOM));
   AssertEquals(room->getOutline().size(), 4);
   AssertTrue(fabs(room->getArea() - 96.0) < 0.000001);

   // L-shaped outline: 10 x 10 m with 4 x 6 m notch, vertices in clockwise order
   json = json_pack("{s:{s:[{s:i,s:i},{s:i,s:i},{s:i,s:i},{s:i,s:i},{s:i,s:i},{s:i,s:i}]}}", "room", "outline",
      "x", 0, "y", 0, "x", 0, "y", 10000, "x", 6000, "y", 10000, "x", 6000, "y", 4000, "x", 10000, "y", 4000, "x", 10000, "y", 0);
   AssertEquals(room->NetObj::modifyFromJSON(json, nullptr), RCC_SUCCESS);
   json_decref(json);
   AssertEquals(room->getOutline().size(), 6);
   AssertTrue(fabs(room->getArea() - 76.0) < 0.000001);

   // Invalid outline is rejected and leaves existing one intact
   json = json_pack("{s:{s:[{s:i,s:i},{s:i,s:i}]}}", "room", "outline", "x", 0, "y", 0, "x", 1000, "y", 1000);
   AssertEquals(room->NetObj::modifyFromJSON(json, nullptr), RCC_INVALID_ARGUMENT);
   json_decref(json);
   AssertEquals(room->getOutline().size(), 6);

   json = json_pack("{s:{s:s}}", "room", "roomType", "KITCHEN");
   AssertEquals(room->NetObj::modifyFromJSON(json, nullptr), RCC_INVALID_ARGUMENT);
   json_decref(json);

   EndTest();
}

/**
 * Room and rack placement attributes and creation methods in NXSL
 */
static void TestRoomNXSL()
{
   StartTest(_T("Room and rack placement in NXSL"));

   shared_ptr<Container> container = make_shared<Container>(_T("container-nxsl-room"));
   NetObjInsert(container, true, false);

   static const wchar_t *script =
      L"room = $object.createRoom(\"nxsl-room\", 0, 12000, 8000, 3000);\n"
      L"assert(room != null);\n"
      L"assert(classof(room) == \"Room\");\n"
      L"assert(room.roomType == 0);\n"
      L"assert(room.roomTypeName == \"COMPUTER_ROOM\");\n"
      L"assert(room.height == 3000);\n"
      L"assert(room.area == 96);\n"
      L"assert(room.gridTileSize == 0);\n"
      L"assert(room.gridLabelsName == \"NONE\");\n"
      L"assert(room.backgroundImage == null);\n"
      L"assert(room.outline.size == 4);\n"
      L"assert(room.outline[2][\"x\"] == 12000);\n"
      L"assert(room.outline[2][\"y\"] == 8000);\n"
      L"assert(room.isAutoBindEnabled == false);\n"
      L"rack = room.createRack(\"nxsl-rack\");\n"
      L"assert(rack.height == 42);\n"
      L"assert(rack.width == 600);\n"
      L"assert(rack.depth == 1000);\n"
      L"assert(rack.isPlacedInRoom == false);\n"
      L"assert(rack.roomX == 0);\n"
      L"assert(rack.roomRotation == 0);\n"
      L"assert(rack.room.id == room.id);\n"
      L"wideRack = $object.createRack(\"nxsl-rack-wide\", 47, 800, 1200);\n"
      L"assert(wideRack.height == 47);\n"
      L"assert(wideRack.width == 800);\n"
      L"assert(wideRack.depth == 1200);\n"
      L"assert(wideRack.room == null);\n";

   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(script, new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
      WriteToTerminalEx(L"\n   Compilation error: %s\n", diag.errorText.cstr());
   AssertNotNull(vm);
   SetupServerScriptVM(vm, container, shared_ptr<DCObjectInfo>());
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(L"\n   Script error: %s\n", vm->getErrorText());
   AssertTrue(success);
   delete vm;

   container->deleteObject();

   EndTest();
}

/**
 * Client session that counts audit records instead of writing them to audit log
 */
class AuditCountingSession : public GenericClientSession
{
public:
   mutable int count;

   AuditCountingSession() : GenericClientSession()
   {
      m_id = 1;
      m_systemAccessRights = ~static_cast<uint64_t>(0);
      count = 0;
   }

   virtual void writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const override
   {
      count++;
   }

   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const override
   {
      count++;
   }

   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const override
   {
      count++;
   }
};

/**
 * Move of rack between rooms and cooling zones: binding to new parent of the same class is validated
 * with old parent treated as removed, failed move leaves object with old parent
 */
static void TestRackMove()
{
   StartTest(_T("Rack move between rooms and cooling zones"));

   AuditCountingSession session;
   shared_ptr<Room> room1 = CreateObject<Room>(_T("move-room-1"));
   shared_ptr<Room> room2 = CreateObject<Room>(_T("move-room-2"));
   shared_ptr<CoolingZone> zone1 = CreateObject<CoolingZone>(_T("move-cz-1"));
   shared_ptr<CoolingZone> zone2 = CreateObject<CoolingZone>(_T("move-cz-2"));
   shared_ptr<Rack> rack = make_shared<Rack>(_T("move-rack"), 42);
   NetObjInsert(rack, true, false);
   NetObj::linkObjects(room1, rack);
   NetObj::linkObjects(zone1, rack);
   rack->setFlag(RKF_PLACED_IN_ROOM);

   AssertEquals(ValidateObjectBinding(*rack, *room2), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertEquals(ValidateObjectBinding(*rack, *room2, room1.get()), RCC_SUCCESS);
   AssertEquals(ValidateObjectBinding(*rack, *room2, zone1.get()), RCC_OBJECT_HIERARCHY_VIOLATION);   // Replacing other parent does not help

   AssertEquals(MoveObject(rack, room1, room2, &session), RCC_SUCCESS);
   AssertTrue(rack->isDirectParent(room2->getId()));
   AssertFalse(rack->isDirectParent(room1->getId()));
   AssertTrue(rack->isDirectParent(zone1->getId()));
   AssertFalse(rack->isPlacedInRoom());   // Placement was made in old room
   AssertEquals(session.count, 3);

   // Old parent is no longer a parent
   AssertEquals(MoveObject(rack, room1, room2, &session), RCC_INVALID_ARGUMENT);

   // Cooling zone parent replaced by room while rack already has a room
   AssertEquals(MoveObject(rack, zone1, room1, &session), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertTrue(rack->isDirectParent(zone1->getId()));
   AssertTrue(rack->isDirectParent(room2->getId()));
   AssertFalse(rack->isDirectParent(room1->getId()));

   AssertEquals(MoveObject(rack, zone1, zone2, &session), RCC_SUCCESS);
   AssertTrue(rack->isDirectParent(zone2->getId()));
   AssertFalse(rack->isDirectParent(zone1->getId()));

   // Same parent is a no-op
   AssertEquals(MoveObject(rack, zone2, zone2, &session), RCC_SUCCESS);
   AssertTrue(rack->isDirectParent(zone2->getId()));
   AssertEquals(session.count, 6);

   room1->deleteObject();
   room2->deleteObject();
   zone1->deleteObject();
   zone2->deleteObject();

   EndTest();
}

/**
 * Move of power domain from facility to power domain of another facility, loop and template checks
 */
static void TestPowerDomainMove()
{
   StartTest(_T("Power domain move between facility lineages"));

   AuditCountingSession session;
   shared_ptr<Facility> facility1 = CreateObject<Facility>(_T("move-facility-1"));
   shared_ptr<Facility> facility2 = CreateObject<Facility>(_T("move-facility-2"));
   shared_ptr<PowerDomain> domain = CreateObject<PowerDomain>(_T("move-pd"));
   shared_ptr<PowerDomain> child = CreateObject<PowerDomain>(_T("move-pd-child"));
   shared_ptr<PowerDomain> parent2 = CreateObject<PowerDomain>(_T("move-pd-parent-2"));
   NetObj::linkObjects(facility1, domain);
   NetObj::linkObjects(domain, child);
   NetObj::linkObjects(facility2, parent2);

   AssertEquals(ValidateObjectBinding(*domain, *parent2), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertEquals(ValidateObjectBinding(*domain, *parent2, facility1.get()), RCC_SUCCESS);

   // Descendant with its own facility-1 membership still conflicts with facility-2 lineage
   NetObj::linkObjects(facility1, child);
   AssertEquals(MoveObject(domain, facility1, parent2, &session), RCC_OBJECT_HIERARCHY_VIOLATION);
   AssertTrue(domain->isDirectParent(facility1->getId()));
   NetObj::unlinkObjects(facility1.get(), child.get());

   AssertEquals(MoveObject(domain, facility1, parent2, &session), RCC_SUCCESS);
   AssertTrue(domain->isDirectParent(parent2->getId()));
   AssertFalse(domain->isDirectParent(facility1->getId()));

   // Move under own descendant
   AssertEquals(MoveObject(domain, parent2, child, &session), RCC_OBJECT_LOOP);
   AssertTrue(domain->isDirectParent(parent2->getId()));

   // Template links are not part of object hierarchy
   shared_ptr<Template> tmpl = make_shared<Template>(_T("move-template"));
   NetObjInsert(tmpl, true, false);
   AssertEquals(MoveObject(domain, parent2, tmpl, &session), RCC_INCOMPATIBLE_OPERATION);
   AssertTrue(domain->isDirectParent(parent2->getId()));

   tmpl->deleteObject();
   facility1->deleteObject();
   facility2->deleteObject();

   EndTest();
}

/**
 * Get flags of custom attribute (0 if attribute does not exist)
 */
static uint32_t GetAttributeFlags(const NetObj& object, const wchar_t *name)
{
   uint32_t flags = 0;
   object.forEachCustomAttribute(
      [name, &flags] (const wchar_t *n, const CustomAttribute *attr) -> EnumerationCallbackResult
      {
         if (!wcscmp(n, name))
         {
            flags = attr->flags;
            return _STOP;
         }
         return _CONTINUE;
      });
   return flags;
}

/**
 * Inherited custom attributes of old parent are replaced by those of new parent without conflict
 */
static void TestMoveInheritedAttributes()
{
   StartTest(_T("Object move replaces inherited custom attributes"));

   AuditCountingSession session;
   shared_ptr<Container> container1 = CreateObject<Container>(_T("move-container-1"));
   shared_ptr<Container> container2 = CreateObject<Container>(_T("move-container-2"));
   shared_ptr<Container> child = CreateObject<Container>(_T("move-container-child"));
   container1->setCustomAttribute(L"location", SharedString(L"A"), StateChange::SET);
   container1->setCustomAttribute(L"only1", SharedString(L"x"), StateChange::SET);
   container2->setCustomAttribute(L"location", SharedString(L"B"), StateChange::SET);
   NetObj::linkObjects(container1, child);
   AssertTrue(!wcscmp(child->getCustomAttribute(L"location").cstr(), L"A"));

   AssertEquals(MoveObject(child, container1, container2, &session), RCC_SUCCESS);
   AssertTrue(!wcscmp(child->getCustomAttribute(L"location").cstr(), L"B"));
   AssertEquals(GetAttributeFlags(*child, L"location") & CAF_CONFLICT, 0u);
   AssertTrue(child->getCustomAttribute(L"only1").isNull());

   container1->deleteObject();
   container2->deleteObject();

   EndTest();
}

/**
 * Object that runs given callback once, on the first call to one of virtual methods used by code that walks
 * through object relation lists
 */
template<typename T> class CallbackObject : public T
{
private:
   mutable std::function<void ()> m_callback;
   bool m_callbackOnClassCheck = false;

   void runCallback() const
   {
      if (m_callback == nullptr)
         return;
      std::function<void ()> callback = std::move(m_callback);
      m_callback = nullptr;
      callback();
   }

public:
   /**
    * Set callback. Class check is optional trigger because getChildren() and getParents() with type filter do it with list locked.
    */
   void setCallback(std::function<void ()> callback, bool onClassCheck = false)
   {
      m_callbackOnClassCheck = onClassCheck;
      m_callback = callback;
   }

   virtual int getObjectClass() const override
   {
      if (m_callbackOnClassCheck)
         runCallback();
      return T::getObjectClass();
   }

   virtual bool isDataCollectionTarget() const override
   {
      runCallback();
      return T::isDataCollectionTarget();
   }

   virtual int getRackPlacement(json_t *element) const override
   {
      runCallback();
      return T::getRackPlacement(element);
   }

   virtual json_t *getChassisPlacement() const override
   {
      runCallback();
      return T::getChassisPlacement();
   }

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override
   {
      runCallback();
      T::calculateCompoundStatus(forcedRecalc);
   }

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override
   {
      runCallback();
      return T::createNXSLObject(vm);
   }
};

/**
 * Check that code walking through children of an object does not keep child list locked while it calls the children:
 * sibling is unlinked by callback called from the first child, which blocks forever if the list is locked.
 */
template<typename P, typename C> static void CheckChildTraversal(const wchar_t *name, std::function<void (P*)> traversal, bool onClassCheck = false)
{
   StartTest(name);

   shared_ptr<P> parent = CreateObject<P>(L"traversal-parent");
   shared_ptr<CallbackObject<C>> child = CreateObject<CallbackObject<C>>(L"traversal-child");
   shared_ptr<Container> sibling = CreateObject<Container>(L"traversal-sibling");
   NetObj::linkObjects(parent, child);
   NetObj::linkObjects(parent, sibling);

   // Shared with thread because it can outlive this function if assertion fails
   auto completed = make_shared<Condition>(true);
   ThreadPoolExecute(g_mainThreadPool,
      [parent, child, sibling, traversal, onClassCheck, completed] () -> void
      {
         child->setCallback([parent, sibling] () { NetObj::unlinkObjects(parent.get(), sibling.get()); }, onClassCheck);
         traversal(parent.get());
         completed->set();
      });
   AssertTrue(completed->wait(10000));
   AssertFalse(parent->isDirectChild(sibling->getId()));
   AssertTrue(parent->isDirectChild(child->getId()));

   sibling->deleteObject();
   child->deleteObject();
   parent->deleteObject();

   EndTest();
}

/**
 * Object relation lists are not locked while related objects are called
 */
static void TestRelationListTraversal()
{
   CheckChildTraversal<Rack, Chassis>(L"Child list is not locked by rack layout",
      [] (Rack *rack) { json_decref(rack->getRackLayout(0)); });

   CheckChildTraversal<Chassis, Node>(L"Child list is not locked by chassis layout",
      [] (Chassis *chassis) { json_decref(chassis->getChassisLayout(0)); });

   CheckChildTraversal<Container, Node>(L"Child list is not locked by node search",
      [] (Container *container)
      {
         SharedObjectArray<Node> nodes;
         container->addChildNodesToList(&nodes, 0);
         AssertEquals(nodes.size(), 1);
      }, true);

   CheckChildTraversal<Container, Chassis>(L"Child list is not locked by data collection target search",
      [] (Container *container)
      {
         SharedObjectArray<DataCollectionTarget> targets;
         container->addChildDCTargetsToList(&targets, 0);
         AssertEquals(targets.size(), 1);
      });

   CheckChildTraversal<Container, Chassis>(L"Child list is not locked by NXSL attribute \"children\"",
      [] (Container *container)
      {
         NXSL_VM vm(new NXSL_ServerEnv());
         vm.destroyValue(container->getChildrenForNXSL(&vm));
      });

   CheckChildTraversal<Node, Interface>(L"Child list is not locked by NXSL attribute \"interfaces\"",
      [] (Node *node)
      {
         NXSL_VM vm(new NXSL_ServerEnv());
         vm.destroyValue(node->getInterfacesForNXSL(&vm));
      });

   StartTest(L"Parent list is not locked by status update of parents");
   shared_ptr<CallbackObject<Container>> parent1 = CreateObject<CallbackObject<Container>>(L"traversal-parent-1");
   shared_ptr<Container> parent2 = CreateObject<Container>(L"traversal-parent-2");
   shared_ptr<NetworkMap> map = CreateObject<NetworkMap>(L"traversal-map");
   map->setFlag(MF_CALCULATE_STATUS);
   NetObj::linkObjects(parent1, map);
   NetObj::linkObjects(parent2, map);
   auto completed = make_shared<Condition>(true);
   ThreadPoolExecute(g_mainThreadPool,
      [parent1, parent2, map, completed] () -> void
      {
         parent1->setCallback([parent2, map] () { NetObj::unlinkObjects(parent2.get(), map.get()); });
         map->calculateCompoundStatus(true);
         completed->set();
      });
   AssertTrue(completed->wait(10000));
   AssertFalse(map->isDirectParent(parent2->getId()));
   map->deleteObject();
   parent1->deleteObject();
   parent2->deleteObject();
   EndTest();
}

/**
 * Entry point
 */
void TestObjectHierarchy()
{
   TestRackCoolingZoneRule();
   TestRackMaintenancePropagation();
   TestBindingLoopRejected();
   TestEnergyClassAttributeValidation();
   TestPowerDomainFacilityRule();
   TestPowerDomainTwoFacilitiesAllowed();
   TestPowerDomainChainAndDescendants();
   TestRoomContainmentRules();
   TestRackRoomPlacement();
   TestRoomOutline();
   TestRoomNXSL();
   TestRackMove();
   TestPowerDomainMove();
   TestMoveInheritedAttributes();
   TestRelationListTraversal();
}
