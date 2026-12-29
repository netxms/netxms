/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: nxsl_classes.cpp
**
**/

#include "nxcore.h"
#include <entity_mib.h>
#include <ethernet_ip.h>
#include <nxbacnet.h>
#include <nxcore_agent_tunnel.h>
#include <nxcore_websvc.h>
#include <netxms_maps.h>
#include <asset_management.h>
#include <nms_users.h>
#include <nms_pkg.h>
#include <nxai.h>
#include <nddrv.h>
#include <device-backup.h>
#include <nxassess.h>
#include <nxcore_netconf.h>
#include <nxnetconf.h>

/**
 * Maintenance journal access
 */
bool AddMaintenanceJournalRecord(uint32_t objectId, uint32_t userId, const TCHAR *description);
NXSL_Value *ReadMaintenanceJournal(const shared_ptr<NetObj>& object, NXSL_VM *vm, time_t startTime, time_t endTime);

/**
 * SSH session handle for NXSL
 */
struct SSHSessionData
{
   shared_ptr<SSHInteractiveChannel> channel;
   uint32_t nodeId;

   SSHSessionData(const shared_ptr<SSHInteractiveChannel>& ch, uint32_t node) : channel(ch)
   {
      nodeId = node;
   }

   ~SSHSessionData()
   {
      if (channel != nullptr && channel->isConnected())
      {
         channel->close();
      }
   }
};

/**
 * NETCONF session handle for NXSL. Server side is stateless - each operation is executed
 * as separate request via node's effective NETCONF proxy, and consecutive calls may be
 * served by different pooled NETCONF sessions on the proxy agent. Operations whose effect
 * is bound to a NETCONF session (lock/unlock, kill-session, non-persistent confirmed
 * commit) are therefore not supported through this class.
 */
struct NetconfSessionData
{
   shared_ptr<Node> node;
   MutableString lastError;

   NetconfSessionData(const shared_ptr<Node>& n) : node(n) { }
};

/**
 * Safely get pointer from object data
 */
template<typename T> static T *SharedObjectFromData(NXSL_Object *nxslObject)
{
   void *data = nxslObject->getData();
   return (data != nullptr) ? static_cast<shared_ptr<T>*>(data)->get() : nullptr;
}

/**
 * Write audit record for object modification made by NXSL method
 */
static void AuditObjectModification(NXSL_VM *vm, NXSL_Object *object, const wchar_t *method)
{
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Object %s modified by script (%s called)", netobj->getName(), method);
}

/**
 * Generic implementation for flag changing methods
 */
static int ChangeFlagMethod(NXSL_Object *object, NXSL_Value *arg, NXSL_Value **result, uint32_t flag, bool invert, const wchar_t *methodName)
{
   NetObj *nobject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   if (arg->isTrue())
   {
      if (invert)
         nobject->clearFlag(flag);
      else
         nobject->setFlag(flag);
   }
   else
   {
      if (invert)
         nobject->setFlag(flag);
      else
         nobject->clearFlag(flag);
   }
   object->vm()->writeAuditLog(AUDIT_OBJECTS, true, nobject->getId(), L"Object %s modified by script (%s(%s) called)",
      nobject->getName(), methodName, arg->isTrue() ? L"true" : L"false");

   *result = object->vm()->createValue(true);
   return 0;
}

/**
 * NetObj::bind(object)
 */
NXSL_METHOD_DEFINITION(NetObj, bind)
{
   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   if ((thisObject->getObjectClass() != OBJECT_CONTAINER) && (thisObject->getObjectClass() != OBJECT_COLLECTOR) &&
       (thisObject->getObjectClass() != OBJECT_FACILITY) && (thisObject->getObjectClass() != OBJECT_POWERDOMAIN) &&
       (thisObject->getObjectClass() != OBJECT_COOLINGZONE) && (thisObject->getObjectClass() != OBJECT_SERVICEROOT))
      return NXSL_ERR_BAD_CLASS;

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslChild = argv[0]->getValueAsObject();
   if (!nxslChild->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<NetObj> child = *static_cast<shared_ptr<NetObj>*>(nxslChild->getData());
   uint32_t rcc = ValidateObjectBinding(*child, *thisObject);
   if (rcc == RCC_INCOMPATIBLE_OPERATION)
      return NXSL_ERR_BAD_CLASS;
   if (rcc != RCC_SUCCESS)
      return NXSL_ERR_INVALID_OBJECT_OPERATION;

   if (NetObj::linkObjects(thisObject, child))
   {
      thisObject->calculateCompoundStatus();
      vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"%s %s [%u] bound to %s %s [%u] by script",
         child->getObjectClassName(), child->getName(), child->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
      *result = vm->createValue(true);
   }
   else
   {
      *result = vm->createValue(false);
   }

   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::bindTo(object)
 */
NXSL_METHOD_DEFINITION(NetObj, bindTo)
{
   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslParent = argv[0]->getValueAsObject();
   if (!nxslParent->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<NetObj> parent = *static_cast<shared_ptr<NetObj>*>(nxslParent->getData());
   if ((parent->getObjectClass() != OBJECT_CONTAINER) && (parent->getObjectClass() != OBJECT_COLLECTOR) &&
       (parent->getObjectClass() != OBJECT_FACILITY) && (parent->getObjectClass() != OBJECT_POWERDOMAIN) &&
       (parent->getObjectClass() != OBJECT_COOLINGZONE) && (parent->getObjectClass() != OBJECT_SERVICEROOT))
      return NXSL_ERR_BAD_CLASS;

   uint32_t rcc = ValidateObjectBinding(*thisObject, *parent);
   if (rcc == RCC_INCOMPATIBLE_OPERATION)
      return NXSL_ERR_BAD_CLASS;
   if (rcc != RCC_SUCCESS)
      return NXSL_ERR_INVALID_OBJECT_OPERATION;

   if (NetObj::linkObjects(parent, thisObject))
   {
      parent->calculateCompoundStatus();
      vm->writeAuditLog(AUDIT_OBJECTS, true, parent->getId(), L"%s %s [%u] bound to %s %s [%u] by script",
         thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId(), parent->getObjectClassName(), parent->getName(), parent->getId());
      *result = vm->createValue(true);
   }
   else
   {
      *result = vm->createValue(false);
   }

   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::calculateDowntime(tag, periodStart, periodEnd)
 */
NXSL_METHOD_DEFINITION(NetObj, calculateDowntime)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (!argv[1]->isInteger() || !argv[2]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   uint32_t objectId = static_cast<shared_ptr<NetObj>*>(object->getData())->get()->getId();
   StructArray<DowntimeInfo> downtimes = CalculateDowntime(objectId, static_cast<time_t>(argv[1]->getValueAsInt64()), static_cast<time_t>(argv[2]->getValueAsInt64()), argv[0]->getValueAsCString());
   if (!downtimes.isEmpty())
   {
      NXSL_Array *a = new NXSL_Array(vm);
      for(int i = 0; i < downtimes.size(); i++)
         a->append(vm->createValue(vm->createObject(&g_nxslDowntimeInfoClass, MemCopyBlock(downtimes.get(i), sizeof(DowntimeInfo)))));
      *result = vm->createValue(a);
   }
   else
   {
      *result = vm->createValue();
   }

   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::clearGeoLocation()
 */
NXSL_METHOD_DEFINITION(NetObj, clearGeoLocation)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->setGeoLocation(GeoLocation());
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Geolocation of object %s cleared by script", netobj->getName());
   *result = vm->createValue(true);
   return 0;
}

/**
 * Create user agent notification
 * Syntax:
 *    createUserAgentNotification(message, startTime, endTime, showOnStartup)
 * where:
 *     message       - message to be sent
 *     startTime     - start time of message delivery
 *     endTime       - end time of message delivery
 *     showOnStartup - true to show message on startup (optional, defaults to false)
 * Return value:
 *     message id
 */
NXSL_METHOD_DEFINITION(NetObj, createUserAgentNotification)
{
   if ((argc < 3) || (argc > 4))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (!argv[1]->isInteger() || !argv[2]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if (!vm->validateAccess(NXSL_AC_SYSTEM, SYSTEM_ACCESS_UA_NOTIFICATIONS))
   {
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }

   uint32_t len = MAX_USER_AGENT_MESSAGE_SIZE;
   const TCHAR *message = argv[0]->getValueAsString(&len);
   IntegerArray<uint32_t> idList(16,16);
   idList.add(static_cast<shared_ptr<NetObj>*>(object->getData())->get()->getId());
   time_t startTime = static_cast<time_t>(argv[1]->getValueAsInt64());
   time_t endTime = static_cast<time_t>(argv[2]->getValueAsInt64());

   UserAgentNotificationItem *n = CreateNewUserAgentNotification(message, idList, startTime, endTime, (argc > 3) ? argv[3]->getValueAsBoolean() : false, vm->getUserId());
   vm->writeAuditLog(AUDIT_OBJECTS, true, idList.get(0), L"User support application notification %u created by script", n->getId());
   *result = vm->createValue(n->getId());
   n->decRefCount();
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::delete()
 */
NXSL_METHOD_DEFINITION(NetObj, delete)
{
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_DELETE, netobj) || (ValidateObjectDeletion(*netobj) != RCC_SUCCESS))
   {
      *result = vm->createValue(false);
      return 0;
   }
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Object %s deleted by script", netobj->getName());
   netobj->deleteObject();
   *result = vm->createValue(true);
   return 0;
}

/**
 * NetObj::deleteCustomAttribute(name)
 * Returns last attribute value
 */
NXSL_METHOD_DEFINITION(NetObj, deleteCustomAttribute)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   const TCHAR *name = argv[0]->getValueAsCString();
   if (IsInternalCustomAttribute(name))
   {
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }

   NXSL_Value *value = netobj->getCustomAttributeForNXSL(vm, name);
   *result = (value != nullptr) ? value : vm->createValue();
   netobj->deleteCustomAttribute(name);
   if (value != nullptr)
      vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), value->getValueAsCString(), nullptr, 'T',
         L"Custom attribute \"%s\" of object %s deleted by script", name, netobj->getName());
   return 0;
}

/**
 * NetObj::enterMaintenance(comment)
 */
NXSL_METHOD_DEFINITION(NetObj, enterMaintenance)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MAINTENANCE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (argc > 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if ((argc != 0) && !argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->enterMaintenanceMode(vm->getUserId(), (argc != 0) ? argv[0]->getValueAsCString() : nullptr);
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Requested maintenance mode enter for object %s [%u] by script", netobj->getName(), netobj->getId());
   *result = vm->createValue(true);
   return 0;
}

/**
 * NetObj::expandString() method
 */
NXSL_METHOD_DEFINITION(NetObj, expandString)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *n = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   *result = vm->createValue(n->expandText(argv[0]->getValueAsCString()));
   return 0;
}

/**
 * Schedule forced poll on poller thread pool.
 * Returns true on success, false on access denial or when poll type is not applicable to the object.
 */
template<bool (Pollable::*IsAvailable)() const, void (Pollable::*DoForcedPoll)(PollerInfo*), PollerType Type>
static int ScheduleForcedPoll(NXSL_VM *vm, NXSL_Object *object, NXSL_Value **result)
{
   const shared_ptr<NetObj>& netObj = *static_cast<shared_ptr<NetObj>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, netObj.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   Pollable *pollable = netObj->getAsPollable();
   if ((pollable == nullptr) || !(pollable->*IsAvailable)())
   {
      *result = vm->createValue(false);
      return 0;
   }
   ThreadPoolExecute(g_pollerThreadPool, pollable, DoForcedPoll, RegisterPoller(Type, netObj));
   *result = vm->createValue(true);
   return 0;
}

/**
 * NetObj::forceAutobindPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceAutobindPoll)
{
   return ScheduleForcedPoll<&Pollable::isAutobindPollAvailable, &Pollable::doForcedAutobindPoll, PollerType::AUTOBIND>(vm, object, result);
}

/**
 * NetObj::forceConfigurationPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceConfigurationPoll)
{
   return ScheduleForcedPoll<&Pollable::isConfigurationPollAvailable, &Pollable::doForcedConfigurationPoll, PollerType::CONFIGURATION>(vm, object, result);
}

/**
 * NetObj::forceDiscoveryPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceDiscoveryPoll)
{
   return ScheduleForcedPoll<&Pollable::isDiscoveryPollAvailable, &Pollable::doForcedDiscoveryPoll, PollerType::DISCOVERY>(vm, object, result);
}

/**
 * NetObj::forceInstanceDiscoveryPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceInstanceDiscoveryPoll)
{
   return ScheduleForcedPoll<&Pollable::isInstanceDiscoveryPollAvailable, &Pollable::doForcedInstanceDiscoveryPoll, PollerType::INSTANCE_DISCOVERY>(vm, object, result);
}

/**
 * NetObj::forceMapUpdatePoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceMapUpdatePoll)
{
   return ScheduleForcedPoll<&Pollable::isMapUpdatePollAvailable, &Pollable::doForcedMapUpdatePoll, PollerType::MAP_UPDATE>(vm, object, result);
}

/**
 * NetObj::forceRoutingTablePoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceRoutingTablePoll)
{
   return ScheduleForcedPoll<&Pollable::isRoutingTablePollAvailable, &Pollable::doForcedRoutingTablePoll, PollerType::ROUTING_TABLE>(vm, object, result);
}

/**
 * NetObj::forceStatusPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceStatusPoll)
{
   return ScheduleForcedPoll<&Pollable::isStatusPollAvailable, &Pollable::doForcedStatusPoll, PollerType::STATUS>(vm, object, result);
}

/**
 * NetObj::forceTopologyPoll()
 */
NXSL_METHOD_DEFINITION(NetObj, forceTopologyPoll)
{
   return ScheduleForcedPoll<&Pollable::isTopologyPollAvailable, &Pollable::doForcedTopologyPoll, PollerType::TOPOLOGY>(vm, object, result);
}

/**
 * NetObj::getCustomAttribute(name)
 */
NXSL_METHOD_DEFINITION(NetObj, getCustomAttribute)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NXSL_Value *value = static_cast<shared_ptr<NetObj>*>(object->getData())->get()->getCustomAttributeForNXSL(vm, argv[0]->getValueAsCString());
   *result = (value != nullptr) ? value : vm->createValue();
   return 0;
}

/**
 * NetObj::getResponsibleUsers(tag)
 */
NXSL_METHOD_DEFINITION(NetObj, getResponsibleUsers)
{
   if (!argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;

   NXSL_Array *array = new NXSL_Array(vm);
   unique_ptr<StructArray<ResponsibleUser>> responsibleUsers = static_cast<shared_ptr<NetObj>*>(object->getData())->get()->getAllResponsibleUsers(argv[0]->isNull() ? nullptr : argv[0]->getValueAsCString());
   unique_ptr<ObjectArray<UserDatabaseObject>> userDB = FindUserDBObjects(*responsibleUsers);
   userDB->setOwner(Ownership::False);
   for(int i = 0; i < userDB->size(); i++)
   {
      array->append(userDB->get(i)->createNXSLObject(vm));
   }
   *result = vm->createValue(array);
   return 0;
}

/**
 * Generic implementation for NetObj methods isParent, isChild, isDirectParent, isDirectChild
 */
template<bool (NObject::*method)(uint32_t) const> int TestObjectRelation(NXSL_VM *vm, NXSL_Object *object, NXSL_Value *arg, NXSL_Value **result)
{
   if (!arg->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslObject = arg->getValueAsObject();
   if (!nxslObject->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   NetObj *testingObject = static_cast<shared_ptr<NetObj>*>(nxslObject->getData())->get();
   NetObj *thisObject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   *result = vm->createValue((thisObject->*method)(testingObject->getId()));
   return 0;
}

/**
 * NetObj::isChild(object)
 */
NXSL_METHOD_DEFINITION(NetObj, isChild)
{
   return TestObjectRelation<&NObject::isChild>(vm, object, argv[0], result);
}

/**
 * NetObj::isDirectChild(object)
 */
NXSL_METHOD_DEFINITION(NetObj, isDirectChild)
{
   return TestObjectRelation<&NObject::isDirectChild>(vm, object, argv[0], result);
}

/**
 * NetObj::isDirectParent(object)
 */
NXSL_METHOD_DEFINITION(NetObj, isDirectParent)
{
   return TestObjectRelation<&NObject::isDirectParent>(vm, object, argv[0], result);
}

/**
 * NetObj::isParent(object)
 */
NXSL_METHOD_DEFINITION(NetObj, isParent)
{
   return TestObjectRelation<&NObject::isParent>(vm, object, argv[0], result);
}

/**
 * NetObj::leaveMaintenance()
 */
NXSL_METHOD_DEFINITION(NetObj, leaveMaintenance)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MAINTENANCE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->leaveMaintenanceMode(vm->getUserId());
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Requested maintenance mode exit for object %s [%u] by script", netobj->getName(), netobj->getId());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::manage()
 */
NXSL_METHOD_DEFINITION(NetObj, manage)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   if (!netobj->isManagementStatusChangeAllowed(true))
   {
      *result = vm->createValue(false);
      return 0;
   }
   netobj->setMgmtStatus(true);
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Object %s set to managed state by script", netobj->getName());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::readMaintenanceJournal(startTime, endTime)
 */
NXSL_METHOD_DEFINITION(NetObj, readMaintenanceJournal)
{
   if (argc > 2)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (((argc > 0) && !argv[0]->isInteger()) || ((argc > 1) && !argv[1]->isInteger()))
      return NXSL_ERR_NOT_INTEGER;

   time_t startTime = (argc > 0) ? static_cast<time_t>(argv[0]->getValueAsInt64()) : 0;
   time_t endTime = (argc > 1) ? static_cast<time_t>(argv[1]->getValueAsInt64()) : 0;

   *result = ReadMaintenanceJournal(*static_cast<shared_ptr<NetObj>*>(object->getData()), vm, startTime, endTime);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::rename(name)
 */
NXSL_METHOD_DEFINITION(NetObj, rename)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   String oldName(netobj->getName());
   netobj->setName(argv[0]->getValueAsCString());
   vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), oldName, argv[0]->getValueAsCString(), 'T',
      L"Object %s renamed to %s by script", oldName.cstr(), argv[0]->getValueAsCString());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * setAlias(text)
 */
NXSL_METHOD_DEFINITION(NetObj, setAlias)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   SharedString oldAlias = netobj->getAlias();
   netobj->setAlias(argv[0]->getValueAsCString());
   vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), oldAlias, argv[0]->getValueAsCString(), 'T',
      L"Alias of object %s changed by script", netobj->getName());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * setTimeZone(name, [rule])
 * Sets object's time zone. Name is an IANA time zone name; optional rule is a POSIX TZ rule string, required
 * when the server does not know the name. Null or empty name removes object's own setting (time zone inherited
 * from parent objects, if any, stays in effect). Returns true on success.
 */
NXSL_METHOD_DEFINITION(NetObj, setTimeZone)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;

   if ((argc > 1) && !argv[1]->isString() && !argv[1]->isNull())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   SharedString oldTimeZone = netobj->getTimeZone();
   uint32_t oldSourceObjectId = netobj->getTimeZoneSourceObjectId();
   TimeZoneRule oldRule;
   netobj->getTimeZoneRule(&oldRule);
   uint32_t rcc;
   if (argv[0]->isNull() || (argv[0]->getValueAsCString()[0] == 0))
   {
      netobj->clearTimeZone();
      rcc = RCC_SUCCESS;
   }
   else
   {
      rcc = netobj->setTimeZone(argv[0]->getValueAsCString(), ((argc > 1) && argv[1]->isString()) ? argv[1]->getValueAsCString() : nullptr);
   }
   if (rcc == RCC_SUCCESS)
   {
      SharedString newTimeZone = netobj->getTimeZone();
      TimeZoneRule newRule;
      netobj->getTimeZoneRule(&newRule);
      if (wcscmp(oldTimeZone, newTimeZone) || (oldSourceObjectId != netobj->getTimeZoneSourceObjectId()) || strcmp(oldRule.toString(), newRule.toString()))
      {
         vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), oldTimeZone, newTimeZone, 'T',
            L"Time zone of object %s changed by script", netobj->getName());
      }
   }
   *result = vm->createValue(rcc == RCC_SUCCESS);
   return NXSL_ERR_SUCCESS;
}

/**
 * setCategory(idOrName)
 */
NXSL_METHOD_DEFINITION(NetObj, setCategory)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<ObjectCategory> category =
            argv[0]->isInteger() ?
                     GetObjectCategory(argv[0]->getValueAsUInt32()) :
                     FindObjectCategoryByName(argv[0]->getValueAsCString());
   if (category != nullptr)
   {
      NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
      netobj->setCategoryId(category->getId());
      vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Category of object %s set to \"%s\" by script", netobj->getName(), category->getName());
      *result = vm->createValue(true);
   }
   else
   {
      *result = vm->createValue(false);
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * setComments(text, [isMarkdown])
 */
NXSL_METHOD_DEFINITION(NetObj, setComments)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_EDIT_COMMENTS, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   SharedString oldComments = netobj->getComments();
   if ((argc == 1) || argv[1]->isNull())
   {
      static_cast<shared_ptr<NetObj>*>(object->getData())->get()->setComments(argv[0]->getValueAsCString());
   }
   else
   {
      const TCHAR *s = argv[0]->getValueAsCString();
      if ((argv[1]->isTrue() && !_tcsncmp(s, _T("{\x7f}"), 3)) || (argv[1]->isFalse() && _tcsncmp(s, _T("{\x7f}"), 3)))
      {
         // Correct mode already
         static_cast<shared_ptr<NetObj>*>(object->getData())->get()->setComments(s);
      }
      else
      {
         if (!_tcsncmp(s, _T("{\x7f}"), 3))
         {
            // Remove Markdown indicator
            static_cast<shared_ptr<NetObj>*>(object->getData())->get()->setComments(&s[3]);
         }
         else
         {
            // Add Markdown indicator
            Buffer<TCHAR, 256> ms(_tcslen(s) + 4);
            memcpy(ms, _T("{\x7f}"), 3 * sizeof(TCHAR));
            _tcscpy(ms.buffer() + 3, s);
            static_cast<shared_ptr<NetObj>*>(object->getData())->get()->setComments(ms);
         }
      }
   }
   vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), oldComments, netobj->getComments(), 'T',
      L"Comments of object %s changed by script", netobj->getName());

   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * Set custom attribute from NXSL value. Strings, numbers, and booleans are stored as text; hash maps, arrays,
 * JsonObject and JsonArray instances are stored as structured (JSON) values. Returns NXSL error code.
 */
int SetCustomAttributeFromNXSL(NObject *object, const wchar_t *name, NXSL_Value *value, StateChange inheritable)
{
   if (value->isHashMap() || value->isArray() || value->isObject(_T("JsonObject")) || value->isObject(_T("JsonArray")))
   {
      json_t *json = value->toJson();
      object->setCustomAttribute(name, json, inheritable);
      json_decref(json);
      return NXSL_ERR_SUCCESS;
   }

   if (value->isObject())
      return NXSL_ERR_NOT_CONTAINER;

   if (!value->isString())
      return NXSL_ERR_NOT_STRING;

   object->setCustomAttribute(name, value->getValueAsCString(), inheritable);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::setCustomAttribute(name, value, ...)
 */
NXSL_METHOD_DEFINITION(NetObj, setCustomAttribute)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (argc > 3 || argc < 2)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netxmsObject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   const TCHAR *name = argv[0]->getValueAsCString();
   if (IsInternalCustomAttribute(name))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   NXSL_Value *value = netxmsObject->getCustomAttributeForNXSL(vm, name);
   StateChange inherit = (argc == 3) ? (argv[2]->getValueAsBoolean() ? StateChange::SET : StateChange::CLEAR) : StateChange::IGNORE;
   int rc = SetCustomAttributeFromNXSL(netxmsObject, name, argv[1], inherit);
   if (rc != NXSL_ERR_SUCCESS)
   {
      vm->destroyValue(value);
      return rc;
   }
   vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netxmsObject->getId(), (value != nullptr) ? value->getValueAsCString() : nullptr,
      netxmsObject->getCustomAttribute(name), 'T', L"Custom attribute \"%s\" of object %s set by script", name, netxmsObject->getName());
   *result = (value != nullptr) ? value : vm->createValue(); // Return nullptr if attribute not found
   return NXSL_ERR_SUCCESS;
}

/**
 * setGeoLocation(loc)
 */
NXSL_METHOD_DEFINITION(NetObj, setGeoLocation)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *o = argv[0]->getValueAsObject();
   if (_tcscmp(o->getClass()->getName(), g_nxslGeoLocationClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   GeoLocation *gl = (GeoLocation *)o->getData();
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->setGeoLocation(*gl);
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Geolocation of object %s set to %s %s by script",
      netobj->getName(), gl->getLatitudeAsString(), gl->getLongitudeAsString());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * Find image in image library by GUID or name. Null value and null GUID are resolved to null GUID.
 * Returns false if there is no such image.
 */
static bool FindLibraryImage(NXSL_Value *reference, uuid *guid)
{
   if (reference->isNull() || !wcscmp(reference->getValueAsCString(), L"00000000-0000-0000-0000-000000000000"))
   {
      *guid = uuid::NULL_UUID;
      return true;
   }

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT guid FROM images WHERE upper(guid)=upper(?) OR upper(name)=upper(?)");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, reference->getValueAsCString(), DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, reference->getValueAsCString(), DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            *guid = DBGetFieldGUID(hResult, 0, 0);
            success = true;
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * setMapImage(image)
 */
NXSL_METHOD_DEFINITION(NetObj, setMapImage)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;

   uuid image;
   bool success = FindLibraryImage(argv[0], &image);
   if (success)
   {
      NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
      netobj->setMapImage(image);
      vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Map image of object %s set to %s by script",
         netobj->getName(), image.toString().cstr());
   }
   *result = vm->createValue(success);
   return NXSL_ERR_SUCCESS;
}

/**
 * setNameOnMap(text)
 */
NXSL_METHOD_DEFINITION(NetObj, setNameOnMap)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   SharedString oldName = netobj->getNameOnMap();
   netobj->setNameOnMap(argv[0]->getValueAsCString());
   vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, netobj->getId(), oldName, argv[0]->getValueAsCString(), 'T',
      L"Name on map of object %s changed by script", netobj->getName());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * setPostalAddress(country, region, city, district, streetAddress, postcode)
 *
 * Each argument must be a string or null. Null or empty values clear the corresponding field.
 */
NXSL_METHOD_DEFINITION(NetObj, setPostalAddress)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   for(int i = 0; i < 6; i++)
   {
      if (!argv[i]->isString() && !argv[i]->isNull())
         return NXSL_ERR_NOT_STRING;
   }

   PostalAddress addr(
      argv[0]->isNull() ? nullptr : argv[0]->getValueAsCString(),
      argv[1]->isNull() ? nullptr : argv[1]->getValueAsCString(),
      argv[2]->isNull() ? nullptr : argv[2]->getValueAsCString(),
      argv[3]->isNull() ? nullptr : argv[3]->getValueAsCString(),
      argv[4]->isNull() ? nullptr : argv[4]->getValueAsCString(),
      argv[5]->isNull() ? nullptr : argv[5]->getValueAsCString());
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->setPostalAddress(addr);
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Postal address of object %s changed by script", netobj->getName());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::setStatusCalculation(type, ...)
 */
NXSL_METHOD_DEFINITION(NetObj, setStatusCalculation)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   INT32 success = 1;
   int method = argv[0]->getValueAsInt32();
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   switch(method)
   {
      case SA_CALCULATE_DEFAULT:
      case SA_CALCULATE_MOST_CRITICAL:
         netobj->setStatusCalculation(method);
         break;
      case SA_CALCULATE_SINGLE_THRESHOLD:
         if (argc < 2)
            return NXSL_ERR_INVALID_ARGUMENT_COUNT;
         if (!argv[1]->isInteger())
            return NXSL_ERR_NOT_INTEGER;
         netobj->setStatusCalculation(method, argv[1]->getValueAsInt32());
         break;
      case SA_CALCULATE_MULTIPLE_THRESHOLDS:
         if (argc < 5)
            return NXSL_ERR_INVALID_ARGUMENT_COUNT;
         for(int i = 1; i <= 4; i++)
         {
            if (!argv[i]->isInteger())
               return NXSL_ERR_NOT_INTEGER;
         }
         netobj->setStatusCalculation(method, argv[1]->getValueAsInt32(), argv[2]->getValueAsInt32(), argv[3]->getValueAsInt32(), argv[4]->getValueAsInt32());
         break;
      default:
         success = 0;   // invalid method
         break;
   }
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Status calculation method of object %s set to %d by script", netobj->getName(), method);
   *result = vm->createValue(success);
   return 0;
}

/**
 * NetObj::setStatusPropagation(type, ...)
 */
NXSL_METHOD_DEFINITION(NetObj, setStatusPropagation)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   INT32 success = 1;
   int method = argv[0]->getValueAsInt32();
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   switch(method)
   {
      case SA_PROPAGATE_DEFAULT:
      case SA_PROPAGATE_UNCHANGED:
         netobj->setStatusPropagation(method);
         break;
      case SA_PROPAGATE_FIXED:
      case SA_PROPAGATE_RELATIVE:
         if (argc < 2)
            return NXSL_ERR_INVALID_ARGUMENT_COUNT;
         if (!argv[1]->isInteger())
            return NXSL_ERR_NOT_INTEGER;
         netobj->setStatusPropagation(method, argv[1]->getValueAsInt32());
         break;
      case SA_PROPAGATE_TRANSLATED:
         if (argc < 5)
            return NXSL_ERR_INVALID_ARGUMENT_COUNT;
         for(int i = 1; i <= 4; i++)
         {
            if (!argv[i]->isInteger())
               return NXSL_ERR_NOT_INTEGER;
         }
         netobj->setStatusPropagation(method, argv[1]->getValueAsInt32(), argv[2]->getValueAsInt32(), argv[3]->getValueAsInt32(), argv[4]->getValueAsInt32());
         break;
      default:
         success = 0;   // invalid method
         break;
   }
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Status propagation method of object %s set to %d by script", netobj->getName(), method);
   *result = vm->createValue(success);
   return 0;
}

/**
 * NetObj::unbind(object)
 */
NXSL_METHOD_DEFINITION(NetObj, unbind)
{
   NetObj *thisObject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject))
   {
      *result = vm->createValue(false);
      return 0;
   }
   if ((thisObject->getObjectClass() != OBJECT_CONTAINER) && (thisObject->getObjectClass() != OBJECT_COLLECTOR) &&
       (thisObject->getObjectClass() != OBJECT_FACILITY) && (thisObject->getObjectClass() != OBJECT_POWERDOMAIN) &&
       (thisObject->getObjectClass() != OBJECT_COOLINGZONE) && (thisObject->getObjectClass() != OBJECT_SERVICEROOT))
      return NXSL_ERR_BAD_CLASS;

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslChild = argv[0]->getValueAsObject();
   if (!nxslChild->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   NetObj *child = static_cast<shared_ptr<NetObj>*>(nxslChild->getData())->get();
   NetObj::unlinkObjects(thisObject, child);
   vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"%s %s [%u] unbound from %s %s [%u] by script",
      child->getObjectClassName(), child->getName(), child->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());

   *result = vm->createValue(true);
   return 0;
}

/**
 * NetObj::unbindFrom(object)
 */
NXSL_METHOD_DEFINITION(NetObj, unbindFrom)
{
   NetObj *thisObject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslParent = argv[0]->getValueAsObject();
   if (!nxslParent->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   NetObj *parent = static_cast<shared_ptr<NetObj>*>(nxslParent->getData())->get();
   if ((parent->getObjectClass() != OBJECT_CONTAINER) && (parent->getObjectClass() != OBJECT_COLLECTOR) &&
       (parent->getObjectClass() != OBJECT_FACILITY) && (parent->getObjectClass() != OBJECT_POWERDOMAIN) &&
       (parent->getObjectClass() != OBJECT_COOLINGZONE) && (parent->getObjectClass() != OBJECT_SERVICEROOT))
      return NXSL_ERR_BAD_CLASS;

   NetObj::unlinkObjects(parent, thisObject);
   vm->writeAuditLog(AUDIT_OBJECTS, true, parent->getId(), L"%s %s [%u] unbound from %s %s [%u] by script",
      thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId(), parent->getObjectClassName(), parent->getName(), parent->getId());

   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::unmanage()
 */
NXSL_METHOD_DEFINITION(NetObj, unmanage)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   netobj->setMgmtStatus(false);
   vm->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Object %s set to unmanaged state by script", netobj->getName());
   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NetObj::writeMaintenanceJournal(description)
 */
NXSL_METHOD_DEFINITION(NetObj, writeMaintenanceJournal)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MAINTENANCE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetObj *thisObject = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   bool success = AddMaintenanceJournalRecord(thisObject->getId(), vm->getUserId(), argv[0]->getValueAsCString());
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"Maintenance journal record for object %s added by script", thisObject->getName());
   *result = vm->createValue(success);
   return NXSL_ERR_SUCCESS;
}

/**
 * NXSL class NetObj: constructor
 */
NXSL_NetObjClass::NXSL_NetObjClass() : NXSL_Class()
{
   setName(_T("NetObj"));

   NXSL_REGISTER_METHOD(NetObj, bind, 1);
   NXSL_REGISTER_METHOD(NetObj, bindTo, 1);
   NXSL_REGISTER_METHOD(NetObj, calculateDowntime, 3);
   NXSL_REGISTER_METHOD(NetObj, clearGeoLocation, 0);
   NXSL_REGISTER_METHOD(NetObj, createUserAgentNotification, -1);
   NXSL_REGISTER_METHOD(NetObj, delete, 0);
   NXSL_REGISTER_METHOD(NetObj, deleteCustomAttribute, 1);
   NXSL_REGISTER_METHOD(NetObj, isDirectChild, 1);
   NXSL_REGISTER_METHOD(NetObj, isDirectParent, 1);
   NXSL_REGISTER_METHOD(NetObj, enterMaintenance, -1);
   NXSL_REGISTER_METHOD(NetObj, expandString, 1);
   NXSL_REGISTER_METHOD(NetObj, forceAutobindPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceConfigurationPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceDiscoveryPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceInstanceDiscoveryPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceMapUpdatePoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceRoutingTablePoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceStatusPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, forceTopologyPoll, 0);
   NXSL_REGISTER_METHOD(NetObj, getCustomAttribute, 1);
   NXSL_REGISTER_METHOD(NetObj, getResponsibleUsers, 1);
   NXSL_REGISTER_METHOD(NetObj, isChild, 1);
   NXSL_REGISTER_METHOD(NetObj, isParent, 1);
   NXSL_REGISTER_METHOD(NetObj, leaveMaintenance, 0);
   NXSL_REGISTER_METHOD(NetObj, manage, 0);
   NXSL_REGISTER_METHOD(NetObj, readMaintenanceJournal, -1);
   NXSL_REGISTER_METHOD(NetObj, rename, 1);
   NXSL_REGISTER_METHOD(NetObj, setAlias, 1);
   NXSL_REGISTER_METHOD(NetObj, setCategory, 1);
   NXSL_REGISTER_METHOD(NetObj, setComments, -1);
   NXSL_REGISTER_METHOD(NetObj, setCustomAttribute, -1);
   NXSL_REGISTER_METHOD(NetObj, setGeoLocation, 1);
   NXSL_REGISTER_METHOD(NetObj, setMapImage, 1);
   NXSL_REGISTER_METHOD(NetObj, setNameOnMap, 1);
   NXSL_REGISTER_METHOD(NetObj, setPostalAddress, 6);
   NXSL_REGISTER_METHOD(NetObj, setStatusCalculation, -1);
   NXSL_REGISTER_METHOD(NetObj, setStatusPropagation, -1);
   NXSL_REGISTER_METHOD(NetObj, setTimeZone, -1);
   NXSL_REGISTER_METHOD(NetObj, unbind, 1);
   NXSL_REGISTER_METHOD(NetObj, unbindFrom, 1);
   NXSL_REGISTER_METHOD(NetObj, unmanage, 0);
   NXSL_REGISTER_METHOD(NetObj, writeMaintenanceJournal, 1);
}

/**
 * Object destruction handler
 */
void NXSL_NetObjClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<NetObj>*>(object->getData());
}

/**
 * Convert object to JSON
 */
json_t *NXSL_NetObjClass::toJson(NXSL_Object *object, int depth)
{
   return SharedObjectFromData<NetObj>(object)->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES | OBJECT_JSON_RUNTIME_DATA);
}

/**
 * NXSL class NetObj: get attribute
 */
NXSL_Value *NXSL_NetObjClass::getAttr(NXSL_Object *_object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(_object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = _object->vm();
   auto object = SharedObjectFromData<NetObj>(_object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("aiHint"))
   {
      value = vm->createValue(object->getAIHint());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("alarms"))
   {
      ObjectArray<Alarm> *alarms = GetAlarms(object->getId(), true);
      alarms->setOwner(Ownership::False);
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < alarms->size(); i++)
      {
         Alarm *alarm = alarms->get(i);
         if (alarm->checkScriptAccess(vm, OBJECT_ACCESS_READ_ALARMS))
            array->append(vm->createValue(vm->createObject(&g_nxslAlarmClass, alarm)));
         else
            delete alarm;
      }
      value = vm->createValue(array);
      delete alarms;
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("findings"))
   {
      ObjectArray<FindingDetails> findings(0, 32, Ownership::False);
      GetObjectFindings(object->getId(), &findings);
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < findings.size(); i++)
         array->append(vm->createValue(vm->createObject(&g_nxslFindingClass, findings.get(i))));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("alarmStats"))
   {
      std::array<int, 5> stats = GetAlarmStatsForObject(object->getId());

      unique_ptr<SharedObjectArray<NetObj>> children = object->getAllChildren(true);
      for(int n = 0; n < children->size(); n++)
      {
         std::array<int, 5> cs = GetAlarmStatsForObject(children->get(n)->getId());
         for(int i = 0; i < 5; i++)
            stats[i] += cs[i];
      }

      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < 5; i++)
         array->append(vm->createValue(stats[i]));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("alias"))
   {
      value = vm->createValue(object->getAlias());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("asset"))
   {
      uint32_t assetId = object->getAssetId();
      if (assetId != 0)
      {
         shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(assetId, OBJECT_ASSET));
         value = (asset != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, asset.get())) ? asset->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("assetId"))
   {
      value = vm->createValue(object->getAssetId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("assetProperties"))
   {
      uint32_t assetId = object->getAssetId();
      if (assetId != 0)
      {
         shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(assetId, OBJECT_ASSET));
         value = (asset != nullptr) ? vm->createValue(vm->createObject(&g_nxslAssetPropertiesClass, new shared_ptr<Asset>(asset))) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backupZoneProxy"))
   {
      uint32_t id = object->getAssignedZoneProxyId(true);
      if (id != 0)
      {
         shared_ptr<NetObj> proxy = FindObjectById(id, OBJECT_NODE);
         value = (proxy != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, proxy.get())) ? proxy->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backupZoneProxyId"))
   {
      value = vm->createValue(object->getAssignedZoneProxyId(true));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("category"))
   {
      if (object->getCategoryId() != 0)
      {
         shared_ptr<ObjectCategory> category = GetObjectCategory(object->getCategoryId());
         value = (category != nullptr) ? vm->createValue(category->getName()) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("categoryId"))
   {
      value = vm->createValue(object->getCategoryId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("children"))
   {
      value = object->getChildrenForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("city"))
   {
      value = vm->createValue(object->getPostalAddress().getCity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("comments"))
   {
      value = vm->createValue(object->getComments());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("country"))
   {
      value = vm->createValue(object->getPostalAddress().getCountry());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("creationTime"))
   {
      value = vm->createValue(static_cast<INT64>(object->getCreationTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("customAttributes"))
   {
      value = object->getCustomAttributesForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("district"))
   {
      value = vm->createValue(object->getPostalAddress().getDistrict());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("geolocation"))
   {
      value = NXSL_GeoLocationClass::createObject(vm, object->getGeoLocation());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("guid"))
   {
      TCHAR buffer[64];
      value = vm->createValue(object->getGuid().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(object->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddr"))
   {
      TCHAR buffer[64];
      value = vm->createValue(object->getPrimaryIpAddress().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddress"))
   {
      value = NXSL_InetAddressClass::createObject(vm, object->getPrimaryIpAddress());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isInMaintenanceMode"))
   {
      value = vm->createValue(object->isInMaintenanceMode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isMaintenanceScheduled"))
   {
      value = vm->createValue(object->isMaintenanceScheduled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("maintenanceInitiator"))
   {
      value = vm->createValue(object->getMaintenanceInitiator());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("mapImage"))
   {
      TCHAR buffer[64];
      value = vm->createValue(object->getMapImage().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(object->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nameOnMap"))
   {
      value = vm->createValue(object->getNameOnMap());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("parents"))
   {
      value = object->getParentsForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("postcode"))
   {
      value = vm->createValue(object->getPostalAddress().getPostCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("primaryZoneProxy"))
   {
      UINT32 id = object->getAssignedZoneProxyId(false);
      if (id != 0)
      {
         shared_ptr<NetObj> proxy = FindObjectById(id, OBJECT_NODE);
         value = (proxy != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, proxy.get())) ? proxy->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("primaryZoneProxyId"))
   {
      value = vm->createValue(object->getAssignedZoneProxyId(false));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("region"))
   {
      value = vm->createValue(object->getPostalAddress().getRegion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("responsibleUsers"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      unique_ptr<StructArray<ResponsibleUser>> responsibleUsers = object->getAllResponsibleUsers();
      unique_ptr<ObjectArray<UserDatabaseObject>> userDB = FindUserDBObjects(*responsibleUsers);
      userDB->setOwner(Ownership::False);
      for(int i = 0; i < userDB->size(); i++)
      {
         array->append(userDB->get(i)->createNXSLObject(vm));
      }
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(object->getState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("status"))
   {
      value = vm->createValue(object->getStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("streetAddress"))
   {
      value = vm->createValue(object->getPostalAddress().getStreetAddress());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("timeZone"))
   {
      SharedString timeZone = object->getTimeZone();
      value = timeZone.isEmpty() ? vm->createValue() : vm->createValue(timeZone);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("timeZoneRule"))
   {
      TimeZoneRule rule;
      value = object->getTimeZoneRule(&rule) ? vm->createValue(rule.toString()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(object->getObjectClass());
   }
   else if (object != nullptr)   // Object can be null if attribute scan is running
   {
      wchar_t wattr[MAX_IDENTIFIER_LENGTH];
      utf8_to_wchar(attr.value, -1, wattr, MAX_IDENTIFIER_LENGTH);
      wattr[MAX_IDENTIFIER_LENGTH - 1] = 0;
      value = object->getCustomAttributeForNXSL(vm, wattr);
   }
   return value;
}

/**
 * NXSL class Subnet: constructor
 */
NXSL_SubnetClass::NXSL_SubnetClass() : NXSL_NetObjClass()
{
   setName(L"Subnet");
}

/**
 * NXSL class Subnet: get attribute
 */
NXSL_Value *NXSL_SubnetClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto subnet = SharedObjectFromData<Subnet>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("ipNetMask"))
   {
      value = vm->createValue(subnet->getIpAddress().getMaskBits());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSyntheticMask"))
   {
      value = vm->createValue(subnet->isSyntheticMask());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zone"))
   {
      if (g_flags & AF_ENABLE_ZONING)
      {
         shared_ptr<Zone> zone = FindZoneByUIN(subnet->getZoneUIN());
         if (zone != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, zone.get()))
         {
            value = zone->createNXSLObject(vm);
         }
         else
         {
            value = vm->createValue();
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(subnet->getZoneUIN());
   }
   return value;
}

/**
 * NXSL class NetworkMap: constructor
 */
NXSL_NetworkMapClass::NXSL_NetworkMapClass() : NXSL_NetObjClass()
{
   setName(_T("NetworkMap"));
}

/**
 * NXSL class NetworkMap: get attribute
 */
NXSL_Value *NXSL_NetworkMapClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto netmap = SharedObjectFromData<NetworkMap>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundColor"))
   {
      value = vm->createValue(netmap->getBackgroundColor());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundImageId"))
   {
      value = vm->createValue(netmap->getBackgroundImageId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundLatitude"))
   {
      value = vm->createValue(netmap->getBackgroundLatitude());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundLongitude"))
   {
      value = vm->createValue(netmap->getBackgroundLongitude());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundZoom"))
   {
      value = vm->createValue(netmap->getBackgroundZoom());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("defaultLinkColor"))
   {
      value = vm->createValue(netmap->getDefaultLinkColor());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("defaultLinkRouting"))
   {
      value = vm->createValue(netmap->getDefaultLinkRouting());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("defaultLinkStyle"))
   {
      value = vm->createValue(netmap->getDefaultLinkStyle());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("defaultLinkWidth"))
   {
      value = vm->createValue(netmap->getDefaultLinkWidth());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("discoveryRadius"))
   {
      value = vm->createValue(netmap->getDiscoveryRadius());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("height"))
   {
      value = vm->createValue(netmap->getHeight());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isUpdateFailed"))
   {
      value = vm->createValue(netmap->isUpdateFailed());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("layout"))
   {
      value = vm->createValue(netmap->getLayout());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("mapType"))
   {
      value = vm->createValue(netmap->getMapType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectDisplayMode"))
   {
      value = vm->createValue(netmap->getObjectDisplayMode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("seedObjects"))
   {
      value = vm->createValue(netmap->getSeedObjectsForNXSL(vm));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("width"))
   {
      value = vm->createValue(netmap->getWidth());
   }
   return value;
}

/**
 * NXSL class "Asset" constructor
 */
NXSL_AssetClass::NXSL_AssetClass() : NXSL_NetObjClass()
{
   setName(_T("Asset"));
}

/**
 * NXSL class "Asset" attribute getter
 */
NXSL_Value *NXSL_AssetClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto asset = SharedObjectFromData<Asset>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("componentSerial"))
   {
      value = vm->createValue(asset->getComponentSerial());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isComponent"))
   {
      value = vm->createValue(asset->isComponent());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastUpdateTimestamp"))
   {
      value = vm->createValue(static_cast<int64_t>(asset->getLastUpdateTimestamp()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastUpdateUserId"))
   {
      value = vm->createValue(asset->getLastUpdateUserId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("linkedObject"))
   {
      uint32_t id = asset->getLinkedObjectId();
      if (id != 0)
      {
         shared_ptr<NetObj> object = FindObjectById(id);
         value = (object != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, object.get())) ? object->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("linkedObjectId"))
   {
      value = vm->createValue(asset->getLinkedObjectId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("properties"))
   {
      value = vm->createValue(vm->createObject(&g_nxslAssetPropertiesClass, new shared_ptr<Asset>(asset->self())));
   }
   return value;
}

/**
 * NXSL class "AssetProperties" constructor
 */
NXSL_AssetPropertiesClass::NXSL_AssetPropertiesClass() : NXSL_Class()
{
   setName(_T("AssetProperties"));
}

/**
 * NXSL class "AssetProperties" destructor
 */
void NXSL_AssetPropertiesClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<Asset>*>(object->getData());
}

/**
 * NXSL class "AssetProperties" attribute getter
 */
NXSL_Value *NXSL_AssetPropertiesClass::getAttr(NXSL_Object *_object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(_object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = _object->vm();
   auto asset = SharedObjectFromData<Asset>(_object);
   if (asset != nullptr)   // Object can be null if attribute scan is running
   {
      wchar_t wattr[MAX_IDENTIFIER_LENGTH];
      utf8_to_wchar(attr.value, -1, wattr, MAX_IDENTIFIER_LENGTH);
      wattr[MAX_IDENTIFIER_LENGTH - 1] = 0;
      value = asset->getPropertyValueForNXSL(vm, wattr);
   }
   else if (attr.value[0] == '?')
   {
      registerAttributes(*GetAssetAttributeNames());
   }

   return value;
}

/**
 * DataCollectionTarget::applyTemplate(object)
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, applyTemplate)
{
   shared_ptr<DataCollectionTarget> thisObject = *static_cast<shared_ptr<DataCollectionTarget>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslTemplate = argv[0]->getValueAsObject();
   if (!nxslTemplate->getClass()->instanceOf(g_nxslTemplateClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   Template *templateObject = static_cast<shared_ptr<Template>*>(nxslTemplate->getData())->get();
   shared_ptr<Template> conflictingTemplate = templateObject->findExclusionGroupConflict(*thisObject);
   if (conflictingTemplate != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 4, L"DataCollectionTarget::applyTemplate(): template \"%s\" [%u] not applied to %s \"%s\" [%u] - template \"%s\" [%u] from the same exclusion group \"%s\" already applied",
            templateObject->getName(), templateObject->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId(),
            conflictingTemplate->getName(), conflictingTemplate->getId(), templateObject->getExclusionGroup().cstr());
      *result = vm->createValue(false);
      return 0;
   }

   bool success = templateObject->applyToTarget(thisObject);
   if (success)
   {
      vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"Template %s [%u] applied to %s %s [%u] by script",
         templateObject->getName(), templateObject->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   }
   *result = vm->createValue(success);
   return 0;
}

/**
 * enableConfigurationPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, enableConfigurationPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   return ChangeFlagMethod(object, argv[0], result, DCF_DISABLE_CONF_POLL, true, L"enableConfigurationPolling");
}

/**
 * enableDataCollection(enabled) method
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, enableDataCollection)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   return ChangeFlagMethod(object, argv[0], result, DCF_DISABLE_DATA_COLLECT, true, L"enableDataCollection");
}

/**
 * enableStatusPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, enableStatusPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   return ChangeFlagMethod(object, argv[0], result, DCF_DISABLE_STATUS_POLL, true, L"enableStatusPolling");
}

/**
 * readInternalParameter(name) method
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, readInternalParameter)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   DataCollectionTarget *dct = static_cast<shared_ptr<DataCollectionTarget>*>(object->getData())->get();

   TCHAR value[MAX_RESULT_LENGTH];
   DataCollectionError rc = dct->getInternalMetric(argv[0]->getValueAsCString(), value, MAX_RESULT_LENGTH);
   *result = (rc == DCE_SUCCESS) ? object->vm()->createValue(value) : object->vm()->createValue();
   return 0;
}

/**
 * DataCollectionTarget::removeTemplate(object)
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, removeTemplate)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   DataCollectionTarget *thisObject = static_cast<shared_ptr<DataCollectionTarget>*>(object->getData())->get();

   NXSL_Object *nxslTemplate = argv[0]->getValueAsObject();
   if (!nxslTemplate->getClass()->instanceOf(g_nxslTemplateClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   Template *tmpl = static_cast<shared_ptr<Template>*>(nxslTemplate->getData())->get();
   NetObj::unlinkObjects(tmpl, thisObject);
   tmpl->queueRemoveFromTarget(thisObject->getId(), true);
   vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"Template %s [%u] removed from %s %s [%u] by script",
      tmpl->getName(), tmpl->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());

   *result = vm->createValue(true);
   return 0;
}

/**
 * Common implementation for findDCIBy* methods on DataCollectionTarget.
 * Returns the DCI as NXSL object, or NXSL NULL if not found.
 */
static int FindDCIByAttributeMethod(NXSL_Object *object, NXSL_Value *arg, NXSL_Value **result, NXSL_VM *vm,
         shared_ptr<DCObject> (DataCollectionOwner::*method)(const wchar_t*, uint32_t) const)
{
   if (!arg->isString())
      return NXSL_ERR_NOT_STRING;

   DataCollectionTarget *target = static_cast<shared_ptr<DataCollectionTarget>*>(object->getData())->get();
   shared_ptr<DCObject> dci = ((*target).*method)(arg->getValueAsCString(), 0);
   *result = (dci != nullptr) ? dci->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * findDCIById(id) method - returns DCI object or null
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findDCIById)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   DataCollectionTarget *target = static_cast<shared_ptr<DataCollectionTarget>*>(object->getData())->get();
   shared_ptr<DCObject> dci = target->getDCObjectById(argv[0]->getValueAsUInt32(), 0);
   *result = (dci != nullptr) ? dci->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * findDCIByName(name) method - returns DCI object or null
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findDCIByName)
{
   return FindDCIByAttributeMethod(object, argv[0], result, vm, &DataCollectionOwner::getDCObjectByName);
}

/**
 * findDCIByDescription(description) method - returns DCI object or null
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findDCIByDescription)
{
   return FindDCIByAttributeMethod(object, argv[0], result, vm, &DataCollectionOwner::getDCObjectByDescription);
}

/**
 * findDCIByTag(tag) method - returns DCI object or null
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findDCIByTag)
{
   return FindDCIByAttributeMethod(object, argv[0], result, vm, &DataCollectionOwner::getDCObjectByTag);
}

/**
 * findDCIByTagPattern(pattern) method - returns DCI object or null
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findDCIByTagPattern)
{
   return FindDCIByAttributeMethod(object, argv[0], result, vm, &DataCollectionOwner::getDCObjectByTagPattern);
}

/**
 * findAllDCIs([name], [description], [tag], [relatedObject]) - returns array of DCI objects.
 * Any of the four filters can be null/omitted.
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, findAllDCIs)
{
   if (argc > 4)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   const wchar_t *nameFilter = nullptr;
   const wchar_t *descriptionFilter = nullptr;
   const wchar_t *tagFilter = nullptr;
   uint32_t relatedObjectId = 0;

   if (argc > 0)
   {
      if (!argv[0]->isNull())
      {
         if (!argv[0]->isString())
            return NXSL_ERR_NOT_STRING;
         nameFilter = argv[0]->getValueAsCString();
      }
      if (argc > 1)
      {
         if (!argv[1]->isNull())
         {
            if (!argv[1]->isString())
               return NXSL_ERR_NOT_STRING;
            descriptionFilter = argv[1]->getValueAsCString();
         }
         if (argc > 2)
         {
            if (!argv[2]->isNull())
            {
               if (!argv[2]->isString())
                  return NXSL_ERR_NOT_STRING;
               tagFilter = argv[2]->getValueAsCString();
            }
            if ((argc > 3) && !argv[3]->isNull())
            {
               if (argv[3]->isObject(L"NetObj"))
               {
                  NXSL_Object *o = argv[3]->getValueAsObject();
                  relatedObjectId = (*static_cast<shared_ptr<NetObj>*>(o->getData()))->getId();
               }
               else if (argv[3]->isInteger())
               {
                  relatedObjectId = argv[3]->getValueAsUInt32();
               }
               else
               {
                  return NXSL_ERR_NOT_INTEGER;
               }
            }
         }
      }
   }

   DataCollectionTarget *target = static_cast<shared_ptr<DataCollectionTarget>*>(object->getData())->get();
   NXSL_Array *list = new NXSL_Array(vm);
   target->getAllDCObjectsForNXSL(list, vm, nameFilter, descriptionFilter, tagFilter, relatedObjectId, 0);
   *result = vm->createValue(list);
   return 0;
}

/**
 * createDCI(origin, name, description, dataType, [pollingInterval], [retentionTime]) method.
 * Returns the new DCI as NXSL object, or null on failure.
 * Origin/dataType accepted as either string name or integer constant; matches legacy CreateDCI() behaviour.
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, createDCI)
{
   if ((argc < 4) || (argc > 6))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!(argv[0]->isString() || argv[0]->isInteger()) ||
       !argv[1]->isString() || !argv[2]->isString() ||
       !(argv[3]->isString() || argv[3]->isInteger()) ||
       ((argc > 4) && !(argv[4]->isString() || argv[4]->isNull())) ||
       ((argc > 5) && !(argv[5]->isString() || argv[5]->isNull())))
      return NXSL_ERR_NOT_STRING;

   int origin = -1;
   if (argv[0]->isInteger())
   {
      origin = argv[0]->getValueAsInt32();
      if (CodeToText(origin, g_dciOriginNames, nullptr) == nullptr)
         origin = -1;
   }
   else
   {
      origin = CodeFromText(argv[0]->getValueAsCString(), g_dciOriginNames, -1);
   }

   int dataType = -1;
   if (argv[3]->isInteger())
   {
      dataType = argv[3]->getValueAsInt32();
      if ((dataType < 0) || (dataType > 8))
         dataType = -1;
   }
   else
   {
      dataType = TextToDataType(argv[3]->getValueAsCString());
   }

   if ((origin == -1) || (dataType == -1))
   {
      *result = vm->createValue();
      return 0;
   }

   StringBuffer pollingType(((argc > 4) && argv[4]->isString()) ? argv[4]->getValueAsCString() : L"");
   pollingType.trim();
   BYTE scheduleType = (pollingType.isEmpty() || pollingType.equals(L"0")) ? DC_POLLING_SCHEDULE_DEFAULT : DC_POLLING_SCHEDULE_CUSTOM;

   StringBuffer retentionTypeArg(((argc > 5) && argv[5]->isString()) ? argv[5]->getValueAsCString() : L"");
   retentionTypeArg.trim();
   BYTE retentionType = DC_RETENTION_CUSTOM;
   if (retentionTypeArg.isEmpty())
      retentionType = DC_RETENTION_POLICY;
   else if (retentionTypeArg.equals(L"0"))
      retentionType = DC_RETENTION_NONE;

   shared_ptr<DataCollectionTarget> target = *static_cast<shared_ptr<DataCollectionTarget>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target.get()))
   {
      *result = vm->createValue();
      return 0;
   }

   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), argv[1]->getValueAsCString(),
            origin, dataType, scheduleType,
            ((argc > 4) && argv[4]->isString()) ? argv[4]->getValueAsCString() : nullptr,
            retentionType,
            ((argc > 5) && argv[5]->isString()) ? argv[5]->getValueAsCString() : nullptr,
            target, argv[2]->getValueAsCString());
   target->addDCObject(dci);
   vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"DCI \"%s\" [%u] created on object %s by script",
      dci->getName().cstr(), dci->getId(), target->getName());
   *result = dci->createNXSLObject(vm);
   return 0;
}

/**
 * DataCollectionTarget::deleteDCI() method
 *
 * Deletes DCI from this object. DCIs created from a template cannot be deleted this way.
 * Returns true on success, false on failure (no modify access, template-originated DCI, or owner/DCI already gone).
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, deleteDCI)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   shared_ptr<DataCollectionTarget> target = *static_cast<shared_ptr<DataCollectionTarget>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   shared_ptr<DCObject> dci = target->getDCObjectById(argv[0]->getValueAsUInt32(), vm->getUserId());
   if (dci == nullptr)
   {
      *result = vm->createValue(false);
      return 0;
   }

   // DCIs created from a template are managed by that template and cannot be deleted directly
   if (dci->getTemplateId() != 0)
   {
      *result = vm->createValue(false);
      return 0;
   }

   bool success = target->deleteDCObject(dci->getId(), true, vm->getUserId());
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"DCI \"%s\" [%u] deleted from object %s by script",
         dci->getName().cstr(), dci->getId(), target->getName());
   *result = vm->createValue(success);
   return 0;
}

/**
 * pushDCIData(dciId, value, [timestamp]) method.
 * Returns true on success, false if access is denied, the DCI is not eligible or push failed.
 */
NXSL_METHOD_DEFINITION(DataCollectionTarget, pushDCIData)
{
   if ((argc < 2) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;
   if (!argv[1]->isString())
      return NXSL_ERR_NOT_STRING;
   if ((argc > 2) && !argv[2]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   shared_ptr<DataCollectionTarget> target = *static_cast<shared_ptr<DataCollectionTarget>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_PUSH_DATA, target.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   bool success = false;
   shared_ptr<DCObject> dci = target->getDCObjectById(argv[0]->getValueAsUInt32(), vm->getUserId());
   if ((dci != nullptr) && ((dci->getDataSource() == DS_PUSH_AGENT) || (dci->getDataSource() == DS_OTLP)) && (dci->getType() == DCO_TYPE_ITEM))
   {
      Timestamp t = (argc < 3) ? Timestamp::now() : Timestamp::fromMilliseconds(argv[2]->getValueAsInt64());
      if (dci->getLastValueTimestamp() == t)
      {
         // Ensure 1 ms difference between two consecutive values
         ThreadSleepMs(1);
         t = Timestamp::now();
      }
      success = target->processNewDCValue(dci, t, argv[1]->getValueAsCString(), shared_ptr<Table>(), argc > 2);
      if (success && (dci->getLastPollTime() < t))
         dci->setLastPollTime(t);
   }
   *result = vm->createValue(success);
   return 0;
}

/**
 * NXSL class DataCollectionTarget: constructor
 */
NXSL_DCTargetClass::NXSL_DCTargetClass() : NXSL_NetObjClass()
{
   setName(_T("DataCollectionTarget"));

   NXSL_REGISTER_METHOD(DataCollectionTarget, applyTemplate, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, createDCI, -1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, deleteDCI, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, enableConfigurationPolling, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, enableDataCollection, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, enableStatusPolling, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findAllDCIs, -1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findDCIById, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findDCIByName, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findDCIByDescription, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findDCIByTag, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, findDCIByTagPattern, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, pushDCIData, -1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, readInternalParameter, 1);
   NXSL_REGISTER_METHOD(DataCollectionTarget, removeTemplate, 1);
}

/**
 * NXSL class Zone: get attribute
 */
NXSL_Value *NXSL_DCTargetClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto dcTarget = SharedObjectFromData<DataCollectionTarget>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("templates"))
   {
      value = vm->createValue(dcTarget->getTemplatesForNXSL(vm));
   }
   return value;
}

/**
 * NXSL class Zone: constructor
 */
NXSL_ZoneClass::NXSL_ZoneClass() : NXSL_NetObjClass()
{
   setName(_T("Zone"));
}

/**
 * NXSL class Zone: get attribute
 */
NXSL_Value *NXSL_ZoneClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto zone = SharedObjectFromData<Zone>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("proxyNodes"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      IntegerArray<uint32_t> proxies = zone->getAllProxyNodes();
      for(int i = 0; i < proxies.size(); i++)
      {
         shared_ptr<NetObj> node = FindObjectById(proxies.get(i), OBJECT_NODE);
         if (node != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, node.get()))
            array->append(node->createNXSLObject(vm));
      }
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("proxyNodeIds"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      IntegerArray<uint32_t> proxies = zone->getAllProxyNodes();
      for(int i = 0; i < proxies.size(); i++)
         array->append(vm->createValue(proxies.get(i)));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("uin"))
   {
      value = vm->createValue(zone->getUIN());
   }
   return value;
}

/**
 * Node::createSNMPTransport(port, community, context, failIfUnreachable) method
 */
NXSL_METHOD_DEFINITION(Node, createSNMPTransport)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_SNMP, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (argc > 4)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if ((argc > 0) && !argv[0]->isNull() && !argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if ((argc > 1) && !argv[1]->isNull() && !argv[1]->isString())
      return NXSL_ERR_NOT_STRING;

   if ((argc > 2) && !argv[2]->isNull() && !argv[2]->isString())
      return NXSL_ERR_NOT_STRING;

   // If 4th argument is provided and is true, check that SNMP is reachable on the node before creating SNMP transport
   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   if ((argc <= 3) || argv[3]->isFalse() || (node->isSNMPSupported() && ((node->getState() & (NSF_SNMP_UNREACHABLE | DCSF_UNREACHABLE)) == 0)))
   {
      uint16_t port = ((argc > 0) && argv[0]->isInteger()) ? static_cast<uint16_t>(argv[0]->getValueAsInt32()) : 0;
      const char *community = ((argc > 1) && argv[1]->isString()) ? argv[1]->getValueAsMBString() : nullptr;
      const char *context = ((argc > 2) && argv[2]->isString()) ? argv[2]->getValueAsMBString() : nullptr;
      SNMP_Transport *t = node->createSnmpTransport(port, SNMP_VERSION_DEFAULT, context, community);
      *result = (t != nullptr) ? vm->createValue(vm->createObject(&g_nxslSnmpTransportClass, t)) : vm->createValue();
   }
   else
   {
      *result = vm->createValue();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * Node::createSNMPTransportForAgent(name, failIfUnreachable) method - create SNMP transport
 * for additional SNMP agent configured on the node, selected by name
 */
NXSL_METHOD_DEFINITION(Node, createSNMPTransportForAgent)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_SNMP, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   // If 2nd argument is provided and is true, check that node is reachable before creating SNMP transport
   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   if ((argc <= 1) || argv[1]->isFalse() || ((node->getState() & DCSF_UNREACHABLE) == 0))
   {
      SNMP_Transport *t = node->createSnmpTransportForAgent(argv[0]->getValueAsCString());
      *result = (t != nullptr) ? vm->createValue(vm->createObject(&g_nxslSnmpTransportClass, t)) : vm->createValue();
   }
   else
   {
      *result = vm->createValue();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * Web service handle (combination of web service definition and node used for executing request)
 */
typedef std::pair<shared_ptr<WebServiceDefinition>, shared_ptr<Node>> WebServiceHandle;

/**
 * Check if script can send web service request with given method. GET requires access right to query web services
 * on node, other methods require control access as well. If access is denied, result is set to response object with error message.
 */
static bool ValidateWebServiceAccess(WebServiceHandle *websvc, HttpRequestMethod requestMethod, NXSL_Value **result, NXSL_VM *vm)
{
   uint64_t requiredAccess = (requestMethod == HttpRequestMethod::_GET) ? OBJECT_ACCESS_QUERY_WEBSVC : (OBJECT_ACCESS_QUERY_WEBSVC | OBJECT_ACCESS_CONTROL);
   if (vm->validateAccess(NXSL_AC_OBJECT, requiredAccess, websvc->second.get()))
      return true;

   WebServiceCallResult *response = new WebServiceCallResult();
   wcslcpy(response->errorMessage, L"Access denied", WEBSVC_ERROR_TEXT_MAX_SIZE);
   *result = vm->createValue(vm->createObject(&g_nxslWebServiceResponseClass, response));
   return false;
}

/**
 * Web service custom request with data
 */
static int BaseWebServiceRequestWithData(WebServiceHandle *websvc, int argc, NXSL_Value **argv,
      NXSL_Value **result, NXSL_VM *vm, const HttpRequestMethod requestMethod)
{
   if (!ValidateWebServiceAccess(websvc, requestMethod, result, vm))
      return 0;

   // Mandatory first positional parameter:
   TCHAR *data = nullptr;
   // Optional second positional parameter:
   const TCHAR *contentType = _T("application/json");
   // Optional named parameter. Can go before, after or between the above positional parameters:
   bool acceptCached = false;
   // Optional variadic parameters.
   StringList parameters;

   // Before processing the first positional parameter, let's check if it's the named parameter.
   if (argc > 0 && argv[0]->getName() && !strcmp(argv[0]->getName(), "acceptCached"))
   {
      acceptCached = argv[0]->getValueAsBoolean();
      argc--;
      argv++;
   }

   // Process first positional parameter.
   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if (argv[0]->isObject(_T("JsonObject")) || argv[0]->isObject(_T("JsonArray")))
   {
      json_t *json = static_cast<json_t*>(argv[0]->getValueAsObject()->getData());
      char *tmp = json_dumps(json, JSON_INDENT(3));
      data = WideStringFromUTF8String(tmp);
      MemFree(tmp);
   }
   else if (argv[0]->isString())
   {
      data = MemCopyString(argv[0]->getValueAsCString());
   }
   else if (argv[0]->isNull())
   {
      data = MemCopyStringW(websvc->first->getRequestData());
   }
   else
   {
      return NXSL_ERR_NOT_STRING;
   }
   argc--;
   argv++;

   // What are the possibilities after the first parameter?
   // - No more params.
   // - contentType: optional positional parameter.
   // - cacheAccepted: optional named parameter.
   // We are not considering variadic parameters yet, they can only follow
   // contentType, otherwise we can't distinguish contentType from the first
   // variadic parameter.
   if (argc > 0 && argv[0]->getName() && !strcmp(argv[0]->getName(), "acceptCached"))
   {
      acceptCached = argv[0]->getValueAsBoolean();
      argc--;
      argv++;
   }

   if (argc > 0)
   {
      if (!argv[0]->isString())
      {
         return NXSL_ERR_NOT_STRING;
      }
      else
      {
         contentType = argv[0]->getValueAsCString();
      }
      argc--;
      argv++;

      // Handle optional variadic parameters
      for (int i = 0; i < argc; i++)
         parameters.add(argv[i]->getValueAsCString());
   }

   // GET, HEAD, OPTIONS, TRACE are cacheable per 4.2.1 of RFC 7231.
   // Of those, netxms knows only GET.
   if (requestMethod != HttpRequestMethod::_GET)
   {
      acceptCached = false;
   }
   WebServiceCallResult response = websvc->first->makeCustomRequest(websvc->second, requestMethod, parameters, data, contentType, acceptCached);
   *result = vm->createValue(vm->createObject(&g_nxslWebServiceResponseClass, new WebServiceCallResult(std::move(response))));
   MemFree(data);

   return 0;
}

/**
 * Web service custom request with data
 */
static int BaseWebServiceRequestWithoutData(WebServiceHandle *websvc, int argc, NXSL_Value **argv,
      NXSL_Value **result, NXSL_VM *vm, const HttpRequestMethod requestMethod)
{
   if (!ValidateWebServiceAccess(websvc, requestMethod, result, vm))
      return 0;

   bool acceptCached = false;
   if (argc > 0 && argv[0]->getName() && !strcmp(argv[0]->getName(), "acceptCached"))
   {
      acceptCached = argv[0]->getValueAsBoolean();
      argc -= 1;
      argv += 1;
   }

   StringList parameters;
   for (int i = 0 ; i < argc; i++)
      parameters.add(argv[i]->getValueAsCString());

   // GET, HEAD, OPTIONS, TRACE are cacheable per 4.2.1 of RFC 7231.
   // Of those, netxms knows only GET.
   if (requestMethod != HttpRequestMethod::_GET)
   {
      acceptCached = false;
   }

   WebServiceCallResult response = websvc->first->makeCustomRequest(websvc->second, requestMethod, parameters, nullptr, nullptr, acceptCached);
   *result = vm->createValue(vm->createObject(&g_nxslWebServiceResponseClass, new WebServiceCallResult(std::move(response))));

   return 0;
}

static inline bool HttpRequestMethodFromString(const wchar_t *s, HttpRequestMethod *value)
{
   if (!_tcsicmp(s, _T("GET")))
   {
      *value = HttpRequestMethod::_GET;
      return true;
   }
   else if (!_tcsicmp(s, _T("POST")))
   {
      *value = HttpRequestMethod::_POST;
      return true;
   }
   else if (!_tcsicmp(s, _T("PUT")))
   {
      *value = HttpRequestMethod::_PUT;
      return true;
   }
   else if (!_tcsicmp(s, _T("DELETE")))
   {
      *value = HttpRequestMethod::_DELETE;
      return true;
   }
   else if (!_tcsicmp(s, _T("PATCH")))
   {
      *value = HttpRequestMethod::_PATCH;
      return true;
   }
   return false;
}

/**
 * Node::callWebService(webSwcName, requestMethod, [postData], parameters...) method
 */
NXSL_METHOD_DEFINITION(Node, callWebService)
{
   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if ((argc > 1) && !argv[1]->isString() && !argv[1]->isNull())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<WebServiceDefinition> d = FindWebServiceDefinition(argv[0]->getValueAsCString());
   shared_ptr<Node> *node = static_cast<shared_ptr<Node>*>(object->getData());

   if (d == nullptr)
   {
      WebServiceCallResult *webSwcResult = new WebServiceCallResult();
      wcslcpy(webSwcResult->errorMessage, L"Web service definition not found", WEBSVC_ERROR_TEXT_MAX_SIZE);
      *result = vm->createValue(vm->createObject(&g_nxslWebServiceResponseClass, webSwcResult));
      return 0;
   }

   WebServiceHandle websvc = WebServiceHandle(d, *node);
   HttpRequestMethod method = d->getHttpRequestMethod();
   int argOffset = 1;
   if (argc > 1)
   {
      if (argv[1]->isString() && !HttpRequestMethodFromString(argv[1]->getValueAsCString(), &method))
      {
         WebServiceCallResult *webSwcResult = new WebServiceCallResult();
         wcslcpy(webSwcResult->errorMessage, L"Invalid web service request method", WEBSVC_ERROR_TEXT_MAX_SIZE);
         *result = vm->createValue(vm->createObject(&g_nxslWebServiceResponseClass, webSwcResult));
         return 0;
      }
      argOffset = 2;
   }

   if (method == HttpRequestMethod::_GET || method == HttpRequestMethod::_DELETE)
   {
      return BaseWebServiceRequestWithoutData(&websvc, argc - argOffset, &argv[argOffset], result, vm, method);
   }
   return BaseWebServiceRequestWithData(&websvc, argc - argOffset, &argv[argOffset], result, vm, method);
}

/**
 * enable8021x(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enable8021xStatusPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_8021X_STATUS_POLL, true, L"enable8021xStatusPolling");
}

/**
 * enableBACnet(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableBACnet)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_BACNET, true, L"enableBACnet");
}

/**
 * enableAgent(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableAgent)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_NXCP, true, L"enableAgent");
}

/**
 * enableDiscoveryPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableDiscoveryPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_DISCOVERY_POLL, true, L"enableDiscoveryPolling");
}

/**
 * enableEtherNetIP(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableEtherNetIP)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_ETHERNET_IP, true, L"enableEtherNetIP");
}

/**
 * enableIcmp(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableIcmp)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_ICMP, true, L"enableIcmp");
}

/**
 * enableModbusTcp(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableModbusTcp)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_MODBUS_TCP, true, L"enableModbusTcp");
}

/**
 * enableRoutingTablePolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableRoutingTablePolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_ROUTE_POLL, true, L"enableRoutingTablePolling");
}

/**
 * enableSmclpPropertyPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableSmclpPropertyPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_SMCLP_PROPERTIES, true, L"enableSmclpPropertyPolling");
}

/**
 * enableSnmp(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableSnmp)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_SNMP, true, L"enableSnmp");
}

/**
 * enableSsh(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableSsh)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_SSH, true, L"enableSsh");
}

/**
 * enableNetconf(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableNetconf)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_NETCONF, true, L"enableNetconf");
}

/**
 * enableTopologyPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableTopologyPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_TOPOLOGY_POLL, true, L"enableTopologyPolling");
}

/**
 * enableVnc(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableVnc)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_VNC, true, L"enableVnc");
}

/**
 * enableWinPerfCountersCache(enabled) method
 */
NXSL_METHOD_DEFINITION(Node, enableWinPerfCountersCache)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, NF_DISABLE_PERF_COUNT, true, L"enableWinPerfCountersCache");
}

/**
 * Node::executeAgentCommand(command, ...) method
 */
NXSL_METHOD_DEFINITION(Node, executeAgentCommand)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   for(int i = 0; i < argc; i++)
      if (!argv[i]->isString())
         return NXSL_ERR_NOT_STRING;

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   shared_ptr<AgentConnectionEx> conn = node->createAgentConnection();
   if (conn != nullptr)
   {
      StringList list;
      for(int i = 1; (i < argc) && (i < 128); i++)
         list.add(argv[i]->getValueAsCString());
      uint32_t rcc = conn->executeCommand(argv[0]->getValueAsCString(), list);
      *result = vm->createValue(rcc == ERR_SUCCESS);
      nxlog_debug_tag(_T("nxsl.agent"), 5, _T("NXSL: Node::executeAgentCommand: command \"%s\" on node %s [%u]: RCC=%u"), argv[0]->getValueAsCString(), node->getName(), node->getId(), rcc);
      vm->writeAuditLog(AUDIT_OBJECTS, rcc == ERR_SUCCESS, node->getId(), L"Executed agent action %s on node %s by script", argv[0]->getValueAsCString(), node->getName());
   }
   else
   {
      *result = vm->createValue(false);
   }
   return 0;
}

/**
 * Node::executeAgentCommandWithOutput(command, ...) method
 */
NXSL_METHOD_DEFINITION(Node, executeAgentCommandWithOutput)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (argc < 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   for(int i = 0; i < argc; i++)
      if (!argv[i]->isString())
         return NXSL_ERR_NOT_STRING;

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   shared_ptr<AgentConnectionEx> conn = node->createAgentConnection();
   if (conn != nullptr)
   {
      StringList list;
      for(int i = 1; (i < argc) && (i < 128); i++)
         list.add(argv[i]->getValueAsCString());
      StringBuffer output;
      uint32_t rcc = conn->executeCommand(argv[0]->getValueAsCString(), list, true,
         [] (ActionCallbackEvent event, const void *text, void *context) -> void
         {
            if (event == ACE_DATA)
               static_cast<StringBuffer*>(context)->append(static_cast<const wchar_t*>(text));
         }, &output);
      *result = (rcc == ERR_SUCCESS) ? vm->createValue(output) : vm->createValue();
      nxlog_debug_tag(_T("nxsl.agent"), 5, _T("NXSL: Node::executeAgentCommandWithOutput: command \"%s\" on node %s [%u]: RCC=%u"), argv[0]->getValueAsCString(), node->getName(), node->getId(), rcc);
      vm->writeAuditLog(AUDIT_OBJECTS, rcc == ERR_SUCCESS, node->getId(), L"Executed agent action %s on node %s by script", argv[0]->getValueAsCString(), node->getName());
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * Node::executeSSHCommand(command) method
 */
NXSL_METHOD_DEFINITION(Node, executeSSHCommand)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   uint32_t proxyId = node->getEffectiveSshProxy();
   if (proxyId != 0)
   {
      shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
      if (proxyNode != nullptr)
      {
         TCHAR ipAddr[64];
         StringBuffer request(_T("SSH.Command("));
         request.append(node->getIpAddress().toString(ipAddr));
         request.append(_T(':'));
         request.append(node->getSshPort());
         request.append(_T(",\""));
         request.append(EscapeStringForAgent(node->getSshLogin()).cstr());
         request.append(_T("\",\""));
         request.append(EscapeStringForAgent(node->getSshPassword()).cstr());
         request.append(_T("\",\""));
         request.append(EscapeStringForAgent(argv[0]->getValueAsCString()).cstr());
         request.append(_T("\",,"));
         request.append(node->getSshKeyId());
         request.append(_T(')'));

         StringList *list;
         uint32_t rcc = proxyNode->getListFromAgent(request, &list);
         vm->writeAuditLog(AUDIT_OBJECTS, rcc == DCE_SUCCESS, node->getId(), L"Executed SSH command \"%s\" on node %s by script", argv[0]->getValueAsCString(), node->getName());
         *result = (rcc == DCE_SUCCESS) ? vm->createValue(new NXSL_Array(vm, *list)) : vm->createValue();
         delete list;
      }
      else
      {
         *result = vm->createValue();
      }
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * Node::getInstalledPackages(filter, useRegex) method
 */
NXSL_METHOD_DEFINITION(Node, getInstalledPackages)
{
   if (argc > 2)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   const wchar_t *filter = nullptr;
   bool useRegex = false;

   if (argc >= 1)
   {
      if (!argv[0]->isNull())
      {
         if (!argv[0]->isString())
            return NXSL_ERR_NOT_STRING;
         filter = argv[0]->getValueAsCString();
      }
   }

   if (argc >= 2)
   {
      useRegex = argv[1]->isTrue();
   }

   auto node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   *result = node->getInstalledPackagesForNXSL(vm, filter, useRegex);
   return 0;
}

/**
 * Node::getInterface(interfaceId) method
 * Interface ID could be ifIndex, name, or MAC address
 */
NXSL_METHOD_DEFINITION(Node, getInterface)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<Interface> iface;
   if (argv[0]->isInteger())  // Assume interface index
   {
      iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByIndex(argv[0]->getValueAsUInt32());
   }
   else
   {
      MacAddress macAddr = MacAddress::parse(argv[0]->getValueAsCString());
      if (macAddr.isValid() && macAddr.length() >= 6)
         iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByMAC(macAddr);
      else
         iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByName(argv[0]->getValueAsCString());
   }
   *result = (iface != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, iface.get())) ? iface->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * Node::getInterfaceByIndex(ifIndex) method
 */
NXSL_METHOD_DEFINITION(Node, getInterfaceByIndex)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   shared_ptr<Interface> iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByIndex(argv[0]->getValueAsUInt32());
   *result = (iface != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, iface.get())) ? iface->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * Node::getInterfaceByMACAddress(macAddress) method
 */
NXSL_METHOD_DEFINITION(Node, getInterfaceByMACAddress)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   MacAddress macAddr = MacAddress::parse(argv[0]->getValueAsCString());
   shared_ptr<Interface> iface = macAddr.isValid() ? static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByMAC(macAddr) : shared_ptr<Interface>();
   *result = (iface != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, iface.get())) ? iface->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * Node::getInterfaceByName(name) method
 */
NXSL_METHOD_DEFINITION(Node, getInterfaceByName)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<Interface> iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByName(argv[0]->getValueAsCString());
   *result = (iface != nullptr && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, iface.get())) ? iface->createNXSLObject(vm) : vm->createValue();
   return 0;
}

/**
 * Node::getInterfaceName(ifIndex) method
 */
NXSL_METHOD_DEFINITION(Node, getInterfaceName)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   shared_ptr<Interface> iface = static_cast<shared_ptr<Node>*>(object->getData())->get()->findInterfaceByIndex(argv[0]->getValueAsUInt32());
   *result = (iface != nullptr) ? vm->createValue(iface->getName()) : vm->createValue();
   return 0;
}

/**
 * Node::getRunningConfig() method
 */
NXSL_METHOD_DEFINITION(Node, getRunningConfig)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   shared_ptr<Node> node = *static_cast<shared_ptr<Node>*>(object->getData());
   NetworkDeviceDriver *driver = node->getDriver();
   NodeDeviceContext ctx(node);
   if (driver == nullptr || !driver->isConfigBackupSupported(&ctx))
   {
      *result = vm->createValue();
      return 0;
   }

   ByteStream output;
   if (!driver->getRunningConfig(&ctx, &output))
   {
      *result = vm->createValue();
      return 0;
   }

   output.write("\0", 1);
   *result = vm->createValue(reinterpret_cast<const char*>(output.buffer()));
   return NXSL_ERR_SUCCESS;
}

/**
 * Node::getStartupConfig() method
 */
NXSL_METHOD_DEFINITION(Node, getStartupConfig)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   shared_ptr<Node> node = *static_cast<shared_ptr<Node>*>(object->getData());
   NetworkDeviceDriver *driver = node->getDriver();
   NodeDeviceContext ctx(node);
   if (driver == nullptr || !driver->isConfigBackupSupported(&ctx))
   {
      *result = vm->createValue();
      return 0;
   }

   ByteStream output;
   if (!driver->getStartupConfig(&ctx, &output))
   {
      *result = vm->createValue();
      return 0;
   }

   output.write("\0", 1);
   *result = vm->createValue(reinterpret_cast<const char*>(output.buffer()));
   return NXSL_ERR_SUCCESS;
}

/**
 * Node::getWebService(name) method
 */
NXSL_METHOD_DEFINITION(Node, getWebService)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<Node> *node = static_cast<shared_ptr<Node>*>(object->getData());

   shared_ptr<WebServiceDefinition> d = FindWebServiceDefinition(argv[0]->getValueAsCString());
   if (d == nullptr)
   {
      *result = vm->createValue();
   }
   else
   {
      *result = vm->createValue(vm->createObject(&g_nxslWebServiceClass, new WebServiceHandle(d, *node)));
   }
   return 0;
}

/**
 * Node::openSSHSession([user], [password], [keyId]) method
 */
NXSL_METHOD_DEFINITION(Node, openSSHSession)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (argc > 3)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();

   const wchar_t *login = nullptr, *password = nullptr;
   uint32_t keyId = 0;
   if (argc >= 1)
   {
      if (!argv[0]->isString())
         return NXSL_ERR_NOT_STRING;
      login = argv[0]->getValueAsCString();

      if (argc >= 2)
      {
         if (!argv[1]->isString())
            return NXSL_ERR_NOT_STRING;
         password = argv[1]->getValueAsCString();

         if (argc >= 3)
         {
            if (!argv[2]->isInteger())
               return NXSL_ERR_NOT_INTEGER;
            keyId = argv[2]->getValueAsUInt32();
         }
      }
   }

   shared_ptr<SSHInteractiveChannel> channel = node->openInteractiveSSHChannel(login, password, keyId);
   if (channel == nullptr)
   {
      nxlog_debug_tag(L"nxsl.ssh", 5, L"openSSHSession: cannot open SSH channel to %s [%u]", node->getName(), node->getId());
      *result = vm->createValue();
      return 0;
   }

   // Wait for initial prompt
   if (!channel->waitForInitialPrompt())
   {
      nxlog_debug_tag(L"nxsl.ssh", 5, L"openSSHSession: timeout waiting for initial prompt from %s [%u]", node->getName(), node->getId());
      channel->close();
      *result = vm->createValue();
      return 0;
   }

   // Disable pagination
   channel->disablePagination();

   nxlog_debug_tag(L"nxsl.ssh", 5, L"SSH session opened to %s [%u], channel %u", node->getName(), node->getId(), channel->getChannelId());

   // Create NXSL object
   SSHSessionData *sessionData = new SSHSessionData(channel, node->getId());
   *result = vm->createValue(vm->createObject(&g_nxslSSHSessionClass, sessionData));
   return 0;
}

/**
 * Node::openNETCONFSession() method
 */
NXSL_METHOD_DEFINITION(Node, openNETCONFSession)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   shared_ptr<Node> node = *static_cast<shared_ptr<Node>*>(object->getData());
   *result = vm->createValue(vm->createObject(&g_nxslNetconfSessionClass, new NetconfSessionData(node)));
   return 0;
}

/**
 * Node::readAgentParameter(name) method
 */
NXSL_METHOD_DEFINITION(Node, readAgentParameter)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_AGENT, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   TCHAR buffer[MAX_RESULT_LENGTH];
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getMetricFromAgent(argv[0]->getValueAsCString(), buffer, MAX_RESULT_LENGTH);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(buffer) : vm->createValue();
   return 0;
}

/**
 * Node::getDHCPScopes() method - returns array of DHCPScope objects or null on failure
 */
NXSL_METHOD_DEFINITION(Node, getDHCPScopes)
{
   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_AGENT, node))
   {
      *result = vm->createValue();
      return 0;
   }

   ObjectArray<DhcpScopeInfo> scopes(0, 32, Ownership::False);
   if (node->getDhcpScopes(&scopes) == DCE_SUCCESS)
   {
      NXSL_Array *a = new NXSL_Array(vm);
      for(int i = 0; i < scopes.size(); i++)
         a->append(vm->createValue(vm->createObject(&g_nxslDHCPScopeClass, scopes.get(i))));
      *result = vm->createValue(a);
   }
   else
   {
      scopes.setOwner(Ownership::True);
      *result = vm->createValue();
   }
   return 0;
}

/**
 * Node::getDHCPLeases([scopeId]) method - returns array of DHCPLease objects or null on failure
 */
NXSL_METHOD_DEFINITION(Node, getDHCPLeases)
{
   if (argc > 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if ((argc > 0) && !argv[0]->isNull() && !argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_AGENT, node))
   {
      *result = vm->createValue();
      return 0;
   }

   const wchar_t *scopeId = ((argc > 0) && argv[0]->isString()) ? argv[0]->getValueAsCString() : nullptr;
   ObjectArray<DhcpLeaseInfo> leases(0, 256, Ownership::False);
   if (node->getDhcpLeases(scopeId, &leases) == DCE_SUCCESS)
   {
      NXSL_Array *a = new NXSL_Array(vm);
      for(int i = 0; i < leases.size(); i++)
         a->append(vm->createValue(vm->createObject(&g_nxslDHCPLeaseClass, leases.get(i))));
      *result = vm->createValue(a);
   }
   else
   {
      leases.setOwner(Ownership::True);
      *result = vm->createValue();
   }
   return 0;
}

/**
 * Node::readAgentList(name) method
 */
NXSL_METHOD_DEFINITION(Node, readAgentList)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_AGENT, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   StringList *list;
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getListFromAgent(argv[0]->getValueAsCString(), &list);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(new NXSL_Array(vm, *list)) : vm->createValue();
   delete list;
   return 0;
}

/**
 * Node::readAgentTable(name) method
 */
NXSL_METHOD_DEFINITION(Node, readAgentTable)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_AGENT, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<Table> table;
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getTableFromAgent(argv[0]->getValueAsCString(), &table);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(vm->createObject(&g_nxslTableClass, new shared_ptr<Table>(table))) : vm->createValue();
   return 0;
}

/**
 * Node::readDriverParameter(name) method
 */
NXSL_METHOD_DEFINITION(Node, readDriverParameter)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ_SNMP, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue();
      return 0;
   }

   TCHAR buffer[MAX_RESULT_LENGTH];
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getMetricFromDeviceDriver(argv[0]->getValueAsCString(), buffer, MAX_RESULT_LENGTH);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(buffer) : vm->createValue();
   return 0;
}

/**
 * Node::readInternalParameter(name) method
 */
NXSL_METHOD_DEFINITION(Node, readInternalParameter)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   TCHAR buffer[MAX_RESULT_LENGTH];
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getInternalMetric(argv[0]->getValueAsCString(), buffer, MAX_RESULT_LENGTH);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(buffer) : vm->createValue();
   return 0;
}

/**
 * Node::readInternalTable(name) method
 */
NXSL_METHOD_DEFINITION(Node, readInternalTable)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<Table> table;
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getInternalTable(argv[0]->getValueAsCString(), &table);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(vm->createObject(&g_nxslTableClass, new shared_ptr<Table>(table))) : vm->createValue();
   return 0;
}

/**
 * Node::readWebServiceParameter(name) method
 */
NXSL_METHOD_DEFINITION(Node, readWebServiceParameter)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   TCHAR buffer[MAX_RESULT_LENGTH];
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getMetricFromWebService(argv[0]->getValueAsCString(), buffer, MAX_RESULT_LENGTH);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(buffer) : vm->createValue();
   return 0;
}

/**
 * Node::readWebServiceList(name) method
 */
NXSL_METHOD_DEFINITION(Node, readWebServiceList)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   StringList *list;
   uint32_t rcc = static_cast<shared_ptr<Node>*>(object->getData())->get()->getListFromWebService(argv[0]->getValueAsCString(), &list);
   *result = (rcc == DCE_SUCCESS) ? vm->createValue(new NXSL_Array(vm, *list)) : vm->createValue();
   delete list;
   return 0;
}

/**
 * Node::setExpectedCapabilities(capabilities) method
 */
NXSL_METHOD_DEFINITION(Node, setExpectedCapabilities)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   uint64_t capabilities = argv[0]->getValueAsUInt64();
   capabilities &= NC_IS_NATIVE_AGENT | NC_IS_SNMP | NC_IS_ETHERNET_IP | NC_IS_MODBUS_TCP | NC_IS_BACNET | NC_IS_SSH;
   static_cast<shared_ptr<Node>*>(object->getData())->get()->setExpectedCapabilities(capabilities);
   AuditObjectModification(vm, object, L"Node::setExpectedCapabilities");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setIfXTableUsageMode(mode) method
 */
NXSL_METHOD_DEFINITION(Node, setIfXTableUsageMode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   int mode = argv[0]->getValueAsInt32();
   if ((mode != IFXTABLE_DISABLED) && (mode != IFXTABLE_ENABLED))
      mode = IFXTABLE_DEFAULT;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setIfXtableUsageMode(mode);
   AuditObjectModification(vm, object, L"Node::setIfXTableUsageMode");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setPollCountForStatusChange(count) method
 */
NXSL_METHOD_DEFINITION(Node, setPollCountForStatusChange)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   int count = argv[0]->getValueAsInt32();
   if (count >= 0)
   {
      static_cast<shared_ptr<Node>*>(object->getData())->get()->setRequiredPollCount(count);
      AuditObjectModification(vm, object, L"Node::setPollCountForStatusChange");
   }
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setProductCode(code) method
 */
NXSL_METHOD_DEFINITION(Node, setProductCode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setProductCode(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setProductCode");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setProductName(name) method
 */
NXSL_METHOD_DEFINITION(Node, setProductName)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setProductName(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setProductName");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setProductVersion(version) method
 */
NXSL_METHOD_DEFINITION(Node, setProductVersion)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setProductVersion(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setProductVersion");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setSNMPCommunity(community) method.
 * Sets SNMP community string for polling (SNMP v1/v2c).
 */
NXSL_METHOD_DEFINITION(Node, setSNMPCommunity)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSnmpCommunity(argv[0]->getValueAsMBString());
   AuditObjectModification(vm, object, L"Node::setSNMPCommunity");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Resolve SNMP v3 authentication method from NXSL value. Accepts either a numeric enum
 * value (0-6) or a symbolic name ("none", "md5", "sha1", "sha224", "sha256", "sha384",
 * "sha512", case-insensitive). Returns false if the value is not a valid method.
 */
static bool ResolveSnmpAuthMethodArg(NXSL_Value *value, SNMP_AuthMethod *method)
{
   if (value->isInteger())
   {
      int m = value->getValueAsInt32();
      if ((m < SNMP_AUTH_NONE) || (m > SNMP_AUTH_SHA512))
         return false;
      *method = static_cast<SNMP_AuthMethod>(m);
      return true;
   }
   if (value->isString())
      return SnmpAuthMethodFromName(value->getValueAsMBString(), method);
   return false;
}

/**
 * Resolve SNMP v3 encryption method from NXSL value. Accepts either a numeric enum value
 * (0-4) or a symbolic name ("none", "des", "aes-128", "aes-192", "aes-256",
 * case-insensitive). Returns false if the value is not a valid method.
 */
static bool ResolveSnmpPrivMethodArg(NXSL_Value *value, SNMP_EncryptionMethod *method)
{
   if (value->isInteger())
   {
      int m = value->getValueAsInt32();
      if ((m < SNMP_ENCRYPT_NONE) || (m > SNMP_ENCRYPT_AES_256))
         return false;
      *method = static_cast<SNMP_EncryptionMethod>(m);
      return true;
   }
   if (value->isString())
      return SnmpPrivMethodFromName(value->getValueAsMBString(), method);
   return false;
}

/**
 * Node::setSNMPTrapCommunity(community) method.
 * Sets separate community string for SNMP trap reception (SNMP v1/v2c).
 */
NXSL_METHOD_DEFINITION(Node, setSNMPTrapCommunity)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSnmpTrapCommunity(argv[0]->getValueAsMBString());
   AuditObjectModification(vm, object, L"Node::setSNMPTrapCommunity");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setSNMPTrapUSMCredentials(userName, authPassword, privPassword, authMethod, privMethod) method.
 * Sets separate SNMP v3 USM credentials for trap reception.
 * authMethod: numeric 0-6 or name "none"/"md5"/"sha1"/"sha224"/"sha256"/"sha384"/"sha512".
 * privMethod: numeric 0-4 or name "none"/"des"/"aes-128"/"aes-192"/"aes-256".
 */
NXSL_METHOD_DEFINITION(Node, setSNMPTrapUSMCredentials)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString() || !argv[1]->isString() || !argv[2]->isString())
      return NXSL_ERR_NOT_STRING;

   SNMP_AuthMethod authMethod;
   SNMP_EncryptionMethod privMethod;
   if (!ResolveSnmpAuthMethodArg(argv[3], &authMethod) || !ResolveSnmpPrivMethodArg(argv[4], &privMethod))
   {
      *result = vm->createValue(false);
      return 0;
   }

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSnmpTrapUSMCredentials(
            argv[0]->getValueAsMBString(), argv[1]->getValueAsMBString(), argv[2]->getValueAsMBString(),
            authMethod, privMethod);
   AuditObjectModification(vm, object, L"Node::setSNMPTrapUSMCredentials");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::clearSNMPTrapCredentials() method.
 * Removes separate SNMP trap credentials; traps are validated against polling credentials again.
 */
NXSL_METHOD_DEFINITION(Node, clearSNMPTrapCredentials)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   static_cast<shared_ptr<Node>*>(object->getData())->get()->clearSnmpTrapCredentials();
   AuditObjectModification(vm, object, L"Node::clearSNMPTrapCredentials");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setSNMPUSMCredentials(userName, authPassword, privPassword, authMethod, privMethod) method.
 * Sets SNMP v3 USM credentials for polling and switches the node to SNMP v3.
 * authMethod: numeric 0-6 or name "none"/"md5"/"sha1"/"sha224"/"sha256"/"sha384"/"sha512".
 * privMethod: numeric 0-4 or name "none"/"des"/"aes-128"/"aes-192"/"aes-256".
 */
NXSL_METHOD_DEFINITION(Node, setSNMPUSMCredentials)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString() || !argv[1]->isString() || !argv[2]->isString())
      return NXSL_ERR_NOT_STRING;

   SNMP_AuthMethod authMethod;
   SNMP_EncryptionMethod privMethod;
   if (!ResolveSnmpAuthMethodArg(argv[3], &authMethod) || !ResolveSnmpPrivMethodArg(argv[4], &privMethod))
   {
      *result = vm->createValue(false);
      return 0;
   }

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSnmpUSMCredentials(
            argv[0]->getValueAsMBString(), argv[1]->getValueAsMBString(), argv[2]->getValueAsMBString(),
            authMethod, privMethod);
   AuditObjectModification(vm, object, L"Node::setSNMPUSMCredentials");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setSNMPVersion(version) method.
 * version: numeric 0=v1, 1=v2c, 3=v3, or symbolic name "1", "2c", "3".
 */
NXSL_METHOD_DEFINITION(Node, setSNMPVersion)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   SNMP_Version version;
   if (!SnmpVersionFromName(argv[0]->getValueAsMBString(), &version) || (version == SNMP_VERSION_DEFAULT))
   {
      *result = vm->createValue(false);
      return 0;
   }

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSnmpVersion(version);
   AuditObjectModification(vm, object, L"Node::setSNMPVersion");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setSerialNumber(serialNumber) method
 */
NXSL_METHOD_DEFINITION(Node, setSerialNumber)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setSerialNumber(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setSerialNumber");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setVendor(vendor) method
 */
NXSL_METHOD_DEFINITION(Node, setVendor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setVendor(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setVendor");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::setVNCPassword(password) method.
 * Sets password used for VNC connections.
 */
NXSL_METHOD_DEFINITION(Node, setVNCPassword)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Node>*>(object->getData())->get()->setVncPassword(argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Node::setVNCPassword");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Node::isPortBlocked(port, protocol) method
 */
NXSL_METHOD_DEFINITION(Node, isPortBlocked)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;
   if (!argv[1]->isString())
      return NXSL_ERR_NOT_STRING;

   int port = argv[0]->getValueAsInt32();
   if ((port < 1) || (port > 65535))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   const TCHAR *protocol = argv[1]->getValueAsCString();
   bool tcp;
   if (!_tcsicmp(protocol, _T("tcp")))
      tcp = true;
   else if (!_tcsicmp(protocol, _T("udp")))
      tcp = false;
   else
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   *result = vm->createValue(node->isPortBlocked(static_cast<uint16_t>(port), tcp));
   return NXSL_ERR_SUCCESS;
}

/**
 * Node::getBlockedPorts(protocol) method
 */
NXSL_METHOD_DEFINITION(Node, getBlockedPorts)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   const TCHAR *protocol = argv[0]->getValueAsCString();
   bool tcp;
   if (!_tcsicmp(protocol, _T("tcp")))
      tcp = true;
   else if (!_tcsicmp(protocol, _T("udp")))
      tcp = false;
   else
   {
      *result = vm->createValue(new NXSL_Array(vm));
      return NXSL_ERR_SUCCESS;
   }

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   IntegerArray<uint16_t> tcpPorts, udpPorts;
   node->getEffectivePortStopList(&tcpPorts, &udpPorts);

   NXSL_Array *array = new NXSL_Array(vm);
   IntegerArray<uint16_t> *ports = tcp ? &tcpPorts : &udpPorts;
   for(int i = 0; i < ports->size(); i++)
      array->append(vm->createValue(ports->get(i)));

   *result = vm->createValue(array);
   return NXSL_ERR_SUCCESS;
}

/**
 * Common implementation for Node::traceL2Path and Node::traceRoute methods
 */
static int TraceNetworkPath(shared_ptr<NetworkPath> (*traceFunction)(const shared_ptr<Node>&, const shared_ptr<Node>&),
         NXSL_VM *vm, NXSL_Object *object, NXSL_Value *arg, NXSL_Value **result)
{
   if (!arg->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *destObject = arg->getValueAsObject();
   if (!destObject->getClass()->instanceOf(g_nxslNodeClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<Node> dest = *static_cast<shared_ptr<Node>*>(destObject->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, dest.get()))
   {
      *result = vm->createValue();
      return 0;
   }

   shared_ptr<Node> src = *static_cast<shared_ptr<Node>*>(object->getData());
   shared_ptr<NetworkPath> path = traceFunction(src, dest);
   *result = (path != nullptr) ? vm->createValue(vm->createObject(&g_nxslNetworkPathClass, new shared_ptr<NetworkPath>(path))) : vm->createValue();
   return 0;
}

/**
 * Node::traceL2Path(destination) method
 */
NXSL_METHOD_DEFINITION(Node, traceL2Path)
{
   return TraceNetworkPath(TraceL2Path, vm, object, argv[0], result);
}

/**
 * Node::traceRoute(destination) method
 */
NXSL_METHOD_DEFINITION(Node, traceRoute)
{
   return TraceNetworkPath(TraceRoute, vm, object, argv[0], result);
}

/**
 * Node::wakeUp() method
 */
NXSL_METHOD_DEFINITION(Node, wakeUp)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   Node *node = static_cast<shared_ptr<Node>*>(object->getData())->get();
   uint32_t rcc = node->wakeUp();
   vm->writeAuditLog(AUDIT_OBJECTS, rcc == RCC_SUCCESS, node->getId(), L"Wakeup packet sent to node %s by script", node->getName());
   *result = vm->createValue(rcc == RCC_SUCCESS);
   return 0;
}

/**
 * Modify physical placement of node or chassis. Takes ownership of property group document.
 */
static int ModifyPhysicalPlacement(NXSL_Object *object, json_t *group, NXSL_Value **result, const wchar_t *methodName)
{
   NetObj *netobj = static_cast<shared_ptr<NetObj>*>(object->getData())->get();
   bool changed;
   uint32_t rcc = (netobj->getObjectClass() == OBJECT_NODE) ?
      static_cast<Node*>(netobj)->modifyPhysicalPlacement(group, &changed) :
      static_cast<Chassis*>(netobj)->modifyPhysicalPlacement(group, &changed);
   json_decref(group);
   if (changed)
      object->vm()->writeAuditLog(AUDIT_OBJECTS, true, netobj->getId(), L"Object %s modified by script (%s::%s called)",
         netobj->getName(), netobj->getObjectClassName(), methodName);
   *result = object->vm()->createValue(rcc == RCC_SUCCESS);
   return NXSL_ERR_SUCCESS;
}

/**
 * Generic implementation for methods changing rack image
 */
static int SetRackImage(NXSL_Object *object, NXSL_Value *image, NXSL_Value **result, const char *key, const wchar_t *methodName)
{
   NXSL_VM *vm = object->vm();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   if (!image->isString() && !image->isNull())
      return NXSL_ERR_NOT_STRING;

   uuid guid;
   if (!FindLibraryImage(image, &guid))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   json_t *group = json_object();
   json_object_set_new(group, key, guid.toJson());
   return ModifyPhysicalPlacement(object, group, result, methodName);
}

/**
 * Add integer property to physical placement property group. Returns false if value is out of range. Upper
 * limit is checked here because placement properties are stored as 16 bit integers and core code truncates them.
 */
static bool AddPlacementProperty(json_t *group, const char *key, NXSL_Value *value, int64_t minValue)
{
   int64_t v = value->getValueAsInt64();
   if ((v < minValue) || (v > INT16_MAX))
      return false;
   json_object_set_new(group, key, json_integer(v));
   return true;
}

/**
 * setPhysicalContainer(container, [position], [height], [orientation]) method (class Node and Chassis)
 */
NXSL_METHOD_DEFINITION(PhysicalPlacement, setPhysicalContainer)
{
   if ((argc < 1) || (argc > 4))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   uint32_t containerId = 0;
   if (!argv[0]->isNull())
   {
      if (!argv[0]->isObject())
         return NXSL_ERR_NOT_OBJECT;

      NXSL_Object *container = argv[0]->getValueAsObject();
      if (!container->getClass()->instanceOf(g_nxslRackClass.getName()) && !container->getClass()->instanceOf(g_nxslChassisClass.getName()))
         return NXSL_ERR_BAD_CLASS;
      containerId = static_cast<shared_ptr<NetObj>*>(container->getData())->get()->getId();
   }

   for(int i = 1; i < argc; i++)
      if (!argv[i]->isInteger() && !argv[i]->isNull())
         return NXSL_ERR_NOT_INTEGER;

   json_t *group = json_object();
   json_object_set_new(group, "containerId", json_integer(containerId));

   static const struct { const char *key; int64_t minValue; } properties[] = { { "position", 1 }, { "height", 1 }, { "orientation", FILL } };
   for(int i = 1; i < argc; i++)
   {
      if (argv[i]->isNull())
         continue;
      if (!AddPlacementProperty(group, properties[i - 1].key, argv[i], properties[i - 1].minValue))
      {
         json_decref(group);
         *result = vm->createValue(false);
         return NXSL_ERR_SUCCESS;
      }
   }
   return ModifyPhysicalPlacement(object, group, result, L"setPhysicalContainer");
}

/**
 * Generic implementation for methods changing single integer placement property
 */
static int SetPlacementProperty(NXSL_Object *object, NXSL_Value *value, NXSL_Value **result, const char *key, int64_t minValue, const wchar_t *methodName)
{
   NXSL_VM *vm = object->vm();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   if (!value->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   json_t *group = json_object();
   if (!AddPlacementProperty(group, key, value, minValue))
   {
      json_decref(group);
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }
   return ModifyPhysicalPlacement(object, group, result, methodName);
}

/**
 * setRackHeight(height) method (class Node and Chassis)
 */
NXSL_METHOD_DEFINITION(PhysicalPlacement, setRackHeight)
{
   return SetPlacementProperty(object, argv[0], result, "height", 1, L"setRackHeight");
}

/**
 * setRackImageFront(image) method (class Node and Chassis)
 */
NXSL_METHOD_DEFINITION(PhysicalPlacement, setRackImageFront)
{
   return SetRackImage(object, argv[0], result, "imageFront", L"setRackImageFront");
}

/**
 * setRackImageRear(image) method (class Node and Chassis)
 */
NXSL_METHOD_DEFINITION(PhysicalPlacement, setRackImageRear)
{
   return SetRackImage(object, argv[0], result, "imageRear", L"setRackImageRear");
}

/**
 * setRackOrientation(orientation) method (class Node and Chassis)
 */
NXSL_METHOD_DEFINITION(PhysicalPlacement, setRackOrientation)
{
   return SetPlacementProperty(object, argv[0], result, "orientation", FILL, L"setRackOrientation");
}

/**
 * NXSL class Node: constructor
 */
NXSL_NodeClass::NXSL_NodeClass() : NXSL_DCTargetClass()
{
   setName(_T("Node"));

   NXSL_REGISTER_METHOD(Node, callWebService, -1);
   NXSL_REGISTER_METHOD(Node, clearSNMPTrapCredentials, 0);
   NXSL_REGISTER_METHOD(Node, createSNMPTransport, -1);
   NXSL_REGISTER_METHOD(Node, createSNMPTransportForAgent, -1);
   NXSL_REGISTER_METHOD(Node, enable8021xStatusPolling, 1);
   NXSL_REGISTER_METHOD(Node, enableAgent, 1);
   NXSL_REGISTER_METHOD(Node, enableBACnet, 1);
   NXSL_REGISTER_METHOD(Node, enableDiscoveryPolling, 1);
   NXSL_REGISTER_METHOD(Node, enableEtherNetIP, 1);
   NXSL_REGISTER_METHOD(Node, enableIcmp, 1);
   NXSL_REGISTER_METHOD(Node, enableModbusTcp, 1);
   NXSL_REGISTER_METHOD(Node, enableNetconf, 1);
   NXSL_REGISTER_METHOD(Node, enableRoutingTablePolling, 1);
   NXSL_REGISTER_METHOD(Node, enableSmclpPropertyPolling, 1);
   NXSL_REGISTER_METHOD(Node, enableSnmp, 1);
   NXSL_REGISTER_METHOD(Node, enableSsh, 1);
   NXSL_REGISTER_METHOD(Node, enableTopologyPolling, 1);
   NXSL_REGISTER_METHOD(Node, enableVnc, 1);
   NXSL_REGISTER_METHOD(Node, enableWinPerfCountersCache, 1);
   NXSL_REGISTER_METHOD(Node, executeAgentCommand, -1);
   NXSL_REGISTER_METHOD(Node, executeAgentCommandWithOutput, -1);
   NXSL_REGISTER_METHOD(Node, executeSSHCommand, 1);
   NXSL_REGISTER_METHOD(Node, openNETCONFSession, 0);
   NXSL_REGISTER_METHOD(Node, openSSHSession, -1);
   NXSL_REGISTER_METHOD(Node, getBlockedPorts, 1);
   NXSL_REGISTER_METHOD(Node, getDHCPLeases, -1);
   NXSL_REGISTER_METHOD(Node, getDHCPScopes, 0);
   NXSL_REGISTER_METHOD(Node, getInstalledPackages, -1);
   NXSL_REGISTER_METHOD(Node, getInterface, 1);
   NXSL_REGISTER_METHOD(Node, getInterfaceByIndex, 1);
   NXSL_REGISTER_METHOD(Node, getInterfaceByMACAddress, 1);
   NXSL_REGISTER_METHOD(Node, getInterfaceByName, 1);
   NXSL_REGISTER_METHOD(Node, getInterfaceName, 1);
   NXSL_REGISTER_METHOD(Node, getRunningConfig, 0);
   NXSL_REGISTER_METHOD(Node, getStartupConfig, 0);
   NXSL_REGISTER_METHOD(Node, getWebService, 1);
   NXSL_REGISTER_METHOD(Node, isPortBlocked, 2);
   NXSL_REGISTER_METHOD(Node, readAgentList, 1);
   NXSL_REGISTER_METHOD(Node, readAgentParameter, 1);
   NXSL_REGISTER_METHOD(Node, readAgentTable, 1);
   NXSL_REGISTER_METHOD(Node, readDriverParameter, 1);
   NXSL_REGISTER_METHOD(Node, readInternalParameter, 1);
   NXSL_REGISTER_METHOD(Node, readInternalTable, 1);
   NXSL_REGISTER_METHOD(Node, readWebServiceList, 1);
   NXSL_REGISTER_METHOD(Node, readWebServiceParameter, 1);
   NXSL_REGISTER_METHOD(Node, setExpectedCapabilities, 1);
   NXSL_REGISTER_METHOD(Node, setIfXTableUsageMode, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setPhysicalContainer, -1);
   NXSL_REGISTER_METHOD(Node, setPollCountForStatusChange, 1);
   NXSL_REGISTER_METHOD(Node, setProductCode, 1);
   NXSL_REGISTER_METHOD(Node, setProductName, 1);
   NXSL_REGISTER_METHOD(Node, setProductVersion, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackHeight, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackImageFront, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackImageRear, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackOrientation, 1);
   NXSL_REGISTER_METHOD(Node, setSNMPCommunity, 1);
   NXSL_REGISTER_METHOD(Node, setSNMPTrapCommunity, 1);
   NXSL_REGISTER_METHOD(Node, setSNMPTrapUSMCredentials, 5);
   NXSL_REGISTER_METHOD(Node, setSNMPUSMCredentials, 5);
   NXSL_REGISTER_METHOD(Node, setSNMPVersion, 1);
   NXSL_REGISTER_METHOD(Node, setSerialNumber, 1);
   NXSL_REGISTER_METHOD(Node, setVendor, 1);
   NXSL_REGISTER_METHOD(Node, setVNCPassword, 1);
   NXSL_REGISTER_METHOD(Node, traceL2Path, 1);
   NXSL_REGISTER_METHOD(Node, traceRoute, 1);
   NXSL_REGISTER_METHOD(Node, wakeUp, 0);
}

/**
 * Get ICMP statistic for object
 */
static NXSL_Value *GetNodeIcmpStatistic(Node *node, IcmpStatFunction function, NXSL_VM *vm)
{
   NXSL_Value *value;
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (node->getIcmpStatistic(nullptr, function, buffer) == DCE_SUCCESS)
   {
      value = vm->createValue(buffer);
   }
   else
   {
      value = vm->createValue();
   }
   return value;
}

/**
 * NXSL class Node: get attribute
 */
NXSL_Value *NXSL_NodeClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto node = SharedObjectFromData<Node>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("agentCertificateMappingData"))
   {
      value = vm->createValue(node->getAgentCertificateMappingData());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentCertificateMappingMethod"))
   {
      value = vm->createValue(static_cast<int32_t>(node->getAgentCertificateMappingMethod()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentCertificateSubject"))
   {
      value = vm->createValue(node->getAgentCertificateSubject());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentCertificateFingerprint"))
   {
      value = vm->createValue(node->getAgentCertificateFingerprint());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentId"))
   {
      TCHAR buffer[64];
      value = vm->createValue(node->getAgentId().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentPlatformName"))
   {
      value = vm->createValue(node->getAgentPlatformName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getAgentProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentTlsMode"))
   {
      value = vm->createValue(static_cast<int32_t>(node->getAgentTlsMode()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentVersion"))
   {
      value = vm->createValue(node->getAgentVersion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bacnetDeviceInstance"))
   {
      if (node->getBACnetDeviceInstance() != BACNET_WILDCARD_INSTANCE)
         value = vm->createValue(node->getBACnetDeviceInstance());
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bacnetPort"))
   {
      value = vm->createValue(node->getBACnetPort());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bacnetProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getBACnetProxy());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bacnetProxyId"))
   {
      value = vm->createValue(node->getBACnetProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bootTime"))
   {
      value = vm->createValue(static_cast<INT64>(node->getBootTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bridgeBaseAddress"))
   {
      TCHAR buffer[64];
      value = vm->createValue(node->getBridgeId().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("capabilities"))
   {
      value = vm->createValue(node->getCapabilities());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipDeviceType"))
   {
      value = vm->createValue(node->getCipDeviceType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipDeviceTypeAsText"))
   {
      value = vm->createValue(CIP_DeviceTypeNameFromCode(node->getCipDeviceType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipExtendedStatus"))
   {
      value = vm->createValue((node->getCipStatus() & CIP_DEVICE_STATUS_EXTENDED_STATUS_MASK) >> 4);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipExtendedStatusAsText"))
   {
      value = vm->createValue(CIP_DecodeExtendedDeviceStatus(node->getCipStatus()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipStatus"))
   {
      value = vm->createValue(node->getCipStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipStatusAsText"))
   {
      value = vm->createValue(CIP_DecodeDeviceStatus(node->getCipStatus()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipState"))
   {
      value = vm->createValue(node->getCipState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipStateAsText"))
   {
      value = vm->createValue(CIP_DeviceStateTextFromCode(node->getCipState()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cipVendorCode"))
   {
      value = vm->createValue(node->getCipVendorCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cluster"))
   {
      shared_ptr<Cluster> cluster = node->getCluster();
      value = (cluster != nullptr) ? cluster->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("componentAssets"))
   {
      value = node->getComponentAssetsForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("components"))
   {
      shared_ptr<ComponentTree> components = node->getComponents();
      if (components != nullptr)
      {
         value = ComponentTree::getRootForNXSL(vm, components);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dependentNodes"))
   {
      unique_ptr<StructArray<DependentNode>> dependencies = GetNodeDependencies(node->getId());
      NXSL_Array *a = new NXSL_Array(vm);
      for(int i = 0; i < dependencies->size(); i++)
      {
         a->append(vm->createValue(vm->createObject(&g_nxslNodeDependencyClass, new DependentNode(*dependencies->get(i)))));
      }
      value = vm->createValue(a);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("driver"))
   {
      value = vm->createValue(node->getDriverName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("downSince"))
   {
      value = vm->createValue(static_cast<INT64>(node->getDownSince()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("effectiveAgentProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getEffectiveAgentProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("effectiveIcmpProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getEffectiveIcmpProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("effectiveSnmpProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getEffectiveSnmpProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("etherNetIPAddress"))
   {
      value = NXSL_InetAddressClass::createObject(vm, node->getEffectiveEtherNetIPAddress());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("expectedCapabilities"))
   {
      value = vm->createValue(node->getExpectedCapabilities());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("firmware"))
   {
      value = node->getFirmwareForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("firmwarePlatform"))
   {
      FirmwareInfo fw;
      value = node->getMainFirmware(&fw) ? vm->createValue(fw.platform) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("firmwareVersion"))
   {
      FirmwareInfo fw;
      value = node->getMainFirmware(&fw) ? vm->createValue(fw.version) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
		value = vm->createValue(node->getFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasAgentIfXCounters"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_AGENT_IFXCOUNTERS));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasEntityMIB"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_ENTITY_MIB));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasIfXTable"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_IFXTABLE));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasUserAgent"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_USER_AGENT));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasVLANs"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_VLANS));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hardwareId"))
   {
      TCHAR buffer[HARDWARE_ID_LENGTH * 2 + 1];
      value = vm->createValue(BinToStr(node->getHardwareId().value(), HARDWARE_ID_LENGTH, buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hardwareComponents"))
   {
      value = node->getHardwareComponentsForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasServiceManager"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_SERVICE_MANAGER));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasWinPDH"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_HAS_WINPDH));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hypervisorInfo"))
   {
      value = vm->createValue(node->getHypervisorInfo());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hypervisorType"))
   {
      value = vm->createValue(node->getHypervisorType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpAverageRTT"))
   {
      value = GetNodeIcmpStatistic(node, IcmpStatFunction::AVERAGE, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpLastRTT"))
   {
      value = GetNodeIcmpStatistic(node, IcmpStatFunction::LAST, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpMaxRTT"))
   {
      value = GetNodeIcmpStatistic(node, IcmpStatFunction::MAX, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpMinRTT"))
   {
      value = GetNodeIcmpStatistic(node, IcmpStatFunction::MIN, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpPacketLoss"))
   {
      value = GetNodeIcmpStatistic(node, IcmpStatFunction::LOSS, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getIcmpProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interfaces"))
   {
      value = node->getInterfacesForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAgent"))
   {
      value = vm->createValue(node->isNativeAgent());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAgentRestartPending"))
   {
      value = vm->createValue(node->isAgentRestartPending());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isBridge"))
   {
      value = vm->createValue(node->isBridge());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isCDP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_CDP));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isDecommissioned"))
   {
      value = vm->createValue(node->isDecommissioned());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isNativeAgent"))
   {
      value = vm->createValue(node->isNativeAgent());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isEtherNetIP"))
   {
      value = vm->createValue(node->isEthernetIPSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isInMaintenanceMode"))
   {
      value = vm->createValue(node->isInMaintenanceMode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isLLDP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_LLDP));
   }
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("isLocalMgmt") || NXSL_COMPARE_ATTRIBUTE_NAME("isLocalManagement"))
	{
		value = vm->createValue(node->isLocalManagement());
	}
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isModbusTCP"))
   {
      value = vm->createValue(node->isModbusTCPSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isBACnet"))
   {
      value = vm->createValue(node->isBACnetSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isNETCONF"))
   {
      value = vm->createValue(node->isNETCONFSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isOSPF"))
   {
      value = vm->createValue(node->isOSPFSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isPAE") || NXSL_COMPARE_ATTRIBUTE_NAME("is802_1x"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_8021X));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isPrinter"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_PRINTER));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isProfiNet"))
   {
      value = vm->createValue(node->isProfiNetSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isRemotelyManaged") || NXSL_COMPARE_ATTRIBUTE_NAME("isExternalGateway"))
   {
      value = vm->createValue(is_bit_set(node->getFlags(), NF_EXTERNAL_GATEWAY));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isRouter"))
   {
      value = vm->createValue(node->isRouter());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSMCLP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_SMCLP));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isObserved"))
   {
      value = vm->createValue(IsNodeObserved(node->getId()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSNMP"))
   {
      value = vm->createValue(node->isSNMPSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSSH"))
   {
      value = vm->createValue(node->isSSHSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSSHCommandChannelAvailable"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_SSH_COMMAND_CHANNEL));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSSHInteractiveChannelAvailable"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_SSH_INTERACTIVE_CHANNEL));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSONMP") || NXSL_COMPARE_ATTRIBUTE_NAME("isNDP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_NDP));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSTP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_STP));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isVirtual"))
   {
      value = vm->createValue(node->isVirtual());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isDHCPServer"))
   {
      value = vm->createValue(node->isDHCPServer());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isVRRP"))
   {
      value = vm->createValue(is_bit_set(node->getCapabilities(), NC_IS_VRRP));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isWirelessAP"))
   {
      value = vm->createValue(node->isWirelessAccessPoint());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isWirelessController"))
   {
      value = vm->createValue(node->isWirelessController());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastAgentCommTime"))
   {
      value = vm->createValue(static_cast<int64_t>(node->getLastAgentCommTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modbusProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getModbusProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modbusProxyId"))
   {
      value = vm->createValue(node->getModbusProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modbusTCPPort"))
   {
      value = vm->createValue(node->getModbusTcpPort());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modbusUnitId"))
   {
      value = vm->createValue(node->getModbusUnitId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("netconfCapabilities"))
   {
      value = vm->createValue(new NXSL_Array(vm, node->getNetconfCapabilities()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("netconfPort"))
   {
      value = vm->createValue(node->getNetconfPort());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("netconfProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getNetconfProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("netconfProxyId"))
   {
      value = vm->createValue(node->getNetconfProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("networkPathCheckResult"))
   {
      value = vm->createValue(vm->createObject(&g_nxslNetworkPathCheckResultClass, new NetworkPathCheckResult(node->getNetworkPathCheckResult())));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeSubType"))
   {
      value = vm->createValue(node->getSubType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeType"))
   {
      value = vm->createValue(static_cast<int32_t>(node->getType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("observationPoints"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      unique_ptr<ObjectArray<ObservationPointHostRecord>> records = GetObservationPointHostsForNode(node->getId());
      HashSet<uint32_t> seen;
      for (int i = 0; i < records->size(); i++)
      {
         uint32_t pid = records->get(i)->pointId;
         if (seen.contains(pid))
            continue;
         seen.put(pid);
         shared_ptr<NetObj> point = FindObjectById(pid, OBJECT_OBSERVATIONPOINT);
         if (point != nullptr)
            array->append(point->createNXSLObject(vm));
      }
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfAreas"))
   {
      value = node->isOSPFSupported() ? node->getOSPFAreasForNXSL(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfNeighbors"))
   {
      value = node->isOSPFSupported() ? node->getOSPFNeighborsForNXSL(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfRouterId"))
   {
      TCHAR buffer[16];
      value = node->isOSPFSupported() ? vm->createValue(IpToStr(node->getOSPFRouterId(), buffer)) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("physicalContainer"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getPhysicalContainerId());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("physicalContainerId"))
   {
      value = vm->createValue(node->getPhysicalContainerId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("platformName"))
   {
      value = vm->createValue(node->getPlatformName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pollCountForStatusChange"))
   {
      value = vm->createValue(node->getRequiredPollCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("primaryHostName"))
   {
      value = vm->createValue(node->getPrimaryHostName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("productCode"))
   {
      value = vm->createValue(node->getProductCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("productName"))
   {
      value = vm->createValue(node->getProductName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("productVersion"))
   {
      value = vm->createValue(node->getProductVersion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rack"))
   {
      shared_ptr<NetObj> rack = FindObjectById(node->getPhysicalContainerId(), OBJECT_RACK);
      if (rack != nullptr)
      {
         value = rack->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackId"))
   {
      if (FindObjectById(node->getPhysicalContainerId(), OBJECT_RACK) != nullptr)
      {
         value = vm->createValue(node->getPhysicalContainerId());
      }
      else
      {
         value = vm->createValue(0);
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackHeight"))
   {
      value = vm->createValue(node->getRackHeight());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackImageFront"))
   {
      TCHAR buffer[64];
      value = vm->createValue(node->getRackImageFront().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackImageRear"))
   {
      TCHAR buffer[64];
      value = vm->createValue(node->getRackImageRear().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackOrientation"))
   {
      value = vm->createValue(static_cast<int32_t>(node->getRackOrientation()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackPosition"))
   {
      value = vm->createValue(node->getRackPosition());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("runtimeFlags"))
   {
      value = vm->createValue(node->getRuntimeFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(node->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpAgentNames"))
   {
      StringList names;
      node->getAdditionalSnmpAgentNames(&names);
      value = vm->createValue(new NXSL_Array(vm, names));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpOID"))
   {
      value = vm->createValue(node->getSNMPObjectId().toString());   // FIXME: use object representation
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpProxy"))
   {
      shared_ptr<NetObj> object = FindObjectById(node->getSNMPProxy());
      if (object != nullptr)
      {
         value = object->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpProxyId"))
   {
      value = vm->createValue(node->getSNMPProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpSysContact"))
   {
      value = vm->createValue(node->getSysContact());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpSysLocation"))
   {
      value = vm->createValue(node->getSysLocation());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpSysName"))
   {
      value = vm->createValue(node->getSysName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpVersion"))
   {
      value = vm->createValue(node->getSNMPVersion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("softwarePackages"))
   {
      value = node->getSoftwarePackagesForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sysDescription"))
   {
      value = vm->createValue(node->getSysDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("tunnel"))
   {
      shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(node->getId());
      if (tunnel != nullptr)
         value = vm->createValue(vm->createObject(&g_nxslTunnelClass, new shared_ptr<AgentTunnel>(tunnel)));
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(node->getVendor());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vlans"))
   {
      shared_ptr<VlanList> vlans = node->getVlans();
      if (vlans != nullptr)
      {
         NXSL_Array *a = new NXSL_Array(vm);
         for(int i = 0; i < vlans->size(); i++)
         {
            a->append(vm->createValue(vm->createObject(&g_nxslVlanClass, new VlanInfo(vlans->get(i), node->getId()))));
         }
         value = vm->createValue(a);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessDomain"))
   {
      shared_ptr<WirelessDomain> wirelessDomain = node->getWirelessDomain();
      value = (wirelessDomain != nullptr) ? wirelessDomain->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessDomainId"))
   {
      shared_ptr<WirelessDomain> wirelessDomain = node->getWirelessDomain();
      value = (wirelessDomain != nullptr) ? vm->createValue(wirelessDomain->getId()) : vm->createValue(static_cast<uint32_t>(0));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessStations"))
   {
      if (node->getCapabilities() & (NC_IS_WIFI_AP | NC_IS_WIFI_CONTROLLER))
      {
         value = node->getWirelessStationsForNXSL(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zone"))
	{
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByUIN(node->getZoneUIN());
		   if (zone != nullptr)
		   {
			   value = zone->createNXSLObject(vm);
		   }
		   else
		   {
			   value = vm->createValue();
		   }
	   }
	   else
	   {
		   value = vm->createValue();
	   }
	}
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneProxyAssignments"))
   {
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByProxyId(node->getId());
         if (zone != nullptr)
         {
            value = vm->createValue(zone->getProxyNodeAssignments(node->getId()));
         }
         else
         {
            value = vm->createValue(0);
         }
      }
      else
      {
         value = vm->createValue(0);
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneProxyStatus"))
   {
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByProxyId(node->getId());
         if (zone != nullptr)
         {
            value = vm->createValue(zone->isProxyNodeAvailable(node->getId()));
         }
         else
         {
            value = vm->createValue(0);
         }
      }
      else
      {
         value = vm->createValue(0);
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
	{
      value = vm->createValue(node->getZoneUIN());
   }
   return value;
}

/**
 * Interface::clearPeer(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, clearPeer)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   Interface *iface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
   if (iface->getPeerInterfaceId() != 0)
   {
      ClearPeer(iface->getPeerInterfaceId());
      ClearPeer(iface->getId());
      AuditObjectModification(vm, object, L"Interface::clearPeer");
   }
   *result = vm->createValue(true);
   return 0;
}

/**
 * Interface::setPeer(peerInterface) method
 */
NXSL_METHOD_DEFINITION(Interface, setPeer)
{
   Interface *localInterface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, localInterface))
   {
      *result = vm->createValue(false);
      return 0;
   }

   shared_ptr<Interface> peerInterface;
   if (argv[0]->isObject(L"Interface"))
   {
      peerInterface = *static_cast<shared_ptr<Interface>*>(argv[0]->getValueAsObject()->getData());
   }
   else if (argv[0]->isInteger())
   {
      peerInterface = static_pointer_cast<Interface>(FindObjectById(argv[0]->getValueAsUInt32(), OBJECT_INTERFACE));
   }
   else
   {
      return NXSL_ERR_NOT_OBJECT;
   }

   if ((peerInterface == nullptr) || (peerInterface.get() == localInterface))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, peerInterface.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   bool success = LinkInterfaces(localInterface, peerInterface.get());
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, localInterface->getId(), L"Peer of interface %s [%u] set to interface %s [%u] by script",
         localInterface->getName(), localInterface->getId(), peerInterface->getName(), peerInterface->getId());
   *result = vm->createValue(success);
   return 0;
}

/**
 * Interface::enableAgentStatusPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, enableAgentStatusPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, IF_DISABLE_AGENT_STATUS_POLL, true, L"enableAgentStatusPolling");
}

/**
 * Interface::enableICMPStatusPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, enableICMPStatusPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, IF_DISABLE_ICMP_STATUS_POLL, true, L"enableICMPStatusPolling");
}

/**
 * Interface::enableSNMPStatusPolling(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, enableSNMPStatusPolling)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(false); return 0; }
   return ChangeFlagMethod(object, argv[0], result, IF_DISABLE_SNMP_STATUS_POLL, true, L"enableSNMPStatusPolling");
}

/**
 * Interface::setExcludeFromTopology(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, setExcludeFromTopology)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   Interface *iface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
   iface->setExcludeFromTopology(argv[0]->getValueAsBoolean());
   AuditObjectModification(vm, object, L"Interface::setExcludeFromTopology");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Interface::setExpectedState(state) method
 */
NXSL_METHOD_DEFINITION(Interface, setExpectedState)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   int state;
   if (argv[0]->isInteger())
   {
      state = argv[0]->getValueAsInt32();
   }
   else if (argv[0]->isString())
   {
      static const TCHAR *stateNames[] = { _T("UP"), _T("DOWN"), _T("IGNORE"), nullptr };
      const TCHAR *name = argv[0]->getValueAsCString();
      for(state = 0; stateNames[state] != nullptr; state++)
         if (!_tcsicmp(stateNames[state], name))
            break;
   }
   else
   {
      return NXSL_ERR_NOT_STRING;
   }

   if ((state >= 0) && (state <= 2))
   {
      static const wchar_t *stateNames[] = { L"UP", L"DOWN", L"IGNORE" };
      Interface *iface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
      int oldState = iface->getExpectedState();
      iface->setExpectedState(state);
      vm->writeAuditLogWithValues(AUDIT_OBJECTS, true, iface->getId(), ((oldState >= 0) && (oldState <= 2)) ? stateNames[oldState] : L"UNKNOWN", stateNames[state], 'T',
         L"Expected state of interface %s [%u] on node %s changed by script", iface->getName(), iface->getId(), iface->getParentNodeName().cstr());
   }

   *result = vm->createValue(true);
   return 0;
}

/**
 * Interface::setIncludeInIcmpPoll(enabled) method
 */
NXSL_METHOD_DEFINITION(Interface, setIncludeInIcmpPoll)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   Interface *iface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
   iface->setIncludeInIcmpPoll(argv[0]->getValueAsBoolean());
   AuditObjectModification(vm, object, L"Interface::setIncludeInIcmpPoll");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Interface::setPollCountForStatusChange(count) method
 */
NXSL_METHOD_DEFINITION(Interface, setPollCountForStatusChange)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   int count = argv[0]->getValueAsInt32();
   if (count >= 0)
   {
      static_cast<shared_ptr<Interface>*>(object->getData())->get()->setRequiredPollCount(count);
      AuditObjectModification(vm, object, L"Interface::setPollCountForStatusChange");
   }
   *result = vm->createValue(true);
   return 0;
}

/**
 * Interface::wakeUp() method
 */
NXSL_METHOD_DEFINITION(Interface, wakeUp)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CONTROL, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   Interface *iface = static_cast<shared_ptr<Interface>*>(object->getData())->get();
   uint32_t rcc = iface->wakeUp();
   vm->writeAuditLog(AUDIT_OBJECTS, rcc == RCC_SUCCESS, iface->getId(), L"Wakeup packet sent via interface %s [%u] by script", iface->getName(), iface->getId());
   *result = vm->createValue(rcc == RCC_SUCCESS);
   return 0;
}

/**
 * NXSL class Interface: constructor
 */
NXSL_InterfaceClass::NXSL_InterfaceClass() : NXSL_NetObjClass()
{
   setName(_T("Interface"));

   NXSL_REGISTER_METHOD(Interface, clearPeer, 0);
   NXSL_REGISTER_METHOD(Interface, enableAgentStatusPolling, 1);
   NXSL_REGISTER_METHOD(Interface, enableICMPStatusPolling, 1);
   NXSL_REGISTER_METHOD(Interface, enableSNMPStatusPolling, 1);
   NXSL_REGISTER_METHOD(Interface, setExcludeFromTopology, 1);
   NXSL_REGISTER_METHOD(Interface, setExpectedState, 1);
   NXSL_REGISTER_METHOD(Interface, setIncludeInIcmpPoll, 1);
   NXSL_REGISTER_METHOD(Interface, setPeer, 1);
   NXSL_REGISTER_METHOD(Interface, setPollCountForStatusChange, 1);
   NXSL_REGISTER_METHOD(Interface, wakeUp, 0);
}

/**
 * Get ICMP statistic for interface
 */
static NXSL_Value *GetInterfaceIcmpStatistic(const Interface *iface, IcmpStatFunction function, NXSL_VM *vm)
{
   NXSL_Value *value;
   auto parentNode = iface->getParentNode();
   if (parentNode != nullptr)
   {
      TCHAR target[MAX_OBJECT_NAME + 5], buffer[MAX_RESULT_LENGTH];
      _sntprintf(target, MAX_OBJECT_NAME + 4, _T("X(N:%s)"), iface->getName());
      if (parentNode->getIcmpStatistic(target, function, buffer) == DCE_SUCCESS)
      {
         value = vm->createValue(buffer);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else
   {
      value = vm->createValue();
   }
   return value;
}

/**
 * NXSL class Interface: get attribute
 */
NXSL_Value *NXSL_InterfaceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto iface = SharedObjectFromData<Interface>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("adminState"))
   {
		value = vm->createValue(iface->getAdminState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("aggregateInterface"))
   {
      shared_ptr<NetObj> aggregate = FindObjectById(iface->getAggregateInterfaceId(), OBJECT_INTERFACE);
      value = (aggregate != nullptr) ? aggregate->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bridgePortNumber"))
   {
		value = vm->createValue(iface->getBridgePortNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("chassis"))
   {
      value = vm->createValue(iface->getChassis());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(iface->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dot1xBackendAuthState"))
   {
		value = vm->createValue(iface->getDot1xBackendAuthState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dot1xPaeAuthState"))
   {
		value = vm->createValue(iface->getDot1xPaeAuthState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("expectedState"))
   {
		value = vm->createValue((iface->getFlags() & IF_EXPECTED_STATE_MASK) >> 28);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
		value = vm->createValue(iface->getFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpAverageRTT"))
   {
      value = GetInterfaceIcmpStatistic(iface, IcmpStatFunction::AVERAGE, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpLastRTT"))
   {
      value = GetInterfaceIcmpStatistic(iface, IcmpStatFunction::LAST, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpMaxRTT"))
   {
      value = GetInterfaceIcmpStatistic(iface, IcmpStatFunction::MAX, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpMinRTT"))
   {
      value = GetInterfaceIcmpStatistic(iface, IcmpStatFunction::MIN, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("icmpPacketLoss"))
   {
      value = GetInterfaceIcmpStatistic(iface, IcmpStatFunction::LOSS, vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifAlias"))
   {
      value = vm->createValue(iface->getIfAlias());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifIndex"))
   {
		value = vm->createValue(iface->getIfIndex());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifName"))
   {
      value = vm->createValue(iface->getIfName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifType"))
   {
		value = vm->createValue(iface->getIfType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("inboundUtilization"))
   {
      int32_t util = iface->getInboundUtilization();
      if (util >= 0)
      {
         TCHAR buffer[32];
         _sntprintf(buffer, 32, _T("%d.%d"), util / 10, util % 10);
         value = vm->createValue(buffer);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddressList"))
   {
      InetAddressList addrList = iface->getIpAddressList();
      NXSL_Array *a = new NXSL_Array(vm);
      for(int i = 0; i < addrList.size(); i++)
      {
         a->append(NXSL_InetAddressClass::createObject(vm, addrList.get(i)));
      }
      value = vm->createValue(a);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isExcludedFromTopology"))
   {
      value = vm->createValue(iface->isExcludedFromTopology());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isIncludedInIcmpPoll"))
   {
      value = vm->createValue(iface->isIncludedInIcmpPoll());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isLoopback"))
   {
		value = vm->createValue(iface->isLoopback());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isManuallyCreated"))
   {
		value = vm->createValue(iface->isManuallyCreated());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isOSPF"))
   {
      value = vm->createValue(iface->isOSPF());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isPseudo"))
   {
      value = vm->createValue(iface->isPseudoInterface());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isPhysicalPort"))
   {
		value = vm->createValue(iface->isPhysicalPort());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lane"))
   {
      value = iface->isSplitPort() ? vm->createValue(iface->getLane()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddress") || NXSL_COMPARE_ATTRIBUTE_NAME("macAddr"))
   {
		TCHAR buffer[256];
		value = vm->createValue(iface->getMacAddress().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("module"))
   {
      value = vm->createValue(iface->getModule());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("mtu"))
   {
      value = vm->createValue(iface->getMTU());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("node"))
	{
      shared_ptr<Node> parentNode = iface->getParentNode();
		if (parentNode != nullptr)
		{
         value = parentNode->createNXSLObject(vm);
		}
		else
		{
			value = vm->createValue();
		}
	}
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("operState"))
   {
		value = vm->createValue(iface->getOperState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfAreaId"))
   {
      TCHAR buffer[16];
      value = vm->createValue(IpToStr(iface->getOSPFArea(), buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfState"))
   {
      value = vm->createValue(static_cast<int32_t>(iface->getOSPFState()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfStateText"))
   {
      value = vm->createValue(OSPFInterfaceStateToText(iface->getOSPFState()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfType"))
   {
      value = vm->createValue(static_cast<int32_t>(iface->getOSPFType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ospfTypeText"))
   {
      value = vm->createValue(OSPFInterfaceTypeToText(iface->getOSPFType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("outboundUtilization"))
   {
      int32_t util = iface->getOutboundUtilization();
      if (util >= 0)
      {
         TCHAR buffer[32];
         _sntprintf(buffer, 32, _T("%d.%d"), util / 10, util % 10);
         value = vm->createValue(buffer);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("peerInterface"))
   {
      shared_ptr<NetObj> peerIface = FindObjectById(iface->getPeerInterfaceId(), OBJECT_INTERFACE);
		if (peerIface != nullptr)
		{
			if (g_flags & AF_CHECK_TRUSTED_OBJECTS)
			{
			   shared_ptr<Node> parentNode = iface->getParentNode();
				shared_ptr<Node> peerNode = static_cast<Interface*>(peerIface.get())->getParentNode();
				if ((parentNode != nullptr) && (peerNode != nullptr))
				{
					if (peerNode->isTrustedObject(parentNode->getId()))
					{
						value = peerIface->createNXSLObject(vm);
					}
					else
					{
						// No access, return null
						value = vm->createValue();
						nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::Interface::peerInterface(%s [%u]): access denied for node %s [%u]"),
									 iface->getName(), iface->getId(), peerNode->getName(), peerNode->getId());
					}
				}
				else
				{
					value = vm->createValue();
					nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::Interface::peerInterface(%s [%u]): parentNode=%s [%u] peerNode=%s [%u]"),
                     iface->getName(), iface->getId(), (parentNode != nullptr) ? parentNode->getName() : L"(null)", (parentNode != nullptr) ? parentNode->getId() : 0,
                     (peerNode != nullptr) ? peerNode->getName() : L"(null)", (peerNode != nullptr) ? peerNode->getId() : 0);
				}
			}
			else
			{
				value = peerIface->createNXSLObject(vm);
			}
		}
		else
		{
			value = vm->createValue();
		}
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("peerLastUpdateTime"))
   {
      value = vm->createValue(static_cast<int64_t>(iface->getPeerLastUpdateTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("peerNode"))
   {
      shared_ptr<NetObj> peerNode = FindObjectById(iface->getPeerNodeId());
		if (peerNode != nullptr)
		{
			if (g_flags & AF_CHECK_TRUSTED_OBJECTS)
			{
			   shared_ptr<Node> parentNode = iface->getParentNode();
				if ((parentNode != nullptr) && (peerNode->isTrustedObject(parentNode->getId())))
				{
					value = peerNode->createNXSLObject(vm);
				}
				else
				{
					// No access, return null
					value = vm->createValue();
					nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::Interface::peerNode(%s [%d]): access denied for node %s [%d]"),
					          iface->getName(), iface->getId(), peerNode->getName(), peerNode->getId());
				}
			}
			else
			{
				value = peerNode->createNXSLObject(vm);
			}
		}
		else
		{
			value = vm->createValue();
		}
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pic"))
   {
      value = vm->createValue(iface->getPIC());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pollCountForStatusChange"))
   {
      value = vm->createValue(iface->getRequiredPollCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("port"))
   {
      value = vm->createValue(iface->getPort());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("speed"))
   {
      value = vm->createValue(iface->getSpeed());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("stpState"))
   {
      value = vm->createValue(static_cast<int32_t>(iface->getSTPPortState()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("stpStateText"))
   {
      value = vm->createValue(STPPortStateToText(iface->getSTPPortState()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vlans"))
   {
      value = iface->getVlanListForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zone"))
	{
      if (g_flags & AF_ENABLE_ZONING)
      {
         shared_ptr<Zone> zone = FindZoneByUIN(iface->getZoneUIN());
		   if (zone != nullptr)
		   {
			   value = zone->createNXSLObject(vm);
		   }
		   else
		   {
			   value = vm->createValue();
		   }
	   }
	   else
	   {
		   value = vm->createValue();
	   }
	}
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
	{
      value = vm->createValue(iface->getZoneUIN());
   }
   return value;
}

/**
 * NXSL class AccessPoint: constructor
 */
NXSL_AccessPointClass::NXSL_AccessPointClass() : NXSL_DCTargetClass()
{
   setName(_T("AccessPoint"));
}

/**
 * NXSL class AccessPoint: get attribute
 */
NXSL_Value* NXSL_AccessPointClass::getAttr(NXSL_Object* object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto ap = SharedObjectFromData<AccessPoint>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("apState"))
   {
      value = vm->createValue(ap->getApState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("controller"))
   {
      shared_ptr<Node> controller = ap->getController();
      value = (controller != nullptr) ? controller->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("controllerId"))
   {
      value = vm->createValue(ap->getControllerId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("downSince"))
   {
      value = vm->createValue(static_cast<INT64>(ap->getDownSince()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("index"))
   {
      value = vm->createValue(ap->getIndex());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddress"))
   {
      TCHAR buffer[64];
      value = vm->createValue(ap->getMacAddress().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("model"))
   {
      value = vm->createValue(ap->getModel());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("peerInterface"))
   {
      shared_ptr<NetObj> peerIface = FindObjectById(ap->getPeerInterfaceId(), OBJECT_INTERFACE);
      if (peerIface != nullptr)
      {
         if (g_flags & AF_CHECK_TRUSTED_OBJECTS)
         {
            shared_ptr<Node> parentNode = ap->getController();
            shared_ptr<Node> peerNode = static_cast<Interface*>(peerIface.get())->getParentNode();
            if ((parentNode != nullptr) && (peerNode != nullptr))
            {
               if (peerNode->isTrustedObject(parentNode->getId()))
               {
                  value = peerIface->createNXSLObject(vm);
               }
               else
               {
                  // No access, return null
                  value = vm->createValue();
                  nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::AccessPoint::peerInterface(%s [%u]): access denied for node %s [%u]"),
                            ap->getName(), ap->getId(), peerNode->getName(), peerNode->getId());
               }
            }
            else
            {
               value = vm->createValue();
               nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::AccessPoint::peerInterface(%s [%u]): parentNode=%s [%u] peerNode=%s [%u]"),
                     ap->getName(), ap->getId(), (parentNode != nullptr) ? parentNode->getName() : L"(null)", (parentNode != nullptr) ? parentNode->getId() : 0,
                     (peerNode != nullptr) ? peerNode->getName() : L"(null)", (peerNode != nullptr) ? peerNode->getId() : 0);
            }
         }
         else
         {
            value = peerIface->createNXSLObject(vm);
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("peerNode"))
   {
      shared_ptr<NetObj> peerNode = FindObjectById(ap->getPeerNodeId(), OBJECT_NODE);
      if (peerNode != nullptr)
      {
         if (g_flags & AF_CHECK_TRUSTED_OBJECTS)
         {
            shared_ptr<Node> parentNode = ap->getController();
            if ((parentNode != nullptr) && (peerNode->isTrustedObject(parentNode->getId())))
            {
               value = peerNode->createNXSLObject(vm);
            }
            else
            {
               // No access, return null
               value = vm->createValue();
               nxlog_debug_tag(_T("nxsl.objects"), 4, _T("NXSL::AccessPoint::peerNode(%s [%u]): access denied for node %s [%u]"),
                         ap->getName(), ap->getId(), peerNode->getName(), peerNode->getId());
            }
         }
         else
         {
            value = peerNode->createNXSLObject(vm);
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("radioInterfaces"))
   {
      value = ap->getRadioInterfacesForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(ap->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(ap->getVendor());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessDomain"))
   {
      shared_ptr<WirelessDomain> wirelessDomain = ap->getWirelessDomain();
      value = (wirelessDomain != nullptr) ? wirelessDomain->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessDomainId"))
   {
      value = vm->createValue(ap->getWirelessDomainId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("wirelessStations"))
   {
      value = ap->getWirelessStationsForNXSL(vm);
   }
   return value;
}

/**
 * NXSL class RadioInterface: constructor
 */
NXSL_RadioInterfaceClass::NXSL_RadioInterfaceClass()
{
   setName(_T("RadioInterface"));
}

/**
 * NXSL class RadioInterface: get attribute
 */
NXSL_Value *NXSL_RadioInterfaceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto rif = static_cast<RadioInterfaceInfo*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("band"))
   {
      value = vm->createValue(rif->band);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bandName"))
   {
      value = vm->createValue(RadioBandDisplayName(rif->band));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bssid"))
   {
      TCHAR buffer[64];
      value = vm->createValue(BinToStrEx(rif->bssid, MAC_ADDR_LENGTH, buffer, ':', 0));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("channel"))
   {
      value = vm->createValue(rif->channel);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("frequency"))
   {
      value = vm->createValue(rif->frequency);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifIndex"))
   {
      value = vm->createValue(rif->ifIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("index"))
   {
      value = vm->createValue(rif->index);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(rif->name);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("powerDBm"))
   {
      value = vm->createValue(rif->powerDBm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("powerMW"))
   {
      value = vm->createValue(rif->powerMW);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ssid"))
   {
      value = vm->createValue(rif->ssid);
   }
   return value;
}

/**
 * NXSL class RadioInterface: destroy object
 */
void NXSL_RadioInterfaceClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<RadioInterfaceInfo*>(object->getData());
}

/**
 * NXSL class WirelessStation: constructor
 */
NXSL_WirelessStationClass::NXSL_WirelessStationClass()
{
   setName(_T("WirelessStation"));
}

/**
 * NXSL class WirelessStation: get attribute
 */
NXSL_Value *NXSL_WirelessStationClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto ws = static_cast<WirelessStationInfo*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("accessPointId"))
   {
      value = vm->createValue(ws->apObjectId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("bssid"))
   {
      TCHAR buffer[64];
      value = vm->createValue(BinToStrEx(ws->bssid, MAC_ADDR_LENGTH, buffer, ':', 0));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddress"))
   {
      value = NXSL_InetAddressClass::createObject(vm, ws->ipAddr);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddress"))
   {
      TCHAR buffer[64];
      value = vm->createValue(BinToStrEx(ws->macAddr, MAC_ADDR_LENGTH, buffer, ':', 0));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rfIndex"))
   {
      value = vm->createValue(ws->rfIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rfName"))
   {
      value = vm->createValue(ws->rfName);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rssi"))
   {
      value = vm->createValue(ws->rssi);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rxRate"))
   {
      value = vm->createValue(ws->rxRate);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ssid"))
   {
      value = vm->createValue(ws->ssid);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("txRate"))
   {
      value = vm->createValue(ws->txRate);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vlan"))
   {
      value = vm->createValue(ws->vlan);
   }
   return value;
}

/**
 * NXSL class WirelessStation: destroy object
 */
void NXSL_WirelessStationClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<WirelessStationInfo*>(object->getData());
}

/**
 * NXSL class DHCPScope: constructor
 */
NXSL_DHCPScopeClass::NXSL_DHCPScopeClass()
{
   setName(L"DHCPScope");
}

/**
 * NXSL class DHCPScope: get attribute
 */
NXSL_Value *NXSL_DHCPScopeClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto scope = static_cast<DhcpScopeInfo*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("declinedAddresses"))
   {
      value = scope->declinedAddressesKnown ? vm->createValue(scope->declinedAddresses) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("freeAddresses"))
   {
      value = vm->createValue(scope->freeAddresses);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(scope->id);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isEnabled"))
   {
      value = vm->createValue(scope->enabled);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(scope->name);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("network"))
   {
      value = scope->network.isValid() ? NXSL_InetAddressClass::createObject(vm, scope->network) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ranges"))
   {
      value = vm->createValue(scope->ranges);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("totalAddresses"))
   {
      value = vm->createValue(scope->totalAddresses);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("usedAddresses"))
   {
      value = vm->createValue(scope->usedAddresses);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("utilization"))
   {
      value = vm->createValue((scope->totalAddresses > 0) ? static_cast<double>(scope->usedAddresses) * 100.0 / static_cast<double>(scope->totalAddresses) : 0.0);
   }
   return value;
}

/**
 * NXSL class DHCPScope: destroy object
 */
void NXSL_DHCPScopeClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<DhcpScopeInfo*>(object->getData());
}

/**
 * NXSL class DHCPLease: constructor
 */
NXSL_DHCPLeaseClass::NXSL_DHCPLeaseClass()
{
   setName(L"DHCPLease");
}

/**
 * NXSL class DHCPLease: get attribute
 */
NXSL_Value *NXSL_DHCPLeaseClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto lease = static_cast<DhcpLeaseInfo*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("clientId"))
   {
      value = vm->createValue(lease->clientId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("expiration"))
   {
      value = vm->createValue(static_cast<int64_t>(lease->expiration));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hostname"))
   {
      value = vm->createValue(lease->hostname);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddress"))
   {
      value = NXSL_InetAddressClass::createObject(vm, lease->ipAddress);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastTransaction"))
   {
      value = vm->createValue(static_cast<int64_t>(lease->lastTransaction));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddress"))
   {
      value = lease->macAddress.isValid() ? NXSL_MacAddressClass::createObject(vm, lease->macAddress) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("scopeId"))
   {
      value = vm->createValue(lease->scopeId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(static_cast<int32_t>(lease->state));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(static_cast<int32_t>(lease->type));
   }
   return value;
}

/**
 * NXSL class DHCPLease: destroy object
 */
void NXSL_DHCPLeaseClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<DhcpLeaseInfo*>(object->getData());
}

/**
 * NXSL class "WirelessDomain" constructor
 */
NXSL_WirelessDomainClass::NXSL_WirelessDomainClass() : NXSL_NetObjClass()
{
   setName(_T("WirelessDomain"));
}

/**
 * NXSL class "Container" attributes
 */
NXSL_Value *NXSL_WirelessDomainClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto wirelessDomain = SharedObjectFromData<WirelessDomain>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("apCountDown"))
   {
      value = vm->createValue(wirelessDomain->getApCountDown());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("apCountUnknown"))
   {
      value = vm->createValue(wirelessDomain->getApCountUnknown());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("apCountUnprovisioned"))
   {
      value = vm->createValue(wirelessDomain->getApCountUnprovisioned());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("apCountUp"))
   {
      value = vm->createValue(wirelessDomain->getApCountUp());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("effectiveZoneUIN"))
   {
      value = vm->createValue(wirelessDomain->getEffectiveZoneUIN());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(wirelessDomain->getZoneUIN());
   }
   return value;
}

/**
 * NXSL class Mobile Device: constructor
 */
NXSL_MobileDeviceClass::NXSL_MobileDeviceClass() : NXSL_DCTargetClass()
{
   setName(_T("MobileDevice"));
}

/**
 * NXSL class Mobile Device: get attribute
 */
NXSL_Value *NXSL_MobileDeviceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto mobileDevice = SharedObjectFromData<MobileDevice>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("altitude"))
   {
		value = vm->createValue(mobileDevice->getAltitude());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("batteryLevel"))
   {
      value = vm->createValue(mobileDevice->getBatteryLevel());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("commProtocol"))
   {
      value = vm->createValue(mobileDevice->getCommProtocol());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("deviceId"))
   {
      value = vm->createValue(mobileDevice->getDeviceId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("direction"))
   {
      value = vm->createValue(mobileDevice->getDirection());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastReportTime"))
   {
      value = vm->createValue(static_cast<int64_t>(mobileDevice->getLastReportTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("model"))
   {
      value = vm->createValue(mobileDevice->getModel());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("osName"))
   {
      value = vm->createValue(mobileDevice->getOsName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("osVersion"))
   {
      value = vm->createValue(mobileDevice->getOsVersion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(mobileDevice->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("speed"))
   {
      value = vm->createValue(mobileDevice->getSpeed());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("userId"))
   {
      value = vm->createValue(mobileDevice->getUserId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(mobileDevice->getVendor());
   }

   return value;
}

/**
 * NXSL class "Chassis" constructor
 */
NXSL_ChassisClass::NXSL_ChassisClass() : NXSL_DCTargetClass()
{
   setName(_T("Chassis"));

   NXSL_REGISTER_METHOD(PhysicalPlacement, setPhysicalContainer, -1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackHeight, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackImageFront, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackImageRear, 1);
   NXSL_REGISTER_METHOD(PhysicalPlacement, setRackOrientation, 1);
}

/**
 * NXSL class "Chassis" attributes
 */
NXSL_Value *NXSL_ChassisClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto chassis = SharedObjectFromData<Chassis>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("controller"))
   {
      shared_ptr<NetObj> node = FindObjectById(chassis->getControllerId(), OBJECT_NODE);
      if (node != nullptr)
      {
         value = node->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("controllerId"))
   {
      value = vm->createValue(chassis->getControllerId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
      value = vm->createValue(chassis->getFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rack"))
   {
      shared_ptr<NetObj> rack = FindObjectById(chassis->getRackId(), OBJECT_RACK);
      if (rack != nullptr)
      {
         value = rack->createNXSLObject(vm);
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackId"))
   {
      value = vm->createValue(chassis->getRackId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackHeight"))
   {
      value = vm->createValue(chassis->getRackHeight());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackImageFront"))
   {
      TCHAR buffer[64];
      value = vm->createValue(chassis->getRackImageFront().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackImageRear"))
   {
      TCHAR buffer[64];
      value = vm->createValue(chassis->getRackImageRear().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackOrientation"))
   {
      value = vm->createValue(static_cast<int32_t>(chassis->getRackOrientation()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rackPosition"))
   {
      value = vm->createValue(chassis->getRackPosition());
   }
   return value;
}

/**
 * Cluster::getResourceOwner() method
 */
NXSL_METHOD_DEFINITION(Cluster, getResourceOwner)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   UINT32 ownerId = static_cast<shared_ptr<Cluster>*>(object->getData())->get()->getResourceOwner(argv[0]->getValueAsCString());
   if (ownerId != 0)
   {
      shared_ptr<NetObj> object = FindObjectById(ownerId);
      *result = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * Cluster::add(object)
 */
NXSL_METHOD_DEFINITION(Cluster, add)
{
   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslChild = argv[0]->getValueAsObject();
   if (!nxslChild->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<NetObj> child = *static_cast<shared_ptr<NetObj>*>(nxslChild->getData());
   if (child->getObjectClass() != OBJECT_NODE)
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<Cluster> thisObject = *static_cast<shared_ptr<Cluster>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()) ||
       !vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, child.get()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   bool success;
   shared_ptr<Cluster> currentCluster = static_cast<Node&>(*child).getCluster();
   if (currentCluster == nullptr)
   {
      success = thisObject->addNode(static_pointer_cast<Node>(child));
      if (success)
         vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"Node %s [%u] added to cluster %s [%u] by script",
            child->getName(), child->getId(), thisObject->getName(), thisObject->getId());
   }
   else
   {
      // Node already in this cluster is success, node in another cluster is failure
      success = (currentCluster->getId() == thisObject->getId());
   }
   *result = vm->createValue(success);
   return NXSL_ERR_SUCCESS;
}

/**
 * Cluster::remove(object)
 */
NXSL_METHOD_DEFINITION(Cluster, remove)
{
   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslChild = argv[0]->getValueAsObject();
   if (!nxslChild->getClass()->instanceOf(g_nxslNetObjClass.getName()))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<NetObj> child = *static_cast<shared_ptr<NetObj>*>(nxslChild->getData());
   if (child->getObjectClass() != OBJECT_NODE)
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<Cluster> thisObject = *static_cast<shared_ptr<Cluster>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()) ||
       !vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, child.get()) ||
       !thisObject->isDirectChild(child->getId()))
   {
      *result = vm->createValue(false);
      return NXSL_ERR_SUCCESS;
   }

   NetObj::unlinkObjects(thisObject.get(), child.get());
   thisObject->removeNode(static_pointer_cast<Node>(child));
   vm->writeAuditLog(AUDIT_OBJECTS, true, thisObject->getId(), L"Node %s [%u] removed from cluster %s [%u] by script",
      child->getName(), child->getId(), thisObject->getName(), thisObject->getId());

   *result = vm->createValue(true);
   return NXSL_ERR_SUCCESS;
}

/**
 * NXSL class "Cluster" constructor
 */
NXSL_ClusterClass::NXSL_ClusterClass() : NXSL_DCTargetClass()
{
   setName(_T("Cluster"));

   NXSL_REGISTER_METHOD(Cluster, getResourceOwner, 1);
   NXSL_REGISTER_METHOD(Cluster, add, 1);
   NXSL_REGISTER_METHOD(Cluster, remove, 1);
}

/**
 * NXSL class "Cluster" attributes
 */
NXSL_Value *NXSL_ClusterClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto cluster = SharedObjectFromData<Cluster>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("nodes"))
   {
      value = cluster->getNodesForNXSL(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zone"))
   {
      if (g_flags & AF_ENABLE_ZONING)
      {
         shared_ptr<Zone> zone = FindZoneByUIN(cluster->getZoneUIN());
         if (zone != nullptr)
         {
            value = zone->createNXSLObject(vm);
         }
         else
         {
            value = vm->createValue();
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(cluster->getZoneUIN());
   }
   return value;
}

/**
 * Create container object - common method implementation
 */
static int CreateContainerImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<Container> container = make_shared<Container>(argv[0]->getValueAsCString());
   NetObjInsert(container, true, false);
   if (!NetObj::linkObjects(thisObject, container))
   {
      container->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   container->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, container->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      container->getObjectClassName(), container->getName(), container->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = container->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Create collector object - common method implementation
 */
static int CreateCollectorImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<Collector> collector = make_shared<Collector>(argv[0]->getValueAsCString());
   NetObjInsert(collector, true, false);
   if (!NetObj::linkObjects(thisObject, collector))
   {
      collector->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   collector->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, collector->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      collector->getObjectClassName(), collector->getName(), collector->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = collector->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Create facility object - common method implementation
 * Arguments: name
 */
static int CreateFacilityImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<Facility> facility = make_shared<Facility>(argv[0]->getValueAsCString());
   NetObjInsert(facility, true, false);
   if (!NetObj::linkObjects(thisObject, facility))
   {
      facility->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   facility->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, facility->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      facility->getObjectClassName(), facility->getName(), facility->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = facility->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Create power domain object - common method implementation
 * Arguments: name, [domainType], [feedTag], [ratedPower], [sourceKind]
 */
static int CreatePowerDomainImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 5))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString() || ((argc > 2) && !argv[2]->isString()))
      return NXSL_ERR_NOT_STRING;

   if (((argc > 1) && !argv[1]->isInteger()) || ((argc > 3) && !argv[3]->isInteger()) || ((argc > 4) && !argv[4]->isInteger()))
      return NXSL_ERR_NOT_INTEGER;

   json_t *json = json_object();
   if (argc > 1)
      json_object_set_new(json, "domainType", json_integer(argv[1]->getValueAsInt32()));
   if (argc > 2)
      json_object_set_new(json, "feedTag", json_string_t(argv[2]->getValueAsCString()));
   if (argc > 3)
      json_object_set_new(json, "ratedPower", json_integer(argv[3]->getValueAsInt32()));
   if (argc > 4)
      json_object_set_new(json, "sourceKind", json_integer(argv[4]->getValueAsInt32()));

   if (!PowerDomain::validateAttributes(json))
   {
      json_decref(json);
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<PowerDomain> domain = make_shared<PowerDomain>(argv[0]->getValueAsCString(), json);
   json_decref(json);
   NetObjInsert(domain, true, false);
   if (!NetObj::linkObjects(thisObject, domain))
   {
      domain->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   domain->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, domain->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      domain->getObjectClassName(), domain->getName(), domain->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = domain->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Create cooling zone object - common method implementation
 * Arguments: name, [zoneType], [ratedCapacity]
 */
static int CreateCoolingZoneImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (((argc > 1) && !argv[1]->isInteger()) || ((argc > 2) && !argv[2]->isInteger()))
      return NXSL_ERR_NOT_INTEGER;

   json_t *json = json_object();
   if (argc > 1)
      json_object_set_new(json, "zoneType", json_integer(argv[1]->getValueAsInt32()));
   if (argc > 2)
      json_object_set_new(json, "ratedCapacity", json_integer(argv[2]->getValueAsInt32()));

   if (!CoolingZone::validateAttributes(json))
   {
      json_decref(json);
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<CoolingZone> zone = make_shared<CoolingZone>(argv[0]->getValueAsCString(), json);
   json_decref(json);
   NetObjInsert(zone, true, false);
   if (!NetObj::linkObjects(thisObject, zone))
   {
      zone->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   zone->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, zone->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      zone->getObjectClassName(), zone->getName(), zone->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = zone->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Create rack object - common method implementation
 * Arguments: name, [height], [width], [depth]
 */
static int CreateRackImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 4))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   for(int i = 1; i < argc; i++)
      if (!argv[i]->isInteger())
         return NXSL_ERR_NOT_INTEGER;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<Rack> rack = make_shared<Rack>(argv[0]->getValueAsCString(), (argc > 1) ? argv[1]->getValueAsInt32() : 0,
      (argc > 2) ? argv[2]->getValueAsInt32() : 0, (argc > 3) ? argv[3]->getValueAsInt32() : 0);
   NetObjInsert(rack, true, false);
   if (!NetObj::linkObjects(thisObject, rack))
   {
      rack->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   rack->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, rack->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      rack->getObjectClassName(), rack->getName(), rack->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = rack->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}


/**
 * Create room object - common method implementation
 * Arguments: name, [roomType], [width], [depth], [height]
 */
static int CreateRoomImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 5))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   for(int i = 1; i < argc; i++)
      if (!argv[i]->isInteger())
         return NXSL_ERR_NOT_INTEGER;

   static const char *tags[] = { "roomType", "width", "depth", "height" };
   json_t *json = json_object();
   for(int i = 1; i < argc; i++)
      json_object_set_new(json, tags[i - 1], json_integer(argv[i]->getValueAsInt32()));

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());
   shared_ptr<Room> room = make_shared<Room>(argv[0]->getValueAsCString(), json);
   json_decref(json);
   NetObjInsert(room, true, false);
   if (!NetObj::linkObjects(thisObject, room))
   {
      room->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   room->publish();

   vm->writeAuditLog(AUDIT_OBJECTS, true, room->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      room->getObjectClassName(), room->getName(), room->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = room->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}
/**
 * Create node object - common method implementation
 */
static int CreateNodeImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());

   if (!argv[0]->isString() || ((argc > 1) && !argv[1]->isString()))
      return NXSL_ERR_NOT_STRING;

   if ((argc > 2) && !argv[2]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   const TCHAR *pname;
   if (argc > 1)
   {
      pname = argv[1]->getValueAsCString();
      if (*pname == 0)
         pname = argv[0]->getValueAsCString();
   }
   else
   {
      pname = argv[0]->getValueAsCString();
   }
   NewNodeData newNodeData(InetAddress::resolveHostName(pname));
   _tcslcpy(newNodeData.name, argv[0]->getValueAsCString(), MAX_OBJECT_NAME);
   newNodeData.zoneUIN = (argc > 2) ? argv[2]->getValueAsUInt32() : 0;
   newNodeData.doConfPoll = true;

   shared_ptr<Node> node = PollNewNode(&newNodeData);
   if (node != nullptr)
   {
      node->setPrimaryHostName(pname);
      if (NetObj::linkObjects(thisObject, node))
      {
         node->publish();
         vm->writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"%s %s [%u] created under %s %s [%u] by script",
            node->getObjectClassName(), node->getName(), node->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
         *result = node->createNXSLObject(vm);
      }
      else
      {
         node->deleteObject();
         *result = vm->createValue();
      }
   }
   else
   {
      *result = vm->createValue();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * Create sensor object - common method implementation
 * Arguments: name, [deviceClass], [gateway], [modbusUnitId], [bacnetDeviceInstance]
 */
static int CreateSensorImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if ((argc < 1) || (argc > 5))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   shared_ptr<NetObj> thisObject = *static_cast<shared_ptr<NetObj>*>(object->getData());

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if ((argc > 1) && !argv[1]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if ((argc > 2) && !argv[2]->isNull() && !argv[2]->isObject(L"Node"))
      return NXSL_ERR_NOT_OBJECT;

   if ((argc > 3) && !argv[3]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if ((argc > 4) && !argv[4]->isNull() && !argv[4]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   uint32_t gatewayId = ((argc > 2) && !argv[2]->isNull()) ? static_cast<shared_ptr<NetObj>*>(argv[2]->getValueAsObject()->getData())->get()->getId() : 0;
   SensorDeviceClass deviceClass = (argc > 1) ? SensorDeviceClassFromInt(argv[1]->getValueAsInt32()) : SENSOR_OTHER;

   uint32_t bacnetDeviceInstance = ((argc > 4) && !argv[4]->isNull()) ? argv[4]->getValueAsUInt32() : BACNET_WILDCARD_INSTANCE;
   shared_ptr<Sensor> sensor = make_shared<Sensor>(argv[0]->getValueAsCString(), deviceClass, gatewayId,
            static_cast<uint16_t>((argc > 3) ? argv[3]->getValueAsUInt32() : 255), bacnetDeviceInstance);
   NetObjInsert(sensor, true, false);
   if (!NetObj::linkObjects(thisObject, sensor))
   {
      sensor->deleteObject();
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   sensor->publish();
   vm->writeAuditLog(AUDIT_OBJECTS, true, sensor->getId(), L"%s %s [%u] created under %s %s [%u] by script",
      sensor->getObjectClassName(), sensor->getName(), sensor->getId(), thisObject->getObjectClassName(), thisObject->getName(), thisObject->getId());
   *result = sensor->createNXSLObject(vm);
   return NXSL_ERR_SUCCESS;
}

/**
 * Container::createCollector() method
 */
NXSL_METHOD_DEFINITION(Container, createCollector)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateCollectorImpl(object, argc, argv, result, vm);
}

/**
 * Container::createContainer() method
 */
NXSL_METHOD_DEFINITION(Container, createContainer)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateContainerImpl(object, argc, argv, result, vm);
}

/**
 * Container::createFacility() method
 */
NXSL_METHOD_DEFINITION(Container, createFacility)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateFacilityImpl(object, argc, argv, result, vm);
}

/**
 * Container::createNode() method
 */
NXSL_METHOD_DEFINITION(Container, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * Container::createRack() method
 */
NXSL_METHOD_DEFINITION(Container, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * Container::createRoom() method
 */
NXSL_METHOD_DEFINITION(Container, createRoom)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRoomImpl(object, argc, argv, result, vm);
}

/**
 * Container::createSensor() method
 */
NXSL_METHOD_DEFINITION(Container, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * Container::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(Container, setAutoBindMode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   static_cast<shared_ptr<Container>*>(object->getData())->get()->setAutoBindMode(0, argv[0]->getValueAsBoolean(), argv[1]->getValueAsBoolean());
   AuditObjectModification(vm, object, L"Container::setAutoBindMode");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Container::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(Container, setAutoBindScript)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Container>*>(object->getData())->get()->setAutoBindFilter(0, argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Container::setAutoBindScript");
   *result = vm->createValue(true);
   return 0;
}

/**
 * NXSL class "Container" constructor
 */
NXSL_ContainerClass::NXSL_ContainerClass() : NXSL_NetObjClass()
{
   setName(_T("Container"));

   NXSL_REGISTER_METHOD(Container, createCollector, 1);
   NXSL_REGISTER_METHOD(Container, createContainer, 1);
   NXSL_REGISTER_METHOD(Container, createFacility, 1);
   NXSL_REGISTER_METHOD(Container, createNode, -1);
   NXSL_REGISTER_METHOD(Container, createRack, -1);
   NXSL_REGISTER_METHOD(Container, createRoom, -1);
   NXSL_REGISTER_METHOD(Container, createSensor, -1);
   NXSL_REGISTER_METHOD(Container, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(Container, setAutoBindScript, 1);
}

/**
 * NXSL class "Container" attributes
 */
NXSL_Value *NXSL_ContainerClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto container = SharedObjectFromData<Container>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("autoBindScript"))
   {
      const TCHAR *script = container->getAutoBindFilterSource();
      value = vm->createValue(CHECK_NULL_EX(script));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoBindEnabled"))
   {
      value = vm->createValue(container->isAutoBindEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoUnbindEnabled"))
   {
      value = vm->createValue(container->isAutoUnbindEnabled());
   }
   return value;
}

/**
 * Collector::createCollector() method
 */
NXSL_METHOD_DEFINITION(Collector, createCollector)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateCollectorImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createContainer() method
 */
NXSL_METHOD_DEFINITION(Collector, createContainer)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateContainerImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createFacility() method
 */
NXSL_METHOD_DEFINITION(Collector, createFacility)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateFacilityImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createNode() method
 */
NXSL_METHOD_DEFINITION(Collector, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createRack() method
 */
NXSL_METHOD_DEFINITION(Collector, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createRoom() method
 */
NXSL_METHOD_DEFINITION(Collector, createRoom)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRoomImpl(object, argc, argv, result, vm);
}

/**
 * Collector::createSensor() method
 */
NXSL_METHOD_DEFINITION(Collector, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * Set auto bind mode on data collection container - common method implementation
 */
static int SetAutoBindModeImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   static_cast<shared_ptr<DataCollectionContainer>*>(object->getData())->get()->setAutoBindMode(0, argv[0]->getValueAsBoolean(), argv[1]->getValueAsBoolean());
   AuditObjectModification(vm, object, L"setAutoBindMode");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Set auto bind script on data collection container - common method implementation
 */
static int SetAutoBindScriptImpl(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<DataCollectionContainer>*>(object->getData())->get()->setAutoBindFilter(0, argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"setAutoBindScript");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Get auto bind related attribute of data collection target with auto bind support.
 * Returns nullptr if attribute name is not recognized. Target is null when NXSL_Class::scanAttributes()
 * collects attribute names; it is used only after attribute name is matched.
 */
NXSL_Value *NXSL_DCTargetClass::getAutoBindAttr(NXSL_VM *vm, const AutoBindTarget *target, const NXSL_Identifier& attr)
{
   NXSL_Value *value = nullptr;
   if (NXSL_COMPARE_ATTRIBUTE_NAME("autoBindScript"))
   {
      const TCHAR *script = target->getAutoBindFilterSource();
      value = vm->createValue(CHECK_NULL_EX(script));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoBindEnabled"))
   {
      value = vm->createValue(target->isAutoBindEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoUnbindEnabled"))
   {
      value = vm->createValue(target->isAutoUnbindEnabled());
   }
   return value;
}

/**
 * Collector::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(Collector, setAutoBindMode)
{
   return SetAutoBindModeImpl(object, argc, argv, result, vm);
}

/**
 * Collector::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(Collector, setAutoBindScript)
{
   return SetAutoBindScriptImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "Collector" constructor
 */
NXSL_CollectorClass::NXSL_CollectorClass() : NXSL_DCTargetClass()
{
   setName(_T("Collector"));

   NXSL_REGISTER_METHOD(Collector, createCollector, 1);
   NXSL_REGISTER_METHOD(Collector, createContainer, 1);
   NXSL_REGISTER_METHOD(Collector, createFacility, 1);
   NXSL_REGISTER_METHOD(Collector, createNode, -1);
   NXSL_REGISTER_METHOD(Collector, createRack, -1);
   NXSL_REGISTER_METHOD(Collector, createRoom, -1);
   NXSL_REGISTER_METHOD(Collector, createSensor, -1);
   NXSL_REGISTER_METHOD(Collector, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(Collector, setAutoBindScript, 1);
}

/**
 * NXSL class "Collector" attributes
 */
NXSL_Value *NXSL_CollectorClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;
   return getAutoBindAttr(object->vm(), SharedObjectFromData<Collector>(object), attr);
}

/**
 * Facility::createContainer() method
 */
NXSL_METHOD_DEFINITION(Facility, createContainer)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateContainerImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createCoolingZone() method
 */
NXSL_METHOD_DEFINITION(Facility, createCoolingZone)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateCoolingZoneImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createNode() method
 */
NXSL_METHOD_DEFINITION(Facility, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createPowerDomain() method
 */
NXSL_METHOD_DEFINITION(Facility, createPowerDomain)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreatePowerDomainImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createRack() method
 */
NXSL_METHOD_DEFINITION(Facility, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createRoom() method
 */
NXSL_METHOD_DEFINITION(Facility, createRoom)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRoomImpl(object, argc, argv, result, vm);
}

/**
 * Facility::createSensor() method
 */
NXSL_METHOD_DEFINITION(Facility, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * Create NXSL value from KPI document (JsonObject or JsonArray, takes ownership of the document); null if document is null
 */
static NXSL_Value *KpiDocumentToNXSL(NXSL_VM *vm, json_t *document)
{
   if (document == nullptr)
      return vm->createValue();
   return vm->createValue(vm->createObject(json_is_array(document) ? static_cast<NXSL_Class*>(&g_nxslJsonArrayClass) : static_cast<NXSL_Class*>(&g_nxslJsonObjectClass), document));
}

/**
 * Get window of facility-local days from method arguments ("YYYY-MM-DD" strings). Returns NXSL error code or 0.
 * Window that is not valid gives *valid set to false.
 */
static int GetKpiWindowArguments(const Facility& facility, NXSL_Value **argv, int32_t *dayFrom, int32_t *dayTo, bool *valid)
{
   if (!argv[0]->isString() || !argv[1]->isString())
      return NXSL_ERR_NOT_STRING;
   char from[16], to[16];
   wchar_to_utf8(argv[0]->getValueAsCString(), -1, from, sizeof(from) - 1);
   from[sizeof(from) - 1] = 0;
   wchar_to_utf8(argv[1]->getValueAsCString(), -1, to, sizeof(to) - 1);
   to[sizeof(to) - 1] = 0;
   *valid = (GetKpiDayRange(facility, from, to, dayFrom, dayTo) == RCC_SUCCESS);
   return 0;
}

/**
 * Facility::deriveKpi(from, to, [definitionSet]) method - derive KPI for window of facility-local days ("YYYY-MM-DD")
 * from stored daily records and energy attribute ledger. Returns JsonObject of the same form as WebAPI window, or null
 * if window is not valid, facility is in design or not in operation in the window, or data cannot be read.
 */
NXSL_METHOD_DEFINITION(Facility, deriveKpi)
{
   if ((argc < 2) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if ((argc == 3) && !argv[2]->isString())
      return NXSL_ERR_NOT_STRING;

   const Facility& facility = *static_cast<shared_ptr<Facility>*>(object->getData())->get();
   int32_t dayFrom, dayTo;
   bool valid;
   int rc = GetKpiWindowArguments(facility, argv, &dayFrom, &dayTo, &valid);
   if (rc != 0)
      return rc;

   json_t *document = nullptr;
   if (valid)
      DeriveKpiWindowDocument(facility, dayFrom, dayTo, (argc == 3) ? argv[2]->getValueAsCString() : L"", &document);
   *result = KpiDocumentToNXSL(vm, document);
   return 0;
}

/**
 * Facility::kpiRecords(from, to) method - daily KPI records of facility-local days ("YYYY-MM-DD") with diagnostics.
 * Returns JsonArray with one element per day that has records, or null if window is not valid or data cannot be read.
 */
NXSL_METHOD_DEFINITION(Facility, kpiRecords)
{
   const Facility& facility = *static_cast<shared_ptr<Facility>*>(object->getData())->get();
   int32_t dayFrom, dayTo;
   bool valid;
   int rc = GetKpiWindowArguments(facility, argv, &dayFrom, &dayTo, &valid);
   if (rc != 0)
      return rc;

   json_t *document = nullptr;
   if (valid)
      GetKpiDailyRecordsDocument(facility, dayFrom, dayTo, true, &document);
   *result = KpiDocumentToNXSL(vm, document);
   return 0;
}

/**
 * Facility::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(Facility, setAutoBindMode)
{
   return SetAutoBindModeImpl(object, argc, argv, result, vm);
}

/**
 * Facility::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(Facility, setAutoBindScript)
{
   return SetAutoBindScriptImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "Facility" constructor
 */
NXSL_FacilityClass::NXSL_FacilityClass() : NXSL_DCTargetClass()
{
   setName(_T("Facility"));

   NXSL_REGISTER_METHOD(Facility, createContainer, 1);
   NXSL_REGISTER_METHOD(Facility, createCoolingZone, -1);
   NXSL_REGISTER_METHOD(Facility, createNode, -1);
   NXSL_REGISTER_METHOD(Facility, createPowerDomain, -1);
   NXSL_REGISTER_METHOD(Facility, createRack, -1);
   NXSL_REGISTER_METHOD(Facility, createRoom, -1);
   NXSL_REGISTER_METHOD(Facility, createSensor, -1);
   NXSL_REGISTER_METHOD(Facility, deriveKpi, -1);
   NXSL_REGISTER_METHOD(Facility, kpiRecords, 2);
   NXSL_REGISTER_METHOD(Facility, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(Facility, setAutoBindScript, 1);
}

/**
 * NXSL class "Facility" attributes
 */
NXSL_Value *NXSL_FacilityClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto facility = SharedObjectFromData<Facility>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("isEngineEnabled"))
   {
      value = vm->createValue(facility->isEngineEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("kpiStatus"))
   {
      json_t *document = nullptr;
      GetKpiStatusDocument(*facility, &document);
      value = KpiDocumentToNXSL(vm, document);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("providerId"))
   {
      value = vm->createValue(facility->getProviderId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("settlementLag"))
   {
      value = vm->createValue(facility->getSettlementLag());
   }
   else
   {
      value = getAutoBindAttr(vm, facility, attr);
   }
   return value;
}

/**
 * PowerDomain::createNode() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * PowerDomain::createPowerDomain() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, createPowerDomain)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreatePowerDomainImpl(object, argc, argv, result, vm);
}

/**
 * PowerDomain::createRack() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * PowerDomain::createSensor() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * PowerDomain::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, setAutoBindMode)
{
   return SetAutoBindModeImpl(object, argc, argv, result, vm);
}

/**
 * PowerDomain::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(PowerDomain, setAutoBindScript)
{
   return SetAutoBindScriptImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "PowerDomain" constructor
 */
NXSL_PowerDomainClass::NXSL_PowerDomainClass() : NXSL_DCTargetClass()
{
   setName(_T("PowerDomain"));

   NXSL_REGISTER_METHOD(PowerDomain, createNode, -1);
   NXSL_REGISTER_METHOD(PowerDomain, createPowerDomain, -1);
   NXSL_REGISTER_METHOD(PowerDomain, createRack, -1);
   NXSL_REGISTER_METHOD(PowerDomain, createSensor, -1);
   NXSL_REGISTER_METHOD(PowerDomain, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(PowerDomain, setAutoBindScript, 1);
}

/**
 * NXSL class "PowerDomain" attributes
 */
NXSL_Value *NXSL_PowerDomainClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto domain = SharedObjectFromData<PowerDomain>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("domainType"))
   {
      value = vm->createValue(static_cast<int32_t>(domain->getDomainType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("domainTypeName"))
   {
      value = vm->createValue(PowerDomainTypeName(domain->getDomainType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("feedTag"))
   {
      value = vm->createValue(domain->getFeedTag());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ratedPower"))
   {
      value = vm->createValue(domain->getRatedPower());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceKind"))
   {
      value = vm->createValue(static_cast<int32_t>(domain->getSourceKind()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceKindName"))
   {
      value = vm->createValue(PowerSourceKindName(domain->getSourceKind()));
   }
   else
   {
      value = getAutoBindAttr(vm, domain, attr);
   }
   return value;
}

/**
 * CoolingZone::createCoolingZone() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, createCoolingZone)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateCoolingZoneImpl(object, argc, argv, result, vm);
}

/**
 * CoolingZone::createNode() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * CoolingZone::createRack() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * CoolingZone::createSensor() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * CoolingZone::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, setAutoBindMode)
{
   return SetAutoBindModeImpl(object, argc, argv, result, vm);
}

/**
 * CoolingZone::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(CoolingZone, setAutoBindScript)
{
   return SetAutoBindScriptImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "CoolingZone" constructor
 */
NXSL_CoolingZoneClass::NXSL_CoolingZoneClass() : NXSL_DCTargetClass()
{
   setName(_T("CoolingZone"));

   NXSL_REGISTER_METHOD(CoolingZone, createCoolingZone, -1);
   NXSL_REGISTER_METHOD(CoolingZone, createNode, -1);
   NXSL_REGISTER_METHOD(CoolingZone, createRack, -1);
   NXSL_REGISTER_METHOD(CoolingZone, createSensor, -1);
   NXSL_REGISTER_METHOD(CoolingZone, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(CoolingZone, setAutoBindScript, 1);
}

/**
 * NXSL class "CoolingZone" attributes
 */
NXSL_Value *NXSL_CoolingZoneClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto zone = SharedObjectFromData<CoolingZone>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("ratedCapacity"))
   {
      value = vm->createValue(zone->getRatedCapacity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneType"))
   {
      value = vm->createValue(static_cast<int32_t>(zone->getZoneType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneTypeName"))
   {
      value = vm->createValue(CoolingZoneTypeName(zone->getZoneType()));
   }
   else
   {
      value = getAutoBindAttr(vm, zone, attr);
   }
   return value;
}

/**
 * NXSL class "Circuit" constructor
 */
NXSL_CircuitClass::NXSL_CircuitClass() : NXSL_DCTargetClass()
{
   setName(_T("Circuit"));
}

/**
 * NXSL class "Circuit" attributes
 */
NXSL_Value *NXSL_CircuitClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto circuit = SharedObjectFromData<Circuit>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("autoBindScript"))
   {
      const TCHAR *script = circuit->getAutoBindFilterSource();
      value = vm->createValue(CHECK_NULL_EX(script));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interfaces"))
   {
      value = vm->createValue(circuit->getInterfacesForNXSL(vm));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoBindEnabled"))
   {
      value = vm->createValue(circuit->isAutoBindEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoUnbindEnabled"))
   {
      value = vm->createValue(circuit->isAutoUnbindEnabled());
   }
   return value;
}

/**
 * Room::createNode() method
 */
NXSL_METHOD_DEFINITION(Room, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * Room::createRack() method
 */
NXSL_METHOD_DEFINITION(Room, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * Room::createSensor() method
 */
NXSL_METHOD_DEFINITION(Room, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * Room::setAutoBindMode() method
 */
NXSL_METHOD_DEFINITION(Room, setAutoBindMode)
{
   return SetAutoBindModeImpl(object, argc, argv, result, vm);
}

/**
 * Room::setAutoBindScript() method
 */
NXSL_METHOD_DEFINITION(Room, setAutoBindScript)
{
   return SetAutoBindScriptImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "Room" constructor
 */
NXSL_RoomClass::NXSL_RoomClass() : NXSL_DCTargetClass()
{
   setName(_T("Room"));

   NXSL_REGISTER_METHOD(Room, createNode, -1);
   NXSL_REGISTER_METHOD(Room, createRack, -1);
   NXSL_REGISTER_METHOD(Room, createSensor, -1);
   NXSL_REGISTER_METHOD(Room, setAutoBindMode, 2);
   NXSL_REGISTER_METHOD(Room, setAutoBindScript, 1);
}

/**
 * NXSL class "Room" attributes
 */
NXSL_Value *NXSL_RoomClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto room = SharedObjectFromData<Room>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("area"))
   {
      value = vm->createValue(room->getArea());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("backgroundImage"))
   {
      uuid image = room->getBackgroundImage();
      value = image.isNull() ? vm->createValue() : vm->createValue(image.toString());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gridLabels"))
   {
      value = vm->createValue(static_cast<int32_t>(room->getGridLabels()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gridLabelsName"))
   {
      value = vm->createValue(RoomGridLabelsName(room->getGridLabels()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gridOriginX"))
   {
      value = vm->createValue(room->getGridOriginX());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gridOriginY"))
   {
      value = vm->createValue(room->getGridOriginY());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gridTileSize"))
   {
      value = vm->createValue(room->getGridTileSize());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("height"))
   {
      value = vm->createValue(room->getHeight());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("outline"))
   {
      StructArray<RoomPoint> outline = room->getOutline();
      NXSL_Array *points = new NXSL_Array(vm);
      for(int i = 0; i < outline.size(); i++)
      {
         NXSL_HashMap *point = new NXSL_HashMap(vm);
         point->set(L"x", vm->createValue(outline.get(i)->x));
         point->set(L"y", vm->createValue(outline.get(i)->y));
         points->append(vm->createValue(point));
      }
      value = vm->createValue(points);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("roomType"))
   {
      value = vm->createValue(static_cast<int32_t>(room->getRoomType()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("roomTypeName"))
   {
      value = vm->createValue(RoomTypeName(room->getRoomType()));
   }
   else
   {
      value = getAutoBindAttr(vm, room, attr);
   }
   return value;
}

/**
 * NXSL class "Rack" constructor
 */
NXSL_RackClass::NXSL_RackClass() : NXSL_DCTargetClass()
{
   setName(_T("Rack"));
}

/**
 * NXSL class "Rack" attributes
 */
NXSL_Value *NXSL_RackClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto rack = SharedObjectFromData<Rack>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("depth"))
   {
      value = vm->createValue(rack->getDepth());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("height"))
   {
      value = vm->createValue(rack->getHeight());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isPlacedInRoom"))
   {
      value = vm->createValue(rack->isPlacedInRoom());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("room"))
   {
      unique_ptr<SharedObjectArray<NetObj>> rooms = rack->getParents(OBJECT_ROOM);
      NetObj *room = rooms->isEmpty() ? nullptr : rooms->get(0);
      value = ((room != nullptr) && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, room)) ? room->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("roomRotation"))
   {
      value = vm->createValue(rack->getRoomRotation());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("roomX"))
   {
      value = vm->createValue(rack->getRoomX());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("roomY"))
   {
      value = vm->createValue(rack->getRoomY());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("topBottomNumbering"))
   {
      value = vm->createValue(rack->isTopBottomNumbering());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("width"))
   {
      value = vm->createValue(rack->getWidth());
   }
   return value;
}

/**
 * ServiceRoot::createCollector() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createCollector)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateCollectorImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createFacility() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createFacility)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateFacilityImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createContainer() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createContainer)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateContainerImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createNode() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createNode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateNodeImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createRack() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createRack)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRackImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createRoom() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createRoom)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateRoomImpl(object, argc, argv, result, vm);
}

/**
 * ServiceRoot::createSensor() method
 */
NXSL_METHOD_DEFINITION(ServiceRoot, createSensor)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_CREATE, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   { *result = vm->createValue(); return 0; }
   return CreateSensorImpl(object, argc, argv, result, vm);
}

/**
 * NXSL class "ServiceRoot" constructor
 */
NXSL_ServiceRootClass::NXSL_ServiceRootClass() : NXSL_NetObjClass()
{
   setName(_T("ServiceRoot"));

   NXSL_REGISTER_METHOD(ServiceRoot, createCollector, 1);
   NXSL_REGISTER_METHOD(ServiceRoot, createContainer, 1);
   NXSL_REGISTER_METHOD(ServiceRoot, createFacility, 1);
   NXSL_REGISTER_METHOD(ServiceRoot, createNode, -1);
   NXSL_REGISTER_METHOD(ServiceRoot, createRack, -1);
   NXSL_REGISTER_METHOD(ServiceRoot, createRoom, -1);
   NXSL_REGISTER_METHOD(ServiceRoot, createSensor, -1);
}

/**
 * NXSL class "BusinessService" constructor
 */
NXSL_BusinessServiceClass::NXSL_BusinessServiceClass() : NXSL_NetObjClass()
{
   setName(_T("BusinessService"));
}

/**
 * NXSL class "BusinessService" attributes
 */
NXSL_Value *NXSL_BusinessServiceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto businessService = SharedObjectFromData<BusinessService>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("checks"))
   {
      unique_ptr<SharedObjectArray<BusinessServiceCheck>> checks = businessService->getChecks();
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < checks->size(); i++)
         array->append(vm->createValue(vm->createObject(&g_nxslBusinessServiceCheckClass, new shared_ptr<BusinessServiceCheck>(checks->getShared(i)))));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("instance"))
   {
      value = vm->createValue(businessService->getInstance());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("prototypeId"))
   {
      value = vm->createValue(businessService->getPrototypeId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serviceState"))
   {
      value = vm->createValue(businessService->getServiceState());
   }
   return value;
}

/**
 * NXSL class "BusinessServiceCheck" constructor
 */
NXSL_BusinessServiceCheckClass::NXSL_BusinessServiceCheckClass() : NXSL_Class()
{
   setName(_T("BusinessServiceCheck"));
}

/**
 * NXSL object destructor for class "BusinessServiceCheck"
 */
void NXSL_BusinessServiceCheckClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<BusinessServiceCheck>*>(object->getData());
}

/**
 * NXSL class "BusinessService" attributes
 */
NXSL_Value *NXSL_BusinessServiceCheckClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   BusinessServiceCheck *check = (object->getData() != nullptr) ? static_cast<shared_ptr<BusinessServiceCheck>*>(object->getData())->get() : nullptr;

   if (NXSL_COMPARE_ATTRIBUTE_NAME("currentTicketId"))
   {
      value = vm->createValue(check->getCurrentTicket());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(check->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("failureReason"))
   {
      value = vm->createValue(check->getFailureReason());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(check->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedDCI"))
   {
      uint32_t dciId = check->getRelatedDCI();
      uint32_t objectId = check->getRelatedObject();
      if ((dciId != 0) && (objectId != 0))
      {
         shared_ptr<NetObj> object = FindObjectById(objectId);
         if ((object != nullptr) && object->isDataCollectionTarget())
         {
            shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, 0);
            value = (dci != nullptr) ? dci->createNXSLObject(vm) : vm->createValue();
         }
         else
         {
            value = vm->createValue();
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedDCIId"))
   {
      value = vm->createValue(check->getRelatedDCI());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedObject"))
   {
      uint32_t id = check->getRelatedObject();
      if (id != 0)
      {
         shared_ptr<NetObj> object = FindObjectById(id);
         value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedObjectId"))
   {
      value = vm->createValue(check->getRelatedObject());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(check->getStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(static_cast<int32_t>(check->getType()));
   }
   return value;
}

/**
 * Template::applyTo(object)
 */
NXSL_METHOD_DEFINITION(Template, applyTo)
{
   shared_ptr<Template> thisObject = *static_cast<shared_ptr<Template>*>(object->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, thisObject.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *nxslTarget = argv[0]->getValueAsObject();
   if (!nxslTarget->getClass()->instanceOf(_T("DataCollectionTarget")))
      return NXSL_ERR_BAD_CLASS;

   const shared_ptr<DataCollectionTarget>& target = *static_cast<shared_ptr<DataCollectionTarget>*>(nxslTarget->getData());
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   shared_ptr<Template> conflictingTemplate = thisObject->findExclusionGroupConflict(*target);
   if (conflictingTemplate != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 4, L"Template::applyTo(): template \"%s\" [%u] not applied to %s \"%s\" [%u] - template \"%s\" [%u] from the same exclusion group \"%s\" already applied",
            thisObject->getName(), thisObject->getId(), target->getObjectClassName(), target->getName(), target->getId(),
            conflictingTemplate->getName(), conflictingTemplate->getId(), thisObject->getExclusionGroup().cstr());
      *result = vm->createValue(false);
      return 0;
   }

   bool success = thisObject->applyToTarget(target);
   if (success)
   {
      vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"Template %s [%u] applied to %s %s [%u] by script",
         thisObject->getName(), thisObject->getId(), target->getObjectClassName(), target->getName(), target->getId());
   }
   *result = vm->createValue(success);
   return 0;
}

/**
 * Template::removeFrom(object)
 */
NXSL_METHOD_DEFINITION(Template, removeFrom)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   Template *thisObject = static_cast<shared_ptr<Template>*>(object->getData())->get();

   NXSL_Object *nxslTarget = argv[0]->getValueAsObject();
   if (!nxslTarget->getClass()->instanceOf(_T("DataCollectionTarget")))
      return NXSL_ERR_BAD_CLASS;

   DataCollectionTarget *target = static_cast<shared_ptr<DataCollectionTarget>*>(nxslTarget->getData())->get();
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target))
   {
      *result = vm->createValue(false);
      return 0;
   }

   NetObj::unlinkObjects(thisObject, target);
   thisObject->queueRemoveFromTarget(target->getId(), true);
   vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"Template %s [%u] removed from %s %s [%u] by script",
      thisObject->getName(), thisObject->getId(), target->getObjectClassName(), target->getName(), target->getId());

   *result = vm->createValue(true);
   return 0;
}

/**
 * Template::setAutoApplyMode() method
 */
NXSL_METHOD_DEFINITION(Template, setAutoApplyMode)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }
   static_cast<shared_ptr<Template>*>(object->getData())->get()->setAutoBindMode(0, argv[0]->getValueAsBoolean(), argv[1]->getValueAsBoolean());
   AuditObjectModification(vm, object, L"Template::setAutoApplyMode");
   *result = vm->createValue(true);
   return 0;
}

/**
 * Template::setAutoApplyScript() method
 */
NXSL_METHOD_DEFINITION(Template, setAutoApplyScript)
{
   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, static_cast<shared_ptr<NetObj>*>(object->getData())->get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   static_cast<shared_ptr<Template>*>(object->getData())->get()->setAutoBindFilter(0, argv[0]->getValueAsCString());
   AuditObjectModification(vm, object, L"Template::setAutoApplyScript");
   *result = vm->createValue(true);
   return 0;
}

/**
 * NXSL class "Template" constructor
 */
NXSL_TemplateClass::NXSL_TemplateClass() : NXSL_NetObjClass()
{
   setName(_T("Template"));

   NXSL_REGISTER_METHOD(Template, applyTo, 1);
   NXSL_REGISTER_METHOD(Template, removeFrom, 1);
   NXSL_REGISTER_METHOD(Template, setAutoApplyMode, 2);
   NXSL_REGISTER_METHOD(Template, setAutoApplyScript, 1);
}

/**
 * NXSL class "Template" attributes
 */
NXSL_Value *NXSL_TemplateClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_NetObjClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto tmpl = SharedObjectFromData<Template>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("autoApplyScript"))
   {
      const TCHAR *script = tmpl->getAutoBindFilterSource();
      value = vm->createValue(CHECK_NULL_EX(script));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoApplyEnabled"))
   {
      value = vm->createValue(tmpl->isAutoBindEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAutoRemoveEnabled"))
   {
      value = vm->createValue(tmpl->isAutoUnbindEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("exclusionGroup"))
   {
      value = vm->createValue(tmpl->getExclusionGroup());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("version"))
   {
      value = vm->createValue(tmpl->getVersion());
   }
   return value;
}

/**
 * Tunnel::bind(node) method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Tunnel, bind)
{
   if (!argv[0]->isObject())
      return NXSL_ERR_NOT_OBJECT;

   NXSL_Object *node = argv[0]->getValueAsObject();
   if (!node->getClass()->instanceOf(L"Node"))
      return NXSL_ERR_BAD_CLASS;

   shared_ptr<AgentTunnel> tunnel = *static_cast<shared_ptr<AgentTunnel>*>(object->getData());
   uint32_t nodeId = (*static_cast<shared_ptr<Node>*>(node->getData()))->getId();
   uint32_t rcc = tunnel->isInbound() ? static_cast<InboundAgentTunnel&>(*tunnel).bind(nodeId, vm->getUserId(), MAP_CERTIFICATE_BY_SUBJECT) : RCC_OUT_OF_STATE_REQUEST;
   if (rcc != RCC_SUCCESS)
      nxlog_debug_tag(L"nxsl.tunnel", 5, L"Tunnel::bind() failed for tunnel [%u] and node [%u] (RCC = %u)", tunnel->getId(), nodeId, rcc);
   else
      vm->writeAuditLog(AUDIT_SYSCFG, true, nodeId, L"Agent tunnel [%u] bound to node [%u] by script", tunnel->getId(), nodeId);
   *result = vm->createValue(rcc == RCC_SUCCESS);
   return 0;
}

/**
 * NXSL class Tunnel: constructor
 */
NXSL_TunnelClass::NXSL_TunnelClass() : NXSL_Class()
{
   setName(_T("Tunnel"));

   NXSL_REGISTER_METHOD(Tunnel, bind, 1);
}

/**
 * NXSL object destructor
 */
void NXSL_TunnelClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<AgentTunnel>*>(object->getData());
}

/**
 * NXSL class Alarm: get attribute
 */
NXSL_Value *NXSL_TunnelClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   AgentTunnel *tunnel = (object->getData() != nullptr) ? static_cast<shared_ptr<AgentTunnel>*>(object->getData())->get() : nullptr;

   if (NXSL_COMPARE_ATTRIBUTE_NAME("address"))
   {
      value = NXSL_InetAddressClass::createObject(vm, tunnel->getAddress());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentBuildTag"))
   {
      value = vm->createValue(tunnel->getAgentBuildTag());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentId"))
   {
      value = vm->createValue(tunnel->getAgentId().toString());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("agentVersion"))
   {
      value = vm->createValue(tunnel->getAgentVersion());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("certificateExpirationTime"))
   {
      value = vm->createValue(static_cast<int64_t>(tunnel->getCertificateExpirationTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("guid"))
   {
      value = vm->createValue(tunnel->getGUID().toString());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hostname"))
   {
      value = vm->createValue(tunnel->getHostname());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("inbound"))
   {
      value = vm->createValue(tunnel->isInbound());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hardwareId"))
   {
      TCHAR buffer[HARDWARE_ID_LENGTH * 2 + 1];
      value = vm->createValue(BinToStr(tunnel->getHardwareId().value(), HARDWARE_ID_LENGTH, buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(tunnel->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAgentProxy"))
   {
      value = vm->createValue(tunnel->isAgentProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isBound"))
   {
      value = vm->createValue(tunnel->isBound());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSnmpProxy"))
   {
      value = vm->createValue(tunnel->isSnmpProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSnmpTrapProxy"))
   {
      value = vm->createValue(tunnel->isSnmpTrapProxy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isUserAgentInstalled"))
   {
      value = vm->createValue(tunnel->isUserAgentInstalled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddresses"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      for(const MacAddress *m : tunnel->getMacAddressList())
         array->append(vm->createValue(m->toString()));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("mismatch"))
   {
      const wchar_t *name = tunnel->getMismatchName();
      value = (name != nullptr) ? vm->createValue(name) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("platformName"))
   {
      value = vm->createValue(tunnel->getPlatformName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("startTime"))
   {
      value = vm->createValue(static_cast<int64_t>(tunnel->getStartTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(tunnel->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("systemInfo"))
   {
      value = vm->createValue(tunnel->getSystemInfo());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("systemName"))
   {
      value = vm->createValue(tunnel->getSystemName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(tunnel->getZoneUIN());
   }
   return value;
}

/**
 * Event::setMessage() method
 */
NXSL_METHOD_DEFINITION(Event, setMessage)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   event->setMessage(argv[0]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::setSeverity() method
 */
NXSL_METHOD_DEFINITION(Event, setSeverity)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   int s = argv[0]->getValueAsInt32();
   if ((s >= SEVERITY_NORMAL) && (s <= SEVERITY_CRITICAL))
   {
      Event *event = static_cast<Event*>(object->getData());
      event->setSeverity(s);
   }
   *result = vm->createValue();
   return 0;
}

/**
 * Event::addParameter() method
 */
NXSL_METHOD_DEFINITION(Event, addParameter)
{
   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString() || ((argc == 2) && !argv[1]->isString()))
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   if (argc == 1)
      event->addParameter(_T(""), argv[0]->getValueAsCString());
   else
      event->addParameter(argv[0]->getValueAsCString(), argv[1]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::addTag() method
 */
NXSL_METHOD_DEFINITION(Event, addTag)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   event->addTag(argv[0]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::correlateTo() method
 */
NXSL_METHOD_DEFINITION(Event, correlateTo)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   Event *event = static_cast<Event*>(object->getData());
   event->setRootId(argv[0]->getValueAsUInt64());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::expandString() method
 */
NXSL_METHOD_DEFINITION(Event, expandString)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   *result = vm->createValue(event->expandText(argv[0]->getValueAsCString()));
   return 0;
}

/**
 * Event::getParameter() method
 */
NXSL_METHOD_DEFINITION(Event, getParameter)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   const TCHAR *value = argv[0]->isInteger() ? event->getParameter(argv[0]->getValueAsInt32() - 1) : event->getNamedParameter(argv[0]->getValueAsCString());
   *result = (value != nullptr) ? vm->createValue(value) : vm->createValue();
   return 0;
}

/**
 * Event::hasTag() method
 */
NXSL_METHOD_DEFINITION(Event, hasTag)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   *result = vm->createValue(event->hasTag(argv[0]->getValueAsCString()));
   return 0;
}

/**
 * Event::removeTag() method
 */
NXSL_METHOD_DEFINITION(Event, removeTag)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   event->removeTag(argv[0]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::setNamedParameter() method
 */
NXSL_METHOD_DEFINITION(Event, setNamedParameter)
{
   if (!argv[0]->isString() || !argv[1]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   event->setNamedParameter(argv[0]->getValueAsCString(), argv[1]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::setParameter() method
 */
NXSL_METHOD_DEFINITION(Event, setParameter)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if (!argv[1]->isString())
      return NXSL_ERR_NOT_STRING;

   Event *event = static_cast<Event*>(object->getData());
   event->setParameter(argv[0]->getValueAsInt32() - 1, nullptr, argv[1]->getValueAsCString());
   *result = vm->createValue();
   return 0;
}

/**
 * Event::toJson() method
 */
NXSL_METHOD_DEFINITION(Event, toJson)
{
   Event *event = static_cast<Event*>(object->getData());
   json_t *json = event->toJson();
   char *text = json_dumps(json, JSON_INDENT(3));
   *result = vm->createValue(text);
   MemFree(text);
   json_decref(json);
   return 0;
}

/**
 * NXSL class Event: constructor
 */
NXSL_EventClass::NXSL_EventClass() : NXSL_Class()
{
   setName(_T("Event"));

   NXSL_REGISTER_METHOD(Event, addParameter, -1);
   NXSL_REGISTER_METHOD(Event, addTag, 1);
   NXSL_REGISTER_METHOD(Event, correlateTo, 1);
   NXSL_REGISTER_METHOD(Event, expandString, 1);
   NXSL_REGISTER_METHOD(Event, getParameter, 1);
   NXSL_REGISTER_METHOD(Event, hasTag, 1);
   NXSL_REGISTER_METHOD(Event, removeTag, 1);
   NXSL_REGISTER_METHOD(Event, setMessage, 1);
   NXSL_REGISTER_METHOD(Event, setNamedParameter, 2);
   NXSL_REGISTER_METHOD(Event, setParameter, 2);
   NXSL_REGISTER_METHOD(Event, setSeverity, 1);
   NXSL_REGISTER_METHOD(Event, toJson, 0);
}

/**
 * Destructor
 */
void NXSL_EventClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<Event*>(object->getData());
}

/**
 * NXSL class Event: get attribute
 */
NXSL_Value *NXSL_EventClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   const Event *event = static_cast<Event*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("code"))
   {
      value = vm->createValue(event->getCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("customMessage"))
   {
      value = vm->createValue(event->getCustomMessage());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dci"))
   {
      uint32_t dciId = event->getDciId();
      if (dciId != 0)
      {
         shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
         if ((object != nullptr) && object->isDataCollectionTarget())
         {
            shared_ptr<DCObject> dci = static_cast<DataCollectionTarget*>(object.get())->getDCObjectById(dciId, 0, true);
            if (dci != nullptr)
            {
               value = dci->createNXSLObject(vm);
            }
            else
            {
               value = vm->createValue();
            }
         }
         else
         {
            value = vm->createValue();
         }
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dciId"))
   {
      value = vm->createValue(event->getDciId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(event->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastAlarmId"))
   {
      value = vm->createValue(event->getLastAlarmId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastAlarmKey"))
   {
      value = vm->createValue(event->getLastAlarmKey());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastAlarmMessage"))
   {
      value = vm->createValue(event->getLastAlarmMessage());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("message"))
   {
      value = vm->createValue(event->getMessage());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
		value = vm->createValue(event->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("origin"))
   {
      value = vm->createValue(static_cast<int32_t>(event->getOrigin()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("originTimestamp"))
   {
      value = vm->createValue(static_cast<INT64>(event->getOriginTimestamp()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("parameters"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < event->getParametersCount(); i++)
         array->set(i + 1, vm->createValue(event->getParameter(i)));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("parameterNames"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < event->getParametersCount(); i++)
         array->set(i + 1, vm->createValue(event->getParameterName(i)));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rootId"))
   {
      value = vm->createValue(event->getRootId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("severity"))
   {
      value = vm->createValue(event->getSeverity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("source"))
   {
      shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceId"))
   {
      value = vm->createValue(event->getSourceId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("tagList"))
   {
      value = vm->createValue(event->getTagsAsList());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("tags"))
   {
      NXSL_Array *a = new NXSL_Array(vm);
      String::split(event->getTagsAsList(), _T(","), false,
         [a, vm] (const String& s)
         {
            a->append(vm->createValue(s));
         });
      value = vm->createValue(a);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("timestamp"))
   {
      value = vm->createValue(static_cast<INT64>(event->getTimestamp()));
   }
   else if (event != nullptr)    // Event can be null if getAttr called by attribute scan
   {
      if (attr.value[0] == _T('$'))
      {
         // Try to find parameter with given index
         char *eptr;
         int index = strtol(&attr.value[1], &eptr, 10);
         if ((index > 0) && (*eptr == 0))
         {
            const TCHAR *s = event->getParameter(index - 1);
            if (s != nullptr)
            {
               value = vm->createValue(s);
            }
         }
      }

      // Try to find named parameter with given name
      if (value == nullptr)
      {
         wchar_t wattr[MAX_IDENTIFIER_LENGTH];
         utf8_to_wchar(attr.value, -1, wattr, MAX_IDENTIFIER_LENGTH);
         wattr[MAX_IDENTIFIER_LENGTH - 1] = 0;
         const TCHAR *s = event->getNamedParameter(wattr);
         if (s != nullptr)
         {
            value = vm->createValue(s);
         }
      }
   }
   return value;
}

/**
 * NXSL class Event: set attribute
 */
bool NXSL_EventClass::setAttr(NXSL_Object *object, const NXSL_Identifier& attr, NXSL_Value *value)
{
   Event *event = static_cast<Event*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("customMessage"))
   {
      if (value->isString())
      {
         event->setCustomMessage(value->getValueAsCString());
      }
      else
      {
         event->setCustomMessage(nullptr);
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("message"))
   {
      if (value->isString())
      {
         event->setMessage(value->getValueAsCString());
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("severity"))
   {
      int s = value->getValueAsInt32();
      if ((s >= SEVERITY_NORMAL) && (s <= SEVERITY_CRITICAL))
      {
         event->setSeverity(s);
      }
   }
   else
   {
      bool success = false;
      if (attr.value[0] == _T('$'))
      {
         // Try to find parameter with given index
         char *eptr;
         int index = strtol(&attr.value[1], &eptr, 10);
         if ((index > 0) && (*eptr == 0))
         {
            const TCHAR *name = event->getParameterName(index - 1);
            event->setParameter(index - 1, CHECK_NULL_EX(name), value->getValueAsCString());
            success = true;
         }
      }
      if (!success)
      {
         wchar_t wattr[MAX_IDENTIFIER_LENGTH];
         utf8_to_wchar(attr.value, -1, wattr, MAX_IDENTIFIER_LENGTH);
         wattr[MAX_IDENTIFIER_LENGTH - 1] = 0;
         event->setNamedParameter(wattr, value->getValueAsCString());
      }
   }
   return true;
}

/**
 * Create return value for Alarm method from RCC returned by alarm manager (true on success)
 */
static NXSL_Value *AlarmMethodResult(NXSL_VM *vm, const Alarm *alarm, const wchar_t *method, uint32_t rcc)
{
   if (rcc != RCC_SUCCESS)
      nxlog_debug_tag(L"nxsl.alarm", 5, L"Alarm::%s() failed for alarm [%u] (RCC = %u)", method, alarm->getAlarmId(), rcc);
   else
      vm->writeAuditLog(AUDIT_OBJECTS, true, alarm->getSourceObject(), L"Alarm %u (%s) on object %s modified by script (Alarm::%s called)",
         alarm->getAlarmId(), alarm->getMessage(), GetObjectName(alarm->getSourceObject(), L""), method);
   return vm->createValue(rcc == RCC_SUCCESS);
}

/**
 * Alarm::acknowledge() method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, acknowledge)
{
   if (argc > 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_UPDATE_ALARMS))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"acknowledge", AckAlarmById(alarm->getAlarmId(), nullptr, false, 0, (argc == 1) ? argv[0]->getValueAsBoolean() : true));
   return 0;
}

/**
 * Alarm::resolve() method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, resolve)
{
   if (argc > 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_UPDATE_ALARMS))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"resolve", ResolveAlarmById(alarm->getAlarmId(), nullptr, false, (argc == 1) ? argv[0]->getValueAsBoolean() : true));
   return 0;
}

/**
 * Alarm::terminate() method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, terminate)
{
   if (argc > 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_TERM_ALARMS))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"terminate", ResolveAlarmById(alarm->getAlarmId(), nullptr, true, (argc == 1) ? argv[0]->getValueAsBoolean() : true));
   return 0;
}

/**
 * Alarm::addComment() method
 */
NXSL_METHOD_DEFINITION(Alarm, addComment)
{
   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   bool syncWithHelpdesk = (argc > 1) ? argv[1]->getValueAsBoolean() : true;

   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_UPDATE_ALARMS))
   {
      *result = vm->createValue();
      return 0;
   }

   uint32_t id = 0;
   uint32_t rcc = UpdateAlarmComment(alarm->getAlarmId(), &id, argv[0]->getValueAsCString(), vm->getUserId(), syncWithHelpdesk);
   if (rcc == RCC_SUCCESS)
      vm->writeAuditLog(AUDIT_OBJECTS, true, alarm->getSourceObject(), L"Comment added to alarm %u (%s) on object %s by script",
         alarm->getAlarmId(), alarm->getMessage(), GetObjectName(alarm->getSourceObject(), L""));
   *result = (rcc == RCC_SUCCESS) ? vm->createValue(id) : vm->createValue();
   return 0;
}

/**
 * Alarm::getComments() method
 */
NXSL_METHOD_DEFINITION(Alarm, getComments)
{
   NXSL_Array *array = new NXSL_Array(vm);
   ObjectArray<AlarmComment> *alarmComments = GetAlarmComments(((Alarm *)object->getData())->getAlarmId());
   for(int i = 0; (alarmComments != nullptr) && (i < alarmComments->size()); i++)
   {
      array->append(vm->createValue(vm->createObject(&g_nxslAlarmCommentClass, alarmComments->get(i))));
   }
   delete alarmComments;
   *result = vm->createValue(array);
   return 0;
}

/**
 * Alarm::getComments() method
 */
NXSL_METHOD_DEFINITION(Alarm, requestAiAssistantComment)
{
   Alarm *alarm = static_cast<Alarm*>(object->getData());
   String response = alarm->requestAIAssistantComment();
   *result = !response.isEmpty() ? vm->createValue(response) : vm->createValue();
   return 0;
}

/**
 * Alarm::setHelpdeskReference(ref) method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, setHelpdeskReference)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_CREATE_ISSUE))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"setHelpdeskReference", SetHelpdeskReference(alarm->getAlarmId(), argv[0]->getValueAsCString()));
   return 0;
}

/**
 * Alarm::closeHelpdeskIssue() method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, closeHelpdeskIssue)
{
   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_UPDATE_ALARMS))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"closeHelpdeskIssue", CloseHelpdeskIssue(alarm->getAlarmId()));
   return 0;
}

/**
 * Alarm::unlinkFromHelpdesk() method (returns true on success)
 */
NXSL_METHOD_DEFINITION(Alarm, unlinkFromHelpdesk)
{
   Alarm *alarm = static_cast<Alarm*>(object->getData());
   if (!alarm->checkScriptAccess(vm, OBJECT_ACCESS_UPDATE_ALARMS) || !vm->validateAccess(NXSL_AC_SYSTEM, SYSTEM_ACCESS_UNLINK_ISSUES))
   {
      *result = vm->createValue(false);
      return 0;
   }
   *result = AlarmMethodResult(vm, alarm, L"unlinkFromHelpdesk", UnlinkHelpdeskIssueById(alarm->getAlarmId(), nullptr));
   return 0;
}

/**
 * NXSL class AIOperator: constructor
 */
NXSL_AIOperatorClass::NXSL_AIOperatorClass() : NXSL_Class()
{
   setName(_T("AIOperator"));
}

/**
 * NXSL class AIOperator: object destruction handler
 */
void NXSL_AIOperatorClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<AIOperatorInstance>*>(object->getData());
}

/**
 * NXSL class AIOperator: get attribute
 */
NXSL_Value *NXSL_AIOperatorClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   const AIOperatorInstance *instance = SharedObjectFromData<AIOperatorInstance>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("consecutiveFailures"))
   {
      value = vm->createValue(instance->getConsecutiveFailures());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("creationTime"))
   {
      value = vm->createValue(static_cast<int64_t>(instance->getCreationTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("currentFocus"))
   {
      value = vm->createValue(instance->getCurrentFocus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dailyTokenBudget"))
   {
      value = vm->createValue(instance->getDailyTokenBudget());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(instance->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("enabled"))
   {
      value = vm->createValue(instance->isEnabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("executing"))
   {
      value = vm->createValue(instance->isExecuting());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(instance->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cycle") || NXSL_COMPARE_ATTRIBUTE_NAME("iteration"))   // "iteration" is the name used before 7.1
   {
      value = vm->createValue(instance->getCycle());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastExecutionTime"))
   {
      value = vm->createValue(static_cast<int64_t>(instance->getLastExecutionTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastExplanation"))
   {
      value = vm->createValue(instance->getLastExplanation());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("maxInterval"))
   {
      value = vm->createValue(instance->getMaxInterval());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("memento"))
   {
      value = vm->createValue(instance->getMemento().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("minInterval"))
   {
      value = vm->createValue(instance->getMinInterval());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modelSlot"))
   {
      value = vm->createValue(instance->getModelSlot().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modificationTime"))
   {
      value = vm->createValue(static_cast<int64_t>(instance->getModificationTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(instance->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nextExecutionTime"))
   {
      value = vm->createValue(static_cast<int64_t>(instance->getNextExecutionTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ownerUserId"))
   {
      value = vm->createValue(instance->getOwnerUserId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("personaPrompt"))
   {
      value = vm->createValue(instance->getPersonaPrompt().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("scopeFilter"))
   {
      value = vm->createValue(instance->getScopeFilter().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("tokensUsedToday"))
   {
      value = vm->createValue(instance->getTokensUsedToday());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("watchList"))
   {
      value = vm->createValue(instance->getWatchList().c_str());
   }
   return value;
}

/**
 * NXSL class Alarm: constructor
 */
NXSL_AlarmClass::NXSL_AlarmClass() : NXSL_Class()
{
   setName(_T("Alarm"));

   NXSL_REGISTER_METHOD(Alarm, acknowledge, -1);
   NXSL_REGISTER_METHOD(Alarm, resolve, -1);
   NXSL_REGISTER_METHOD(Alarm, terminate, -1);
   NXSL_REGISTER_METHOD(Alarm, addComment, -1);
   NXSL_REGISTER_METHOD(Alarm, getComments, 0);
   NXSL_REGISTER_METHOD(Alarm, requestAiAssistantComment, 0);
   NXSL_REGISTER_METHOD(Alarm, setHelpdeskReference, 1);
   NXSL_REGISTER_METHOD(Alarm, closeHelpdeskIssue, 0);
   NXSL_REGISTER_METHOD(Alarm, unlinkFromHelpdesk, 0);
}

/**
 * NXSL object destructor
 */
void NXSL_AlarmClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<Alarm*>(object->getData());
}

/**
 * NXSL class Alarm: get attribute
 */
NXSL_Value *NXSL_AlarmClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   Alarm *alarm = static_cast<Alarm*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("ackBy"))
   {
      // Cast UID to signed to represent invalid UID as -1
      value = vm->createValue(static_cast<int32_t>(alarm->getAckByUser()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ackByUser"))
   {
      value = GetUserDBObjectForNXSL(alarm->getAckByUser(), vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("categories"))
   {
      value = alarm->categoryListToNXSLArray(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("creationTime"))
   {
      value = vm->createValue((INT64)alarm->getCreationTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dciId"))
   {
      value = vm->createValue(alarm->getDciId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("eventCode"))
   {
      value = vm->createValue(alarm->getSourceEventCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("eventId"))
   {
      value = vm->createValue(alarm->getSourceEventId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("eventName"))
   {
      shared_ptr<EventTemplate> e = FindEventTemplateByCode(alarm->getSourceEventCode());
      if (e != nullptr)
         value = vm->createValue(e->getName());
      else
         value = vm->createValue(alarm->getSourceEventCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("eventTagList"))
   {
      value = vm->createValue(alarm->getEventTags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("helpdeskReference"))
   {
      value = vm->createValue(alarm->getHelpDeskRef());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("helpdeskState"))
   {
      value = vm->createValue(alarm->getHelpDeskState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(alarm->getAlarmId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("impact"))
   {
      value = vm->createValue(alarm->getImpact());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isFlapping"))
   {
      value = vm->createValue(alarm->isFlapping());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("key"))
   {
      value = vm->createValue(alarm->getKey());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastChangeTime"))
   {
      value = vm->createValue((INT64)alarm->getLastChangeTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("message"))
   {
      value = vm->createValue(alarm->getMessage());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("originalSeverity"))
   {
      value = vm->createValue(alarm->getOriginalSeverity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("parentId"))
   {
      value = vm->createValue(alarm->getParentAlarmId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedEvents"))
   {
      value = alarm->relatedEventsToNXSLArray(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("repeatCount"))
   {
      value = vm->createValue(alarm->getRepeatCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("resolvedBy"))
   {
      // Cast UID to signed to represent invalid UID as -1
      value = vm->createValue(static_cast<int32_t>(alarm->getResolvedByUser()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("resolvedByUser"))
   {
      value = GetUserDBObjectForNXSL(alarm->getResolvedByUser(), vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rcaScriptName"))
   {
      value = vm->createValue(alarm->getRcaScriptName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ruleGuid"))
   {
      wchar_t buffer[64];
      value = vm->createValue(alarm->getRuleGuid().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ruleDescription"))
   {
      value = vm->createValue(alarm->getRuleDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("severity"))
   {
      value = vm->createValue(alarm->getCurrentSeverity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceObject"))
   {
      value = vm->createValue(alarm->getSourceObject());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(alarm->getState());
   }
   return value;
}

/**
 * NXSL class Finding: constructor
 */
NXSL_FindingClass::NXSL_FindingClass() : NXSL_Class()
{
   setName(L"Finding");
}

/**
 * NXSL object destructor
 */
void NXSL_FindingClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<FindingDetails*>(object->getData());
}

/**
 * NXSL class Finding: get attribute
 */
NXSL_Value *NXSL_FindingClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   FindingDetails *details = static_cast<FindingDetails*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("componentIndex"))
   {
      value = vm->createValue(details->finding.componentIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("confidence"))
   {
      value = vm->createValue(FindingConfidenceName(details->finding.confidence));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cvssScore"))
   {
      value = (details->cvssScore >= 0) ? vm->createValue(details->cvssScore / 10.0) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cvssVector"))
   {
      value = !details->cvssVector.isEmpty() ? vm->createValue(details->cvssVector) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("epssPercentile"))
   {
      value = (details->epssPercentile >= 0) ? vm->createValue(details->epssPercentile / 100000.0) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("epssScore"))
   {
      value = (details->epssScore >= 0) ? vm->createValue(details->epssScore / 100000.0) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("evidence"))
   {
      value = vm->createValue(String(details->finding.evidence.c_str(), "utf8"));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("fixedVersions"))
   {
      value = vm->createValue(new NXSL_Array(vm, details->fixedVersions));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("firstSeen"))
   {
      value = vm->createValue(static_cast<int64_t>(details->finding.firstSeen));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(details->finding.id);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isKnownExploited"))
   {
      value = vm->createValue(details->knownExploited);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSuppressed"))
   {
      value = vm->createValue(details->state == FindingState::SUPPRESSED);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("knownExploitedDueDate"))
   {
      value = (details->knownExploitedDueDate != 0) ? vm->createValue(static_cast<int64_t>(details->knownExploitedDueDate)) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastChanged"))
   {
      value = vm->createValue(static_cast<int64_t>(details->finding.lastChanged));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastEvaluated"))
   {
      value = vm->createValue(static_cast<int64_t>(details->finding.lastEvaluated));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectId"))
   {
      value = vm->createValue(details->finding.objectId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("platform"))
   {
      value = !details->platform.isEmpty() ? vm->createValue(details->platform) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("priority"))
   {
      value = vm->createValue(details->finding.priority);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("reason"))
   {
      value = vm->createValue(details->reason);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("result"))
   {
      value = vm->createValue(FindingResultName(details->finding.result));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("severity"))
   {
      value = vm->createValue(details->finding.severity);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceId"))
   {
      value = vm->createValue(details->finding.sourceId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceSubId"))
   {
      value = vm->createValue(details->finding.sourceSubId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceType"))
   {
      value = vm->createValue(FindingSourceTypeName(details->finding.sourceType));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(FindingStateName(details->state));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("suppressionComments"))
   {
      value = details->suppressionDefined ? vm->createValue(details->suppressionComments) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("suppressionTime"))
   {
      value = details->suppressionDefined ? vm->createValue(static_cast<int64_t>(details->suppressionTime)) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("suppressionUserId"))
   {
      value = details->suppressionDefined ? vm->createValue(details->suppressionUserId) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("title"))
   {
      value = vm->createValue(details->title);
   }
   return value;
}

/**
 * NXSL class Alarm: constructor
 */
NXSL_AlarmCommentClass::NXSL_AlarmCommentClass() : NXSL_Class()
{
   setName(_T("AlarmComment"));
}

/**
 * NXSL object destructor
 */
void NXSL_AlarmCommentClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<AlarmComment*>(object->getData());
}

/**
 * NXSL class Alarm: get attribute
 */
NXSL_Value *NXSL_AlarmCommentClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   AlarmComment *alarmComment = static_cast<AlarmComment*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(alarmComment->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("changeTime"))
   {
      value = vm->createValue((INT64)alarmComment->getChangeTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("user"))
   {
      value = GetUserDBObjectForNXSL(alarmComment->getUserId(), vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("userId"))
   {
      value = vm->createValue(alarmComment->getUserId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("text"))
   {
      value = vm->createValue(alarmComment->getText());
   }
   return value;
}

/**
 * DCI::delete() method
 *
 * Deletes this DCI from its owner. DCIs created from a template cannot be deleted this way.
 * Returns true on success, false on failure (no modify access, template-originated DCI, or owner/DCI already gone).
 */
NXSL_METHOD_DEFINITION(DCI, delete)
{
   const DCObjectInfo *info = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();

   shared_ptr<DataCollectionTarget> target;
   shared_ptr<DCObject> dci = ResolveLiveDCObjectFromNXSL(info, &target);
   if (dci == nullptr)
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   // DCIs created from a template are managed by that template and cannot be deleted directly
   if (dci->getTemplateId() != 0)
   {
      *result = vm->createValue(false);
      return 0;
   }

   bool success = target->deleteDCObject(dci->getId(), true, vm->getUserId());
   if (success)
      vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"DCI \"%s\" [%u] deleted from object %s by script",
         dci->getName().cstr(), dci->getId(), target->getName());
   *result = vm->createValue(success);
   return 0;
}

/**
 * DCI::forcePoll() method
 */
NXSL_METHOD_DEFINITION(DCI, forcePoll)
{
   const DCObjectInfo *dci = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   shared_ptr<NetObj> dcTarget = FindObjectById(dci->getOwnerId());
   if ((dcTarget != nullptr) && dcTarget->isDataCollectionTarget())
   {
      shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget*>(dcTarget.get())->getDCObjectById(dci->getId(), 0, true);
      if (dcObject != nullptr)
      {
         dcObject->requestForcePoll(-1);
      }
   }
   *result = vm->createValue();
   return 0;
}

/**
 * DCI::generateAnomalyProfile() method
 * Starts new baseline for anomaly detection and triggers asynchronous regeneration of anomaly profile
 */
NXSL_METHOD_DEFINITION(DCI, generateAnomalyProfile)
{
   const DCObjectInfo *dci = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   if (dci->getType() != DCO_TYPE_ITEM)
   {
      *result = vm->createValue(false);
      return 0;
   }
   RegenerateAnomalyProfileAsync(dci->getId(), dci->getOwnerId());
   *result = vm->createValue(true);
   return 0;
}

/**
 * Common implementation for DCI aggregate methods (getMinValue/getMaxValue/getAverageValue/getSumValue).
 */
static int DciAggregateMethod(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm, AggregationFunction func)
{
   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if (!argv[0]->isInteger() || ((argc > 1) && !argv[1]->isInteger()))
      return NXSL_ERR_NOT_INTEGER;

   const DCObjectInfo *info = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   shared_ptr<DCObject> dci = ResolveLiveDCObjectFromNXSL(info, nullptr);
   if (dci == nullptr)
   {
      *result = vm->createValue();
      return 0;
   }
   time_t timeFrom = static_cast<time_t>(argv[0]->getValueAsInt64());
   time_t timeTo = (argc > 1) ? static_cast<time_t>(argv[1]->getValueAsInt64()) : time(nullptr);
   *result = DCItemAggregateValueToNXSL(vm, dci.get(), func, timeFrom, timeTo);
   return 0;
}

/**
 * DCI::getMinValue(timeFrom, [timeTo]) method
 */
NXSL_METHOD_DEFINITION(DCI, getMinValue)
{
   return DciAggregateMethod(object, argc, argv, result, vm, DCI_AGG_MIN);
}

/**
 * DCI::getMaxValue(timeFrom, [timeTo]) method
 */
NXSL_METHOD_DEFINITION(DCI, getMaxValue)
{
   return DciAggregateMethod(object, argc, argv, result, vm, DCI_AGG_MAX);
}

/**
 * DCI::getAverageValue(timeFrom, [timeTo]) method
 */
NXSL_METHOD_DEFINITION(DCI, getAverageValue)
{
   return DciAggregateMethod(object, argc, argv, result, vm, DCI_AGG_AVG);
}

/**
 * DCI::getSumValue(timeFrom, [timeTo]) method
 */
NXSL_METHOD_DEFINITION(DCI, getSumValue)
{
   return DciAggregateMethod(object, argc, argv, result, vm, DCI_AGG_SUM);
}

/**
 * Common implementation for DCI::getValues / DCI::getValuesAsDataPoints.
 * Signature: (timeFrom, [timeTo], [rawValue], [tier], [function])
 */
static int DciGetValuesMethod(NXSL_Object *object, int argc, NXSL_Value **argv, NXSL_Value **result, NXSL_VM *vm, bool asDataPoints)
{
   if ((argc < 1) || (argc > 5))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if (!argv[0]->isInteger() || ((argc > 1) && !argv[1]->isInteger()))
      return NXSL_ERR_NOT_INTEGER;
   if (((argc > 3) && !argv[3]->isString()) || ((argc > 4) && !argv[4]->isString()))
      return NXSL_ERR_NOT_STRING;

   bool rawValue = (argc > 2) && argv[2]->isTrue();
   int parsedTier = (argc > 3) ? ParseDciTierName(argv[3]->getValueAsCString()) : DCI_TIER_AUTO;
   int parsedFunction = (argc > 4) ? ParseDciAggFunctionName(argv[4]->getValueAsCString()) : DCI_HAGG_AVG;
   if ((parsedTier < 0) || (parsedFunction < 0) || (parsedFunction == DCI_HAGG_MINMAX))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   const DCObjectInfo *info = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   shared_ptr<DataCollectionTarget> target;
   shared_ptr<DCObject> dci = ResolveLiveDCObjectFromNXSL(info, &target);
   if (dci == nullptr)
   {
      *result = vm->createValue();
      return 0;
   }
   time_t timeFrom = static_cast<time_t>(argv[0]->getValueAsInt64());
   time_t timeTo = (argc > 1) ? static_cast<time_t>(argv[1]->getValueAsInt64()) : time(nullptr);
   *result = GetDCItemValuesForNXSL(vm, dci.get(), target.get(), timeFrom, timeTo, rawValue,
            static_cast<DciTier>(parsedTier), static_cast<DciAggregationFunction>(parsedFunction), asDataPoints);
   return 0;
}

/**
 * DCI::getValues(timeFrom, [timeTo], [rawValue], [tier], [function]) method
 */
NXSL_METHOD_DEFINITION(DCI, getValues)
{
   return DciGetValuesMethod(object, argc, argv, result, vm, false);
}

/**
 * DCI::getValuesAsDataPoints(timeFrom, [timeTo], [rawValue], [tier], [function]) method
 */
NXSL_METHOD_DEFINITION(DCI, getValuesAsDataPoints)
{
   return DciGetValuesMethod(object, argc, argv, result, vm, true);
}

/**
 * DCI::detectAnomalies(timeFrom, [timeTo], [labels]) method
 * See DetectAnomaliesForNXSL for description of arguments and return value
 */
NXSL_METHOD_DEFINITION(DCI, detectAnomalies)
{
   if ((argc < 1) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   const DCObjectInfo *info = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   shared_ptr<DataCollectionTarget> target;
   shared_ptr<DCObject> dci = ResolveLiveDCObjectFromNXSL(info, &target);
   if (dci == nullptr)
   {
      *result = vm->createValue();
      return 0;
   }
   return DetectAnomaliesForNXSL(vm, *target, dci->getId(), argc, argv, result);
}

/**
 * DCI::enable(enabled) method
 *
 * Enables or disables data collection for this DCI.
 * Returns true on success, false on failure (no modify access on owning object or on DCI itself,
 * or owner/DCI already gone).
 */
NXSL_METHOD_DEFINITION(DCI, enable)
{
   int status = argv[0]->isTrue() ? ITEM_STATUS_ACTIVE : ITEM_STATUS_DISABLED;

   const DCObjectInfo *info = static_cast<shared_ptr<DCObjectInfo>*>(object->getData())->get();
   shared_ptr<DataCollectionTarget> target;
   shared_ptr<DCObject> dci = ResolveLiveDCObjectFromNXSL(info, &target);
   if (dci == nullptr)
   {
      *result = vm->createValue(false);
      return 0;
   }

   if (!vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_MODIFY, target.get()))
   {
      *result = vm->createValue(false);
      return 0;
   }

   IntegerArray<uint32_t> dciList(1);
   dciList.add(dci->getId());
   unique_ptr<IntegerArray<uint32_t>> rcc = target->setItemStatus(dciList, status, vm->getUserId(), true);
   bool success = (rcc->get(0) == RCC_SUCCESS);
   if (success)
   {
      target->applyDCIChanges(false);
      vm->writeAuditLog(AUDIT_OBJECTS, true, target->getId(), L"DCI \"%s\" [%u] on object %s %s by script",
         dci->getName().cstr(), dci->getId(), target->getName(), (status == ITEM_STATUS_ACTIVE) ? L"enabled" : L"disabled");
   }
   *result = vm->createValue(success);
   return 0;
}

/**
 * Implementation of "DataPoint" class: constructor
 */
NXSL_DataPointClass::NXSL_DataPointClass() : NXSL_Class()
{
   setName(_T("DataPoint"));
}

/**
 * Implementation of "DataPoint" class: object destructor
 */
void NXSL_DataPointClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<std::pair<time_t, String>*>(object->getData());
}

/**
 * Implementation of "DataPoint" class: get attribute
 */
NXSL_Value *NXSL_DataPointClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto dp = static_cast<std::pair<time_t, String>*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("timestamp"))
   {
      value = vm->createValue(static_cast<int64_t>(dp->first));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("value"))
   {
      value = vm->createValue(dp->second);
   }
   return value;
}

/**
 * Implementation of "DCI" class: constructor
 */
NXSL_DciClass::NXSL_DciClass() : NXSL_Class()
{
   setName(_T("DCI"));

   NXSL_REGISTER_METHOD(DCI, delete, 0);
   NXSL_REGISTER_METHOD(DCI, detectAnomalies, -1);
   NXSL_REGISTER_METHOD(DCI, enable, 1);
   NXSL_REGISTER_METHOD(DCI, forcePoll, 0);
   NXSL_REGISTER_METHOD(DCI, generateAnomalyProfile, 0);
   NXSL_REGISTER_METHOD(DCI, getAverageValue, -1);
   NXSL_REGISTER_METHOD(DCI, getMaxValue, -1);
   NXSL_REGISTER_METHOD(DCI, getMinValue, -1);
   NXSL_REGISTER_METHOD(DCI, getSumValue, -1);
   NXSL_REGISTER_METHOD(DCI, getValues, -1);
   NXSL_REGISTER_METHOD(DCI, getValuesAsDataPoints, -1);
}

/**
 * Implementation of "DCI" class: object destructor
 */
void NXSL_DciClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<DCObjectInfo>*>(object->getData());
}

/**
 * Implementation of "DCI" class: get attribute
 */
NXSL_Value *NXSL_DciClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   const DCObjectInfo *dci = SharedObjectFromData<DCObjectInfo>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("activeThresholdSeverity"))
   {
      value = vm->createValue(dci->getThresholdSeverity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cachedRawValue"))
   {
      shared_ptr<DCObject> live = ResolveLiveDCObjectFromNXSL(dci, nullptr);
      value = (live != nullptr) ? DCObjectValueToNXSL(vm, live.get(), true) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cachedValue"))
   {
      shared_ptr<DCObject> live = ResolveLiveDCObjectFromNXSL(dci, nullptr);
      value = (live != nullptr) ? DCObjectValueToNXSL(vm, live.get(), false) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("comments"))
   {
		value = vm->createValue(dci->getComments());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("currentRawValue"))
   {
      shared_ptr<DCObject> live = ResolveLiveDCObjectFromNXSL(dci, nullptr);
      value = ((live != nullptr) && !live->isInErrorState()) ? DCObjectValueToNXSL(vm, live.get(), true) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("currentValue"))
   {
      shared_ptr<DCObject> live = ResolveLiveDCObjectFromNXSL(dci, nullptr);
      value = ((live != nullptr) && !live->isInErrorState()) ? DCObjectValueToNXSL(vm, live.get(), false) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dataType"))
   {
		value =  (dci->getType() == DCO_TYPE_ITEM) ? vm->createValue(dci->getDataType()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
		value = vm->createValue(dci->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("errorCount"))
   {
		value = vm->createValue(dci->getErrorCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
      value = vm->createValue(dci->getFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hasActiveThreshold"))
   {
      value = vm->createValue(dci->hasActiveThreshold());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
		value = vm->createValue(dci->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("instance") || NXSL_COMPARE_ATTRIBUTE_NAME("instanceValue"))
   {
      value = vm->createValue(dci->getInstanceData());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("instanceName"))
   {
		value = vm->createValue(dci->getInstanceName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastCollectionTime"))
   {
      value = vm->createValue(dci->getLastCollectionTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastPollTime"))
   {
		value = vm->createValue(dci->getLastPollTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("mappingTableId"))
   {
      value = (dci->getType() == DCO_TYPE_ITEM) ? vm->createValue(dci->getMappingTableId()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
		value = vm->createValue(dci->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("origin"))
   {
		value = vm->createValue(dci->getOrigin());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("owner"))
   {
      shared_ptr<NetObj> owner = FindObjectById(dci->getOwnerId());
      value = (owner != nullptr) ? owner->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ownerId"))
   {
      value = vm->createValue(dci->getOwnerId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pollingInterval"))
   {
      value = vm->createValue(dci->getPollingInterval());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pollingSchedules"))
   {
      value = vm->createValue(new NXSL_Array(vm, dci->getPollingSchedules()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pollingScheduleType"))
   {
      value = vm->createValue(dci->getPollingScheduleType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("relatedObject"))
   {
      if (dci->getRelatedObject() != 0)
      {
         shared_ptr<NetObj> object = FindObjectById(dci->getRelatedObject());
         value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("retentionPolicy"))
   {
      unique_ptr<RetentionPolicy> policy = (dci->getRetentionType() == DC_RETENTION_POLICY) ? FindRetentionPolicyById(dci->getRetentionPolicyId()) : unique_ptr<RetentionPolicy>();
      value = (policy != nullptr) ? vm->createValue(policy->getName()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("retentionTime"))
   {
      value = vm->createValue(dci->getRetentionTime());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("retentionType"))
   {
      value = vm->createValue(dci->getRetentionType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("status"))
   {
		value = vm->createValue(dci->getStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("systemTag"))
   {
		value = vm->createValue(dci->getSystemTag());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("template"))
   {
      if (dci->getTemplateId() != 0)
      {
         shared_ptr<NetObj> object = FindObjectById(dci->getTemplateId());
         value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("templateId"))
   {
      value = vm->createValue(dci->getTemplateId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("templateItemId"))
   {
      value = vm->createValue(dci->getTemplateItemId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("thresholdDisableEndTime"))
   {
      value = vm->createValue(static_cast<int64_t>(dci->getThresholdDisableEndTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("transformedDataType"))
   {
      value = (dci->getType() == DCO_TYPE_ITEM) ? vm->createValue(dci->getTransformedDataType()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
		value = vm->createValue(dci->getType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("userTag"))
   {
      value = vm->createValue(dci->getUserTag());
   }
   return value;
}

/**
 * Implementation of "Sensor" class: constructor
 */
NXSL_SensorClass::NXSL_SensorClass() : NXSL_DCTargetClass()
{
   setName(_T("Sensor"));
}

/**
 * Implementation of "Sensor" class: get attribute
 */
NXSL_Value *NXSL_SensorClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto sensor = SharedObjectFromData<Sensor>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("bacnetDeviceInstance"))
   {
      if (sensor->getBACnetDeviceInstance() != BACNET_WILDCARD_INSTANCE)
         value = vm->createValue(sensor->getBACnetDeviceInstance());
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("capabilities"))
   {
      value = vm->createValue(sensor->getCapabilities());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("deviceAddress"))
   {
      value = vm->createValue(sensor->getDeviceAddress());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("deviceClass"))
   {
      value = vm->createValue(sensor->getDeviceClass());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gatewayNode"))
   {
      shared_ptr<NetObj> gatewayNode = FindObjectById(sensor->getGatewayNodeId(), OBJECT_NODE);
      value = (gatewayNode != nullptr) ? gatewayNode->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gatewayNodeId"))
   {
      value = vm->createValue(sensor->getGatewayNodeId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isBACnet"))
   {
      value = vm->createValue(sensor->isBACnetSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isModbus"))
   {
      value = vm->createValue(sensor->isModbusSupported());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("macAddress"))
   {
      TCHAR buffer[64];
      value = vm->createValue(sensor->getMacAddress().toString(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("modbusUnitId"))
   {
      value = vm->createValue(sensor->getModbusUnitId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("model"))
   {
      value = vm->createValue(sensor->getModel());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(sensor->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(sensor->getVendor());
   }

   return value;
}

/**
 * Implementation of "CloudDomain" class: constructor
 */
NXSL_CloudDomainClass::NXSL_CloudDomainClass() : NXSL_DCTargetClass()
{
   setName(L"CloudDomain");
}

/**
 * Implementation of "CloudDomain" class: get attribute
 */
NXSL_Value *NXSL_CloudDomainClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto cloudDomain = SharedObjectFromData<CloudDomain>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("connectorName"))
   {
      value = vm->createValue(cloudDomain->getConnectorName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gracePeriod"))
   {
      value = vm->createValue(cloudDomain->getGracePeriod());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryStatus"))
   {
      value = vm->createValue(cloudDomain->getLastDiscoveryStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryTime"))
   {
      value = vm->createValue(static_cast<int64_t>(cloudDomain->getLastDiscoveryTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("removalPolicy"))
   {
      value = vm->createValue(cloudDomain->getRemovalPolicy());
   }

   return value;
}

/**
 * Implementation of "Resource" class: constructor
 */
NXSL_ResourceClass::NXSL_ResourceClass() : NXSL_DCTargetClass()
{
   setName(L"Resource");
}

/**
 * Implementation of "Resource" class: get attribute
 */
NXSL_Value *NXSL_ResourceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto resource = SharedObjectFromData<Resource>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("accountId"))
   {
      value = vm->createValue(resource->getAccountId().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("cloudRegion"))
   {
      value = vm->createValue(resource->getRegion().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("connectorName"))
   {
      shared_ptr<CloudDomain> domain = resource->getOwnerDomain();
      if (domain != nullptr)
         value = vm->createValue(domain->getConnectorName());
      else
         value = vm->createValue(L"");
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryTime"))
   {
      value = vm->createValue(static_cast<int64_t>(resource->getLastDiscoveryTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("linkedNode"))
   {
      shared_ptr<NetObj> linkedNode = FindObjectById(resource->getLinkedNodeId(), OBJECT_NODE);
      value = (linkedNode != nullptr) ? linkedNode->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("linkedNodeId"))
   {
      value = vm->createValue(resource->getLinkedNodeId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("providerState"))
   {
      value = vm->createValue(resource->getProviderState().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("resourceId"))
   {
      value = vm->createValue(resource->getCloudResourceId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("resourceState"))
   {
      value = vm->createValue(resource->getResourceState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("resourceType"))
   {
      value = vm->createValue(resource->getResourceType().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("tags"))
   {
      const StringMap *tags = resource->getTags();
      NXSL_HashMap *map = new NXSL_HashMap(vm);
      if (tags != nullptr)
      {
         for(auto it : const_cast<StringMap&>(*tags))
         {
            map->set(it->key, vm->createValue(static_cast<const TCHAR*>(it->value)));
         }
      }
      value = vm->createValue(map);
   }

   return value;
}


/**
 * NXSL class TrafficObserver: constructor
 */
NXSL_TrafficObserverClass::NXSL_TrafficObserverClass() : NXSL_DCTargetClass()
{
   setName(L"TrafficObserver");
}

/**
 * Implementation of "TrafficObserver" class: get attribute
 */
NXSL_Value *NXSL_TrafficObserverClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto observer = SharedObjectFromData<TrafficObserver>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("capabilities"))
   {
      value = vm->createValue(observer->getCapabilities());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("connectionState"))
   {
      value = vm->createValue(observer->getConnectionState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("connectorName"))
   {
      value = vm->createValue(observer->getConnectorName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("edition"))
   {
      value = vm->createValue(observer->getBackendEdition().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("gracePeriod"))
   {
      value = vm->createValue(observer->getGracePeriod());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryStatus"))
   {
      value = vm->createValue(observer->getLastDiscoveryStatus());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryTime"))
   {
      value = vm->createValue(static_cast<int64_t>(observer->getLastDiscoveryTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("linkedNode"))
   {
      shared_ptr<NetObj> node = FindObjectById(observer->getLinkedNodeId(), OBJECT_NODE);
      value = (node != nullptr) ? node->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("points"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      unique_ptr<SharedObjectArray<NetObj>> points = observer->getChildren(OBJECT_OBSERVATIONPOINT);
      for(int i = 0; i < points->size(); i++)
         array->append(points->getShared(i)->createNXSLObject(vm));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("product"))
   {
      value = vm->createValue(observer->getBackendProduct().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("removalPolicy"))
   {
      value = vm->createValue(observer->getRemovalPolicy());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("version"))
   {
      value = vm->createValue(observer->getBackendVersion().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(observer->getZoneUIN());
   }

   return value;
}

/**
 * NXSL class ObservationPoint: constructor
 */
NXSL_ObservationPointClass::NXSL_ObservationPointClass() : NXSL_DCTargetClass()
{
   setName(L"ObservationPoint");
}

/**
 * Implementation of "ObservationPoint" class: get attribute
 */
NXSL_Value *NXSL_ObservationPointClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_DCTargetClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto point = SharedObjectFromData<ObservationPoint>(object);
   if (NXSL_COMPARE_ATTRIBUTE_NAME("effectiveZoneUIN"))
   {
      value = vm->createValue(point->getEffectiveZoneUIN());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("externalId"))
   {
      value = vm->createValue(point->getExternalId().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("inScope"))
   {
      value = vm->createValue(point->isInScope());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastDiscoveryTime"))
   {
      value = vm->createValue(static_cast<int64_t>(point->getLastDiscoveryTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("localNetworks"))
   {
      value = vm->createValue(point->getLocalNetworks().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("observer"))
   {
      shared_ptr<TrafficObserver> observer = point->getOwner();
      value = (observer != nullptr) ? observer->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("providerState"))
   {
      value = vm->createValue(point->getProviderState().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("samplingRate"))
   {
      value = vm->createValue(point->getSamplingRate());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pointState"))
   {
      value = vm->createValue(point->getPointState());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("pointType"))
   {
      value = vm->createValue(point->getPointType().c_str());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("zoneUIN"))
   {
      value = vm->createValue(point->getZoneUIN());
   }

   return value;
}

/**
 * SNMPTransport::get() method
 */
NXSL_METHOD_DEFINITION(SNMPTransport, get)
{
   if (!argv[0]->isString() && !argv[0]->isArray())
      return NXSL_ERR_NOT_STRING;

   SNMP_ObjectId oids[64];
   int varbindCount = 0;
   if (argv[0]->isString())
   {
      oids[0] = SNMP_ObjectId::parse(argv[0]->getValueAsCString());
      if (!oids[0].isValid())
      {
         *result = vm->createValue();
         return NXSL_ERR_SUCCESS;
      }
      varbindCount++;
   }
   else
   {
      NXSL_Array *a = argv[0]->getValueAsArray();
      for(int i = 0; (i < a->size()) && (i < 64); i++)
      {
         oids[i] = SNMP_ObjectId::parse(a->getByPosition(i)->getValueAsCString());
         if (!oids[i].isValid())
         {
            *result = vm->createValue();
            return 0;
         }
         varbindCount++;
      }
   }
   if (varbindCount == 0)
   {
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }

   SNMP_Transport *transport = static_cast<SNMP_Transport*>(object->getData());

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
   for(int i = 0; i < varbindCount; i++)
      request.bindVariable(new SNMP_Variable(oids[i]));

   SNMP_PDU *response;
   uint32_t rc = transport->doRequest(&request, &response);
   if (rc == SNMP_ERR_SUCCESS)
   {
      if ((response->getNumVariables() >= varbindCount) && (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS))
      {
         if (argv[0]->isString())
         {
            SNMP_Variable *v = response->getVariable(0);
            *result = vm->createValue(vm->createObject(&g_nxslSnmpVarBindClass, v));
         }
         else
         {
            NXSL_Array *a = new NXSL_Array(vm);
            for(int i = 0; i < varbindCount; i++)
            {
               SNMP_Variable *v = response->getVariable(i);
               a->append(vm->createValue(vm->createObject(&g_nxslSnmpVarBindClass, v)));
            }
            *result = vm->createValue(a);
         }
         response->unlinkVariables();
      }
      else
      {
         *result = vm->createValue();
      }
      delete response;
   }
   else
   {
      *result = vm->createValue();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * SNMPTransport::getValue() method
 */
NXSL_METHOD_DEFINITION(SNMPTransport, getValue)
{
   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   const char *codepage;
   if (argc > 1)
   {
      if (!argv[1]->isString() && !argv[1]->isNull())
         return NXSL_ERR_NOT_STRING;
      codepage = argv[1]->isString() ? argv[1]->getValueAsMBString() : nullptr;
   }
   else
   {
      codepage = nullptr;
   }

   SNMP_Transport *transport = static_cast<SNMP_Transport*>(object->getData());

   TCHAR buffer[4096];
   if (SnmpGetEx(transport, argv[0]->getValueAsCString(), nullptr, 0, buffer, sizeof(buffer), SG_STRING_RESULT, nullptr, codepage) == SNMP_ERR_SUCCESS)
   {
      *result = vm->createValue(buffer);
   }
   else
   {
      *result = vm->createValue();
   }

   return NXSL_ERR_SUCCESS;
}

/**
 * SNMPTransport::getValues() method
 */
NXSL_METHOD_DEFINITION(SNMPTransport, getValues)
{
   if ((argc < 1) || (argc > 2))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isArray())
      return NXSL_ERR_NOT_ARRAY;

   if ((argc > 1) && !argv[1]->isString() && !argv[1]->isNull())
      return NXSL_ERR_NOT_STRING;

   const char *codepage;
   if (argc > 1)
   {
      if (!argv[1]->isString() && !argv[1]->isNull())
         return NXSL_ERR_NOT_STRING;
      codepage = argv[1]->isString() ? argv[1]->getValueAsMBString() : nullptr;
   }
   else
   {
      codepage = nullptr;
   }

   SNMP_ObjectId oids[64];
   int varbindCount = 0;
   NXSL_Array *a = argv[0]->getValueAsArray();
   if (a->size() == 0)
   {
      *result = vm->createValue();
      return NXSL_ERR_SUCCESS;
   }
   for(int i = 0; (i < a->size()) && (i < 64); i++)
   {
      oids[i] = SNMP_ObjectId::parse(a->getByPosition(i)->getValueAsCString());
      if (!oids[i].isValid())
      {
         *result = vm->createValue();
         return 0;
      }
      varbindCount++;
   }

   SNMP_Transport *transport = static_cast<SNMP_Transport*>(object->getData());

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
   for(int i = 0; i < varbindCount; i++)
      request.bindVariable(new SNMP_Variable(oids[i]));

   SNMP_PDU *response;
   uint32_t rc = transport->doRequest(&request, &response);
   if (rc == SNMP_ERR_SUCCESS)
   {
      if ((response->getNumVariables() >= varbindCount) && (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS))
      {
         TCHAR buffer[4096];
         NXSL_Array *a = new NXSL_Array(vm);
         for(int i = 0; i < varbindCount; i++)
         {
            SNMP_Variable *v = response->getVariable(i);
            a->append(vm->createValue(v->getValueAsString(buffer, 4096, codepage)));
         }
         *result = vm->createValue(a);
      }
      else
      {
         *result = vm->createValue();
      }
      delete response;
   }
   else
   {
      *result = vm->createValue();
   }

   return NXSL_ERR_SUCCESS;
}

/**
 * SNMPTransport::set(oid, value, [dataType]) method
 */
NXSL_METHOD_DEFINITION(SNMPTransport, set)
{
   if (argc < 2 || argc > 3)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if (!argv[0]->isString() || (!argv[1]->isString() && !argv[1]->isObject(_T("ByteStream"))) || ((argc == 3) && !argv[2]->isString()))
      return NXSL_ERR_NOT_STRING;

   SNMP_Transport *transport = static_cast<SNMP_Transport*>(object->getData());

   SNMP_PDU request(SNMP_SET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
   bool success;
   if (SnmpIsCorrectOID(argv[0]->getValueAsCString()))
   {
      uint32_t dataType = ASN_OCTET_STRING;
      if (argc == 3)
      {
         dataType = SnmpResolveDataType(argv[2]->getValueAsCString());
         if (dataType == ASN_NULL)
         {
            nxlog_debug_tag(L"snmp.nxsl", 6, L"SNMPTransport::set: failed to resolve data type '%s', assume string",
               argv[2]->getValueAsCString());
            dataType = ASN_OCTET_STRING;
         }
      }
      SNMP_Variable *var = new SNMP_Variable(argv[0]->getValueAsCString());
      if (argv[1]->isObject())
         var->setValueFromByteStream(dataType, *static_cast<ByteStream*>(argv[1]->getValueAsObject()->getData()));
      else
         var->setValueFromString(dataType, argv[1]->getValueAsCString());
      if (var->getType() == ASN_NULL)
      {
         wchar_t typeName[32];
         nxlog_debug_tag(L"snmp.nxsl", 6, L"SNMPTransport::set: value cannot be converted to data type %s from string", SnmpDataTypeName(dataType, typeName, 32));
         delete var;
         success = false;
      }
      else
      {
         request.bindVariable(var);
         success = true;
      }
   }
   else
   {
      nxlog_debug_tag(_T("snmp.nxsl"), 6, _T("SNMPTransport::set: Invalid OID: %s"), argv[0]->getValueAsCString());
      success = false;
   }

   // Send request and process response
   if (success)
   {
      success = false;
      SNMP_PDU *response = nullptr;
      uint32_t snmpResult = transport->doRequest(&request, &response);
      if (snmpResult == SNMP_ERR_SUCCESS)
      {
         if (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS)
         {
            nxlog_debug_tag(_T("snmp.nxsl"), 6, _T("SNMPTransport::set: success"));
            success = true;
         }
         else
         {
            nxlog_debug_tag(_T("snmp.nxsl"), 6, _T("SNMPTransport::set: operation failed (error code %d)"), response->getErrorCode());
         }
         delete response;
      }
      else
      {
         nxlog_debug_tag(_T("snmp.nxsl"), 6, _T("SNMPTransport::set: %s"), SnmpGetErrorText(snmpResult));
      }
      vm->writeAuditLog(AUDIT_NETWORK, success, 0, L"SNMP SET request for %s sent to %s by script",
         argv[0]->getValueAsCString(), transport->getPeerIpAddress().toString().cstr());
   }

   *result = vm->createValue(success);
   return 0;
}

/**
 * SNMP walk callback
 */
static uint32_t WalkCallback(SNMP_Variable *var, SNMP_Transport *transport, NXSL_Array *varbinds)
{
   NXSL_VM *vm = static_cast<NXSL_VM*>(varbinds->vm());
   if (vm->isStopRequested())
      return SNMP_ERR_ABORTED;
   varbinds->append(vm->createValue(vm->createObject(&g_nxslSnmpVarBindClass, new SNMP_Variable(std::move(*var)))));
   return SNMP_ERR_SUCCESS;
}

/**
 * SNMPTransport::walk() method
 */
NXSL_METHOD_DEFINITION(SNMPTransport, walk)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   SNMP_Transport *transport = static_cast<SNMP_Transport*>(object->getData());

   NXSL_Array *varbinds = new NXSL_Array(vm);
   if (SnmpWalk(transport, argv[0]->getValueAsCString(), WalkCallback, varbinds) == SNMP_ERR_SUCCESS)
   {
      *result = vm->createValue(varbinds);
   }
   else
   {
      *result = vm->createValue();
      delete varbinds;
   }
   return 0;
}

/**
 * Implementation of "SNMP_Transport" class: constructor
 */
NXSL_SNMPTransportClass::NXSL_SNMPTransportClass() : NXSL_Class()
{
	setName(_T("SNMPTransport"));

   NXSL_REGISTER_METHOD(SNMPTransport, get, 1);
   NXSL_REGISTER_METHOD(SNMPTransport, getValue, -1);
   NXSL_REGISTER_METHOD(SNMPTransport, getValues, -1);
   NXSL_REGISTER_METHOD(SNMPTransport, set, -1);
   NXSL_REGISTER_METHOD(SNMPTransport, walk, 1);
}

/**
 * Implementation of "SNMP_Transport" class: get attribute
 */
NXSL_Value *NXSL_SNMPTransportClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

	SNMP_Transport *t = static_cast<SNMP_Transport*>(object->getData());

	if (NXSL_COMPARE_ATTRIBUTE_NAME("snmpVersion"))
	{
	   const TCHAR *version = NULL;
		switch (t->getSnmpVersion())
		{
		   case SNMP_VERSION_1:
		      version = _T("1");
		      break;
		   case SNMP_VERSION_2C:
		      version = _T("2c");
		      break;
		   case SNMP_VERSION_3:
		      version = _T("3");
		      break;
		   case SNMP_VERSION_DEFAULT:
		      version = _T("Default");
		      break;
		   default:
		      version = _T("Unknown");
		}

		value = object->vm()->createValue(version);
	}

	return value;
}

/**
 * Implementation of "SNMP_Transport" class: NXSL object destructor
 */
void NXSL_SNMPTransportClass::onObjectDelete(NXSL_Object *object)
{
	delete static_cast<SNMP_Transport*>(object->getData());
}

/**
 * SNMPVarBind::getValueAsString() method
 */
NXSL_METHOD_DEFINITION(SNMPVarBind, getValueAsString)
{
   if (!argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;

   SNMP_Variable *var = static_cast<SNMP_Variable*>(object->getData());
   TCHAR buffer[4096];
   *result = vm->createValue(var->getValueAsString(buffer, sizeof(buffer) / sizeof(TCHAR), argv[0]->isNull() ? nullptr : argv[0]->getValueAsMBString()));
   return 0;
}

/**
 * SNMPVarBind::getValueAsByteStream() method
 */
NXSL_METHOD_DEFINITION(SNMPVarBind, getValueAsByteStream)
{
   SNMP_Variable* var = static_cast<SNMP_Variable*>(object->getData());
   *result = vm->createValue(vm->createObject(&g_nxslByteStreamClass, var->getValueAsByteStream()));
   return 0;
}

/**
 * NXSL class SNMP_VarBind: constructor
 */
NXSL_SNMPVarBindClass::NXSL_SNMPVarBindClass() : NXSL_Class()
{
	setName(_T("SNMPVarBind"));

   NXSL_REGISTER_METHOD(SNMPVarBind, getValueAsByteStream, 0);
   NXSL_REGISTER_METHOD(SNMPVarBind, getValueAsString, 1);
}

/**
 * NXSL class SNMP_VarBind: get attribute
 */
NXSL_Value *NXSL_SNMPVarBindClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
	SNMP_Variable *t = static_cast<SNMP_Variable*>(object->getData());
	if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
	{
		value = vm->createValue((UINT32)t->getType());
	}
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
	{
		value = vm->createValue(t->getName().toString());
	}
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("value"))
	{
   	TCHAR strValue[1024];
		value = vm->createValue(t->getValueAsString(strValue, 1024));
	}
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("printableValue"))
	{
   	TCHAR strValue[1024];
		FormatSNMPValue(t, strValue, 1024);
		value = vm->createValue(strValue);
	}
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("valueAsIp"))
	{
   	TCHAR strValue[128];
		t->getValueAsIPAddr(strValue);
		value = vm->createValue(strValue);
	}
	else if (NXSL_COMPARE_ATTRIBUTE_NAME("valueAsMac"))
	{
   	TCHAR strValue[128];
		value = vm->createValue(t->getValueAsMACAddr().toString(strValue));
	}

	return value;
}

/**
 * NXSL class SNMP_VarBind: NXSL object desctructor
 */
void NXSL_SNMPVarBindClass::onObjectDelete(NXSL_Object *object)
{
	delete static_cast<SNMP_Variable*>(object->getData());
}

/**
 * NXSL class ClientSession: constructor
 */
NXSL_ClientSessionClass::NXSL_ClientSessionClass() : NXSL_Class()
{
   setName(_T("ClientSession"));
}

/**
 * NXSL class ClientSession: get attribute
 */
NXSL_Value *NXSL_ClientSessionClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   // Object can wrap NXCP client session or other session type (WebAPI request context during login);
   // attributes that exist only in NXCP sessions are null for other session types.
   // Object data is null when NXSL_Class::scanAttributes() calls this method to collect attribute names.
   NXSL_VM *vm = object->vm();
   GenericClientSession *session = static_cast<GenericClientSession*>(object->getData());
   ClientSession *nxcpSession = (session != nullptr) ? session->toClientSession() : nullptr;

   if (NXSL_COMPARE_ATTRIBUTE_NAME("clientInfo"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(nxcpSession->getClientInfo()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("clientType"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(nxcpSession->getClientType()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(nxcpSession->getFlags()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(session->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("loginName"))
   {
      value = vm->createValue(session->getLoginName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("loginTime"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(static_cast<int64_t>(nxcpSession->getLoginTime())) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(nxcpSession->getSessionName()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("systemAccessRights"))
   {
      value = vm->createValue(session->getSystemAccessRights());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("user"))
   {
      value = GetUserDBObjectForNXSL(session->getUserId(), vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("userId"))
   {
      value = vm->createValue(session->getUserId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("webServerAddress"))
   {
      value = (nxcpSession != nullptr) ? vm->createValue(nxcpSession->getWebServerAddress()) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("workstation"))
   {
      value = vm->createValue(session->getWorkstation());
   }

   return value;
}

/**
 * NXSL class UserDBObjectClass: constructor
 */
NXSL_UserDBObjectClass::NXSL_UserDBObjectClass() : NXSL_Class()
{
   setName(_T("UserDBObject"));
}

/**
 * NXSL class UserDBObjectClass: get attribute
 */
NXSL_Value *NXSL_UserDBObjectClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   UserDatabaseObject *dbObject = static_cast<UserDatabaseObject*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(dbObject->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("flags"))
   {
      value = vm->createValue(dbObject->getFlags());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("guid"))
   {
      TCHAR buffer[64];
      value = vm->createValue(dbObject->getGuidAsText(buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(dbObject->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isDeleted"))
   {
      value = vm->createValue(dbObject->isDeleted());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isDisabled"))
   {
      value = vm->createValue(dbObject->isDisabled());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isGroup"))
   {
      value = vm->createValue(dbObject->isGroup());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isModified"))
   {
      value = vm->createValue(dbObject->isModified());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isLDAPUser"))
   {
      value = vm->createValue(dbObject->isLDAPUser());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ldapDN"))
   {
      value = vm->createValue(dbObject->getDN());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ldapId"))
   {
      value = vm->createValue(dbObject->getLdapId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(dbObject->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("systemRights"))
   {
      value = vm->createValue(dbObject->getSystemRights());
   }

   return value;
}

/**
 * NXSL class UserClass: constructor
 */
NXSL_UserClass::NXSL_UserClass() : NXSL_UserDBObjectClass()
{
   setName(_T("User"));
}

/**
 * NXSL class UserDBObjectClass: get attribute
 */
NXSL_Value *NXSL_UserClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_UserDBObjectClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   User *user = static_cast<User*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("authMethod"))
   {
      value = vm->createValue(static_cast<int32_t>(user->getAuthMethod()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("certMappingData"))
   {
      value = vm->createValue(user->getCertMappingData());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("certMappingMethod"))
   {
      value = vm->createValue(user->getCertMappingMethod());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("disabledUntil"))
   {
      value = vm->createValue(static_cast<UINT32>(user->getReEnableTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("email"))
   {
      value = vm->createValue(user->getEmail());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("fullName"))
   {
      value = vm->createValue(user->getFullName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("graceLogins"))
   {
      value = vm->createValue(user->getGraceLogins());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("is2FAExempt"))
   {
      value = vm->createValue((user->getFlags() & UF_2FA_EXEMPT) != 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("twoFAGraceLogins"))
   {
      value = vm->createValue(user->get2FAGraceLogins());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastLogin"))
   {
      value = vm->createValue(static_cast<UINT32>(user->getLastLoginTime()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("phoneNumber"))
   {
      value = vm->createValue(user->getPhoneNumber());
   }

   return value;
}

/**
 * NXSL class User: NXSL object destructor
 */
void NXSL_UserClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<User*>(object->getData());
}

/**
 * NXSL class UserGroupClass: constructor
 */
NXSL_UserGroupClass::NXSL_UserGroupClass() : NXSL_UserDBObjectClass()
{
   setName(_T("UserGroup"));
}

/**
 * NXSL class UserDBObjectClass: get attribute
 */
NXSL_Value *NXSL_UserGroupClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_UserDBObjectClass::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   Group *group = static_cast<Group*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("memberCount"))
   {
      value = vm->createValue(group->getMemberCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("members"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      unique_ptr<ObjectArray<UserDatabaseObject>> userDB = FindUserDBObjects(group->getMembers());
      userDB->setOwner(Ownership::False);
      for(int i = 0; i < userDB->size(); i++)
      {
         if (userDB->get(i)->isGroup())
            array->append(vm->createValue(vm->createObject(&g_nxslUserGroupClass, userDB->get(i))));
         else
            array->append(vm->createValue(vm->createObject(&g_nxslUserClass, userDB->get(i))));
      }
      value = vm->createValue(array);
   }

   return value;
}

/**
 * NXSL class UserGroupClass: NXSL object destructor
 */
void NXSL_UserGroupClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<Group*>(object->getData());
}

/**
 * NXSL class NodeDependency: constructor
 */
NXSL_NodeDependencyClass::NXSL_NodeDependencyClass() : NXSL_Class()
{
   setName(_T("NodeDependency"));
}

/**
 * NXSL class NodeDependency: get attribute
 */
NXSL_Value *NXSL_NodeDependencyClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   DependentNode *dn = static_cast<DependentNode*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(dn->nodeId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isAgentProxy"))
   {
      value = vm->createValue((dn->dependencyType & NODE_DEP_AGENT_PROXY) != 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isDataCollectionSource"))
   {
      value = vm->createValue((dn->dependencyType & NODE_DEP_DC_SOURCE) != 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isICMPProxy"))
   {
      value = vm->createValue((dn->dependencyType & NODE_DEP_ICMP_PROXY) != 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isSNMPProxy"))
   {
      value = vm->createValue((dn->dependencyType & NODE_DEP_SNMP_PROXY) != 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(dn->dependencyType);
   }
   return value;
}

/**
 * NXSL class NodeDependency: NXSL object desctructor
 */
void NXSL_NodeDependencyClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<DependentNode*>(object->getData());
}

/**
 * NXSL class Firmware: constructor
 */
NXSL_FirmwareClass::NXSL_FirmwareClass()
{
   setName(L"Firmware");
}

/**
 * NXSL class Firmware: get attribute
 */
NXSL_Value *NXSL_FirmwareClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto fw = static_cast<FirmwareInfo*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("componentIndex"))
   {
      value = vm->createValue(fw->componentIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(fw->name);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("platform"))
   {
      value = vm->createValue(fw->platform);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rawVersion"))
   {
      value = vm->createValue(fw->raw);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("role"))
   {
      value = vm->createValue(FirmwareRoleName(fw->role));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("version"))
   {
      value = vm->createValue(fw->version);
   }
   return value;
}

/**
 * NXSL class Firmware: object destructor
 */
void NXSL_FirmwareClass::onObjectDelete(NXSL_Object *object)
{
   MemFree(object->getData());
}

/**
 * NXSL class HardwareComponent: constructor
 */
NXSL_HardwareComponent::NXSL_HardwareComponent()
{
   setName(_T("HardwareComponent"));
}

/**
 * NXSL class HardwareComponent: get attribute
 */
NXSL_Value* NXSL_HardwareComponent::getAttr(NXSL_Object* object, const NXSL_Identifier& attr)
{
   NXSL_Value* value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM* vm = object->vm();

   auto component = static_cast<HardwareComponent*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("capacity"))
   {
      value = vm->createValue(component->getCapacity());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("category"))
   {
      value = vm->createValue(component->getCategory());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("categoryName"))
   {
      value = vm->createValue(component->getCategoryName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("changeCode"))
   {
      value = vm->createValue(component->getChangeCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(component->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("index"))
   {
      value = vm->createValue(component->getIndex());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("location"))
   {
      value = vm->createValue(component->getLocation());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("model"))
   {
      value = vm->createValue(component->getModel());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("partNumber"))
   {
      value = vm->createValue(component->getPartNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("serialNumber"))
   {
      value = vm->createValue(component->getSerialNumber());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(component->getType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(component->getVendor());
   }
   return value;
}

/**
 * NXSL class HardwareComponent: object destructor
 */
void NXSL_HardwareComponent::onObjectDelete(NXSL_Object* object)
{
   delete static_cast<HardwareComponent*>(object->getData());
}

/**
 * NXSL class SoftwarePackage: constructor
 */
NXSL_SoftwarePackage::NXSL_SoftwarePackage()
{
   setName(_T("SoftwarePackage"));
}

/**
 * NXSL class SoftwarePackage: get attribute
 */
NXSL_Value* NXSL_SoftwarePackage::getAttr(NXSL_Object* object, const NXSL_Identifier& attr)
{
   NXSL_Value* value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM* vm = object->vm();

   auto package = static_cast<SoftwarePackage*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("changeCode"))
   {
      value = vm->createValue(package->getChangeCode());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("date"))
   {
      time_t t = package->getDate();
#if HAVE_LOCALTIME_R
      struct tm tmbuffer;
      struct tm *ltm = localtime_r(&t, &tmbuffer);
#else
      struct tm *ltm = localtime(&t);
#endif
      TCHAR buffer[32];
      _tcsftime(buffer, 32, _T("%Y%m%d"), ltm);
      value = vm->createValue(buffer);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(package->getDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(package->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("timestamp"))
   {
      value = vm->createValue(static_cast<int64_t>(package->getDate()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("uninstallKey"))
   {
      value = vm->createValue(package->getUninstallKey());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("user"))
   {
      value = vm->createValue(package->getUser());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("url"))
   {
      value = vm->createValue(package->getUrl());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("vendor"))
   {
      value = vm->createValue(package->getVendor());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("version"))
   {
      value = vm->createValue(package->getVersion());
   }
   return value;
}

/**
 * NXSL class SoftwarePackage: object destructor
 */
void NXSL_SoftwarePackage::onObjectDelete(NXSL_Object* object)
{
   delete static_cast<SoftwarePackage*>(object->getData());
}

/**
 * NXSL class DeploymentPackage: constructor
 */
NXSL_DeploymentPackageClass::NXSL_DeploymentPackageClass()
{
   setName(_T("DeploymentPackage"));
}

/**
 * NXSL class DeploymentPackage: get attribute
 */
NXSL_Value* NXSL_DeploymentPackageClass::getAttr(NXSL_Object* object, const NXSL_Identifier& attr)
{
   NXSL_Value* value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM* vm = object->vm();

   auto package = static_cast<PackageDetails*>(object->getData());
   if (NXSL_COMPARE_ATTRIBUTE_NAME("command"))
   {
      value = vm->createValue(package->command);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(package->description);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("fileName"))
   {
      value = vm->createValue(package->packageFile);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(package->id);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(package->name);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("platform"))
   {
      value = vm->createValue(package->platform);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(package->type);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("version"))
   {
      value = vm->createValue(package->version);
   }
   return value;
}

/**
 * NXSL class DeploymentPackage: object destructor
 */
void NXSL_DeploymentPackageClass::onObjectDelete(NXSL_Object* object)
{
   delete static_cast<PackageDetails*>(object->getData());
}

/**
 * NXSL "VLAN" class
 */
NXSL_VlanClass::NXSL_VlanClass()
{
   setName(_T("VLAN"));
}

/**
 * NXSL "VLAN" class: get attribute
 */
NXSL_Value *NXSL_VlanClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   VlanInfo *vlan = static_cast<VlanInfo*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(vlan->getVlanId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interfaces"))
   {
      NXSL_Array *a = new NXSL_Array(vm);
      shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(vlan->getNodeId(), OBJECT_NODE));
      if (node != nullptr)
      {
         for(int i = 0; i < vlan->getNumPorts(); i++)
         {
            shared_ptr<Interface> iface = node->findInterfaceByIndex(vlan->getPort(i)->ifIndex);
            if (iface != nullptr)
            {
               a->append(iface->createNXSLObject(vm));
            }
         }
      }
      value = vm->createValue(a);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(vlan->getName());
   }
   return value;
}

/**
 * NXSL "VLAN" class: on object delete
 */
void NXSL_VlanClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<VlanInfo*>(object->getData());
}

/**
 * WebService::get() method
 */
NXSL_METHOD_DEFINITION(WebService, get)
{
   WebServiceHandle *websvc = static_cast<WebServiceHandle*>(object->getData());
   return BaseWebServiceRequestWithoutData(websvc, argc, argv, result, vm, HttpRequestMethod::_GET);
}

/**
 * WebService::post() method
 */
NXSL_METHOD_DEFINITION(WebService, post)
{
   WebServiceHandle *websvc = static_cast<WebServiceHandle*>(object->getData());
   return BaseWebServiceRequestWithData(websvc, argc, argv, result, vm, HttpRequestMethod::_POST);
}

/**
 * WebService::put() method
 */
NXSL_METHOD_DEFINITION(WebService, put)
{
   WebServiceHandle *websvc = static_cast<WebServiceHandle*>(object->getData());
   return BaseWebServiceRequestWithData(websvc, argc, argv, result, vm, HttpRequestMethod::_PUT);
}

/**
 * WebService::delete() method
 */
NXSL_METHOD_DEFINITION(WebService, delete)
{
   WebServiceHandle *websvc = static_cast<WebServiceHandle*>(object->getData());
   return BaseWebServiceRequestWithoutData(websvc, argc, argv, result, vm, HttpRequestMethod::_DELETE);
}

/**
 * WEB_SERVICE::patch() method
 */
NXSL_METHOD_DEFINITION(WebService, patch)
{
   WebServiceHandle *websvc = static_cast<WebServiceHandle*>(object->getData());
   return BaseWebServiceRequestWithData(websvc, argc, argv, result, vm, HttpRequestMethod::_PATCH);
}

/**
 * NXSL class "WebService"
 */
NXSL_WebServiceClass::NXSL_WebServiceClass()
{
   setName(_T("WebService"));

   NXSL_REGISTER_METHOD(WebService, get, -1);
   NXSL_REGISTER_METHOD(WebService, post, -1);
   NXSL_REGISTER_METHOD(WebService, put, -1);
   NXSL_REGISTER_METHOD(WebService, delete, -1);
   NXSL_REGISTER_METHOD(WebService, patch, -1);
}

/**
 * NXSL class WEB_SERVICE: get attribute
 */
NXSL_Value *NXSL_WebServiceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto websvc = static_cast<WebServiceHandle*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      value = vm->createValue(websvc->first->getId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(websvc->first->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(websvc->first->getDescription());
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_WebServiceClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<WebServiceHandle*>(object->getData());
}

/**
 * Convert web service response headers to map in same form as in HttpResponse class: header names are converted
 * to lower case, values of repeated headers are joined with comma.
 */
static void WebServiceResponseHeadersToMap(const WebServiceCallResult& result, StringMap *map)
{
   for(const auto& h : result.headers)
   {
      StringBuffer name;
      name.appendUtf8String(h.first.c_str());
      name.toLowercase();

      StringBuffer value;
      const wchar_t *existing = map->get(name);
      if (existing != nullptr)
      {
         value.append(existing);
         value.append(L", ");
      }
      value.appendUtf8String(h.second.c_str());
      map->set(name, value);
   }
}

/**
 * WebServiceResponse::getHeader(name) method - case-insensitive header lookup
 */
NXSL_METHOD_DEFINITION(WebServiceResponse, getHeader)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   StringMap headers;
   WebServiceResponseHeadersToMap(*static_cast<WebServiceCallResult*>(object->getData()), &headers);
   StringBuffer name(argv[0]->getValueAsCString());
   name.toLowercase();
   const wchar_t *value = headers.get(name);
   *result = (value != nullptr) ? vm->createValue(value) : vm->createValue();
   return NXSL_ERR_SUCCESS;
}

/**
 * NXSL class "WebServiceResponse"
 */
NXSL_WebServiceResponseClass::NXSL_WebServiceResponseClass()
{
   setName(_T("WebServiceResponse"));
   NXSL_REGISTER_METHOD(WebServiceResponse, getHeader, 1);
}

/**
 * NXSL class WebServiceCallResult: get attribute
 */
NXSL_Value *NXSL_WebServiceResponseClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto result = static_cast<WebServiceCallResult*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("agentErrorCode"))
   {
      value = vm->createValue(result->agentErrorCode);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("body"))
   {
      value = vm->createValue(result->document);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("document"))
   {
      value = vm->createValue(result->document);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("errorMessage"))
   {
      value = vm->createValue(result->errorMessage);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("headers"))
   {
      if (result->headersAvailable)
      {
         StringMap headers;
         WebServiceResponseHeadersToMap(*result, &headers);
         value = vm->createValue(new NXSL_HashMap(vm, &headers));
      }
      else
      {
         value = vm->createValue();   // Agent does not report response headers
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("httpResponseCode"))
   {
      value = vm->createValue(result->httpResponseCode);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("redirectUrl"))
   {
      value = (result->redirectUrl != nullptr) ? vm->createValue(result->redirectUrl) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("statusCode"))
   {
      value = vm->createValue(result->httpResponseCode);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("success"))
   {
      value = vm->createValue(result->success);
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_WebServiceResponseClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<WebServiceCallResult*>(object->getData());
}

/**
 * NXSL "OSPFArea" class
 */
NXSL_OSPFAreaClass::NXSL_OSPFAreaClass()
{
   setName(_T("OSPFArea"));
}

/**
 * NXSL class OSPFArea: get attribute
 */
NXSL_Value *NXSL_OSPFAreaClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto area = static_cast<OSPFArea*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("areaBorderRouterCount"))
   {
      value = vm->createValue(area->areaBorderRouterCount);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("asBorderRouterCount"))
   {
      value = vm->createValue(area->asBorderRouterCount);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("id"))
   {
      TCHAR buffer[16];
      value = vm->createValue(IpToStr(area->id, buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lsaCount"))
   {
      value = vm->createValue(area->lsaCount);
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_OSPFAreaClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<OSPFArea*>(object->getData());
}

/**
 * NXSL "OSPFNeighbor" class
 */
NXSL_OSPFNeighborClass::NXSL_OSPFNeighborClass()
{
   setName(_T("OSPFNeighbor"));
}

/**
 * NXSL class OSPFNeighbor: get attribute
 */
NXSL_Value *NXSL_OSPFNeighborClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto neighbor = static_cast<OSPFNeighbor*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("areaId"))
   {
      TCHAR buffer[16];
      value = neighbor->isVirtual ? vm->createValue(IpToStr(neighbor->areaId, buffer)) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ifIndex"))
   {
      value = vm->createValue(neighbor->ifIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("ipAddress"))
   {
      value = NXSL_InetAddressClass::createObject(vm, neighbor->ipAddress);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isVirtual"))
   {
      value = vm->createValue(neighbor->isVirtual);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("node"))
   {
      shared_ptr<NetObj> node = FindObjectById(neighbor->nodeId, OBJECT_NODE);
      value = (node != nullptr) ? node->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeId"))
   {
      value = vm->createValue(neighbor->nodeId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("routerId"))
   {
      TCHAR buffer[16];
      value = vm->createValue(IpToStr(neighbor->routerId, buffer));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("state"))
   {
      value = vm->createValue(static_cast<int32_t>(neighbor->state));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("stateText"))
   {
      value = vm->createValue(OSPFNeighborStateToText(neighbor->state));
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_OSPFNeighborClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<OSPFNeighbor*>(object->getData());
}

/**
 * NetworkMapLink::setName(name) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setName)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   if (_tcscmp(link->get()->getName(), argv[0]->getValueAsCString()))
   {
      link->get()->setName(argv[0]->getValueAsCString());
      link->setModified();
   }
   return 0;
}

/**
 * NetworkMapLink::setConnectorName1(name) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setConnectorName1)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   if (_tcscmp(link->get()->getConnector1Name(), argv[0]->getValueAsCString()))
   {
      link->get()->setConnector1Name(argv[0]->getValueAsCString());
      link->setModified();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * NetworkMapLink::setConnectorName1(name) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setConnectorName2)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   if (_tcscmp(link->get()->getConnector2Name(), argv[0]->getValueAsCString()))
   {
      link->get()->setConnector2Name(argv[0]->getValueAsCString());
      link->setModified();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * NetworkMapLink::setInterface1(name) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setInterface1)
{
   if (!argv[0]->isInteger() && !argv[0]->isObject(_T("Interface")))
      return NXSL_ERR_NOT_INTEGER;

   uint32_t ifaceId = argv[0]->isInteger() ?
      argv[0]->getValueAsUInt32() :
      static_cast<shared_ptr<NetObj>*>(argv[0]->getValueAsObject()->getData())->get()->getId();

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   if (link->get()->getInterface1() != ifaceId)
   {
      link->get()->setInterface1(ifaceId);
      link->setModified();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * NetworkMapLink::setInterface1(name) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setInterface2)
{
   if (!argv[0]->isInteger() && !argv[0]->isObject(_T("Interface")))
      return NXSL_ERR_NOT_INTEGER;

   uint32_t ifaceId = argv[0]->isInteger() ?
      argv[0]->getValueAsUInt32() :
      static_cast<shared_ptr<NetObj>*>(argv[0]->getValueAsObject()->getData())->get()->getId();

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   if (link->get()->getInterface2() != ifaceId)
   {
      link->get()->setInterface2(ifaceId);
      link->setModified();
   }
   return NXSL_ERR_SUCCESS;
}

/**
 * NetworkMapLink::setColorConfig() method
 * 1 - color selection mode
 * 2 - array of objects or object's id for "object status" mode / script name for "script" mode / color definition for "custom color" mode
 * 3 - (optional) indicates if thresholds should be included into calculation for "object status" mode, default false
 * 4 - (optional) indicates if link utilization should be included into calculation for "object status" mode, default false
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setColorConfig)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());

   MapLinkColorSource source = static_cast<MapLinkColorSource>(argv[0]->getValueAsUInt32());
   if (source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_OBJECT_STATUS)
   {
      if (argc < 2)
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;

      IntegerArray<uint32_t> objects;
      if (!argv[1]->isArray())
      {
         return NXSL_ERR_NOT_ARRAY;
      }
      NXSL_Array *array = argv[1]->getValueAsArray();
      int size = array->size();
      for (int i = 0; i < size; i++)
      {
         NXSL_Value *entry = array->get(i);
         if (entry->isObject(_T("NetObj")))
         {
            objects.add(static_cast<shared_ptr<NetObj>*>(entry->getValueAsObject()->getData())->get()->getId());
         }
         else if (entry->isInteger())
         {
            objects.add(entry->getValueAsUInt32());
         }
      }

      bool useThresholds = (argc > 2) ? argv[2]->getValueAsBoolean() : false;
      bool useLinkUtilization = (argc > 3) ? argv[3]->getValueAsBoolean() : false;

      link->setColorSourceToObjectStatus(objects, useThresholds, useLinkUtilization);
   }
   else if (source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_SCRIPT)
   {
      const TCHAR *scriptName = nullptr;
      if (argc > 1)
      {
         if (!argv[1]->isString())
         {
            return NXSL_ERR_NOT_STRING;
         }
         scriptName = argv[1]->getValueAsCString();
      }
      else
      {
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;
      }
      link->setColorSourceToScript(scriptName);
   }
   else if (source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_CUSTOM_COLOR)
   {
      if (argc > 1)
      {
         if (argv[1]->isInteger())
         {
            Color color(argv[1]->getValueAsUInt32());
            color.swap();  // Assume color returned as 0xRRGGBB, but Java UI expects 0xBBGGRR
            link->setColorSourceToCustomColor(color.toInteger());
         }
         else if (argv[1]->isString())
         {
            link->setColorSourceToCustomColor(Color::parseCSS(argv[1]->getValueAsCString()).toInteger());
         }
         else
         {
            return NXSL_ERR_NOT_STRING;
         }
      }
      else
      {
         return NXSL_ERR_INVALID_ARGUMENT_COUNT;
      }
   }
   else if ((source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_DEFAULT) ||
            (source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_INTERFACE_STATUS) ||
            (source == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_LINK_UTILIZATION))
   {
      link->setColorSource(source);
   }
   return 0;
}

/**
 * NetworkMapLink::setRoutingAlgorithm(algorithm) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setRoutingAlgorithm)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   link->setRoutingAlgorithm(argv[0]->getValueAsUInt32());
   return 0;
}

/**
 * NetworkMapLink::setWidth(width) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setWidth)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   link->setWidth(argv[0]->getValueAsUInt32());
   return 0;
}

/**
 * NetworkMapLink::setStyle(style) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, setStyle)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   link->setStyle(argv[0]->getValueAsUInt32());
   return 0;
}

/**
 * NetworkMapLink::updateDataSource(dci, format, location, direction) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, updateDataSource)
{
   if (argc < 1 || argc > 4)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isObject(g_nxslDciClass.getName()))
      return NXSL_ERR_NOT_OBJECT;

   if ((argc > 1) && !argv[1]->isString() && !argv[1]->isNull())
      return NXSL_ERR_NOT_STRING;

   if ((argc > 2) && !argv[2]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   if ((argc > 3) && !argv[3]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());

   const shared_ptr<DCObjectInfo> dci = *static_cast<shared_ptr<DCObjectInfo>*>(argv[0]->getValueAsObject()->getData());
   LinkDataLocation location = LinkLocationFromInt((argc > 2) ? argv[2]->getValueAsUInt32() : 0);
   LinkDataDirection direction = LinkDirectionFromInt((argc > 3) ? argv[3]->getValueAsUInt32() : 0);
   link->updateDataSource(dci, (argc > 1) ? argv[1]->getValueAsCString() : _T(""), location, direction);

   return 0;
}

/**
 * NetworkMapLink::clearDataSource() method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, clearDataSource)
{
   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   link->clearDataSource();
   return 0;
}

/**
 * NetworkMapLink::removeDataSource(index) method
 */
NXSL_METHOD_DEFINITION(NetworkMapLink, removeDataSource)
{
   if (!argv[0]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());
   link->removeDataSource(argv[0]->getValueAsUInt32());
   return 0;
}

/**
 * NXSL "NetworkMapLink" class
 */
NXSL_NetworkMapLinkClass::NXSL_NetworkMapLinkClass()
{
   setName(_T("NetworkMapLink"));

   NXSL_REGISTER_METHOD(NetworkMapLink, setName, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setConnectorName1, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setConnectorName2, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setColorConfig, -1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setInterface1, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setInterface2, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setRoutingAlgorithm, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setStyle, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, setWidth, 1);
   NXSL_REGISTER_METHOD(NetworkMapLink, updateDataSource, -1);
   NXSL_REGISTER_METHOD(NetworkMapLink, clearDataSource, 0);
   NXSL_REGISTER_METHOD(NetworkMapLink, removeDataSource, 1);
}

/**
 * NXSL class NetworkMapLink: get attribute
 */
NXSL_Value *NXSL_NetworkMapLinkClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto link = static_cast<NetworkMapLinkContainer*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("connectorName1"))
   {
      value = vm->createValue(link->get()->getConnector1Name());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("connectorName2"))
   {
      value = vm->createValue(link->get()->getConnector2Name());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("color"))
   {
      if (link->get()->getColorSource() == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_CUSTOM_COLOR)
      {
         Color c(link->get()->getColor());
         value = vm->createValue(c.toCSS());
      }
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("colorScriptName"))
   {
      if (link->get()->getColorSource() == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_SCRIPT)
      {
         value = vm->createValue(link->get()->getColorProvider());
      }
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("colorObjects"))
   {
      if (link->get()->getColorSource() == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_OBJECT_STATUS)
      {
         value = link->getColorObjects(vm);
      }
      else
         value = vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("colorSource"))
   {
      value = vm->createValue(link->get()->getColorSource());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dataSource"))
   {
      value = link->getDataSource(vm);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interface1"))
   {
      shared_ptr<NetObj> object = FindObjectById(link->get()->getInterface1());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interface2"))
   {
      shared_ptr<NetObj> object = FindObjectById(link->get()->getInterface2());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(link->get()->getName());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("object1"))
   {
      shared_ptr<NetObj> object = FindObjectById(link->get()->getElement1());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("object2"))
   {
      shared_ptr<NetObj> object = FindObjectById(link->get()->getElement2());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectId1"))
   {
      value = vm->createValue(link->get()->getElement1());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectId2"))
   {
      value = vm->createValue(link->get()->getElement2());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("routing"))
   {
      value = vm->createValue(link->getRouting());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("style"))
   {
      value = vm->createValue(link->getStyle());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(link->get()->getType());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("useActiveThresholds"))
   {
      if (link->get()->getColorSource() == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_OBJECT_STATUS)
      {
         value = vm->createValue(link->isUsingActiveThresholds());
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("useInterfaceUtilization"))
   {
      if (link->get()->getColorSource() == MapLinkColorSource::MAP_LINK_COLOR_SOURCE_OBJECT_STATUS)
      {
         value = vm->createValue(link->useInterfaceUtilization());
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("width"))
   {
      value = vm->createValue(link->getWidth());
   }
   return value;
}

/**
 * NXSL "LinkDataSource" class
 */
NXSL_LinkDataSourceClass::NXSL_LinkDataSourceClass()
{
   setName(_T("LinkDataSource"));
}

/**
 * NXSL class LinkDataSource: get attribute
 */
NXSL_Value *NXSL_LinkDataSourceClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto linkDataSource = static_cast<LinkDataSouce*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("dci"))
   {
      shared_ptr<NetObj> object = FindObjectById(linkDataSource->getNodeId());
      shared_ptr<DCObject> dci = nullptr;
      if ((object != nullptr) && object->isDataCollectionTarget())
      {
         dci = static_cast<DataCollectionTarget *>(object.get())->getDCObjectById(linkDataSource->getDciId(), 0);
      }
      value = (dci != nullptr) ? dci->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("dciId"))
   {
      value = vm->createValue(linkDataSource->getDciId());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("direction"))
   {
      value = vm->createValue(static_cast<int32_t>(linkDataSource->getDirection()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("format"))
   {
      value = vm->createValue(linkDataSource->getFormat());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("location"))
   {
      value = vm->createValue(IntFromLinkLocation(linkDataSource->getLocation()));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("object"))
   {
      shared_ptr<NetObj> object = FindObjectById(linkDataSource->getNodeId());
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectId"))
   {
      value = vm->createValue(linkDataSource->getNodeId());
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_LinkDataSourceClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<LinkDataSouce*>(object->getData());
}

/**
 * NXSL "DowntimeInfo" class
 */
NXSL_DowntimeInfoClass::NXSL_DowntimeInfoClass()
{
   setName(_T("DowntimeInfo"));
}

/**
 * NXSL class DowntimeInfo: get attribute
 */
NXSL_Value *NXSL_DowntimeInfoClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto downtimeInfo = static_cast<DowntimeInfo*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("object"))
   {
      shared_ptr<NetObj> object = FindObjectById(downtimeInfo->objectId);
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("objectId"))
   {
      value = vm->createValue(downtimeInfo->objectId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("totalDowntime"))
   {
      value = vm->createValue(downtimeInfo->totalDowntime);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("uptimePercentage"))
   {
      value = vm->createValue(downtimeInfo->uptimePct);
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_DowntimeInfoClass::onObjectDelete(NXSL_Object *object)
{
   MemFree(object->getData());
}

/**
 * NXSL "NetworkPathCheckResult" class
 */
NXSL_NetworkPathCheckResultClass::NXSL_NetworkPathCheckResultClass()
{
   setName(_T("NetworkPathCheckResult"));
}

/**
 * NXSL class NetworkPathCheckResult: get attribute
 */
NXSL_Value *NXSL_NetworkPathCheckResultClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto pathCheckResult = static_cast<NetworkPathCheckResult*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("description"))
   {
      value = vm->createValue(pathCheckResult->buildDescription());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("reason"))
   {
      value = vm->createValue(static_cast<int32_t>(pathCheckResult->reason));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rootCauseInterface"))
   {
      shared_ptr<NetObj> object = FindObjectById(pathCheckResult->rootCauseInterfaceId, OBJECT_INTERFACE);
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rootCauseInterfaceId"))
   {
      value = vm->createValue(pathCheckResult->rootCauseInterfaceId);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rootCauseNode"))
   {
      shared_ptr<NetObj> object = FindObjectById(pathCheckResult->rootCauseNodeId);
      value = (object != nullptr) ? object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("rootCauseNodeId"))
   {
      value = vm->createValue(pathCheckResult->rootCauseNodeId);
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_NetworkPathCheckResultClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<NetworkPathCheckResult*>(object->getData());
}

/**
 * Symbolic name for network path element type
 */
static const wchar_t *NetworkPathElementTypeName(NetworkPathElementType type)
{
   switch(type)
   {
      case NetworkPathElementType::ROUTE:
         return L"ROUTE";
      case NetworkPathElementType::VPN:
         return L"VPN";
      case NetworkPathElementType::PROXY:
         return L"PROXY";
      case NetworkPathElementType::DESTINATION:
         return L"DESTINATION";
      case NetworkPathElementType::L2_LINK:
         return L"L2_LINK";
      default:
         return L"UNKNOWN";
   }
}

/**
 * NXSL "NetworkPathElement" class
 */
NXSL_NetworkPathElementClass::NXSL_NetworkPathElementClass()
{
   setName(_T("NetworkPathElement"));
}

/**
 * NXSL class NetworkPathElement: get attribute
 */
NXSL_Value *NXSL_NetworkPathElementClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto element = static_cast<NetworkPathElement*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("ifIndex"))
   {
      value = vm->createValue(element->ifIndex);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("interface"))
   {
      // For ROUTE and L2_LINK hops ifIndex refers to an interface on the hop node
      if ((element->object != nullptr) && (element->object->getObjectClass() == OBJECT_NODE) && (element->ifIndex != 0) &&
          ((element->type == NetworkPathElementType::ROUTE) || (element->type == NetworkPathElementType::L2_LINK)))
      {
         shared_ptr<Interface> iface = static_cast<Node&>(*element->object).findInterfaceByIndex(element->ifIndex);
         value = (iface != nullptr) ? iface->createNXSLObject(vm) : vm->createValue();
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("name"))
   {
      value = vm->createValue(element->name);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nextHop"))
   {
      if (element->nextHop.isValid())
      {
         wchar_t buffer[64];
         value = vm->createValue(element->nextHop.toString(buffer));
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("node"))
   {
      value = (element->object != nullptr) ? element->object->createNXSLObject(vm) : vm->createValue();
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeId"))
   {
      value = vm->createValue((element->object != nullptr) ? element->object->getId() : 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("route"))
   {
      if (element->route.isValid())
      {
         wchar_t buffer[64];
         value = vm->createValue(element->route.toString(buffer));
      }
      else
      {
         value = vm->createValue();
      }
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("type"))
   {
      value = vm->createValue(NetworkPathElementTypeName(element->type));
   }
   return value;
}

/**
 * Get string representation
 */
void NXSL_NetworkPathElementClass::toString(StringBuffer *sb, NXSL_Object *object)
{
   auto element = static_cast<NetworkPathElement*>(object->getData());

   sb->append(NetworkPathElementTypeName(element->type));
   sb->append(L' ');
   if (element->object != nullptr)
   {
      sb->append(element->object->getName());
      sb->append(L" [");
      sb->append(element->object->getId());
      sb->append(L']');
   }

   switch(element->type)
   {
      case NetworkPathElementType::ROUTE:
         if (element->nextHop.isValid())
         {
            wchar_t buffer[64];
            sb->append(L" ==> ");
            sb->append(element->nextHop.toString(buffer));
         }
         if (element->ifIndex != 0)
         {
            sb->append(L" (ifIndex=");
            sb->append(element->ifIndex);
            sb->append(L')');
         }
         break;
      case NetworkPathElementType::L2_LINK:
         if (element->ifIndex != 0)
         {
            sb->append(L" (ifIndex=");
            sb->append(element->ifIndex);
            sb->append(L')');
         }
         break;
      case NetworkPathElementType::PROXY:
      case NetworkPathElementType::VPN:
         if (element->ifIndex != 0)
         {
            sb->append(L" via ");
            sb->append(GetObjectName(element->ifIndex, L"unknown"));
            sb->append(L" [");
            sb->append(element->ifIndex);
            sb->append(L']');
         }
         break;
      default:
         break;
   }
}

/**
 * Object destruction handler
 */
void NXSL_NetworkPathElementClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<NetworkPathElement*>(object->getData());
}

/**
 * NXSL "NetworkPath" class
 */
NXSL_NetworkPathClass::NXSL_NetworkPathClass()
{
   setName(_T("NetworkPath"));
}

/**
 * NXSL class NetworkPath: get attribute
 */
NXSL_Value *NXSL_NetworkPathClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   auto path = SharedObjectFromData<NetworkPath>(object);

   if (NXSL_COMPARE_ATTRIBUTE_NAME("hopCount"))
   {
      value = vm->createValue(path->getHopCount());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("hops"))
   {
      NXSL_Array *array = new NXSL_Array(vm);
      for(int i = 0; i < path->getHopCount(); i++)
         array->append(vm->createValue(vm->createObject(&g_nxslNetworkPathElementClass, new NetworkPathElement(*path->getHopInfo(i)))));
      value = vm->createValue(array);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("isComplete"))
   {
      value = vm->createValue(path->isComplete());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("sourceAddress"))
   {
      if (path->getSourceAddress().isValid())
      {
         wchar_t buffer[64];
         value = vm->createValue(path->getSourceAddress().toString(buffer));
      }
      else
      {
         value = vm->createValue();
      }
   }
   return value;
}

/**
 * Object destruction handler
 */
void NXSL_NetworkPathClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<shared_ptr<NetworkPath>*>(object->getData());
}

/**
 * SSHSession::execute(command, [timeout]) method
 */
NXSL_METHOD_DEFINITION(SSHSession, execute)
{
   if (argc < 1 || argc > 2)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   if (argc > 1 && !argv[1]->isInteger())
      return NXSL_ERR_NOT_INTEGER;

   SSHSessionData *session = static_cast<SSHSessionData*>(object->getData());
   if (session->channel == nullptr || !session->channel->isConnected())
   {
      *result = vm->createValue();
      return 0;
   }

   uint32_t timeout = (argc > 1) ? argv[1]->getValueAsUInt32() : 0;

   char command[4096];
#ifdef UNICODE
   wchar_to_utf8(argv[0]->getValueAsCString(), -1, command, sizeof(command));
#else
   strlcpy(command, argv[0]->getValueAsCString(), sizeof(command));
#endif

   StringList *output = session->channel->executeCommand(command, timeout);
   vm->writeAuditLog(AUDIT_OBJECTS, output != nullptr, session->nodeId, L"Executed SSH command \"%s\" on node %s by script (interactive session)",
      argv[0]->getValueAsCString(), GetObjectName(session->nodeId, L""));
   if (output != nullptr)
   {
      *result = vm->createValue(new NXSL_Array(vm, *output));
      delete output;
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * SSHSession::escalatePrivilege(password) method
 */
NXSL_METHOD_DEFINITION(SSHSession, escalatePrivilege)
{
   if (argc != 1)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;

   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   SSHSessionData *session = static_cast<SSHSessionData*>(object->getData());
   if (session->channel == nullptr || !session->channel->isConnected())
   {
      *result = vm->createValue(false);
      return 0;
   }

   bool success = session->channel->escalatePrivilege(argv[0]->getValueAsCString());
   *result = vm->createValue(success);
   return 0;
}

/**
 * SSHSession::close() method
 */
NXSL_METHOD_DEFINITION(SSHSession, close)
{
   SSHSessionData *session = static_cast<SSHSessionData*>(object->getData());
   if (session->channel != nullptr && session->channel->isConnected())
   {
      session->channel->close();
   }
   *result = vm->createValue();
   return 0;
}

/**
 * NXSL class SSHSession: constructor
 */
NXSL_SSHSessionClass::NXSL_SSHSessionClass() : NXSL_Class()
{
   setName(_T("SSHSession"));
   NXSL_REGISTER_METHOD(SSHSession, execute, -1);
   NXSL_REGISTER_METHOD(SSHSession, escalatePrivilege, 1);
   NXSL_REGISTER_METHOD(SSHSession, close, 0);
}

/**
 * NXSL class SSHSession: get attribute
 */
NXSL_Value *NXSL_SSHSessionClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   SSHSessionData *session = static_cast<SSHSessionData*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("connected"))
   {
      value = vm->createValue(session->channel != nullptr && session->channel->isConnected());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("privileged"))
   {
      value = vm->createValue(session->channel != nullptr && session->channel->isPrivileged());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastError"))
   {
      value = vm->createValue(session->channel != nullptr ?
         static_cast<int32_t>(session->channel->getLastError()) : 0);
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("lastErrorMessage"))
   {
      value = vm->createValue(session->channel != nullptr ?
         session->channel->getLastErrorMessage() : _T(""));
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeId"))
   {
      value = vm->createValue(session->nodeId);
   }
   return value;
}

/**
 * SSHSession object destruction handler
 */
void NXSL_SSHSessionClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<SSHSessionData*>(object->getData());
}

/**
 * XML writer for serializing NETCONF documents into byte stream
 */
class NetconfXmlWriter : public pugi::xml_writer
{
private:
   ByteStream& m_out;

public:
   NetconfXmlWriter(ByteStream& out) : m_out(out) { }

   virtual void write(const void *data, size_t size) override
   {
      m_out.write(data, size);
   }
};

/**
 * Create NXSL string value from XML node serialization
 */
static NXSL_Value *CreateValueFromXmlNode(NXSL_VM *vm, const pugi::xml_node& node)
{
   ByteStream xml;
   NetconfXmlWriter writer(xml);
   node.print(writer, "", pugi::format_raw);
   xml.write('\0');
   wchar_t *text = WideStringFromUTF8String(reinterpret_cast<const char*>(xml.buffer()));
   NXSL_Value *value = vm->createValue(text);
   MemFree(text);
   return value;
}

/**
 * Get NETCONF datastore element name from datastore name given as NXSL argument
 */
static const char *DatastoreElementName(const wchar_t *name)
{
   if (!wcsicmp(name, L"running"))
      return "running";
   if (!wcsicmp(name, L"candidate"))
      return "candidate";
   if (!wcsicmp(name, L"startup"))
      return "startup";
   return nullptr;
}

/**
 * Append filter element to NETCONF get/get-config operation. Returns false on invalid
 * filter with error text stored in session handle.
 */
static bool AppendNetconfFilter(pugi::xml_node op, const wchar_t *filter, const wchar_t *filterType, NetconfSessionData *session)
{
   pugi::xml_node filterNode = op.append_child("filter");
   if ((filterType == nullptr) || !wcsicmp(filterType, L"subtree"))
   {
      filterNode.append_attribute("type").set_value("subtree");
      char *utf8Filter = UTF8StringFromWideString(filter);
      bool success = filterNode.append_buffer(utf8Filter, strlen(utf8Filter));
      MemFree(utf8Filter);
      if (!success)
         session->lastError = L"Invalid subtree filter";
      return success;
   }
   if (!wcsicmp(filterType, L"xpath"))
   {
      filterNode.append_attribute("type").set_value("xpath");
      char *utf8Filter = UTF8StringFromWideString(filter);
      filterNode.append_attribute("select").set_value(utf8Filter);
      MemFree(utf8Filter);
      return true;
   }
   session->lastError = L"Invalid filter type";
   return false;
}

/**
 * Execute NETCONF operation prepared as XML document. Returns parsed rpc-reply on success
 * or nullptr on failure with error text stored in session handle.
 */
static NETCONF_Response *ExecuteNetconfOperation(NetconfSessionData *session, const pugi::xml_document& operation)
{
   ByteStream content;
   NetconfXmlWriter writer(content);
   operation.save(writer, "", pugi::format_raw | pugi::format_no_declaration);
   content.write('\0');

   uint32_t agentRcc;
   char *reply = ExecuteNetconfRpc(*session->node, reinterpret_cast<const char*>(content.buffer()), 0, &agentRcc);
   if (reply == nullptr)
   {
      session->lastError = AgentErrorCodeToText(agentRcc);
      return nullptr;
   }

   auto response = new NETCONF_Response();
   bool success = response->parse(reply, strlen(reply));
   MemFree(reply);
   if (!success)
   {
      session->lastError = L"Cannot parse rpc-reply message";
      delete response;
      return nullptr;
   }
   if (!response->isSuccess())
   {
      session->lastError = response->getErrorText();
      delete response;
      return nullptr;
   }
   session->lastError = L"";
   return response;
}

/**
 * NETCONFSession::get([filter], [filterType]) method
 */
NXSL_METHOD_DEFINITION(NETCONFSession, get)
{
   if (argc > 2)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if ((argc > 0) && !argv[0]->isString() && !argv[0]->isNull())
      return NXSL_ERR_NOT_STRING;
   if ((argc > 1) && !argv[1]->isString() && !argv[1]->isNull())
      return NXSL_ERR_NOT_STRING;

   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());

   pugi::xml_document request;
   pugi::xml_node op = request.append_child("get");
   if ((argc > 0) && argv[0]->isString())
   {
      if (!AppendNetconfFilter(op, argv[0]->getValueAsCString(), ((argc > 1) && argv[1]->isString()) ? argv[1]->getValueAsCString() : nullptr, session))
      {
         *result = vm->createValue();
         return 0;
      }
   }

   NETCONF_Response *response = ExecuteNetconfOperation(session, request);
   if (response != nullptr)
   {
      *result = CreateValueFromXmlNode(vm, response->getData());
      delete response;
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * NETCONFSession::getConfig([datastore], [filter], [filterType]) method
 */
NXSL_METHOD_DEFINITION(NETCONFSession, getConfig)
{
   if (argc > 3)
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   for(int i = 0; i < argc; i++)
      if (!argv[i]->isString() && !argv[i]->isNull())
         return NXSL_ERR_NOT_STRING;

   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());

   const char *datastore = ((argc > 0) && argv[0]->isString()) ? DatastoreElementName(argv[0]->getValueAsCString()) : "running";
   if (datastore == nullptr)
   {
      session->lastError = L"Invalid datastore name";
      *result = vm->createValue();
      return 0;
   }

   pugi::xml_document request;
   pugi::xml_node op = request.append_child("get-config");
   op.append_child("source").append_child(datastore);
   if ((argc > 1) && argv[1]->isString())
   {
      if (!AppendNetconfFilter(op, argv[1]->getValueAsCString(), ((argc > 2) && argv[2]->isString()) ? argv[2]->getValueAsCString() : nullptr, session))
      {
         *result = vm->createValue();
         return 0;
      }
   }

   NETCONF_Response *response = ExecuteNetconfOperation(session, request);
   if (response != nullptr)
   {
      *result = CreateValueFromXmlNode(vm, response->getData());
      delete response;
   }
   else
   {
      *result = vm->createValue();
   }
   return 0;
}

/**
 * NETCONFSession::editConfig(config, [target], [defaultOperation]) method
 */
NXSL_METHOD_DEFINITION(NETCONFSession, editConfig)
{
   if ((argc < 1) || (argc > 3))
      return NXSL_ERR_INVALID_ARGUMENT_COUNT;
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;
   for(int i = 1; i < argc; i++)
      if (!argv[i]->isString() && !argv[i]->isNull())
         return NXSL_ERR_NOT_STRING;

   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());

   const char *target = ((argc > 1) && argv[1]->isString()) ? DatastoreElementName(argv[1]->getValueAsCString()) : "running";
   if (target == nullptr)
   {
      session->lastError = L"Invalid datastore name";
      *result = vm->createValue(false);
      return 0;
   }

   const char *defaultOperation = nullptr;
   if ((argc > 2) && argv[2]->isString())
   {
      const wchar_t *name = argv[2]->getValueAsCString();
      if (!wcsicmp(name, L"merge"))
         defaultOperation = "merge";
      else if (!wcsicmp(name, L"replace"))
         defaultOperation = "replace";
      else if (!wcsicmp(name, L"none"))
         defaultOperation = "none";
      if (defaultOperation == nullptr)
      {
         session->lastError = L"Invalid default operation";
         *result = vm->createValue(false);
         return 0;
      }
   }

   pugi::xml_document request;
   pugi::xml_node op = request.append_child("edit-config");
   op.append_child("target").append_child(target);
   if (defaultOperation != nullptr)
      op.append_child("default-operation").text().set(defaultOperation);

   char *utf8Config = UTF8StringFromWideString(argv[0]->getValueAsCString());
   bool validConfig = op.append_child("config").append_buffer(utf8Config, strlen(utf8Config));
   MemFree(utf8Config);
   if (!validConfig)
   {
      session->lastError = L"Invalid configuration document";
      *result = vm->createValue(false);
      return 0;
   }

   NETCONF_Response *response = ExecuteNetconfOperation(session, request);
   vm->writeAuditLog(AUDIT_OBJECTS, response != nullptr, session->node->getId(),
      L"NETCONF edit-config on datastore %hs of node %s executed by script", target, session->node->getName());
   *result = vm->createValue(response != nullptr);
   delete response;
   return 0;
}

/**
 * NETCONFSession::commit() method
 */
NXSL_METHOD_DEFINITION(NETCONFSession, commit)
{
   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());
   pugi::xml_document request;
   request.append_child("commit");
   NETCONF_Response *response = ExecuteNetconfOperation(session, request);
   vm->writeAuditLog(AUDIT_OBJECTS, response != nullptr, session->node->getId(), L"NETCONF commit on node %s executed by script", session->node->getName());
   *result = vm->createValue(response != nullptr);
   delete response;
   return 0;
}

/**
 * NETCONFSession::discardChanges() method
 */
NXSL_METHOD_DEFINITION(NETCONFSession, discardChanges)
{
   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());
   pugi::xml_document request;
   request.append_child("discard-changes");
   NETCONF_Response *response = ExecuteNetconfOperation(session, request);
   vm->writeAuditLog(AUDIT_OBJECTS, response != nullptr, session->node->getId(), L"NETCONF discard-changes on node %s executed by script", session->node->getName());
   *result = vm->createValue(response != nullptr);
   delete response;
   return 0;
}

/**
 * Check if RPC operation element is bound to NETCONF session state. Each NXSL call may be
 * executed on a different pooled session, so such operations cannot work reliably (a lock
 * taken on one session cannot be released from another, and an unconfirmed commit is
 * rolled back when its session is reused or closed).
 */
static bool IsSessionScopedOperation(const pugi::xml_node& op)
{
   const char *name = NETCONF_LocalName(op);
   if (!strcmp(name, "lock") || !strcmp(name, "unlock") || !strcmp(name, "kill-session") || !strcmp(name, "close-session"))
      return true;
   if (!strcmp(name, "commit") && NETCONF_FindChildByLocalName(op, "confirmed") && !NETCONF_FindChildByLocalName(op, "persist"))
      return true;
   return false;
}

/**
 * NETCONFSession::rpc(content) method. Content is the RPC operation element without
 * rpc envelope. Returns full rpc-reply document (even if it contains rpc-error) or
 * null on communication failure or if operation is bound to session state (lock, unlock,
 * kill-session, close-session, confirmed commit without persist).
 */
NXSL_METHOD_DEFINITION(NETCONFSession, rpc)
{
   if (!argv[0]->isString())
      return NXSL_ERR_NOT_STRING;

   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());

   char *content = UTF8StringFromWideString(argv[0]->getValueAsCString());
   pugi::xml_document validator;
   if (!validator.load_buffer(content, strlen(content)))
   {
      MemFree(content);
      session->lastError = L"Invalid RPC content";
      *result = vm->createValue();
      return 0;
   }

   const char *operation = nullptr;
   for(pugi::xml_node op = validator.first_child(); op; op = op.next_sibling())
   {
      if (op.type() != pugi::node_element)
         continue;
      if (operation == nullptr)
         operation = op.name();
      if (IsSessionScopedOperation(op))
      {
         MemFree(content);
         session->lastError = L"Session-scoped operations (lock, unlock, kill-session, close-session, non-persistent confirmed commit) are not supported";
         *result = vm->createValue();
         return 0;
      }
   }

   uint32_t agentRcc;
   char *reply = ExecuteNetconfRpc(*session->node, content, 0, &agentRcc);
   vm->writeAuditLog(AUDIT_OBJECTS, reply != nullptr, session->node->getId(), L"NETCONF RPC %hs on node %s executed by script",
      (operation != nullptr) ? operation : "", session->node->getName());
   MemFree(content);
   if (reply == nullptr)
   {
      session->lastError = AgentErrorCodeToText(agentRcc);
      *result = vm->createValue();
      return 0;
   }

   NETCONF_Response response;
   if (response.parse(reply, strlen(reply)) && !response.isSuccess())
      session->lastError = response.getErrorText();
   else
      session->lastError = L"";

   wchar_t *text = WideStringFromUTF8String(reply);
   MemFree(reply);
   *result = vm->createValue(text);
   MemFree(text);
   return 0;
}

/**
 * NXSL class NETCONFSession: constructor
 */
NXSL_NetconfSessionClass::NXSL_NetconfSessionClass() : NXSL_Class()
{
   setName(_T("NETCONFSession"));
   NXSL_REGISTER_METHOD(NETCONFSession, get, -1);
   NXSL_REGISTER_METHOD(NETCONFSession, getConfig, -1);
   NXSL_REGISTER_METHOD(NETCONFSession, editConfig, -1);
   NXSL_REGISTER_METHOD(NETCONFSession, commit, 0);
   NXSL_REGISTER_METHOD(NETCONFSession, discardChanges, 0);
   NXSL_REGISTER_METHOD(NETCONFSession, rpc, 1);
}

/**
 * NXSL class NETCONFSession: get attribute
 */
NXSL_Value *NXSL_NetconfSessionClass::getAttr(NXSL_Object *object, const NXSL_Identifier& attr)
{
   NXSL_Value *value = NXSL_Class::getAttr(object, attr);
   if (value != nullptr)
      return value;

   NXSL_VM *vm = object->vm();
   NetconfSessionData *session = static_cast<NetconfSessionData*>(object->getData());

   if (NXSL_COMPARE_ATTRIBUTE_NAME("lastErrorMessage"))
   {
      value = vm->createValue(session->lastError.cstr());
   }
   else if (NXSL_COMPARE_ATTRIBUTE_NAME("nodeId"))
   {
      value = vm->createValue(session->node->getId());
   }
   return value;
}

/**
 * NETCONFSession object destruction handler
 */
void NXSL_NetconfSessionClass::onObjectDelete(NXSL_Object *object)
{
   delete static_cast<NetconfSessionData*>(object->getData());
}

/**
 * Class objects
 */
NXSL_AccessPointClass g_nxslAccessPointClass;
NXSL_AIOperatorClass g_nxslAIOperatorClass;
NXSL_AlarmClass g_nxslAlarmClass;
NXSL_AlarmCommentClass g_nxslAlarmCommentClass;
NXSL_FindingClass g_nxslFindingClass;
NXSL_AssetClass g_nxslAssetClass;
NXSL_AssetPropertiesClass g_nxslAssetPropertiesClass;
NXSL_BusinessServiceClass g_nxslBusinessServiceClass;
NXSL_BusinessServiceCheckClass g_nxslBusinessServiceCheckClass;
NXSL_ChassisClass g_nxslChassisClass;
NXSL_CircuitClass g_nxslCircuitClass;
NXSL_ClientSessionClass g_nxslClientSessionClass;
NXSL_ClusterClass g_nxslClusterClass;
NXSL_CollectorClass g_nxslCollectorClass;
NXSL_ContainerClass g_nxslContainerClass;
NXSL_CoolingZoneClass g_nxslCoolingZoneClass;
NXSL_DataPointClass g_nxslDataPointClass;
NXSL_DciClass g_nxslDciClass;
NXSL_DCTargetClass g_nxslDCTargetClass;
NXSL_DeploymentPackageClass g_nxslDeploymentPackageClass;
NXSL_DowntimeInfoClass g_nxslDowntimeInfoClass;
NXSL_EventClass g_nxslEventClass;
NXSL_FirmwareClass g_nxslFirmwareClass;
NXSL_HardwareComponent g_nxslHardwareComponent;
NXSL_FacilityClass g_nxslFacilityClass;
NXSL_InterfaceClass g_nxslInterfaceClass;
NXSL_LinkDataSourceClass g_nxslLinkDataSourceClass;
NXSL_MaintenanceJournalRecordClass g_nxslMaintenanceJournalRecordClass;
NXSL_MobileDeviceClass g_nxslMobileDeviceClass;
NXSL_NetconfSessionClass g_nxslNetconfSessionClass;
NXSL_NetObjClass g_nxslNetObjClass;
NXSL_NetworkMapClass g_nxslNetworkMapClass;
NXSL_NetworkMapLinkClass g_nxslNetworkMapLinkClass;
NXSL_NetworkPathCheckResultClass g_nxslNetworkPathCheckResultClass;
NXSL_NetworkPathClass g_nxslNetworkPathClass;
NXSL_NetworkPathElementClass g_nxslNetworkPathElementClass;
NXSL_NodeClass g_nxslNodeClass;
NXSL_NodeDependencyClass g_nxslNodeDependencyClass;
NXSL_OSPFAreaClass g_nxslOSPFAreaClass;
NXSL_OSPFNeighborClass g_nxslOSPFNeighborClass;
NXSL_PowerDomainClass g_nxslPowerDomainClass;
NXSL_RackClass g_nxslRackClass;
NXSL_RoomClass g_nxslRoomClass;
NXSL_RadioInterfaceClass g_nxslRadioInterfaceClass;
NXSL_SensorClass g_nxslSensorClass;
NXSL_CloudDomainClass g_nxslCloudDomainClass;
NXSL_ResourceClass g_nxslResourceClass;
NXSL_TrafficObserverClass g_nxslTrafficObserverClass;
NXSL_ObservationPointClass g_nxslObservationPointClass;
NXSL_ServiceRootClass g_nxslServiceRootClass;
NXSL_SNMPTransportClass g_nxslSnmpTransportClass;
NXSL_SNMPVarBindClass g_nxslSnmpVarBindClass;
NXSL_SoftwarePackage g_nxslSoftwarePackage;
NXSL_SSHSessionClass g_nxslSSHSessionClass;
NXSL_SubnetClass g_nxslSubnetClass;
NXSL_TemplateClass g_nxslTemplateClass;
NXSL_TunnelClass g_nxslTunnelClass;
NXSL_UserDBObjectClass g_nxslUserDBObjectClass;
NXSL_UserClass g_nxslUserClass;
NXSL_UserGroupClass g_nxslUserGroupClass;
NXSL_VlanClass g_nxslVlanClass;
NXSL_WebServiceClass g_nxslWebServiceClass;
NXSL_WebServiceResponseClass g_nxslWebServiceResponseClass;
NXSL_WirelessDomainClass g_nxslWirelessDomainClass;
NXSL_WirelessStationClass g_nxslWirelessStationClass;
NXSL_DHCPLeaseClass g_nxslDHCPLeaseClass;
NXSL_DHCPScopeClass g_nxslDHCPScopeClass;
NXSL_ZoneClass g_nxslZoneClass;
