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
** File: netobj.cpp
**
**/

#include "nxcore.h"
#include <netxms-version.h>
#include <asset_management.h>
#include <nms_users.h>
#include <nxai.h>

/**
 * Class names
 */
static const WCHAR *s_classNameW[]=
   {
      L"Generic", L"Subnet", L"Node", L"Interface",
      L"Network", L"Container", L"Zone", L"ServiceRoot",
      L"Template", L"TemplateGroup", L"TemplateRoot",
      L"NetworkService", L"VPNConnector", L"Condition",
      L"Cluster", L"BusinessServiceProto", L"Asset",
      L"AssetGroup", L"AssetRoot", L"NetworkMapRoot",
      L"NetworkMapGroup", L"NetworkMap", L"DashboardRoot",
      L"Dashboard", L"DashboardTemplate", L"ReportGroup", L"Report",
      L"BusinessServiceRoot", L"BusinessService", L"Collector",
      L"Circuit", L"MobileDevice", L"Rack", L"AccessPoint",
      L"WirelessDomain", L"Chassis", L"DashboardGroup",
      L"Sensor", L"CloudDomain", L"Resource",
      L"TrafficObserver", L"ObservationPoint", L"Facility",
      L"PowerDomain", L"CoolingZone", L"Room"
   };
static const char *s_classNameA[]=
   {
      "Generic", "Subnet", "Node", "Interface",
      "Network", "Container", "Zone", "ServiceRoot",
      "Template", "TemplateGroup", "TemplateRoot",
      "NetworkService", "VPNConnector", "Condition",
      "Cluster", "BusinessServiceProto", "Asset",
      "AssetGroup", "AssetRoot", "NetworkMapRoot",
      "NetworkMapGroup", "NetworkMap", "DashboardRoot",
      "Dashboard", "DashboardTemplate", "ReportGroup", "Report",
      "BusinessServiceRoot", "BusinessService", "Collector",
      "Circuit", "MobileDevice", "Rack", "AccessPoint",
      "WirelessDomain", "Chassis", "DashboardGroup",
      "Sensor", "CloudDomain", "Resource",
      "TrafficObserver", "ObservationPoint", "Facility",
      "PowerDomain", "CoolingZone", "Room"
   };

/**
 * Default constructor
 */
NetObj::NetObj() : NObject(), m_mutexProperties(MutexType::FAST), m_dashboards(0, 8), m_urls(0, 8, Ownership::True), m_moduleDataLock(MutexType::FAST), m_mutexResponsibleUsers(MutexType::FAST), m_mutexPortStopList(MutexType::FAST)
{
   m_status = STATUS_UNKNOWN;
   m_savedStatus = STATUS_UNKNOWN;
   m_comments = nullptr;
   m_commentsSource = nullptr;
   m_modified = 0;
   m_saveFlags = 0;
   m_notificationHold = 0;
   m_isDeleted = false;
   m_isDeleteInitiated = false;
   m_isUnpublished = false;
   m_isHidden = false;
   m_maintenanceEventId = 0;
   m_maintenanceStartTime = 0;
   m_maintenanceInitiator = 0;
   m_maintenanceScheduled = false;
   m_inheritAccessRights = true;
   m_accessChangeSequence = 0;
   m_trustedObjects = nullptr;
   m_pollOutputWriter = nullptr;
   m_statusCalcAlg = SA_CALCULATE_DEFAULT;
   m_statusPropAlg = SA_PROPAGATE_DEFAULT;
   m_fixedStatus = STATUS_WARNING;
   m_statusShift = 0;
   m_statusSingleThreshold = 75;
   m_timestamp = 0;
   for(int i = 0; i < 4; i++)
   {
      m_statusTranslation[i] = i + 1;
      m_statusThresholds[i] = 80 - i * 20;
   }
   m_drilldownObjectId = 0;
   m_moduleData = nullptr;
   m_primaryZoneProxyId = 0;
   m_backupZoneProxyId = 0;
   m_state = 0;
   m_savedState = 0;
   m_stateBeforeMaintenance = 0;
   m_runtimeFlags = 0;
   m_flags = 0;
   m_responsibleUsers = nullptr;
   m_portStopList = nullptr;
   m_creationTime = 0;
   m_categoryId = 0;
   m_assetId = 0;
   m_asPollable = nullptr;
   m_asDelegate = nullptr;
}

/**
 * Destructor
 */
NetObj::~NetObj()
{
   if (!(g_flags & AF_SHUTDOWN))
      nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 7, _T("Called destructor for object %s [%u]"), m_name, m_id);
   delete m_trustedObjects;
   delete m_moduleData;
   delete m_responsibleUsers;
   delete m_portStopList;
}

/**
 * Get class name for this object
 */
const WCHAR *NetObj::getObjectClassNameW() const
{
   return getObjectClassNameW(getObjectClass());
}

/**
 * Get class name for this object
 */
const char *NetObj::getObjectClassNameA() const
{
   return getObjectClassNameA(getObjectClass());
}

/**
 * Get class name for given class ID
 */
const wchar_t *NetObj::getObjectClassNameW(int objectClass)
{
   return ((objectClass >= 0) && (objectClass < static_cast<int>(sizeof(s_classNameW) / sizeof(const wchar_t*)))) ? s_classNameW[objectClass] : L"Custom";
}

/**
 * Get class name for given class ID
 */
const char *NetObj::getObjectClassNameA(int objectClass)
{
   return ((objectClass >= 0) && (objectClass < static_cast<int>(sizeof(s_classNameA) / sizeof(const char*)))) ? s_classNameA[objectClass] : "Custom";
}

/**
 * Get object class ID by name
 */
int NetObj::getObjectClassByNameW(const wchar_t *name)
{
   if (name == nullptr)
      return OBJECT_GENERIC;
   for(int i = 0; i < static_cast<int>(sizeof(s_classNameW) / sizeof(const wchar_t*)); i++)
      if (!wcsicmp(name, s_classNameW[i]))
         return i;
   return OBJECT_GENERIC;
}

/**
 * Get object class ID by name
 */
int NetObj::getObjectClassByNameA(const char *name)
{
   if (name == nullptr)
      return OBJECT_GENERIC;
   for(int i = 0; i < static_cast<int>(sizeof(s_classNameA) / sizeof(const char*)); i++)
      if (!stricmp(name, s_classNameA[i]))
         return i;
   return OBJECT_GENERIC;
}

/**
 * Link two objects. Returns false and leaves no link behind if deletion of either object has started.
 */
bool NetObj::linkObjects(const shared_ptr<NetObj>& parent, const shared_ptr<NetObj>& child)
{
   child->addParentReference(parent);
   parent->addChildReference(child);

   // Checked after both references are added: deleteObject() sets the flag before its unlink loop takes the same
   // relation list locks, so either the flag is visible here or the loop runs later and removes the references
   if (child->isDeleteInitiated() || parent->isDeleteInitiated())
   {
      parent->deleteChildReference(child->m_id);
      child->deleteParentReference(parent->m_id);
      parent->markAsModified(MODIFY_RELATIONS);   // relations are saved from the parent side only, so its next save drops the transient link if syncer already saved it
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::linkObjects: link refused, object is being deleted (parent=%s [%u]; child=%s [%u])"),
            parent->m_name, parent->m_id, child->m_name, child->m_id);
      return false;
   }

   child->markAsModified(MODIFY_RELATIONS);
   parent->markAsModified(MODIFY_RELATIONS);
   child->clearInheritedAccessCache();
   child->notifyClientsOnAccessChange();
   nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 7, _T("NetObj::linkObjects: parent=%s [%u]; child=%s [%u]"), parent->m_name, parent->m_id, child->m_name, child->m_id);
   CALL_ALL_MODULES(pfOnObjectRelationChange, (*parent, *child, true));
   return true;
}

/**
 * Remove link between two objects
 */
void NetObj::unlinkObjects(NetObj *parent, NetObj *child)
{
   child->deleteParentReference(parent->m_id);
   parent->deleteChildReference(child->m_id);
   child->onParentRemove(*parent);
   child->markAsModified(MODIFY_RELATIONS);
   parent->markAsModified(MODIFY_RELATIONS);
   child->clearInheritedAccessCache();
   child->notifyClientsOnAccessChange();
   nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 7, _T("NetObj::unlinkObjects: parent=%s [%u]; child=%s [%u]"), parent->m_name, parent->m_id, child->m_name, child->m_id);
   CALL_ALL_MODULES(pfOnObjectRelationChange, (*parent, *child, false));
}

/**
 * Move object from one parent to another. Object is unlinked from old parent first, so that
 * inherited custom attributes of the old parent are removed before those of the new parent are
 * added. Client notifications on changes of moved object (including access change notification) are
 * held until object is linked to new parent, so clients never see it in the intermediate state without
 * that parent. Binding validity and access rights should be checked by caller. If new parent cannot be
 * linked (deletion of new parent or moved object has started), object is linked back to old parent and
 * false is returned.
 */
bool NetObj::moveObject(const shared_ptr<NetObj>& object, const shared_ptr<NetObj>& oldParent, const shared_ptr<NetObj>& newParent)
{
   InterlockedIncrement(&object->m_notificationHold);
   unlinkObjects(oldParent.get(), object.get());
   bool success = linkObjects(newParent, object);
   if (!success && !linkObjects(oldParent, object))
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 4, L"NetObj::moveObject: cannot link %s [%u] to new parent %s [%u] or back to old parent %s [%u]",
            object->m_name, object->m_id, newParent->m_name, newParent->m_id, oldParent->m_name, oldParent->m_id);
   }
   InterlockedDecrement(&object->m_notificationHold);

   // Access change notification queues moved object (and its subtree) unconditionally,
   // so it also covers any regular change notification held during the move
   object->notifyClientsOnAccessChange();
   return success;
}

/**
 * Called on child object after link to given parent was removed by unlinkObjects()
 */
void NetObj::onParentRemove(const NetObj& parent)
{
}

/**
 * Create object from database data
 */
bool NetObj::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   return false;     // Abstract objects cannot be loaded from database
}

/**
 * Post-load hook, can be used to link related objects after loading from database
 */
void NetObj::postLoad()
{
}

/**
 * Callback for saving custom attribute in database
 */
static EnumerationCallbackResult SaveAttributeCallback(const TCHAR *key, const CustomAttribute *value, DB_STATEMENT hStmt)
{
   if ((value->sourceObject != 0) && !(value->flags & CAF_REDEFINED)) // do not save inherited attributes
      return _CONTINUE;

   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, key, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, value->value, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, value->flags);
   return DBExecute(hStmt) ? _CONTINUE : _STOP;
}

/**
 * Save object to database
 */
bool NetObj::saveToDatabase(DB_HANDLE hdb)
{
   // Save custom attributes
   bool success = true;
   if (m_saveFlags & MODIFY_CUSTOM_ATTRIBUTES)
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM object_custom_attributes WHERE object_id=?"));
      if (success)
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO object_custom_attributes (object_id,attr_name,attr_value,flags) VALUES (?,?,?,?)"), true);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            success = (forEachCustomAttribute(SaveAttributeCallback, hStmt) == _CONTINUE);
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
   }

   if (success)
      success = saveACLToDB(hdb);

   if (success && (m_saveFlags & MODIFY_POLL_TIMES) && isPollable())
   {
      success = getAsPollable()->saveToDatabase(hdb);
   }

   // Save responsible users
   if (success && (m_saveFlags & MODIFY_RESPONSIBLE_USERS))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM responsible_users WHERE object_id=?"));
      lockResponsibleUsersList();
      if (success && (m_responsibleUsers != nullptr) && !m_responsibleUsers->isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO responsible_users (object_id,user_id,tag) VALUES (?,?,?)"), m_responsibleUsers->size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_responsibleUsers->size()) && success; i++)
            {
               ResponsibleUser *r = m_responsibleUsers->get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, r->userId);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, r->tag, DB_BIND_STATIC);
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockResponsibleUsersList();
   }

   // Save port stop list
   if (success && (m_saveFlags & MODIFY_PORT_STOP_LIST))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM port_stop_list WHERE object_id=?"));
      lockPortStopList();
      if (success && (m_portStopList != nullptr))
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO port_stop_list (object_id,id,port,protocol) VALUES (?,?,?,?)"), m_portStopList->size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for (int i = 0; (i < m_portStopList->size()) && success; i++)
            {
               PortStopEntry *e = m_portStopList->get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
               DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, e->port);
               char protocol[2];
               protocol[0] = e->protocol;
               protocol[1] = 0;
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, protocol, DB_BIND_STATIC);
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockPortStopList();
   }

   if (success && (m_saveFlags & MODIFY_COMMON_PROPERTIES))
   {
      static const TCHAR *columns[] = {
         _T("name"), _T("status"), _T("is_deleted"), _T("inherit_access_rights"), _T("last_modified"), _T("status_calc_alg"),
         _T("status_prop_alg"), _T("status_fixed_val"), _T("status_shift"), _T("status_translation"), _T("status_single_threshold"),
         _T("status_thresholds"), _T("comments"), _T("location_type"), _T("latitude"), _T("longitude"),
         _T("location_accuracy"), _T("location_timestamp"), _T("guid"), _T("map_image"), _T("drilldown_object_id"), _T("country"),
         _T("region"), _T("city"), _T("district"), _T("street_address"), _T("postcode"), _T("maint_event_id"),
         _T("state_before_maint"), _T("state"), _T("flags"), _T("creation_time"), _T("maint_initiator"), _T("alias"),
         _T("name_on_map"), _T("category"), _T("comments_source"), _T("asset_id"), _T("is_hidden"), _T("ai_hint"), nullptr
      };

      DB_STATEMENT hStmt = DBPrepareMerge(hdb, _T("object_properties"), _T("object_id"), m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();

         wchar_t szTranslation[16], szThresholds[16], lat[32], lon[32];
         for(int i = 0, j = 0; i < 4; i++, j += 2)
         {
            _sntprintf(&szTranslation[j], 16 - j, _T("%02X"), (BYTE)m_statusTranslation[i]);
            _sntprintf(&szThresholds[j], 16 - j, _T("%02X"), (BYTE)m_statusThresholds[i]);
         }
         _sntprintf(lat, 32, _T("%f"), m_geoLocation.getLatitude());
         _sntprintf(lon, 32, _T("%f"), m_geoLocation.getLongitude());

         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_status);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, (m_isDeleted ? 1 : 0));
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, (m_inheritAccessRights ? 1 : 0));
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_timestamp));
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_statusCalcAlg);
         DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_statusPropAlg);
         DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, m_fixedStatus);
         DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, m_statusShift);
         DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, szTranslation, DB_BIND_STATIC);
         DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, m_statusSingleThreshold);
         DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, szThresholds, DB_BIND_STATIC);
         DBBind(hStmt, 13, DB_SQLTYPE_VARCHAR, m_comments, DB_BIND_STATIC);
         DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, m_geoLocation.getType());
         DBBind(hStmt, 15, DB_SQLTYPE_VARCHAR, lat, DB_BIND_STATIC);
         DBBind(hStmt, 16, DB_SQLTYPE_VARCHAR, lon, DB_BIND_STATIC);
         DBBind(hStmt, 17, DB_SQLTYPE_INTEGER, m_geoLocation.getAccuracy());
         DBBind(hStmt, 18, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_geoLocation.getTimestamp()));
         DBBind(hStmt, 19, DB_SQLTYPE_VARCHAR, m_guid);
         DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, m_mapImage);
         DBBind(hStmt, 21, DB_SQLTYPE_INTEGER, m_drilldownObjectId);
         DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, m_postalAddress.getCountry(), DB_BIND_STATIC);
         DBBind(hStmt, 23, DB_SQLTYPE_VARCHAR, m_postalAddress.getRegion(), DB_BIND_STATIC);
         DBBind(hStmt, 24, DB_SQLTYPE_VARCHAR, m_postalAddress.getCity(), DB_BIND_STATIC);
         DBBind(hStmt, 25, DB_SQLTYPE_VARCHAR, m_postalAddress.getDistrict(), DB_BIND_STATIC);
         DBBind(hStmt, 26, DB_SQLTYPE_VARCHAR, m_postalAddress.getStreetAddress(), DB_BIND_STATIC);
         DBBind(hStmt, 27, DB_SQLTYPE_VARCHAR, m_postalAddress.getPostCode(), DB_BIND_STATIC);
         DBBind(hStmt, 28, DB_SQLTYPE_BIGINT, m_maintenanceEventId);
         DBBind(hStmt, 29, DB_SQLTYPE_INTEGER, m_stateBeforeMaintenance);
         DBBind(hStmt, 30, DB_SQLTYPE_INTEGER, m_state);
         DBBind(hStmt, 31, DB_SQLTYPE_INTEGER, m_flags);
         DBBind(hStmt, 32, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_creationTime));
         DBBind(hStmt, 33, DB_SQLTYPE_INTEGER, m_maintenanceInitiator);
         DBBind(hStmt, 34, DB_SQLTYPE_VARCHAR, m_alias, DB_BIND_STATIC);
         DBBind(hStmt, 35, DB_SQLTYPE_VARCHAR, m_nameOnMap, DB_BIND_STATIC);
         DBBind(hStmt, 36, DB_SQLTYPE_INTEGER, m_categoryId);
         DBBind(hStmt, 37, DB_SQLTYPE_TEXT, m_commentsSource, DB_BIND_STATIC);
         DBBind(hStmt, 38, DB_SQLTYPE_INTEGER, m_assetId);
         DBBind(hStmt, 39, DB_SQLTYPE_INTEGER, (m_isHidden ? 1 : 0));
         DBBind(hStmt, 40, DB_SQLTYPE_VARCHAR, m_aiHint, DB_BIND_STATIC, 2000);
         DBBind(hStmt, 41, DB_SQLTYPE_INTEGER, m_id);

         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
         if (success)
         {
            m_savedStatus = m_status;
            m_savedState = m_state;
         }
         unlockProperties();
      }
      else
      {
         success = false;
      }
   }

   // Save dashboard associations
   if (success && (m_saveFlags & MODIFY_DASHBOARD_LIST))
   {
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM dashboard_associations WHERE object_id=?"));
      if (success && !m_dashboards.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO dashboard_associations (object_id,dashboard_id) VALUES (?,?)"), true);
         if (hStmt != nullptr)
         {
            lockProperties();
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_dashboards.size()) && success; i++)
            {
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_dashboards.get(i));
               success = DBExecute(hStmt);
            }
            unlockProperties();
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
   }

   // Save URL associations
   if (success && (m_saveFlags & MODIFY_OBJECT_URLS))
   {
      success = ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM object_urls WHERE object_id=?");
      if (success && !m_urls.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO object_urls (object_id,url_id,url,description) VALUES (?,?,?,?)", true);
         if (hStmt != nullptr)
         {
            lockProperties();
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_urls.size()) && success; i++)
            {
               const ObjectUrl *url = m_urls.get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, url->getId());
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, url->getUrl(), DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, url->getDescription(), DB_BIND_STATIC);
               success = DBExecute(hStmt);
            }
            unlockProperties();
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
   }

   if (success)
      success = saveTrustedObjects(hdb);

   if (success)
      success = saveModuleData(hdb);

   return success;
}

/**
 * Save module data to database
 */
bool NetObj::saveModuleData(DB_HANDLE hdb)
{
   if (!(m_saveFlags & MODIFY_MODULE_DATA))
      return true;

   bool success = true;
   m_moduleDataLock.lock();
   if (m_moduleData != nullptr)
   {
      success = (m_moduleData->forEach(
         [hdb, this] (const TCHAR *key, ModuleData *value) -> EnumerationCallbackResult
         {
            return value->saveToDatabase(hdb, m_id) ? _CONTINUE : _STOP;
         }) == _CONTINUE);
   }
   m_moduleDataLock.unlock();
   return success;
}

/**
 * Save runtime data to database. Called only on server shutdown to save
 * less important but frequently changing runtime data when it is not feasible
 * to mark object as modified on each change of such data.
 */
bool NetObj::saveRuntimeData(DB_HANDLE hdb)
{
   bool success;
   if ((m_status != m_savedStatus) || (m_state != m_savedState))
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE object_properties SET status=?,state=? WHERE object_id=?");
      if (hStmt == nullptr)
         return false;

      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_status);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_state);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_id);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);

      if (success)
      {
         m_savedStatus = m_status;
         m_savedState = m_state;
      }
   }
   else
   {
      success = true;
   }

   // Save module runtime data
   m_moduleDataLock.lock();
   if (success && (m_moduleData != nullptr))
   {
      std::pair<uint32_t, DB_HANDLE> context(m_id, hdb);
      success = (m_moduleData->forEach(
         [hdb, this] (const TCHAR *key, ModuleData *value) -> EnumerationCallbackResult
         {
            return value->saveRuntimeData(hdb, m_id) ? _CONTINUE : _STOP;
         }) == _CONTINUE);
   }
   m_moduleDataLock.unlock();

   return success;
}

/**
 * Delete object from database
 */
bool NetObj::deleteFromDatabase(DB_HANDLE hdb)
{
   // Delete ACL
   bool success = executeQueryOnObject(hdb, _T("DELETE FROM acl WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM object_properties WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM object_custom_attributes WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM object_urls WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM trusted_objects WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM port_stop_list WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM dashboard_associations WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM object_access_snapshot WHERE object_id=?"));
   if (success)
      success = DeleteAIMemoryForScope(hdb, AIMemoryScope::OBJECT, m_id);

   // Delete events
   bool isEventSource = IsEventSource(getObjectClass());
   if (success && isEventSource && (g_dbSyntax != DB_SYNTAX_TSDB) && ConfigReadBoolean(_T("Events.DeleteEventsOfDeletedObject"), true))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM event_log WHERE event_source=?"));
   }

   // Delete alarms
   if (success && isEventSource && ConfigReadBoolean(_T("Alarms.DeleteAlarmsOfDeletedObject"), true))
      success = DeleteObjectAlarms(m_id, hdb);

   if (success && isGeoLocationHistoryTableExists(hdb))
   {
      TCHAR query[256];
      _sntprintf(query, 256, _T("DROP TABLE gps_history_%u"), m_id);
      success = DBQuery(hdb, query);
   }

   // Delete module data
   if (success && (m_moduleData != nullptr))
   {
      std::pair<uint32_t, DB_HANDLE> context(m_id, hdb);
      success = (m_moduleData->forEach(
         [hdb, this] (const TCHAR *key, ModuleData *value) -> EnumerationCallbackResult
         {
            return value->deleteFromDatabase(hdb, m_id) ? _CONTINUE : _STOP;
         }) == _CONTINUE);
   }

   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM responsible_users WHERE object_id=?"));

   if (success && isPollable())
      success = executeQueryOnObject(hdb, _T("DELETE FROM pollable_objects WHERE id=?"));

   if (success && (g_dbSyntax != DB_SYNTAX_TSDB))
      success = executeQueryOnObject(hdb, _T("DELETE FROM maintenance_journal WHERE object_id=?"));

   if (success && isEventSource)
      success = executeQueryOnObject(hdb, _T("DELETE FROM active_downtimes WHERE object_id=?"));

   if (success && isEventSource)
      success = executeQueryOnObject(hdb, _T("DELETE FROM downtime_log WHERE object_id=?"));

   return success;
}

/**
 * Load common object properties from database
 */
bool NetObj::loadCommonProperties(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, bool ignoreEmptyResults)
{
   bool success = false;

   // Load access options
   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_COMMON_PROPERTIES,
                                  _T("SELECT name,status,is_deleted,inherit_access_rights,last_modified,status_calc_alg,")
                                  _T("status_prop_alg,status_fixed_val,status_shift,status_translation,status_single_threshold,")
                                  _T("status_thresholds,comments,location_type,latitude,longitude,location_accuracy,")
                                  _T("location_timestamp,guid,map_image,drilldown_object_id,country,region,city,district,street_address,")
                                  _T("postcode,maint_event_id,state_before_maint,maint_initiator,state,flags,creation_time,alias,")
                                  _T("name_on_map,category,comments_source,asset_id,is_hidden,ai_hint FROM object_properties WHERE object_id=?"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
			if (DBGetNumRows(hResult) > 0)
			{
				DBGetField(hResult, 0, 0, m_name, MAX_OBJECT_NAME);
				m_status = m_savedStatus = DBGetFieldLong(hResult, 0, 1);
				m_isDeleted = DBGetFieldLong(hResult, 0, 2) ? true : false;
				m_inheritAccessRights = DBGetFieldLong(hResult, 0, 3) ? true : false;
				m_timestamp = (time_t)DBGetFieldULong(hResult, 0, 4);
				m_statusCalcAlg = DBGetFieldLong(hResult, 0, 5);
				m_statusPropAlg = DBGetFieldLong(hResult, 0, 6);
				m_fixedStatus = DBGetFieldLong(hResult, 0, 7);
				m_statusShift = DBGetFieldLong(hResult, 0, 8);
				DBGetFieldByteArray(hResult, 0, 9, m_statusTranslation, 4, STATUS_WARNING);
				m_statusSingleThreshold = DBGetFieldLong(hResult, 0, 10);
            DBGetFieldByteArray(hResult, 0, 11, m_statusThresholds, 4, 50);
            m_comments = DBGetFieldAsSharedString(hResult, 0, 12);

            int locType = DBGetFieldLong(hResult, 0, 13);
            if (locType != GL_UNSET)
				{
					TCHAR lat[32], lon[32];

					DBGetField(hResult, 0, 14, lat, 32);
					DBGetField(hResult, 0, 15, lon, 32);
					m_geoLocation = GeoLocation(locType, lat, lon, DBGetFieldLong(hResult, 0, 16), DBGetFieldULong(hResult, 0, 17));
				}
				else
				{
					m_geoLocation = GeoLocation();
				}

				m_guid = DBGetFieldGUID(hResult, 0, 18);
				m_mapImage = DBGetFieldGUID(hResult, 0, 19);
				m_drilldownObjectId = DBGetFieldULong(hResult, 0, 20);

            wchar_t buffer[256];
            m_postalAddress.setCountry(DBGetField(hResult, 0, 21, buffer, 64));
            m_postalAddress.setRegion(DBGetField(hResult, 0, 22, buffer, 64));
            m_postalAddress.setCity(DBGetField(hResult, 0, 23, buffer, 64));
            m_postalAddress.setDistrict(DBGetField(hResult, 0, 24, buffer, 64));
            m_postalAddress.setStreetAddress(DBGetField(hResult, 0, 25, buffer, 256));
            m_postalAddress.setPostCode(DBGetField(hResult, 0, 26, buffer, 32));

            m_maintenanceEventId = DBGetFieldUInt64(hResult, 0, 27);
            m_stateBeforeMaintenance = DBGetFieldULong(hResult, 0, 28);
            m_maintenanceInitiator = DBGetFieldULong(hResult, 0, 29);

            m_state = m_savedState = DBGetFieldULong(hResult, 0, 30);
            m_runtimeFlags = 0;
            m_flags = DBGetFieldULong(hResult, 0, 31);
            m_creationTime = static_cast<time_t>(DBGetFieldULong(hResult, 0, 32));
            m_alias = DBGetFieldAsSharedString(hResult, 0, 33);
            m_nameOnMap = DBGetFieldAsSharedString(hResult, 0, 34);
            m_categoryId = DBGetFieldULong(hResult, 0, 35);
            m_commentsSource = DBGetFieldAsSharedString(hResult, 0, 36);
            m_assetId = DBGetFieldULong(hResult, 0, 37);
            m_isHidden = DBGetFieldLong(hResult, 0, 38) ? true : false;
            m_aiHint = DBGetFieldAsSharedString(hResult, 0, 39);
            success = true;
         }
			else if (ignoreEmptyResults)
			{
			   // Mark object as modified so common properties are saved
            InterlockedOr(&m_modified, MODIFY_COMMON_PROPERTIES);
            m_timestamp = time(nullptr);
			   success = true;
			}
         DBFreeResult(hResult);
      }
   }

   // Load custom attributes
   if (success)
   {
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_CUSTOM_ATTRIBUTES, _T("SELECT attr_name,attr_value,flags FROM object_custom_attributes WHERE object_id=?"));
		if (hStmt != nullptr)
		{
			DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
			DB_RESULT hResult = DBSelectPrepared(hStmt);
			if (hResult != nullptr)
			{
			   setCustomAttributesFromDatabase(hResult);
				DBFreeResult(hResult);
			}
			else
			{
				success = false;
			}
		}
		else
		{
			success = false;
		}
   }

   // Load associated dashboards
   if (success)
   {
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_DASHBOARD_ASSOCIATIONS, _T("SELECT dashboard_id FROM dashboard_associations WHERE object_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               m_dashboards.add(DBGetFieldULong(hResult, i, 0));
            }
            DBFreeResult(hResult);
         }
         else
         {
            success = false;
         }
      }
      else
      {
         success = false;
      }
   }

   // Load associated URLs
   if (success)
   {
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_OBJECT_URLS, _T("SELECT url_id,url,description FROM object_urls WHERE object_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               m_urls.add(new ObjectUrl(hResult, i));
            }
            DBFreeResult(hResult);
         }
         else
         {
            success = false;
         }
      }
      else
      {
         success = false;
      }
   }

	if (success)
		success = loadTrustedObjects(hdb);

	if (success)
	{
      success = false;
	   hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_RESPONSIBLE_USERS, _T("SELECT user_id,tag FROM responsible_users WHERE object_id=?"));
	   if (hStmt != nullptr)
	   {
	      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
	      DB_RESULT hResult = DBSelectPrepared(hStmt);
	      if (hResult != nullptr)
	      {
	         success = true;
	         int numRows = DBGetNumRows(hResult);
	         if (numRows > 0)
	         {
	            m_responsibleUsers = new StructArray<ResponsibleUser>(numRows, 16);
               for(int i = 0; i < numRows; i++)
               {
                  ResponsibleUser *r = m_responsibleUsers->addPlaceholder();
                  r->userId = DBGetFieldULong(hResult, i, 0);
                  DBGetField(hResult, i, 1, r->tag, MAX_RESPONSIBLE_USER_TAG_LEN);
               }
	         }
	         DBFreeResult(hResult);
	      }
	   }
	}

   if (success)
      success = loadPortStopListFromDB(hdb, preparedStatements);

	if (!success)
		nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_OBJECT_INIT, _T("NetObj::loadCommonProperties() failed for %s object %s [%u]"), getObjectClassName(), m_name, m_id);

   return success;
}

/**
 * Method called on custom attribute change
 */
void NetObj::onCustomAttributeChange(const TCHAR *name, const TCHAR *value)
{
   if (value != nullptr)
      nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 7, _T("Object \"%s\" [%u] custom attribute \"%s\" changed to \"%s\""), m_name, m_id, name, value);
   else
      nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 7, _T("Object \"%s\" [%u] custom attribute \"%s\" deleted"), m_name, m_id, name);
   setModified(MODIFY_CUSTOM_ATTRIBUTES, (name[0] != L'$') || IsInternalCustomAttribute(name));
   CALL_ALL_MODULES(pfOnCustomAttributeChange, (*this, name));
}

/**
 * Prepare object for deletion - remove all references, etc.
 *
 * @param initiator pointer to parent object which causes recursive deletion or NULL
 */
void NetObj::deleteObject(NetObj *initiator, SharedObjectArray<NetObj> *accumulatedDeletions)
{
   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("Deleting object %d [%s]"), m_id, m_name);

	// Prevent object change propagation until it's marked as deleted
	// (to prevent the object's incorrect appearance in GUI). linkObjects() relies on the flag
	// being set before the relation lists are cleared below.
	lockProperties();
	if (m_isDeleteInitiated)
	{
	   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("Attempt to call NetObj::deleteObject() multiple times for object %d [%s]"), m_id, m_name);
	   unlockProperties();
	   return;
	}
	m_isDeleteInitiated = true;
   m_isUnpublished = true;
	unlockProperties();

   // Top-level call creates the accumulator for batching onObjectDelete notifications
   bool isTopLevel = (accumulatedDeletions == nullptr);
   SharedObjectArray<NetObj> localDeletions;
   if (isTopLevel)
      accumulatedDeletions = &localDeletions;

	// Notify modules about object deletion
   CALL_ALL_MODULES(pfPreObjectDelete, (this));

   prepareForDeletion();

   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 5, _T("NetObj::deleteObject(): deleting object %d from indexes"), m_id);
   NetObjDeleteFromIndexes(*this);

   // Delete references to this object from child objects
   nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::deleteObject(): clearing child list for object %d"), m_id);
   SharedObjectArray<NetObj> *deleteList = nullptr;
   SharedObjectArray<NetObj> *detachList = nullptr;
   writeLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      shared_ptr<NetObj> o = getChildList().getShared(i);
      if (o->getParentCount() == 1)
      {
         // last parent, delete object
         if (deleteList == nullptr)
            deleteList = new SharedObjectArray<NetObj>();
			deleteList->add(o);
      }
      else
      {
         if (detachList == nullptr)
            detachList = new SharedObjectArray<NetObj>();
         detachList->add(o);
      }
   }
   clearChildList();
   unlockChildList();

   if (detachList != nullptr)
   {
      for(int i = 0; i < detachList->size(); i++)
      {
         NetObj *obj = detachList->get(i);
         nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::deleteObject(): calling deleteParentReference() on %s [%u]"), obj->getName(), obj->getId());
         obj->deleteParentReference(m_id);
         obj->markAsModified(MODIFY_RELATIONS);
      }
      delete detachList;
   }

   // Remove references to this object from parent objects. Parent list is not locked while parents are updated,
   // because other threads can lock child list of a parent first and then parent list of its child.
   nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::deleteObject(): clearing parent list for object %s [%u]"), m_name, m_id);
   SharedObjectArray<NetObj> *recalcList = nullptr;
   writeLockParentList();
   SharedObjectArray<NetObj> parents(getParentList());
   clearParentList();
   unlockParentList();
   for(const shared_ptr<NetObj>& o : parents)
   {
      // If parent is deletion initiator then this object already
      // removed from parent's child list
      if (o.get() != initiator)
      {
         o->deleteChildReference(m_id);
         o->markAsModified(MODIFY_RELATIONS);
         if ((o->getObjectClass() == OBJECT_SUBNET) && (g_flags & AF_DELETE_EMPTY_SUBNETS) && (o->getChildCount() == 0))
         {
            if (deleteList == nullptr)
               deleteList = new SharedObjectArray<NetObj>();
            deleteList->add(o);
         }
         else
         {
            if (recalcList == nullptr)
               recalcList = new SharedObjectArray<NetObj>();
            recalcList->add(o);
         }
      }
   }

   // Delete orphaned child objects and empty subnets
   if (deleteList != nullptr)
   {
      for(int i = 0; i < deleteList->size(); i++)
      {
         NetObj *obj = deleteList->get(i);
         nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::deleteObject(): calling deleteObject() on %s [%d]"), obj->getName(), obj->getId());
         obj->deleteObject(this, accumulatedDeletions);
      }
      delete deleteList;
   }

   // Recalculate statuses of parent objects
   if (recalcList != nullptr)
   {
      for(int i = 0; i < recalcList->size(); i++)
      {
         recalcList->get(i)->calculateCompoundStatus();
      }
      delete recalcList;
   }

   DeleteScheduledTasksByObjectId(m_id);

   lockProperties();
   m_isUnpublished = false;
   m_isDeleted = true;
   setModified(MODIFY_ALL);
   unlockProperties();

   // Add this object to accumulated list for batched notification
   accumulatedDeletions->add(self());

	nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("Object [%u] deleted successfully"), m_id);

   // Top-level call does a single forEach pass notifying about all deletions
   if (isTopLevel)
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 5, _T("NetObj::deleteObject(%s [%u]): sending batched onObjectDelete notifications for %d objects"), m_name, m_id, accumulatedDeletions->size());
      g_idxObjectById.forEach(
         [accumulatedDeletions] (NetObj *object) -> EnumerationCallbackResult
         {
            if (!object->isDeleted())
            {
               for(int i = 0; i < accumulatedDeletions->size(); i++)
               {
                  NetObj *deleted = accumulatedDeletions->get(i);
                  if (object->getId() != deleted->getId())
                     object->onObjectDelete(*deleted);
               }
            }
            return _CONTINUE;
         }
      );
   }
}

/**
 * Default handler for object deletion notification
 */
void NetObj::onObjectDelete(const NetObj& object)
{
   lockProperties();
   if (m_trustedObjects != nullptr)
   {
      int index = m_trustedObjects->indexOf(object.getId());
      if (index != -1)
      {
         nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 5, _T("NetObj::onObjectDelete(%s [%u]): deleted object %s [%u] was listed as trusted object"), m_name, m_id, object.getName(), object.getId());
         m_trustedObjects->remove(index);
         if (m_trustedObjects->isEmpty())
         {
            delete_and_null(m_trustedObjects);
         }
         setModified(MODIFY_COMMON_PROPERTIES);
      }
   }

   int index = m_dashboards.indexOf(object.getId());
   if (index != -1)
   {
      m_dashboards.remove(index);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("NetObj::onObjectDelete(%s [%u]): deleted dashboard %s [%u] was listed as object's dashboard"), m_name, m_id, object.getName(), object.getId());
      setModified(MODIFY_DASHBOARD_LIST);
   }

   if (m_drilldownObjectId == object.getId())
   {
      m_drilldownObjectId = 0;
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("NetObj::onObjectDelete(%s [%u]): deleted object %s [%u] was used as drill down object"), m_name, m_id, object.getName(), object.getId());
      setModified(MODIFY_COMMON_PROPERTIES);
   }

   unlockProperties();
}

/**
 * Destroy partially loaded object
 */
void NetObj::destroy()
{
   // Delete references to this object from child objects
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *o = getChildList().get(i);
      o->deleteParentReference(m_id);
      if (o->getParentCount() == 0)
      {
         // last parent, delete object
         o->destroy();
      }
   }

   // Remove references to this object from parent objects
   for(int i = 0; i < getParentList().size(); i++)
   {
      getParentList().get(i)->deleteChildReference(m_id);
   }
}

/**
 * Detach object from the object graph (cluster standby journal apply): remove
 * all parent and child references in both directions, without any of the
 * database, event or notification side effects of deleteObject() - on the
 * standby those effects already happened on the active node and every object
 * they mutated arrives through its own journal entry. Caller is responsible
 * for removing the object from indexes.
 */
void NetObj::detachForClusterSync(bool markDeleted)
{
   // Relation lists are not locked while related objects are updated (same as in deleteObject())
   writeLockChildList();
   SharedObjectArray<NetObj> children(getChildList());
   clearChildList();
   unlockChildList();
   for(const shared_ptr<NetObj>& child : children)
      child->deleteParentReference(m_id);

   writeLockParentList();
   SharedObjectArray<NetObj> parents(getParentList());
   clearParentList();
   unlockParentList();
   for(const shared_ptr<NetObj>& parent : parents)
      parent->deleteChildReference(m_id);

   if (markDeleted)
   {
      lockProperties();
      m_isDeleted = true;
      unlockProperties();
   }
}

/**
 * Refresh common object data from the database in place (cluster standby
 * journal apply for built-in root objects, which cannot be replaced by a
 * fresh instance because they are referenced through global pointers).
 * Custom attributes are reconciled through the setter/deleter API so
 * inheritable attribute changes propagate to linked child objects; access
 * list is rebuilt and the inherited access cache of the whole subtree is
 * invalidated.
 */
bool NetObj::resyncCommonDataForClusterSync(DB_HANDLE hdb, DB_STATEMENT *preparedStatements)
{
   // Reconcile custom attributes (roots have no parents, so every attribute
   // in memory is the object's own)
   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_CUSTOM_ATTRIBUTES,
         _T("SELECT attr_name,attr_value,flags FROM object_custom_attributes WHERE object_id=?"));
   if (hStmt == nullptr)
      return false;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;

   StringMap databaseValues;
   StringList deletedAttributes;
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      wchar_t *name = DBGetField(hResult, i, 0, nullptr, 0);
      if (name != nullptr)
         databaseValues.setPreallocated(name, DBGetField(hResult, i, 1, nullptr, 0));
   }
   forEachCustomAttribute(
      [&databaseValues, &deletedAttributes] (const TCHAR *name, const CustomAttribute *attribute) -> EnumerationCallbackResult
      {
         if (!databaseValues.contains(name))
            deletedAttributes.add(name);
         return _CONTINUE;
      });
   for(int i = 0; i < deletedAttributes.size(); i++)
      deleteCustomAttribute(deletedAttributes.get(i));
   for(int i = 0; i < count; i++)
   {
      wchar_t name[128];
      DBGetField(hResult, i, 0, name, 128);
      wchar_t *value = DBGetField(hResult, i, 1, nullptr, 0);
      uint32_t flags = DBGetFieldULong(hResult, i, 2);
      setCustomAttribute(name, SharedString(CHECK_NULL_EX(value)), (flags & CAF_INHERITABLE) ? StateChange::SET : StateChange::CLEAR);
      MemFree(value);
   }
   DBFreeResult(hResult);

   // Reset list-valued members that loadCommonProperties() appends to
   lockProperties();
   m_dashboards.clear();
   m_urls.clear();
   delete m_responsibleUsers;
   m_responsibleUsers = nullptr;
   delete m_trustedObjects;
   m_trustedObjects = nullptr;
   delete m_portStopList;
   m_portStopList = nullptr;
   unlockProperties();

   if (!loadCommonProperties(hdb, preparedStatements, true))
      return false;

   // Rebuild access list and drop cached inherited rights in the subtree
   m_accessList.deleteAll();
   if (!loadACLFromDB(hdb, preparedStatements))
      return false;
   clearInheritedAccessCache();
   return true;
}

/**
 * Get most critical additional status from any object specific function or component. Default implementation always return STATUS_UNKNOWN.
 */
int NetObj::getAdditionalMostCriticalStatus(StringBuffer *explanation)
{
   return STATUS_UNKNOWN;
}

/**
 * Status name for JSON output
 */
static const char *StatusName(int status)
{
   switch(status)
   {
      case STATUS_NORMAL: return "Normal";
      case STATUS_WARNING: return "Warning";
      case STATUS_MINOR: return "Minor";
      case STATUS_MAJOR: return "Major";
      case STATUS_CRITICAL: return "Critical";
      case STATUS_UNKNOWN: return "Unknown";
      case STATUS_UNMANAGED: return "Unmanaged";
      default: return "Unknown";
   }
}

/**
 * Status propagation description for JSON output
 */
static const char *PropagationDescription(int propAlg, int fixedStatus, int shift, int *translation, char *buffer, size_t bufferSize)
{
   switch(propAlg)
   {
      case SA_PROPAGATE_DEFAULT:
         return "Default";
      case SA_PROPAGATE_UNCHANGED:
         return "Unchanged";
      case SA_PROPAGATE_FIXED:
         snprintf(buffer, bufferSize, "Fixed to %s", StatusName(fixedStatus));
         return buffer;
      case SA_PROPAGATE_RELATIVE:
         snprintf(buffer, bufferSize, "Relative (shift %+d)", shift);
         return buffer;
      case SA_PROPAGATE_TRANSLATED:
         snprintf(buffer, bufferSize, "Translated (%s/%s/%s/%s)",
            StatusName(translation[0]), StatusName(translation[1]),
            StatusName(translation[2]), StatusName(translation[3]));
         return buffer;
      default:
         return "Unknown";
   }
}

/**
 * Build JSON explanation of how this object's status was calculated.
 * Returns caller-owned json_t*.
 */
json_t *NetObj::buildStatusExplanation()
{
   char propBuffer[256];
   json_t *root = json_object();
   json_object_set_new(root, "objectId", json_integer(m_id));
   json_object_set_new(root, "objectName", json_string_t(m_name));
   json_object_set_new(root, "status", json_integer(m_status));
   json_object_set_new(root, "statusText", json_string(StatusName(m_status)));

   if (m_status == STATUS_UNMANAGED)
   {
      json_object_set_new(root, "unmanaged", json_true());
      return root;
   }

   // Resolve status calculation algorithm (same logic as calculateCompoundStatus)
   int iStatusAlg, nSingleThreshold, *pnThresholds, nThresholds[4];
   lockProperties();
   if (m_statusCalcAlg == SA_CALCULATE_DEFAULT)
   {
      iStatusAlg = GetDefaultStatusCalculation(&nSingleThreshold, &pnThresholds);
   }
   else
   {
      iStatusAlg = m_statusCalcAlg;
      nSingleThreshold = m_statusSingleThreshold;
      pnThresholds = m_statusThresholds;
   }
   if (iStatusAlg == SA_CALCULATE_SINGLE_THRESHOLD)
   {
      for(int i = 0; i < 4; i++)
         nThresholds[i] = nSingleThreshold;
      pnThresholds = nThresholds;
   }
   unlockProperties();

   const char *algName;
   switch(iStatusAlg)
   {
      case SA_CALCULATE_MOST_CRITICAL: algName = "Most Critical"; break;
      case SA_CALCULATE_SINGLE_THRESHOLD: algName = "Single Threshold"; break;
      case SA_CALCULATE_MULTIPLE_THRESHOLDS: algName = "Multiple Thresholds"; break;
      default: algName = "Unknown"; break;
   }
   json_object_set_new(root, "algorithm", json_string(algName));

   // Calculate status from children
   int statusFromChildren = STATUS_UNKNOWN;
   json_t *childrenArray = json_array();

   switch(iStatusAlg)
   {
      case SA_CALCULATE_MOST_CRITICAL:
      {
         int mostCriticalStatus = -1;
         int count = 0;
         readLockChildList();
         for(int i = 0; i < getChildList().size(); i++)
         {
            NetObj *child = getChildList().get(i);
            int childPropagated = child->getPropagatedStatus();
            if ((childPropagated < STATUS_UNKNOWN) && (childPropagated > mostCriticalStatus))
            {
               mostCriticalStatus = childPropagated;
               count++;
            }
         }
         statusFromChildren = (count > 0) ? mostCriticalStatus : STATUS_UNKNOWN;

         // Collect children that contribute to the most critical status
         for(int i = 0; i < getChildList().size(); i++)
         {
            NetObj *child = getChildList().get(i);
            int childStatus = child->getStatus();
            int childPropagated = child->getPropagatedStatus();
            if (childPropagated < STATUS_UNKNOWN)
            {
               json_t *childObj = json_object();
               json_object_set_new(childObj, "objectId", json_integer(child->getId()));
               json_object_set_new(childObj, "name", json_string_t(child->getName()));
               json_object_set_new(childObj, "status", json_integer(childStatus));
               json_object_set_new(childObj, "statusText", json_string(StatusName(childStatus)));
               json_object_set_new(childObj, "propagatedStatus", json_integer(childPropagated));
               json_object_set_new(childObj, "propagatedStatusText", json_string(StatusName(childPropagated)));
               json_object_set_new(childObj, "propagation", json_string(
                  PropagationDescription(child->m_statusPropAlg, child->m_fixedStatus, child->m_statusShift, child->m_statusTranslation, propBuffer, sizeof(propBuffer))));
               json_object_set_new(childObj, "contributor", json_boolean(childPropagated >= mostCriticalStatus));
               json_array_append_new(childrenArray, childObj);
            }
         }
         unlockChildList();
         break;
      }
      case SA_CALCULATE_SINGLE_THRESHOLD:
      case SA_CALCULATE_MULTIPLE_THRESHOLDS:
      {
         int nRating[5];
         memset(nRating, 0, sizeof(int) * 5);
         int count = 0;
         readLockChildList();
         for(int i = 0; i < getChildList().size(); i++)
         {
            int iChildStatus = getChildList().get(i)->getPropagatedStatus();
            if (iChildStatus < STATUS_UNKNOWN)
            {
               int r = iChildStatus;
               while(r >= 0)
                  nRating[r--]++;
               count++;
            }
         }

         if (count > 0)
         {
            int severity;
            for(severity = 4; severity > 0; severity--)
               if (nRating[severity] * 100 / count >= pnThresholds[severity - 1])
                  break;
            statusFromChildren = severity;
         }

         // Collect all children with valid status
         for(int i = 0; i < getChildList().size(); i++)
         {
            NetObj *child = getChildList().get(i);
            int childStatus = child->getStatus();
            int childPropagated = child->getPropagatedStatus();
            if (childPropagated < STATUS_UNKNOWN)
            {
               json_t *childObj = json_object();
               json_object_set_new(childObj, "objectId", json_integer(child->getId()));
               json_object_set_new(childObj, "name", json_string_t(child->getName()));
               json_object_set_new(childObj, "status", json_integer(childStatus));
               json_object_set_new(childObj, "statusText", json_string(StatusName(childStatus)));
               json_object_set_new(childObj, "propagatedStatus", json_integer(childPropagated));
               json_object_set_new(childObj, "propagatedStatusText", json_string(StatusName(childPropagated)));
               json_object_set_new(childObj, "propagation", json_string(
                  PropagationDescription(child->m_statusPropAlg, child->m_fixedStatus, child->m_statusShift, child->m_statusTranslation, propBuffer, sizeof(propBuffer))));
               json_object_set_new(childObj, "contributor", json_boolean(childPropagated >= statusFromChildren));
               json_array_append_new(childrenArray, childObj);
            }
         }
         unlockChildList();

         // Add threshold info
         if (count > 0)
         {
            json_t *thresholdInfo = json_object();
            json_object_set_new(thresholdInfo, "totalChildren", json_integer(count));
            json_t *thresholdArray = json_array();
            const char *severityNames[] = { "Warning", "Minor", "Major", "Critical" };
            for(int i = 0; i < 4; i++)
            {
               json_t *t = json_object();
               json_object_set_new(t, "severity", json_string(severityNames[i]));
               json_object_set_new(t, "threshold", json_integer(pnThresholds[i]));
               json_object_set_new(t, "count", json_integer(nRating[i + 1]));
               json_object_set_new(t, "percentage", json_integer(nRating[i + 1] * 100 / count));
               json_array_append_new(thresholdArray, t);
            }
            json_object_set_new(thresholdInfo, "thresholds", thresholdArray);
            json_object_set_new(root, "thresholdInfo", thresholdInfo);
         }
         break;
      }
      default:
         break;
   }

   json_object_set_new(root, "children", childrenArray);
   json_object_set_new(root, "statusFromChildren", json_integer(statusFromChildren));
   json_object_set_new(root, "statusFromChildrenText", json_string(StatusName(statusFromChildren)));

   // Alarm severity
   int alarmSeverity = GetMostCriticalAlarmForObject(m_id);
   json_object_set_new(root, "alarmSeverity", json_integer(alarmSeverity));
   json_object_set_new(root, "alarmSeverityText", json_string(StatusName(alarmSeverity)));

   // Additional status (DCIs, AP state, business service checks, etc.)
   StringBuffer additionalExplanation;
   int additionalStatus = getAdditionalMostCriticalStatus(&additionalExplanation);
   json_object_set_new(root, "additionalStatus", json_integer(additionalStatus));
   json_object_set_new(root, "additionalStatusText", json_string(StatusName(additionalStatus)));
   if (!additionalExplanation.isEmpty())
   {
      char *utf8 = additionalExplanation.getUTF8String();
      json_object_set_new(root, "additionalExplanation", json_string(utf8));
      MemFree(utf8);
   }

   // Module status
   json_t *modulesArray = json_array();
   ENUMERATE_MODULES(pfCalculateObjectStatus)
   {
      int moduleStatus = CURRENT_MODULE.pfCalculateObjectStatus(this);
      if (moduleStatus != STATUS_UNKNOWN)
      {
         json_t *moduleObj = json_object();
         json_object_set_new(moduleObj, "name", json_string_t(CURRENT_MODULE.name));
         json_object_set_new(moduleObj, "status", json_integer(moduleStatus));
         json_object_set_new(moduleObj, "statusText", json_string(StatusName(moduleStatus)));
         json_array_append_new(modulesArray, moduleObj);
      }
   }
   json_object_set_new(root, "modules", modulesArray);

   // Determine which factor drove the final status (same logic as calculateCompoundStatus)
   int computedStatus = statusFromChildren;
   const char *decidingFactor = "children";

   if (computedStatus != STATUS_CRITICAL)
   {
      if (alarmSeverity != STATUS_UNKNOWN)
      {
         if (computedStatus == STATUS_UNKNOWN || alarmSeverity > computedStatus)
         {
            computedStatus = alarmSeverity;
            decidingFactor = "alarms";
         }
      }
   }

   if (computedStatus != STATUS_CRITICAL)
   {
      if (additionalStatus != STATUS_UNKNOWN)
      {
         if (computedStatus == STATUS_UNKNOWN || additionalStatus > computedStatus)
         {
            computedStatus = additionalStatus;
            decidingFactor = "additional";
         }
      }
   }

   json_object_set_new(root, "decidingFactor", json_string(decidingFactor));

   return root;
}

/**
 * Calculate status for compound object based on children status
 */
void NetObj::calculateCompoundStatus(bool forcedRecalc)
{
   if (m_status == STATUS_UNMANAGED)
      return;

   int mostCriticalStatus, i, count, iStatusAlg;
   int nSingleThreshold, *pnThresholds;
   int nRating[5], iChildStatus, nThresholds[4];

   lockProperties();
   if (m_statusCalcAlg == SA_CALCULATE_DEFAULT)
   {
      iStatusAlg = GetDefaultStatusCalculation(&nSingleThreshold, &pnThresholds);
   }
   else
   {
      iStatusAlg = m_statusCalcAlg;
      nSingleThreshold = m_statusSingleThreshold;
      pnThresholds = m_statusThresholds;
   }
   if (iStatusAlg == SA_CALCULATE_SINGLE_THRESHOLD)
   {
      for(i = 0; i < 4; i++)
         nThresholds[i] = nSingleThreshold;
      pnThresholds = nThresholds;
   }
   unlockProperties();

   int newStatus;
   switch(iStatusAlg)
   {
      case SA_CALCULATE_MOST_CRITICAL:
         readLockChildList();
         for(i = 0, count = 0, mostCriticalStatus = -1; i < getChildList().size(); i++)
         {
            iChildStatus = getChildList().get(i)->getPropagatedStatus();
            if ((iChildStatus < STATUS_UNKNOWN) &&
                (iChildStatus > mostCriticalStatus))
            {
               mostCriticalStatus = iChildStatus;
               count++;
            }
         }
         newStatus = (count > 0) ? mostCriticalStatus : STATUS_UNKNOWN;
         unlockChildList();
         break;
      case SA_CALCULATE_SINGLE_THRESHOLD:
      case SA_CALCULATE_MULTIPLE_THRESHOLDS:
         // Step 1: calculate severity raitings
         memset(nRating, 0, sizeof(int) * 5);
         readLockChildList();
         for(i = 0, count = 0; i < getChildList().size(); i++)
         {
            iChildStatus = getChildList().get(i)->getPropagatedStatus();
            if (iChildStatus < STATUS_UNKNOWN)
            {
               while(iChildStatus >= 0)
                  nRating[iChildStatus--]++;
               count++;
            }
         }
         unlockChildList();

         // Step 2: check what severity rating is above threshold
         if (count > 0)
         {
            for(i = 4; i > 0; i--)
               if (nRating[i] * 100 / count >= pnThresholds[i - 1])
                  break;
            newStatus = i;
         }
         else
         {
            newStatus = STATUS_UNKNOWN;
         }
         break;
      default:
         newStatus = STATUS_UNKNOWN;
         break;
   }

   // If alarms exist for object, apply alarm severity to object's status
   if (newStatus != STATUS_CRITICAL)
   {
      int mostCriticalAlarm = GetMostCriticalAlarmForObject(m_id);
      if (mostCriticalAlarm != STATUS_UNKNOWN)
      {
         if (newStatus == STATUS_UNKNOWN)
         {
            newStatus = mostCriticalAlarm;
         }
         else
         {
            newStatus = std::max(newStatus, mostCriticalAlarm);
         }
      }
   }

   // Apply any additional most critical status
   if (newStatus != STATUS_CRITICAL)
   {
      int mostCriticalAdditional = getAdditionalMostCriticalStatus();
      if (mostCriticalAdditional != STATUS_UNKNOWN)
      {
         if (newStatus == STATUS_UNKNOWN)
         {
            newStatus = mostCriticalAdditional;
         }
         else
         {
            newStatus = std::max(newStatus, mostCriticalAdditional);
         }
      }
   }

   // Query loaded modules for object status
   if (newStatus != STATUS_CRITICAL)
   {
      ENUMERATE_MODULES(pfCalculateObjectStatus)
      {
         int moduleStatus = CURRENT_MODULE.pfCalculateObjectStatus(this);
         if (moduleStatus != STATUS_UNKNOWN)
         {
            if (newStatus == STATUS_UNKNOWN)
            {
               newStatus = moduleStatus;
            }
            else
            {
               newStatus = std::max(m_status, moduleStatus);
            }
         }
         if (newStatus == STATUS_CRITICAL)
            break;
      }
   }

   bool updateParents = forcedRecalc;
   lockProperties();
   if (newStatus != m_status)
   {
      m_status = newStatus;
      setModified(MODIFY_RUNTIME);  // only notify clients
      updateParents = true;
   }
   unlockProperties();

   // Cause parent object(s) to recalculate it's status
   if (updateParents)
   {
      unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
      for(const shared_ptr<NetObj>& parent : *parents)
         parent->calculateCompoundStatus();
   }
}

/**
 * Load ACL from database
 */
bool NetObj::loadACLFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements)
{
   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_ACL, _T("SELECT user_id,access_rights FROM acl WHERE object_id=?"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;

   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
      m_accessList.addElement(DBGetFieldULong(hResult, i, 0), DBGetFieldUInt64(hResult, i, 1));
   DBFreeResult(hResult);

   return true;
}

/**
 * Load port stop list from database
 */
bool NetObj::loadPortStopListFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements)
{
   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_PORT_STOP_LIST,
      _T("SELECT port,protocol FROM port_stop_list WHERE object_id=? ORDER BY id"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;

   int count = DBGetNumRows(hResult);
   if (count > 0)
   {
      m_portStopList = new StructArray<PortStopEntry>(count);
      for (int i = 0; i < count; i++)
      {
         PortStopEntry *e = m_portStopList->addPlaceholder();
         e->port = static_cast<uint16_t>(DBGetFieldULong(hResult, i, 0));
         TCHAR protocol[2];
         DBGetField(hResult, i, 1, protocol, 2);
         e->protocol = static_cast<char>(protocol[0]);
      }
   }
   DBFreeResult(hResult);

   return true;
}

/**
 * Handler for ACL elements enumeration
 */
static void EnumerationHandler(uint32_t userId, uint64_t accessRights, std::pair<uint32_t, DB_HANDLE> *context)
{
   TCHAR query[256];
   _sntprintf(query, sizeof(query) / sizeof(TCHAR), _T("INSERT INTO acl (object_id,user_id,access_rights) VALUES (%u,%u,") UINT64_FMT _T(")"),
            context->first, userId, accessRights);
   DBQuery(context->second, query);
}

/**
 * Save ACL to database
 */
bool NetObj::saveACLToDB(DB_HANDLE hdb)
{
   if (!(m_saveFlags & MODIFY_ACCESS_LIST))
      return true;

   bool success = executeQueryOnObject(hdb, _T("DELETE FROM acl WHERE object_id=?"));
   if (success)
   {
      std::pair<uint32_t, DB_HANDLE> context(m_id, hdb);
      m_accessList.enumerateElements(EnumerationHandler, &context);
   }
   return success;
}

/**
 * Fill NXCP message with basic object's data
 * Object's properties are locked when this method is called. Method should not do any other locks.
 * Data required other locks should be filled in fillMessageInternalStage2().
 */
void NetObj::fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId)
{
   msg->setField(VID_OBJECT_CLASS, static_cast<uint16_t>(getObjectClass()));
   msg->setField(VID_OBJECT_ID, m_id);
   msg->setField(VID_GUID, m_guid);
   msg->setField(VID_OBJECT_NAME, m_name);
   msg->setField(VID_ALIAS, m_alias);
   msg->setField(VID_NAME_ON_MAP, m_nameOnMap);
   msg->setField(VID_OBJECT_STATUS, static_cast<uint16_t>(m_status));
   msg->setField(VID_IS_DELETED, m_isDeleted);
   msg->setField(VID_IS_HIDDEN, m_isHidden);
   msg->setField(VID_MAINTENANCE_MODE, m_maintenanceEventId != 0);
   msg->setField(VID_MAINTENANCE_SCHEDULED, m_maintenanceScheduled);
   msg->setField(VID_COMMENTS, CHECK_NULL_EX(m_comments));
   msg->setField(VID_IMAGE, m_mapImage);
   msg->setField(VID_DRILL_DOWN_OBJECT_ID, m_drilldownObjectId);
   msg->setField(VID_CATEGORY_ID, m_categoryId);
}

/**
 * Fill NXCP message with object's data
 * Object's properties are locked when this method is called. Method should not do any other locks.
 * Data required other locks should be filled in fillMessageInternalStage2().
 */
void NetObj::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   msg->setField(VID_MAINTENANCE_INITIATOR, m_maintenanceInitiator);
   msg->setField(VID_FLAGS, m_flags);
   msg->setField(VID_PRIMARY_ZONE_PROXY_ID, m_primaryZoneProxyId);
   msg->setField(VID_BACKUP_ZONE_PROXY_ID, m_backupZoneProxyId);
   msg->setField(VID_INHERIT_RIGHTS, m_inheritAccessRights);
   msg->setField(VID_STATUS_CALCULATION_ALG, static_cast<uint16_t>(m_statusCalcAlg));
   msg->setField(VID_STATUS_PROPAGATION_ALG, static_cast<uint16_t>(m_statusPropAlg));
   msg->setField(VID_FIXED_STATUS, static_cast<uint16_t>(m_fixedStatus));
   msg->setField(VID_STATUS_SHIFT, static_cast<uint16_t>(m_statusShift));
   msg->setField(VID_STATUS_TRANSLATION_1, static_cast<uint16_t>(m_statusTranslation[0]));
   msg->setField(VID_STATUS_TRANSLATION_2, static_cast<uint16_t>(m_statusTranslation[1]));
   msg->setField(VID_STATUS_TRANSLATION_3, static_cast<uint16_t>(m_statusTranslation[2]));
   msg->setField(VID_STATUS_TRANSLATION_4, static_cast<uint16_t>(m_statusTranslation[3]));
   msg->setField(VID_STATUS_SINGLE_THRESHOLD, static_cast<uint16_t>(m_statusSingleThreshold));
   msg->setField(VID_STATUS_THRESHOLD_1, static_cast<uint16_t>(m_statusThresholds[0]));
   msg->setField(VID_STATUS_THRESHOLD_2, static_cast<uint16_t>(m_statusThresholds[1]));
   msg->setField(VID_STATUS_THRESHOLD_3, static_cast<uint16_t>(m_statusThresholds[2]));
   msg->setField(VID_STATUS_THRESHOLD_4, static_cast<uint16_t>(m_statusThresholds[3]));
   msg->setField(VID_COMMENTS_SOURCE, CHECK_NULL_EX(m_commentsSource));
   msg->setField(VID_ASSET_ID, m_assetId);
   msg->setField(VID_AI_HINT, m_aiHint);
	msg->setFieldFromTime(VID_CREATION_TIME, m_creationTime);

   wchar_t timeZoneName[64];
   char timeZoneRule[128];
   uint32_t timeZoneSource;
   if (readTimeZoneAttribute(timeZoneName, 64, timeZoneRule, sizeof(timeZoneRule), &timeZoneSource))
   {
      msg->setField(VID_TIMEZONE, timeZoneName);
      msg->setFieldFromUtf8String(VID_TIMEZONE_RULE, timeZoneRule);
      msg->setField(VID_SOURCE_OBJECT_ID, timeZoneSource);
   }
	if ((m_trustedObjects != nullptr) && !m_trustedObjects->isEmpty())
	{
		msg->setFieldFromInt32Array(VID_TRUSTED_OBJECTS, m_trustedObjects);
	}
   msg->setFieldFromInt32Array(VID_DASHBOARDS, m_dashboards);

   uint32_t fieldId = VID_CUSTOM_ATTRIBUTES_BASE;
   uint32_t count = 0;
   forEachCustomAttribute(
      [msg, &fieldId, &count] (const TCHAR *n, const CustomAttribute *a) -> EnumerationCallbackResult
      {
         if (n[0] != '$')
         {
            msg->setField(fieldId++, n);
            msg->setField(fieldId++, a->value);
            msg->setField(fieldId++, a->flags);
            msg->setField(fieldId++, a->sourceObject);
            count++;
         }
         return _CONTINUE;
      });
   msg->setField(VID_NUM_CUSTOM_ATTRIBUTES, count);

	m_geoLocation.fillMessage(*msg);

   msg->setField(VID_COUNTRY, m_postalAddress.getCountry());
   msg->setField(VID_REGION, m_postalAddress.getRegion());
   msg->setField(VID_CITY, m_postalAddress.getCity());
   msg->setField(VID_DISTRICT, m_postalAddress.getDistrict());
   msg->setField(VID_STREET_ADDRESS, m_postalAddress.getStreetAddress());
   msg->setField(VID_POSTCODE, m_postalAddress.getPostCode());

   msg->setField(VID_NUM_URLS, static_cast<uint32_t>(m_urls.size()));
   fieldId = VID_URL_LIST_BASE;
   for(int i = 0; i < m_urls.size(); i++)
   {
      m_urls.get(i)->fillMessage(msg, fieldId);
      fieldId += 10;
   }
}

/**
 * Fill NXCP message with essential object's data - stage 2
 * Object's properties are not locked when this method is called. Should be
 * used only to fill data where properties lock is not enough (like data
 * collection configuration).
 */
void NetObj::fillMessageUnlockedEssential(NXCPMessage *msg, uint32_t userId)
{
}

/**
 * Fill NXCP message with object's data - stage 2
 * Object's properties are not locked when this method is called. Should be
 * used only to fill data where properties lock is not enough (like data
 * collection configuration).
 */
void NetObj::fillMessageUnlocked(NXCPMessage *msg, uint32_t userId)
{
   m_moduleDataLock.lock();
   if (m_moduleData != nullptr)
   {
      msg->setField(VID_MODULE_DATA_COUNT, static_cast<uint16_t>(m_moduleData->size()));
      uint32_t fieldId = VID_MODULE_DATA_BASE;
      m_moduleData->forEach(
         [msg, &fieldId] (const TCHAR *name, ModuleData *data) -> EnumerationCallbackResult
         {
            msg->setField(fieldId, name);
            data->fillMessage(msg, fieldId + 1);
            fieldId += 0x100000;
            return _CONTINUE;
         });
   }
   else
   {
      msg->setField(VID_MODULE_DATA_COUNT, static_cast<uint16_t>(0));
   }
   m_moduleDataLock.unlock();
}

/**
 * Get effective rights of given user together with rights generation they were calculated for
 */
NetObj::AccessSnapshot NetObj::getAccessSnapshot(uint32_t userId) const
{
   AccessSnapshot access;
   access.generation = GetObjectRightsGeneration();
   access.rights = getUserRights(userId);
   access.consistent = (GetObjectRightsGeneration() == access.generation);
   return access;
}

/**
 * Fill NXCP message with object's data. Access snapshot must be the one used by caller for visibility decision,
 * so that rights sent to client match object content.
 */
void NetObj::fillMessage(NXCPMessage *msg, uint32_t userId, bool full, const AccessSnapshot& access)
{
   lockProperties();
   fillMessageLockedEssential(msg, userId);
   if (full)
      fillMessageLocked(msg, userId);
   unlockProperties();

   fillMessageUnlockedEssential(msg, userId);

   // Rights computed across membership change are omitted so that client will not cache them as current
   if (access.consistent)
   {
      msg->setField(VID_EFFECTIVE_RIGHTS, access.rights);
      msg->setField(VID_RIGHTS_GENERATION, access.generation);
   }

   if (!full)
   {
      msg->setField(VID_PARTIAL_OBJECT, true);
      return;
   }

   fillMessageUnlocked(msg, userId);

   m_accessList.fillMessage(msg);

   uint32_t dwId;
   int i;

   readLockParentList();
   msg->setField(VID_PARENT_CNT, getParentList().size());
   for(i = 0, dwId = VID_PARENT_ID_BASE; i < getParentList().size(); i++, dwId++)
      msg->setField(dwId, getParentList().get(i)->getId());
   unlockParentList();

   readLockChildList();
   msg->setField(VID_CHILD_CNT, getChildList().size());
   for(i = 0, dwId = VID_CHILD_ID_BASE; i < getChildList().size(); i++, dwId++)
      msg->setField(dwId, getChildList().get(i)->getId());
   unlockChildList();

   lockResponsibleUsersList();
   if (m_responsibleUsers != nullptr)
   {
      msg->setField(VID_RESPONSIBLE_USERS_COUNT, m_responsibleUsers->size());
      uint32_t fieldId = VID_RESPONSIBLE_USERS_BASE;
      for(int i = 0; i < m_responsibleUsers->size(); i++)
      {
         ResponsibleUser *r = m_responsibleUsers->get(i);
         msg->setField(fieldId++, r->userId);
         msg->setField(fieldId++, r->tag);
         fieldId += 8;
      }
   }
   else
   {
      msg->setField(VID_RESPONSIBLE_USERS_COUNT, static_cast<uint32_t>(0));
   }
   unlockResponsibleUsersList();

   lockPortStopList();
   if (m_portStopList != nullptr)
   {
      msg->setField(VID_PORT_STOP_COUNT, m_portStopList->size());
      uint32_t fieldId = VID_PORT_STOP_LIST_BASE;
      for (int i = 0; i < m_portStopList->size(); i++)
      {
         PortStopEntry *e = m_portStopList->get(i);
         msg->setField(fieldId++, e->port);
         msg->setField(fieldId++, static_cast<int16_t>(e->protocol));
         fieldId += 8;
      }
   }
   else
   {
      msg->setField(VID_PORT_STOP_COUNT, static_cast<uint32_t>(0));
   }
   unlockPortStopList();

   if (isPollable())
      getAsPollable()->pollStateToMessage(msg);
}

/**
 * Mark object as modified and put on client's notification queue
 */
void NetObj::setModified(uint32_t flags, bool notify)
{
   if (g_modificationsLocked)
      return;

   if (flags != 0)
   {
      InterlockedOr(&m_modified, flags);
      m_timestamp = time(nullptr);
   }

   // Send event to all connected clients. Notification held during object move is sent by NetObj::moveObject() when move is complete.
   if (notify && !m_isUnpublished && (m_notificationHold == 0))
   {
      nxlog_debug_tag(_T("obj.notify"), 7, _T("Sending object change notification for %s [%u] (flags=0x%08X)"), m_name, m_id, flags);
      shared_ptr<NetObj> object = self();
      EnumerateClientSessions(
         [object] (ClientSession *session) -> void
         {
            session->onObjectChange(object);
         });
      CALL_ALL_MODULES(pfOnObjectChange, (*this, false));
   }
}

/**
 * Modify object from NXCP message - common wrapper
 */
uint32_t NetObj::modifyFromMessage(const NXCPMessage& msg, ClientSession *session)
{
   lockProperties();
   uint32_t rcc = modifyFromMessageInternal(msg, session);
   unlockProperties();
   if (rcc == RCC_SUCCESS)
      rcc = modifyFromMessageInternalStage2(msg, session);
   markAsModified(MODIFY_ALL);
   return rcc;
}

/**
 * Update flags field
 */
void NetObj::updateFlags(uint32_t flags, uint32_t mask)
{
   m_flags &= ~mask;
   m_flags |= (flags & mask);
}

/**
 * Modify object from NXCP message
 */
uint32_t NetObj::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   // Change object's name
   if (msg.isFieldExist(VID_OBJECT_NAME))
   {
      msg.getFieldAsString(VID_OBJECT_NAME, m_name, MAX_OBJECT_NAME);

      // Cleanup
      for(int i = 0; m_name[i] != 0; i++)
      {
         if (m_name[i] < 0x20)
            m_name[i] = L' ';
      }
   }

   if (msg.isFieldExist(VID_ALIAS))
      m_alias = msg.getFieldAsSharedString(VID_ALIAS);

   // Change flags
   if (msg.isFieldExist(VID_FLAGS))
   {
      updateFlags(msg.getFieldAsUInt32(VID_FLAGS), msg.isFieldExist(VID_FLAGS_MASK) ? msg.getFieldAsUInt32(VID_FLAGS_MASK) : UINT_MAX);
   }

   // Change hidden state
   if (msg.isFieldExist(VID_IS_HIDDEN))
      m_isHidden = msg.getFieldAsBoolean(VID_IS_HIDDEN);

   if (msg.isFieldExist(VID_NAME_ON_MAP))
      m_nameOnMap = msg.getFieldAsSharedString(VID_NAME_ON_MAP);

   // Change object's status calculation/propagation algorithms
   if (msg.isFieldExist(VID_STATUS_CALCULATION_ALG))
   {
      m_statusCalcAlg = msg.getFieldAsInt16(VID_STATUS_CALCULATION_ALG);
      m_statusPropAlg = msg.getFieldAsInt16(VID_STATUS_PROPAGATION_ALG);
      m_fixedStatus = msg.getFieldAsInt16(VID_FIXED_STATUS);
      m_statusShift = msg.getFieldAsInt16(VID_STATUS_SHIFT);
      m_statusTranslation[0] = msg.getFieldAsInt16(VID_STATUS_TRANSLATION_1);
      m_statusTranslation[1] = msg.getFieldAsInt16(VID_STATUS_TRANSLATION_2);
      m_statusTranslation[2] = msg.getFieldAsInt16(VID_STATUS_TRANSLATION_3);
      m_statusTranslation[3] = msg.getFieldAsInt16(VID_STATUS_TRANSLATION_4);
      m_statusSingleThreshold = msg.getFieldAsInt16(VID_STATUS_SINGLE_THRESHOLD);
      m_statusThresholds[0] = msg.getFieldAsInt16(VID_STATUS_THRESHOLD_1);
      m_statusThresholds[1] = msg.getFieldAsInt16(VID_STATUS_THRESHOLD_2);
      m_statusThresholds[2] = msg.getFieldAsInt16(VID_STATUS_THRESHOLD_3);
      m_statusThresholds[3] = msg.getFieldAsInt16(VID_STATUS_THRESHOLD_4);
   }

	// Change image
	if (msg.isFieldExist(VID_IMAGE))
		m_mapImage = msg.getFieldAsGUID(VID_IMAGE);

	// Object category
	if (msg.isFieldExist(VID_CATEGORY_ID))
	   m_categoryId = msg.getFieldAsUInt32(VID_CATEGORY_ID);

	// Change trusted nodes list
   if (msg.isFieldExist(VID_TRUSTED_OBJECTS))
   {
      size_t size;
      msg.getBinaryFieldPtr(VID_TRUSTED_OBJECTS, &size);
      if (size > 0)
      {
         if (m_trustedObjects == nullptr)
            m_trustedObjects = new IntegerArray<uint32_t>();
         msg.getFieldAsInt32Array(VID_TRUSTED_OBJECTS, m_trustedObjects);
      }
      else
      {
         delete_and_null(m_trustedObjects);
      }
   }

	// Change geolocation
	if (msg.isFieldExist(VID_GEOLOCATION_TYPE))
	{
		m_geoLocation = GeoLocation(msg);
		TCHAR key[32];
		_sntprintf(key, 32, _T("GLupd-%u"), m_id);
		ThreadPoolExecuteSerialized(g_mainThreadPool, key, self(), &NetObj::updateGeoLocationHistory, m_geoLocation);
	}

	if (msg.isFieldExist(VID_DRILL_DOWN_OBJECT_ID))
	{
	   m_drilldownObjectId = msg.getFieldAsUInt32(VID_DRILL_DOWN_OBJECT_ID);
	}

   if (msg.isFieldExist(VID_COUNTRY))
   {
      TCHAR buffer[64];
      msg.getFieldAsString(VID_COUNTRY, buffer, 64);
      m_postalAddress.setCountry(buffer);
   }

   if (msg.isFieldExist(VID_REGION))
   {
      TCHAR buffer[64];
      msg.getFieldAsString(VID_REGION, buffer, 64);
      m_postalAddress.setRegion(buffer);
   }

   if (msg.isFieldExist(VID_CITY))
   {
      TCHAR buffer[64];
      msg.getFieldAsString(VID_CITY, buffer, 64);
      m_postalAddress.setCity(buffer);
   }

   if (msg.isFieldExist(VID_DISTRICT))
   {
      TCHAR buffer[64];
      msg.getFieldAsString(VID_DISTRICT, buffer, 64);
      m_postalAddress.setDistrict(buffer);
   }

   if (msg.isFieldExist(VID_STREET_ADDRESS))
   {
      TCHAR buffer[256];
      msg.getFieldAsString(VID_STREET_ADDRESS, buffer, 256);
      m_postalAddress.setStreetAddress(buffer);
   }

   if (msg.isFieldExist(VID_POSTCODE))
   {
      TCHAR buffer[32];
      msg.getFieldAsString(VID_POSTCODE, buffer, 32);
      m_postalAddress.setPostCode(buffer);
   }

   // Change dashboard list
   if (msg.isFieldExist(VID_DASHBOARDS))
   {
      msg.getFieldAsInt32Array(VID_DASHBOARDS, &m_dashboards);
   }

   // Update URL list
   if (msg.isFieldExist(VID_NUM_URLS))
   {
      m_urls.clear();
      int count = msg.getFieldAsInt32(VID_NUM_URLS);
      uint32_t fieldId = VID_URL_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         m_urls.add(new ObjectUrl(msg, fieldId));
         fieldId += 10;
      }
   }

   if (msg.isFieldExist(VID_AI_HINT))
      m_aiHint = msg.getFieldAsSharedString(VID_AI_HINT);

   return RCC_SUCCESS;
}

/**
 * Modify object from NXCP message - stage 2
 * Object's properties are not locked when this method is called. Should be
 * used when more direct control over locks is needed (for example when
 * code should lock parent or children list without holding property lock).
 */
uint32_t NetObj::modifyFromMessageInternalStage2(const NXCPMessage& msg, ClientSession *session)
{
   if (msg.isFieldExist(VID_TIMEZONE))
   {
      SharedString timeZone = msg.getFieldAsSharedString(VID_TIMEZONE);
      if (timeZone.isEmpty())
      {
         clearTimeZone();
      }
      else
      {
         uint32_t rcc = setTimeZone(timeZone, msg.getFieldAsSharedString(VID_TIMEZONE_RULE));
         if (rcc != RCC_SUCCESS)
            return rcc;
      }
   }

   if (msg.isFieldExist(VID_NUM_CUSTOM_ATTRIBUTES))
   {
      uint32_t rcc = setCustomAttributesFromMessage(msg);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   if (msg.isFieldExist(VID_RESPONSIBLE_USERS_COUNT))
      setResponsibleUsersFromMessage(msg, session);

   if (msg.isFieldExist(VID_PORT_STOP_COUNT))
      setPortStopListFromMessage(msg);

   // Change object's ACL
   if (msg.isFieldExist(VID_ACL_SIZE))
   {
      m_inheritAccessRights = msg.getFieldAsBoolean(VID_INHERIT_RIGHTS);
      m_accessList.updateFromMessage(msg);
      clearInheritedAccessCache();
      notifyClientsOnAccessChange();
   }

   return RCC_SUCCESS;
}

/**
 * Modify object from JSON document - common wrapper
 */
uint32_t NetObj::modifyFromJSON(json_t *json, GenericClientSession *session)
{
   lockProperties();
   uint32_t rcc = modifyFromJSONInternal(json, session);
   unlockProperties();
   if (rcc == RCC_SUCCESS)
      rcc = modifyFromJSONInternalStage2(json, session);
   markAsModified(MODIFY_ALL);
   return rcc;
}

/**
 * Modify object from JSON document - stage 1 (called under property lock).
 * Mirrors modifyFromMessageInternal for the WebAPI JSON path. Subclasses
 * should override to apply their own fields and chain to the base method
 * when appropriate.
 */
uint32_t NetObj::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   if (!json_is_object(json))
      return RCC_INVALID_ARGUMENT;

   json_t *value;

   value = json_object_get(json, "name");
   if (value != nullptr)
   {
      if (!json_is_string(value))
         return RCC_INVALID_ARGUMENT;
      utf8_to_wchar(json_string_value(value), -1, m_name, MAX_OBJECT_NAME);
      m_name[MAX_OBJECT_NAME - 1] = 0;
      for(int i = 0; m_name[i] != 0; i++)
      {
         if (m_name[i] < 0x20)
            m_name[i] = L' ';
      }
   }

   // SharedString fields where null and empty string both clear to empty.
   const struct { const char *key; SharedString *target; } stringFields[] = {
      { "alias",     &m_alias     },
      { "nameOnMap", &m_nameOnMap }
   };
   for(const auto& field : stringFields)
   {
      value = json_object_get(json, field.key);
      if (value == nullptr)
         continue;
      if (!json_is_null(value) && !json_is_string(value))
         return RCC_INVALID_ARGUMENT;
      *field.target = String(json_is_string(value) ? json_string_value(value) : "", "utf8");
   }

   // Comments: stored as source+expanded pair; null/empty both clear.
   value = json_object_get(json, "comments");
   if (value != nullptr)
   {
      if (!json_is_null(value) && !json_is_string(value))
         return RCC_INVALID_ARGUMENT;
      const String source(json_is_string(value) ? json_string_value(value) : "", "utf8");
      m_commentsSource = source;
      m_comments = expandText(source);
   }

   // uint32_t fields where null clears to 0.
   const struct { const char *key; uint32_t *target; } uint32Fields[] = {
      { "category",          &m_categoryId        },
      { "drilldownObjectId", &m_drilldownObjectId }
   };
   for(const auto& field : uint32Fields)
   {
      if (!json_object_update_integer(json, field.key, field.target))
         return RCC_INVALID_ARGUMENT;
   }

   value = json_object_get(json, "mapImage");
   if (value != nullptr)
   {
      if (json_is_null(value))
      {
         m_mapImage = uuid::NULL_UUID;
      }
      else if (json_is_string(value))
      {
         uuid_t parsed;
         if (_uuid_parseA(json_string_value(value), parsed) != 0)
            return RCC_INVALID_ARGUMENT;
         m_mapImage = uuid(parsed);
      }
      else
      {
         return RCC_INVALID_ARGUMENT;
      }
   }

   // Location: combines geoLocation (type/latitude/longitude/accuracy/timestamp)
   // and postalAddress (country/region/city/district/streetAddress/postcode).
   // JSON null clears the whole group; merge-patch otherwise.
   json_t *locationGroup = json_object_get(json, "location");
   if (locationGroup != nullptr)
   {
      if (json_is_null(locationGroup))
      {
         m_geoLocation = GeoLocation();
         m_postalAddress = PostalAddress();
      }
      else if (json_is_object(locationGroup))
      {
         json_t *geo = json_object_get(locationGroup, "geoLocation");
         if (geo != nullptr)
         {
            if (json_is_null(geo))
            {
               m_geoLocation = GeoLocation();
            }
            else if (json_is_object(geo))
            {
               auto jsonReal = [](json_t *v, double defval) -> double {
                  if (json_is_real(v))
                     return json_real_value(v);
                  if (json_is_integer(v))
                     return static_cast<double>(json_integer_value(v));
                  return defval;
               };
               int type = static_cast<int>(json_object_get_int32(geo, "type", m_geoLocation.getType()));
               double lat = jsonReal(json_object_get(geo, "latitude"), m_geoLocation.getLatitude());
               double lon = jsonReal(json_object_get(geo, "longitude"), m_geoLocation.getLongitude());
               int accuracy = json_object_get_int32(geo, "accuracy", m_geoLocation.getAccuracy());
               time_t timestamp = static_cast<time_t>(json_object_get_int64(geo, "timestamp", m_geoLocation.getTimestamp()));
               m_geoLocation = GeoLocation(type, lat, lon, accuracy, timestamp);
            }
            else
            {
               return RCC_INVALID_ARGUMENT;
            }
            wchar_t key[32];
            _sntprintf(key, 32, L"GLupd-%u", m_id);
            ThreadPoolExecuteSerialized(g_mainThreadPool, key, self(), &NetObj::updateGeoLocationHistory, m_geoLocation);
         }

         json_t *postal = json_object_get(locationGroup, "postalAddress");
         if (postal != nullptr)
         {
            if (json_is_null(postal))
            {
               m_postalAddress = PostalAddress();
            }
            else if (json_is_object(postal))
            {
               static const struct { const char *key; void (PostalAddress::*setter)(const wchar_t *); size_t bufferSize; } postalFields[] = {
                  { "country",       &PostalAddress::setCountry,       64 },
                  { "region",        &PostalAddress::setRegion,        64 },
                  { "city",          &PostalAddress::setCity,          64 },
                  { "district",      &PostalAddress::setDistrict,      64 },
                  { "streetAddress", &PostalAddress::setStreetAddress, 256 },
                  { "postcode",      &PostalAddress::setPostCode,      32 }
               };
               for(const auto& field : postalFields)
               {
                  json_t *f = json_object_get(postal, field.key);
                  if (f == nullptr)
                     continue;
                  if (!json_is_null(f) && !json_is_string(f))
                     return RCC_INVALID_ARGUMENT;
                  wchar_t buffer[256];
                  utf8_to_wchar(json_is_string(f) ? json_string_value(f) : "", -1, buffer, field.bufferSize);
                  buffer[field.bufferSize - 1] = 0;
                  (m_postalAddress.*field.setter)(buffer);
               }
            }
            else
            {
               return RCC_INVALID_ARGUMENT;
            }
         }
      }
      else
      {
         return RCC_INVALID_ARGUMENT;
      }
   }

   // Status calculation: merge-patch within group.
   json_t *statusCalc = json_object_get(json, "statusCalculation");
   if (statusCalc != nullptr)
   {
      if (!json_is_object(statusCalc))
         return RCC_INVALID_ARGUMENT;

      m_statusCalcAlg = static_cast<int16_t>(json_object_get_int32(statusCalc, "calcAlg", m_statusCalcAlg));
      m_statusPropAlg = static_cast<int16_t>(json_object_get_int32(statusCalc, "propAlg", m_statusPropAlg));
      m_fixedStatus = static_cast<int16_t>(json_object_get_int32(statusCalc, "fixedStatus", m_fixedStatus));
      m_statusShift = static_cast<int16_t>(json_object_get_int32(statusCalc, "shift", m_statusShift));
      m_statusSingleThreshold = static_cast<int16_t>(json_object_get_int32(statusCalc, "singleThreshold", m_statusSingleThreshold));

      const struct { const char *key; int *target; } arrayFields[] = {
         { "translation", m_statusTranslation },
         { "thresholds",  m_statusThresholds  }
      };
      for(const auto& field : arrayFields)
      {
         json_t *array = json_object_get(statusCalc, field.key);
         if (array == nullptr)
            continue;
         if (!json_is_array(array) || (json_array_size(array) != 4))
            return RCC_INVALID_ARGUMENT;
         for(int i = 0; i < 4; i++)
            field.target[i] = static_cast<int>(json_integer_value_ex(json_array_get(array, i), field.target[i]));
      }
   }

   return RCC_SUCCESS;
}

/**
 * Modify object from JSON document - stage 2 (called OUTSIDE property lock).
 * Mirrors modifyFromMessageInternalStage2 for the WebAPI JSON path.
 */
uint32_t NetObj::modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session)
{
   // Time zone: null or empty string removes object's own setting, string sets it; optional "timeZoneRule" supplies POSIX rule
   json_t *timeZone = json_object_get(json, "timeZone");
   if (timeZone != nullptr)
   {
      if (!json_is_string(timeZone) && !json_is_null(timeZone))
         return RCC_INVALID_ARGUMENT;

      json_t *rule = json_object_get(json, "timeZoneRule");
      if ((rule != nullptr) && !json_is_string(rule) && !json_is_null(rule))
         return RCC_INVALID_ARGUMENT;

      if (json_is_null(timeZone) || (json_string_value(timeZone)[0] == 0))
      {
         clearTimeZone();
      }
      else
      {
         String name(json_string_value(timeZone), "utf8");
         String ruleText(json_is_string(rule) ? json_string_value(rule) : "", "utf8");
         uint32_t rcc = setTimeZone(name, ruleText);
         if (rcc != RCC_SUCCESS)
            return rcc;
      }
   }
   return RCC_SUCCESS;
}

/**
 * Post-modify hook
 */
void NetObj::postModify()
{
   calculateCompoundStatus(true);
}

/**
 * Get rights to object for specific user
 *
 * @param userId user object ID
 */
uint64_t NetObj::getUserRights(uint32_t userId) const
{
   uint64_t rights;

   // System always has all rights to any object
   if (userId == 0)
      return 0xFFFFFFFFFFFFFFFFULL;

   // Check if have direct right assignment
   AccessList::CacheVersion version;
   bool hasDirectRights = m_accessList.getUserRights(userId, &rights, &version);

   // If we don't and this object inherits rights from parents, get them
   if (!hasDirectRights && m_inheritAccessRights && !m_accessList.getCachedUserRights(userId, version, &rights))
   {
      rights = 0;
      readLockParentList();
      for(int i = 0; i < getParentList().size(); i++)
         rights |= getParentList().get(i)->getUserRights(userId);
      unlockParentList();
      m_accessList.cacheUserRights(userId, rights, version);
   }

   return rights;
}

/**
 * Get user rights on this object without reading the parent list, so it can be called with object locks held.
 * Returns false if rights are inherited from parents and inherited rights are not cached.
 */
bool NetObj::getKnownUserRights(uint32_t userId, uint64_t *rights) const
{
   if (userId == 0)
   {
      *rights = 0xFFFFFFFFFFFFFFFFULL;
      return true;
   }

   AccessList::CacheVersion version;
   if (m_accessList.getUserRights(userId, rights, &version) || !m_inheritAccessRights)
      return true;
   return m_accessList.getCachedUserRights(userId, version, rights);
}

/**
 * Check if given user has specific rights on this object
 *
 * @param userId user object ID
 * @param requiredRights bit mask of requested right
 * @return true if user has all rights specified in requested rights bit mask
 */
bool NetObj::checkAccessRights(uint32_t userId, uint64_t requiredRights) const
{
   uint64_t effectiveRights = getUserRights(userId);
   return (effectiveRights & requiredRights) == requiredRights;
}

/**
 * Set directly assigned user access rights to current object
 */
void NetObj::setUserAccess(uint32_t userId, uint64_t accessRights)
{
   if (m_accessList.addElement(userId, accessRights))
   {
      setModified(MODIFY_ACCESS_LIST, false);
      clearInheritedAccessCache();
      notifyClientsOnAccessChange();
   }
}

/**
 * Drop all user privileges on current object
 */
void NetObj::dropUserAccess(uint32_t userId)
{
   if (m_accessList.deleteElement(userId))
   {
      setModified(MODIFY_ACCESS_LIST, false);
      clearInheritedAccessCache();
      notifyClientsOnAccessChange();
   }
}

/**
 * Serialize object's access control list as JSON:
 *   { "inheritAccessRights": bool, "accessList": [ { "userId": n, "access": n }, ... ] }
 */
json_t *NetObj::accessListToJson()
{
   lockProperties();
   json_t *root = json_object();
   json_object_set_new(root, "inheritAccessRights", json_boolean(m_inheritAccessRights));
   json_object_set_new(root, "accessList", m_accessList.toJson());
   unlockProperties();
   return root;
}

/**
 * Update object's access control list from JSON document. Mirrors the VID_ACL_SIZE
 * block of modifyFromMessageInternal for the WebAPI JSON path. Expects:
 *   { "inheritAccessRights": bool, "accessList": [ { "userId": n, "access": n }, ... ] }
 * Both members are optional; an absent member leaves the current value unchanged.
 */
uint32_t NetObj::updateAccessListFromJson(json_t *json)
{
   if (!json_is_object(json))
      return RCC_INVALID_ARGUMENT;

   json_t *inherit = json_object_get(json, "inheritAccessRights");
   if ((inherit != nullptr) && !json_is_boolean(inherit))
      return RCC_INVALID_ARGUMENT;

   json_t *accessList = json_object_get(json, "accessList");
   if (accessList != nullptr)
   {
      if (!json_is_array(accessList))
         return RCC_INVALID_ARGUMENT;

      size_t i;
      json_t *e;
      json_array_foreach(accessList, i, e)
      {
         if (!json_is_object(e) ||
             !json_is_integer(json_object_get(e, "userId")) ||
             !json_is_integer(json_object_get(e, "access")))
            return RCC_INVALID_ARGUMENT;
      }
   }

   lockProperties();
   if (inherit != nullptr)
      m_inheritAccessRights = json_is_true(inherit);
   if (accessList != nullptr)
      m_accessList.updateFromJson(accessList);
   unlockProperties();

   clearInheritedAccessCache();
   notifyClientsOnAccessChange();

   markAsModified(MODIFY_ACCESS_LIST);
   return RCC_SUCCESS;
}

/**
 * Clear inherited access rights cache for this object and all descendants
 */
void NetObj::clearInheritedAccessCache()
{
   m_accessList.clearCache();
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      static_cast<NetObj*>(getChildList().get(i))->clearInheritedAccessCache();
   unlockChildList();
}

/**
 * Collect this object and all its descendants into the provided list.
 * Uses "processed" set to avoid visiting the same object twice (object tree
 * is a DAG - an object may be reachable through more than one parent).
 */
void NetObj::collectAccessSubtree(SharedObjectArray<NetObj> *list, HashSet<uint32_t> *processed)
{
   if (processed->contains(m_id))
      return;
   processed->put(m_id);
   list->add(self());
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      static_cast<NetObj*>(getChildList().get(i))->collectAccessSubtree(list, processed);
   unlockChildList();
}

/**
 * Sequence number of access change notifications. Every object affected by access change
 * remembers it, so that object synchronization can find changes it might have missed.
 */
static std::atomic<uint64_t> s_accessChangeSequence{0};

/**
 * Notify connected clients about effective access rights change on this object
 * and all its descendants. Because ACLs are inherited down the object tree,
 * a change on one object can change effective access for the whole subtree.
 * Each affected object is re-pushed to every subscribed session; the session
 * decides at send time whether to send the full object (access granted) or a
 * removal notification (access revoked).
 */
void NetObj::notifyClientsOnAccessChange()
{
   if (g_modificationsLocked || m_isUnpublished || (m_notificationHold != 0))
      return;

   auto affected = make_shared<SharedObjectArray<NetObj>>(0, 64);
   HashSet<uint32_t> processed;
   collectAccessSubtree(affected.get(), &processed);

   uint64_t sequence = ++s_accessChangeSequence;
   for(int i = 0; i < affected->size(); i++)
      AtomicStoreMax(affected->get(i)->m_accessChangeSequence, sequence);

   nxlog_debug_tag(_T("obj.notify"), 6, _T("Sending access change notification for %s [%u] and %d related object(s)"),
            m_name, m_id, affected->size() - 1);

   EnumerateClientSessions(
      [affected] (ClientSession *session) -> void
      {
         for(int i = 0; i < affected->size(); i++)
            session->onObjectChange(affected->getShared(i), true);
      });
   for(int i = 0; i < affected->size(); i++)
      CALL_ALL_MODULES(pfOnObjectChange, (*affected->get(i), true));
}

/**
 * Get sequence number of latest access change notification
 */
uint64_t GetAccessChangeSequence()
{
   return s_accessChangeSequence.load();
}

/**
 * Set object's management status
 */
bool NetObj::setMgmtStatus(bool isManaged)
{
   int oldStatus = m_status;

   lockProperties();

   if (!isManagementStatusChangeAllowed(isManaged))
   {
      unlockProperties();
      nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 5, L"Management status change to %s refused for object %s [%u]", isManaged ? L"managed" : L"unmanaged", m_name, m_id);
      return false;
   }

   if ((isManaged && (m_status != STATUS_UNMANAGED)) || ((!isManaged) && (m_status == STATUS_UNMANAGED)))
   {
      unlockProperties();
      return false;  // Status is already correct
   }

   m_status = (isManaged ? STATUS_UNKNOWN : STATUS_UNMANAGED);

   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();

   onMgmtStatusChange(isManaged, oldStatus);

   // Change status for child objects also. Child list is not locked while children are called:
   // each child reads its own parent list (reverse of lock order in deleteObject()) and
   // recalculates status of its parents, this object included, which reads their child lists.
   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& child : *children)
      child->setMgmtStatus(isManaged);

   // Cause parent object(s) to recalculate it's status
   unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
   for(const shared_ptr<NetObj>& parent : *parents)
      parent->calculateCompoundStatus();
   return true;
}

/**
 * Hook called after management status change
 */
void NetObj::onMgmtStatusChange(bool isManaged, int oldStatus)
{
   //Default implementation does nothing
}

/**
 * Check if management status change is allowed
 */
bool NetObj::isManagementStatusChangeAllowed(bool isManaged)
{
   return true;
}

/**
 * Append poll output message to buffer
 */
void PollOutputBuffer::write(PollOutputLevel level, const wchar_t *text)
{
   // Level prefix goes after indentation to keep nesting of poll output visible
   size_t indent = wcsspn(text, L" ");
   LockGuard g(m_lock);
   m_data.append(text, indent);
   if (level == PollOutputLevel::WARNING)
      m_data.append(L"WARNING: ");
   else if (level == PollOutputLevel::FAILURE)
      m_data.append(L"ERROR: ");
   m_data.append(&text[indent]);
   m_data.append(L'\n');
}

/**
 * Send poll output message to current poll output writer (if any)
 */
void NetObj::sendPollerMsg(const wchar_t *format, ...)
{
   PollOutputWriter *writer = m_pollOutputWriter;
   if (writer == nullptr)
      return;

   va_list args;
   va_start(args, format);
   wchar_t buffer[1024];
   nx_vswprintf(buffer, 1024, format, args);
   va_end(args);
   writer->write(PollOutputLevel::NORMAL, buffer);
}

/**
 * Send poll output message with given level to current poll output writer (if any)
 */
void NetObj::sendPollerMsg(PollOutputLevel level, const wchar_t *format, ...)
{
   PollOutputWriter *writer = m_pollOutputWriter;
   if (writer == nullptr)
      return;

   va_list args;
   va_start(args, format);
   wchar_t buffer[1024];
   nx_vswprintf(buffer, 1024, format, args);
   va_end(args);
   writer->write(level, buffer);
}

/**
 * Add child node objects (direct and indirect childs) to list. Child list is not locked while children
 * are processed because access check can read parent list of a child.
 */
void NetObj::addChildNodesToList(SharedObjectArray<Node> *nodeList, uint32_t userId)
{
   // Walk through our own child list
   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& object : *children)
   {
      if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      if (object->getObjectClass() == OBJECT_NODE)
      {
         // Check if this node already in the list
			int j;
			for(j = 0; j < nodeList->size(); j++)
				if (nodeList->get(j)->getId() == object->getId())
               break;
         if (j == nodeList->size())
				nodeList->add(static_pointer_cast<Node>(object));
      }
      else
      {
         object->addChildNodesToList(nodeList, userId);
      }
   }
}

/**
 * Add child data collection targets (direct and indirect childs) to list. Child list is not locked while
 * children are processed because access check can read parent list of a child.
 */
void NetObj::addChildDCTargetsToList(SharedObjectArray<DataCollectionTarget> *dctList, uint32_t userId)
{
   // Walk through our own child list
   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& object : *children)
   {
      if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      if (object->isDataCollectionTarget())
      {
         // Check if this objects already in the list
			int j;
			for(j = 0; j < dctList->size(); j++)
				if (dctList->get(j)->getId() == object->getId())
               break;
         if (j == dctList->size())
				dctList->add(static_pointer_cast<DataCollectionTarget>(object));
      }
      object->addChildDCTargetsToList(dctList, userId);
   }
}

/**
 * Unpublish object and all its children
 */
void NetObj::unpublish()
{
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      getChildList().get(i)->unpublish();
   unlockChildList();

	lockProperties();
   m_isUnpublished = true;
   unlockProperties();
}

/**
 * Publish object and all its children
 */
void NetObj::publish()
{
   lockProperties();
   m_isUnpublished = false;
   unlockProperties();

   shared_ptr<NetObj> object = self();
   EnumerateClientSessions(
      [object] (ClientSession *session) -> void
      {
         session->onObjectChange(object);
      });
   CALL_ALL_MODULES(pfOnObjectChange, (*this, false));

   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& child : *children)
      child->publish();

   // Trigger notifications for parent objects
   unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
   for(const shared_ptr<NetObj>& parent : *parents)
      parent->markAsModified(0);
}

/**
 * Set hidden state
 */
void NetObj::setHidden(bool hidden)
{
   lockProperties();
   m_isHidden = hidden;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Return status propagated to parent
 */
int NetObj::getPropagatedStatus()
{
   int iStatus;

   if (m_statusPropAlg == SA_PROPAGATE_DEFAULT)
   {
      iStatus = DefaultPropagatedStatus(m_status);
   }
   else
   {
      switch(m_statusPropAlg)
      {
         case SA_PROPAGATE_UNCHANGED:
            iStatus = m_status;
            break;
         case SA_PROPAGATE_FIXED:
            iStatus = ((m_status > STATUS_NORMAL) && (m_status < STATUS_UNKNOWN)) ? m_fixedStatus : m_status;
            break;
         case SA_PROPAGATE_RELATIVE:
            if ((m_status > STATUS_NORMAL) && (m_status < STATUS_UNKNOWN))
            {
               iStatus = m_status + m_statusShift;
               if (iStatus < 0)
                  iStatus = 0;
               if (iStatus > STATUS_CRITICAL)
                  iStatus = STATUS_CRITICAL;
            }
            else
            {
               iStatus = m_status;
            }
            break;
         case SA_PROPAGATE_TRANSLATED:
            if ((m_status > STATUS_NORMAL) && (m_status < STATUS_UNKNOWN))
            {
               iStatus = m_statusTranslation[m_status - 1];
            }
            else
            {
               iStatus = m_status;
            }
            break;
         default:
            iStatus = STATUS_UNKNOWN;
            break;
      }
   }
   return iStatus;
}

/**
 * Get event code for object deletion event
 */
uint32_t NetObj::getDeleteEventCode() const
{
   return EVENT_OBJECT_DELETED;
}

/**
 * Prepare object for deletion. Method should return only
 * when object deletion is safe
 */
void NetObj::prepareForDeletion()
{
   executeHookScript(L"ObjectDelete");

   EventBuilder(getDeleteEventCode(), GetServerEventSourceId())
      .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
      .param(L"objectName", m_name)
      .param(L"objectClassName", getObjectClassName())
      .param(L"primaryIpAddress", getPrimaryIpAddress())
      .post();

   if (m_assetId != 0)
   {
      shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(m_assetId, OBJECT_ASSET));

      if (asset != nullptr)
      {
         UnlinkAsset(asset.get(), nullptr);
      }
   }
   UnlinkComponentAssets(this);
}

/**
 * Cleanup object before server shutdown
 */
void NetObj::cleanup()
{
}

/**
 * Set object's description.
 */
void NetObj::setAlias(const TCHAR *alias)
{
   lockProperties();
   m_alias = alias;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Name of internal custom attribute holding object's time zone. Value format is "<IANA name>|<POSIX TZ rule>",
 * for example "Europe/Riga|EET-2EEST,M3.5.0/3,M10.5.0/4". Attribute is inheritable, so time zone set on a
 * container applies to all objects within it unless redefined.
 */
#define TIME_ZONE_ATTRIBUTE   L"$$timeZone"

/**
 * Read effective time zone (own or inherited) from internal custom attribute. Any output argument can be nullptr.
 * Source object ID is 0 if time zone is defined on this object, or ID of the parent object it is inherited from.
 * Returns false if time zone is not set.
 */
bool NetObj::readTimeZoneAttribute(wchar_t *name, size_t nameSize, char *rule, size_t ruleSize, uint32_t *sourceObjectId) const
{
   CustomAttribute attr = getInheritableCustomAttribute(TIME_ZONE_ATTRIBUTE);
   if (attr.value.isEmpty())
      return false;

   const wchar_t *separator = wcschr(attr.value.cstr(), L'|');
   if (separator == nullptr)
      return false;

   if (name != nullptr)
   {
      size_t len = std::min(static_cast<size_t>(separator - attr.value.cstr()), nameSize - 1);
      memcpy(name, attr.value.cstr(), len * sizeof(wchar_t));
      name[len] = 0;
   }
   if (rule != nullptr)
      wchar_to_utf8(separator + 1, -1, rule, ruleSize);
   if (sourceObjectId != nullptr)
      *sourceObjectId = (attr.isInherited() && !attr.isRedefined()) ? attr.sourceObject : 0;
   return true;
}

/**
 * Get effective time zone name (IANA name, own or inherited). Returns empty string if time zone is not set.
 */
SharedString NetObj::getTimeZone() const
{
   wchar_t name[64];
   return readTimeZoneAttribute(name, 64, nullptr, 0, nullptr) ? SharedString(name) : SharedString();
}

/**
 * Get effective time zone rule (own or inherited). Returns false if time zone is not set.
 */
bool NetObj::getTimeZoneRule(TimeZoneRule *rule) const
{
   char text[128];
   if (!readTimeZoneAttribute(nullptr, 0, text, sizeof(text), nullptr))
      return false;
   return rule->parse(text);
}

/**
 * Get ID of object from which time zone is inherited. Returns 0 if time zone is not set or is defined on this object.
 */
uint32_t NetObj::getTimeZoneSourceObjectId() const
{
   uint32_t sourceObjectId;
   return readTimeZoneAttribute(nullptr, 0, nullptr, 0, &sourceObjectId) ? sourceObjectId : 0;
}

/**
 * Set object's time zone. Name is an IANA time zone name. Rule is a POSIX TZ rule string; if null or empty,
 * the rule is resolved from the name using system time zone database or built-in table. Returns RCC_INVALID_TIME_ZONE
 * if the name is malformed, the rule cannot be parsed, or the name cannot be resolved.
 */
uint32_t NetObj::setTimeZone(const wchar_t *name, const wchar_t *rule)
{
   if ((name == nullptr) || (*name == 0))
      return RCC_INVALID_ARGUMENT;

   char nameUtf8[256];
   wchar_to_utf8(name, -1, nameUtf8, sizeof(nameUtf8));
   if (!IsValidTimeZoneName(nameUtf8))
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 5, L"NetObj::setTimeZone(%s [%u]): invalid time zone name \"%s\"", m_name, m_id, name);
      return RCC_INVALID_TIME_ZONE;
   }

   char ruleText[128];
   if ((rule != nullptr) && (*rule != 0))
   {
      size_t len = wcslen(rule);
      if (len >= sizeof(ruleText))
      {
         nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 5, L"NetObj::setTimeZone(%s [%u]): time zone rule is too long", m_name, m_id);
         return RCC_INVALID_TIME_ZONE;
      }
      for(size_t i = 0; i <= len; i++)
      {
         if (rule[i] >= 0x80)
         {
            nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 5, L"NetObj::setTimeZone(%s [%u]): time zone rule \"%s\" contains non-ASCII characters", m_name, m_id, rule);
            return RCC_INVALID_TIME_ZONE;
         }
         ruleText[i] = static_cast<char>(rule[i]);
      }

      TimeZoneRule parsedRule(ruleText);
      if (!parsedRule.isValid())
      {
         nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 5, L"NetObj::setTimeZone(%s [%u]): cannot parse time zone rule \"%s\"", m_name, m_id, rule);
         return RCC_INVALID_TIME_ZONE;
      }
      strlcpy(ruleText, parsedRule.toString(), sizeof(ruleText));
   }
   else if (!ResolveTimeZoneName(nameUtf8, ruleText, sizeof(ruleText)))
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 5, L"NetObj::setTimeZone(%s [%u]): cannot resolve time zone name \"%s\"", m_name, m_id, name);
      return RCC_INVALID_TIME_ZONE;
   }

   StringBuffer value(name);
   value.append(L'|');
   value.appendUtf8String(ruleText);
   setCustomAttribute(TIME_ZONE_ATTRIBUTE, SharedString(value), StateChange::SET);
   return RCC_SUCCESS;
}

/**
 * Remove object's own time zone setting. Time zone inherited from parent objects, if any, stays in effect.
 */
void NetObj::clearTimeZone()
{
   deleteCustomAttribute(TIME_ZONE_ATTRIBUTE);
}

/**
 * Set object's name on map
 */
void NetObj::setNameOnMap(const TCHAR *name)
{
   lockProperties();
   m_nameOnMap = name;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Expands m_commentsSource macros into m_comments.
 * Locks object properties.
 */
void NetObj::expandCommentMacros()
{
   nxlog_debug_tag(_T("obj.comments"), 8, _T("Updating %s comments"), m_name);
   if (!m_commentsSource.isNull() && !m_commentsSource.isEmpty())
   {
      const StringBuffer expandedComments = expandText(m_commentsSource);
      lockProperties();
      m_comments = expandedComments;
      setModified(MODIFY_COMMON_PROPERTIES);
      unlockProperties();
   }
}

/**
 * Set object's comments.
 */
void NetObj::setComments(const TCHAR *comments)
{
   const StringBuffer expandedComments = expandText(comments);
   lockProperties();
   m_commentsSource = comments;
   m_comments = expandedComments;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Load trusted nodes list from database
 */
bool NetObj::loadTrustedObjects(DB_HANDLE hdb)
{
	TCHAR query[256];
	_sntprintf(query, 256, _T("SELECT trusted_object_id FROM trusted_objects WHERE object_id=%u"), m_id);
	DB_RESULT hResult = DBSelect(hdb, query);
	if (hResult != nullptr)
	{
		int numElements = DBGetNumRows(hResult);
		if (numElements > 0)
		{
		   m_trustedObjects = new IntegerArray<uint32_t>(numElements);
			for(int i = 0; i < numElements; i++)
			{
			   m_trustedObjects->add(DBGetFieldULong(hResult, i, 0));
			}
		}
		DBFreeResult(hResult);
	}
	return (hResult != nullptr);
}

/**
 * Save list of trusted nodes to database
 */
bool NetObj::saveTrustedObjects(DB_HANDLE hdb)
{
   bool success = executeQueryOnObject(hdb, _T("DELETE FROM trusted_objects WHERE object_id=?"));
   lockProperties();
	if (success && (m_trustedObjects != nullptr) && !m_trustedObjects->isEmpty())
	{
	   DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO trusted_objects (object_id,trusted_object_id) VALUES (?,?)"), m_trustedObjects->size() > 1);
	   if (hStmt != nullptr)
	   {
	      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         for(int i = 0; (i < m_trustedObjects->size()) && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_trustedObjects->get(i));
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
	   }
	   else
	   {
	      success = false;
	   }
	}
   unlockProperties();
	return success;
}

/**
 * Check if given object is in trust list
 * Will always return TRUE if system parameter Objects.Security.CheckTrustedObjects set to false
 */
bool NetObj::isTrustedObject(uint32_t id) const
{
   if (!(g_flags & AF_CHECK_TRUSTED_OBJECTS))
      return true;

   lockProperties();
   bool rc = (m_trustedObjects != nullptr) ? m_trustedObjects->contains(id) : false;
   unlockProperties();
	return rc;
}

/**
 * Replace full list of trusted objects. An empty list clears the trust list.
 */
void NetObj::setTrustedObjects(const IntegerArray<uint32_t>& trustedObjects)
{
   lockProperties();
   if (trustedObjects.isEmpty())
   {
      delete_and_null(m_trustedObjects);
   }
   else if (m_trustedObjects != nullptr)
   {
      m_trustedObjects->clear();
      m_trustedObjects->addAll(trustedObjects);
   }
   else
   {
      m_trustedObjects = new IntegerArray<uint32_t>(trustedObjects);
   }
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Get list of parent objects for NXSL script
 */
NXSL_Value *NetObj::getParentsForNXSL(NXSL_VM *vm)
{
	NXSL_Array *parents = new NXSL_Array(vm);
	int index = 0;

	unique_ptr<SharedObjectArray<NetObj>> parentList = getParents();
	for(const shared_ptr<NetObj>& obj : *parentList)
	{
		if ((obj->getObjectClass() != OBJECT_TEMPLATE) && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, obj.get()))
		{
			parents->set(index++, obj->createNXSLObject(vm));
		}
	}

	return vm->createValue(parents);
}

/**
 * Get list of child objects for NXSL script
 */
NXSL_Value *NetObj::getChildrenForNXSL(NXSL_VM *vm)
{
	NXSL_Array *children = new NXSL_Array(vm);
	int index = 0;

	unique_ptr<SharedObjectArray<NetObj>> childList = getChildren();
	for(const shared_ptr<NetObj>& child : *childList)
	{
	   if (vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, child.get()))
         children->set(index++, child->createNXSLObject(vm));
	}

	return vm->createValue(children);
}

/**
 * Get full list of child objects (including both direct and indirect children)
 */
void NetObj::getFullChildListInternal(ObjectIndex *list, bool eventSourceOnly) const
{
	readLockChildList();
	for(int i = 0; i < getChildList().size(); i++)
	{
	   NetObj *object = getChildList().get(i);
		if (!eventSourceOnly || IsEventSource(object->getObjectClass()))
		{
			list->put(object->getId(), object->self());
		}
		object->getFullChildListInternal(list, eventSourceOnly);
	}
	unlockChildList();
}

/**
 * Get full list of child objects (including both direct and indirect children).
 *  Returned array is dynamically allocated and must be deleted by the caller.
 *
 * @param eventSourceOnly if true, only objects that can be event source will be included
 */
unique_ptr<SharedObjectArray<NetObj>> NetObj::getAllChildren(bool eventSourceOnly) const
{
	ObjectIndex list;
	getFullChildListInternal(&list, eventSourceOnly);
	return list.getObjects();
}

/**
 * Get list of child objects (direct only). Returned array is
 * dynamically allocated and must be deleted by the caller.
 *
 * @param typeFilter Only return objects with class ID equals given value.
 *                   Set to -1 to disable filtering.
 */
unique_ptr<SharedObjectArray<NetObj>> NetObj::getChildren(int typeFilter) const
{
	readLockChildList();
	auto list = new SharedObjectArray<NetObj>(getChildList().size());
	for(int i = 0; i < getChildList().size(); i++)
	{
		if ((typeFilter == -1) || (typeFilter == getChildList().get(i)->getObjectClass()))
			list->add(getChildList().getShared(i));
	}
	unlockChildList();
	return unique_ptr<SharedObjectArray<NetObj>>(list);
}

/**
 * Get count of child objects with optional type filter.
 */
int NetObj::getChildrenCount(int typeFilter) const
{
   int count;
   readLockChildList();
   if (typeFilter == -1)
   {
      count = getChildList().size();
   }
   else
   {
      count = 0;
      for(int i = 0; i < getChildList().size(); i++)
      {
          if (typeFilter == getChildList().get(i)->getObjectClass())
             count++;
      }
   }
   unlockChildList();
   return count;
}

/**
 * Get count of child objects passing given filter.
 */
int NetObj::getChildrenCount(std::function<bool (const NetObj&)> filter) const
{
   readLockChildList();
   int count = 0;
   for(int i = 0; i < getChildList().size(); i++)
   {
       if (filter(*getChildList().get(i)))
          count++;
   }
   unlockChildList();
   return count;
}

/**
 * Get list of parent objects (direct only). Returned array is
 * dynamically allocated and must be deleted by the caller.
 *
 * @param typeFilter Only return objects with class ID equals given value.
 *                   Set to -1 to disable filtering.
 */
unique_ptr<SharedObjectArray<NetObj>> NetObj::getParents(int typeFilter) const
{
    readLockParentList();
    auto list = new SharedObjectArray<NetObj>(getParentList().size(), 16);
    for(int i = 0; i < getParentList().size(); i++)
    {
        if ((typeFilter == -1) || (typeFilter == getParentList().get(i)->getObjectClass()))
           list->add(getParentList().getShared(i));
    }
    unlockParentList();
    return unique_ptr<SharedObjectArray<NetObj>>(list);
}

/**
 * Get count of parent objects with optional type filter.
 */
int NetObj::getParentsCount(int typeFilter) const
{
   int count;
   readLockParentList();
   if (typeFilter == -1)
   {
      count = getParentList().size();
   }
   else
   {
      count = 0;
      for(int i = 0; i < getParentList().size(); i++)
      {
          if (typeFilter == getParentList().get(i)->getObjectClass())
             count++;
      }
   }
   unlockParentList();
   return count;
}

/**
 * Check if this object has at least one parent accessible by given user
 */
bool NetObj::hasAccessibleParents(uint32_t userId, uint64_t requiredRights) const
{
   bool result = false;
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
   {
       if (getParentList().get(i)->checkAccessRights(userId, requiredRights))
       {
          result = true;
          break;
       }
   }
   unlockParentList();
   return result;
}

/**
 * FInd child object by name (with optional class filter)
 */
shared_ptr<NetObj> NetObj::findChildObject(const TCHAR *name, int typeFilter) const
{
   shared_ptr<NetObj> object;
	readLockChildList();
	for(int i = 0; i < getChildList().size(); i++)
	{
	   NetObj *o = getChildList().get(i);
      if (((typeFilter == -1) || (typeFilter == o->getObjectClass())) && !_tcsicmp(name, o->getName()))
      {
         object = o->self();
         break;
      }
	}
	unlockChildList();
	return object;
}

/**
 * Find child node by IP address
 */
shared_ptr<Node> NetObj::findChildNode(const InetAddress& addr) const
{
   shared_ptr<Node> node;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_NODE) && addr.equals(static_cast<Node*>(curr)->getIpAddress()))
      {
         node = static_cast<Node*>(curr)->self();
         break;
      }
   }
   unlockChildList();
   return node;
}

/**
 * Update indexes for this object and all sub-objects
 */
void NetObj::updateObjectIndexes()
{
   NetObjInsert(self(), false, false);
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObjInsert(getChildList().getShared(i), false, false);
   }
   unlockChildList();
}

/**
 * Called by client session handler to check if threshold summary should
 * be shown for this object. Default implementation always returns false.
 */
bool NetObj::showThresholdSummary() const
{
	return false;
}

/**
 * Must return true if object is a possible event source
 */
bool NetObj::isEventSource() const
{
   return false;
}

/**
 * Must return true if object is a possible data collection target
 */
bool NetObj::isDataCollectionTarget() const
{
   return false;
}

/**
 * Must return true if object is a container object
 */
bool NetObj::isContainerObject() const
{
   return false;
}

/**
 * Validate binding of this object to given parent object beyond class compatibility
 * (which is checked by IsValidParentClass()). Called before this object is linked to the
 * parent, with no object locks held. If replacedParent is not null, binding is part of an
 * object move and replacedParent (current parent of this object) is removed before the new
 * parent is linked; implementation should treat it as already removed. Default implementation
 * accepts any parent.
 */
uint32_t NetObj::validateParent(const NetObj& parent, const NetObj *replacedParent) const
{
   return RCC_SUCCESS;
}

/**
 * Get module data
 */
ModuleData *NetObj::getModuleData(const TCHAR *module)
{
   m_moduleDataLock.lock();
   ModuleData *data = (m_moduleData != nullptr) ? m_moduleData->get(module) : nullptr;
   m_moduleDataLock.unlock();
   return data;
}

/**
 * Set module data
 */
void NetObj::setModuleData(const TCHAR *module, ModuleData *data)
{
   m_moduleDataLock.lock();
   if (m_moduleData == nullptr)
      m_moduleData = new StringObjectMap<ModuleData>(Ownership::True);
   m_moduleData->set(module, data);
   m_moduleDataLock.unlock();
}


/**
 * Add new location entry
 */
void NetObj::updateGeoLocationHistory(GeoLocation location)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   if (!isGeoLocationHistoryTableExists(hdb))
   {
      nxlog_debug_tag(DEBUG_TAG_GEOLOCATION, 4, _T("NetObj::updateGeoLocationHistory: Geolocation history table will be created for object %s [%d]"), m_name, m_id);
      if (!createGeoLocationHistoryTable(hdb))
      {
         nxlog_debug_tag(DEBUG_TAG_GEOLOCATION, 4, _T("NetObj::updateGeoLocationHistory: Error creating geolocation history table for object %s [%d]"), m_name, m_id);
         DBConnectionPoolReleaseConnection(hdb);
         return;
      }
   }

   bool isSamePlace;
   double latitude = 0;
   double longitude = 0;
   uint32_t accuracy = 0;
   time_t startTimestamp = 0;
   DB_RESULT hResult;

	const TCHAR *query;
	switch(g_dbSyntax)
	{
		case DB_SYNTAX_ORACLE:
			query = _T("SELECT * FROM (SELECT latitude,longitude,accuracy,start_timestamp FROM gps_history_%u ORDER BY start_timestamp DESC) WHERE ROWNUM<=1");
			break;
		case DB_SYNTAX_MSSQL:
			query = _T("SELECT TOP 1 latitude,longitude,accuracy,start_timestamp FROM gps_history_%u ORDER BY start_timestamp DESC");
			break;
		case DB_SYNTAX_DB2:
			query = _T("SELECT latitude,longitude,accuracy,start_timestamp FROM gps_history_%u ORDER BY start_timestamp DESC FETCH FIRST 200 ROWS ONLY");
			break;
		default:
			query = _T("SELECT latitude,longitude,accuracy,start_timestamp FROM gps_history_%u ORDER BY start_timestamp DESC LIMIT 1");
			break;
	}
   TCHAR preparedQuery[256];
	_sntprintf(preparedQuery, 256, query, m_id);
	DB_STATEMENT hStmt = DBPrepare(hdb, preparedQuery);

   if (hStmt == nullptr)
		goto onFail;

   hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
		goto onFail;
   if (DBGetNumRows(hResult) > 0)
   {
      latitude = DBGetFieldDouble(hResult, 0, 0);
      longitude = DBGetFieldDouble(hResult, 0, 1);
      accuracy = DBGetFieldLong(hResult, 0, 2);
      startTimestamp = static_cast<time_t>(DBGetFieldUInt64(hResult, 0, 3));
      isSamePlace = location.sameLocation(latitude, longitude, accuracy);
   }
   else
   {
      isSamePlace = false;
   }
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   if (location.getTimestamp() > startTimestamp)
   {
      if (isSamePlace)
      {
         TCHAR query[256];
         _sntprintf(query, 256, _T("UPDATE gps_history_%u SET end_timestamp=? WHERE start_timestamp=?"), m_id);
         hStmt = DBPrepare(hdb, query);
         if (hStmt == nullptr)
            goto onFail;
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(location.getTimestamp()));
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(startTimestamp));
      }
      else
      {
         TCHAR query[256];
         _sntprintf(query, 256, _T("INSERT INTO gps_history_%u (latitude,longitude,accuracy,start_timestamp,end_timestamp) VALUES (?,?,?,?,?)"), m_id);
         hStmt = DBPrepare(hdb, query);
         if (hStmt == nullptr)
            goto onFail;

         TCHAR lat[32], lon[32];
         _sntprintf(lat, 32, _T("%f"), location.getLatitude());
         _sntprintf(lon, 32, _T("%f"), location.getLongitude());

         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, lat, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, lon, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, location.getAccuracy());
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(location.getTimestamp()));
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(location.getTimestamp()));
      }

      if (!DBExecute(hStmt))
      {
         nxlog_debug_tag(DEBUG_TAG_GEOLOCATION, 1, _T("NetObj::updateGeoLocationHistory(%s [%d]): Failed to add location to history (new=[%f, %f, %u, %u] last=[%f, %f, %u, %u])"),
               m_name, m_id, location.getLatitude(), location.getLongitude(), location.getAccuracy(), static_cast<uint32_t>(location.getTimestamp()), latitude, longitude, accuracy, startTimestamp);
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_GEOLOCATION, 1, _T("NetObj::updateGeoLocationHistory(%s [%d]): location ignored because it is older than last known position (new=[%f, %f, %u, %u] last=[%f, %f, %u, %u])"),
            m_name, m_id, location.getLatitude(), location.getLongitude(), location.getAccuracy(), static_cast<uint32_t>(location.getTimestamp()), latitude, longitude, accuracy, startTimestamp);
   }

   DBConnectionPoolReleaseConnection(hdb);
   return;

onFail:
   if (hStmt != nullptr)
      DBFreeStatement(hStmt);
   nxlog_debug_tag(DEBUG_TAG_GEOLOCATION, 4, _T("NetObj::updateGeoLocationHistory(%s [%d]): Failed to add location to history"), m_name, m_id);
   DBConnectionPoolReleaseConnection(hdb);
   return;
}

/**
 * Check if given data table exist
 */
bool NetObj::isGeoLocationHistoryTableExists(DB_HANDLE hdb) const
{
   TCHAR table[256];
   _sntprintf(table, 256, _T("gps_history_%u"), m_id);
   int rc = DBIsTableExist(hdb, table);
   if (rc == DBIsTableExist_Failure)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_GEOLOCATION, _T("Call to DBIsTableExist(\"%s\") failed"), table);
   }
   return rc != DBIsTableExist_NotFound;
}

/**
 * Create table for storing geolocation history for this object
 */
bool NetObj::createGeoLocationHistoryTable(DB_HANDLE hdb)
{
   TCHAR query[256], queryTemplate[256];
   MetaDataReadStr(_T("LocationHistory"), queryTemplate, 256, _T(""));
   _sntprintf(query, 256, queryTemplate, m_id);
   return DBQuery(hdb, query);
}

/**
 * Clean geolocation historical data
 */
void NetObj::cleanGeoLocationHistoryTable(DB_HANDLE hdb, int64_t retentionTime)
{
   if (isGeoLocationHistoryTableExists(hdb))
   {
      TCHAR query[256];
      _sntprintf(query, 256, _T("DELETE FROM gps_history_%u WHERE start_timestamp<") INT64_FMT, m_id, retentionTime);
      DBQuery(hdb, query);
   }
}

/**
 * Set status calculation method
 */
void NetObj::setStatusCalculation(int method, int arg1, int arg2, int arg3, int arg4)
{
   lockProperties();
   m_statusCalcAlg = method;
   switch(method)
   {
      case SA_CALCULATE_SINGLE_THRESHOLD:
         m_statusSingleThreshold = arg1;
         break;
      case SA_CALCULATE_MULTIPLE_THRESHOLDS:
         m_statusThresholds[0] = arg1;
         m_statusThresholds[1] = arg2;
         m_statusThresholds[2] = arg3;
         m_statusThresholds[3] = arg4;
         break;
      default:
         break;
   }
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Set status propagation method
 */
void NetObj::setStatusPropagation(int method, int arg1, int arg2, int arg3, int arg4)
{
   lockProperties();
   m_statusPropAlg = method;
   switch(method)
   {
      case SA_PROPAGATE_FIXED:
         m_fixedStatus = arg1;
         break;
      case SA_PROPAGATE_RELATIVE:
         m_statusShift = arg1;
         break;
      case SA_PROPAGATE_TRANSLATED:
         m_statusTranslation[0] = arg1;
         m_statusTranslation[1] = arg2;
         m_statusTranslation[2] = arg3;
         m_statusTranslation[3] = arg4;
         break;
      default:
         break;
   }
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Set geographical location
 */
void NetObj::setGeoLocation(const GeoLocation& geoLocation)
{
   lockProperties();
   if (!m_geoLocation.equals(geoLocation))
   {
      m_geoLocation = geoLocation;
      TCHAR key[32];
      _sntprintf(key, 32, _T("GLupd-%u"), m_id);
      ThreadPoolExecuteSerialized(g_mainThreadPool, key, self(), &NetObj::updateGeoLocationHistory, m_geoLocation);
      setModified(MODIFY_COMMON_PROPERTIES);
   }
   unlockProperties();
}

/**
 * Enter maintenance mode
 */
void NetObj::enterMaintenanceMode(uint32_t userId, const TCHAR *comments)
{
   nxlog_debug_tag(DEBUG_TAG_MAINTENANCE, 4, _T("Entering maintenance mode for object %s [%d] (%s)"), m_name, m_id, getObjectClassName());

   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& child : *children)
   {
      if (child->getStatus() != STATUS_UNMANAGED)
         child->enterMaintenanceMode(userId, comments);
   }
}

/**
 * Leave maintenance mode
 */
void NetObj::leaveMaintenanceMode(uint32_t userId)
{
   nxlog_debug_tag(DEBUG_TAG_MAINTENANCE, 4, _T("Leaving maintenance mode for object %s [%d] (%s)"), m_name, m_id, getObjectClassName());

   unique_ptr<SharedObjectArray<NetObj>> children = getChildren();
   for(const shared_ptr<NetObj>& child : *children)
   {
      if (child->getStatus() != STATUS_UNMANAGED)
         child->leaveMaintenanceMode(userId);
   }
}

/**
 * Update "maintenance scheduled" indicator (calculated from pending scheduled maintenance tasks)
 */
void NetObj::setMaintenanceScheduled(bool scheduled)
{
   lockProperties();
   if (m_maintenanceScheduled != scheduled)
   {
      m_maintenanceScheduled = scheduled;
      setModified(MODIFY_RUNTIME);
   }
   unlockProperties();
}

/**
 * Update maintenance event ID (used after monitoring state reset to match regenerated event)
 */
void NetObj::updateMaintenanceEventId(uint64_t eventId)
{
   lockProperties();
   m_maintenanceEventId = eventId;
   m_maintenanceStartTime = time(nullptr);
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *NetObj::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslNetObjClass, new shared_ptr<NetObj>(self())));
}

/**
 * Execute hook script
 *
 * @param hookName hook name. Will find and execute script named Hook::hookName
 */
void NetObj::executeHookScript(const TCHAR *hookName)
{
   if (g_flags & AF_SHUTDOWN)
      return;

   TCHAR scriptName[MAX_PATH] = _T("Hook::");
   _tcslcpy(&scriptName[6], hookName, MAX_PATH - 6);
   ScriptVMHandle vm = CreateServerScriptVM(scriptName, self());
   if (!vm.isValid())
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 7, _T("NetObj::executeHookScript(%s [%u]): hook script \"%s\" %s"), m_name, m_id,
               scriptName, (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY) ? _T("is empty") : _T("not found"));
      return;
   }

   vm->setUserData(this);
   if (!vm->run())
   {
      nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("NetObj::executeHookScript(%s [%u]): hook script \"%s\" execution error: %s"),
                m_name, m_id, scriptName, vm->getErrorText());
      ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, vm->getErrorText(), scriptName);
      sendPollerMsg(PollOutputLevel::FAILURE, _T("Runtime error in hook script %s (%s)"), scriptName, vm->getErrorText());
   }
   vm.destroy();
}

/**
 * Serialize object to JSON. Flags are combination of OBJECT_JSON_* values. Server-internal custom attributes
 * (prefixed with $$) are never included. Values that change during normal operation (poll state, counters,
 * measured values, operational state) are included only with OBJECT_JSON_RUNTIME_DATA, so snapshots taken
 * without it (audit log) differ only in configuration.
 */
json_t *NetObj::toJson(uint32_t flags)
{
   json_t *root = json_object();

   lockProperties();
   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "class", json_string(getObjectClassNameA()));
   json_object_set_new(root, "timestamp", json_time_string(m_timestamp));
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "alias", json_string_t(m_alias));
   json_object_set_new(root, "commentsSource", json_string_t(m_commentsSource));
   json_object_set_new(root, "comments", json_string_t(m_comments));
   json_object_set_new(root, "status", json_integer(m_status));
   json_object_set_new(root, "statusText", json_string_t(GetStatusAsText(m_status, false)));
   json_object_set_new(root, "statusCalcAlg", json_integer(m_statusCalcAlg));
   json_object_set_new(root, "statusPropAlg", json_integer(m_statusPropAlg));
   json_object_set_new(root, "fixedStatus", json_integer(m_fixedStatus));
   json_object_set_new(root, "statusShift", json_integer(m_statusShift));
   json_object_set_new(root, "statusTranslation", json_integer_array(m_statusTranslation, 4));
   json_object_set_new(root, "statusSingleThreshold", json_integer(m_statusSingleThreshold));
   json_object_set_new(root, "statusThresholds", json_integer_array(m_statusThresholds, 4));
   json_object_set_new(root, "maintenanceEventId", json_integer(m_maintenanceEventId));
   json_object_set_new(root, "maintenanceInitiator", json_integer(m_maintenanceInitiator));
   json_object_set_new(root, "isMaintenanceScheduled", json_boolean(m_maintenanceScheduled));
   json_object_set_new(root, "mapImage", m_mapImage.toJson());
   json_object_set_new(root, "geoLocation", m_geoLocation.toJson());
   json_object_set_new(root, "postalAddress", m_postalAddress.toJson());
   json_object_set_new(root, "drilldownObjectId", json_integer(m_drilldownObjectId));
   json_object_set_new(root, "dashboards", m_dashboards.toJson());
   json_object_set_new(root, "urls", json_object_array(m_urls));
   json_object_set_new(root, "accessList", m_accessList.toJson());
   json_object_set_new(root, "inheritAccessRights", json_boolean(m_inheritAccessRights));
   json_object_set_new(root, "trustedObjects", (m_trustedObjects != nullptr) ? m_trustedObjects->toJson() : json_array());
   json_object_set_new(root, "creationTime", json_time_string(m_creationTime));
   json_object_set_new(root, "categoryId", json_integer(m_categoryId));
   json_object_set_new(root, "assetId", json_integer(m_assetId));
   json_object_set_new(root, "aiHint", json_string_t(m_aiHint));

   wchar_t timeZoneName[64];
   char timeZoneRule[128];
   uint32_t timeZoneSource = 0;
   if (readTimeZoneAttribute(timeZoneName, 64, timeZoneRule, sizeof(timeZoneRule), &timeZoneSource))
   {
      json_object_set_new(root, "timeZone", json_string_t(timeZoneName));
      json_object_set_new(root, "timeZoneRule", json_string(timeZoneRule));
   }
   else
   {
      json_object_set_new(root, "timeZone", json_null());
      json_object_set_new(root, "timeZoneRule", json_null());
   }
   json_object_set_new(root, "timeZoneSource", json_integer(timeZoneSource));

   json_t *customAttributes = json_array();
   bool includeServerSideAttributes = (flags & OBJECT_JSON_SERVER_SIDE_ATTRIBUTES) != 0;
   forEachCustomAttribute(
      [customAttributes, includeServerSideAttributes] (const TCHAR *key, const CustomAttribute *attr) -> EnumerationCallbackResult
      {
         if ((key[0] != L'$') || (includeServerSideAttributes && !IsInternalCustomAttribute(key)))
            json_array_append_new(customAttributes, attr->toJson(key));
         return _CONTINUE;
      });
   json_object_set_new(root, "customAttributes", customAttributes);
   unlockProperties();

   json_t *children = json_array();
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      json_array_append_new(children, json_integer(getChildList().get(i)->getId()));
   unlockChildList();
   json_object_set_new(root, "children", children);

   json_t *parents = json_array();
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
      json_array_append_new(parents, json_integer(getParentList().get(i)->getId()));
   unlockParentList();
   json_object_set_new(root, "parents", parents);

   json_t *responsibleUsers = json_array();
   lockResponsibleUsersList();
   if (m_responsibleUsers != nullptr)
   {
      for(int i = 0; i < m_responsibleUsers->size(); i++)
      {
         ResponsibleUser *r = m_responsibleUsers->get(i);
         json_t *jr = json_object();
         json_object_set_new(jr, "userId", json_integer(r->userId));
         json_object_set_new(jr, "tag", json_string_t(r->tag));
         json_array_append_new(responsibleUsers, jr);
      }
   }
   unlockResponsibleUsersList();
   json_object_set_new(root, "responsibleUsers", responsibleUsers);

   m_moduleDataLock.lock();
   if (m_moduleData != nullptr)
   {
      json_t *moduleData = json_object();
      m_moduleData->forEach(
         [moduleData] (const TCHAR *key, const ModuleData *value) -> EnumerationCallbackResult
         {
            char mbname[128];
            wchar_to_utf8(key, -1, mbname, 128);
            json_object_set_new(moduleData, mbname, value->toJson());
            return _CONTINUE;
         });
      json_object_set_new(root, "moduleData", moduleData);
   }
   m_moduleDataLock.unlock();

   if ((flags & OBJECT_JSON_RUNTIME_DATA) && isPollable())
      getAsPollable()->pollStateToJson(root);

   return root;
}

/**
 * Expand script macro - free function version accepting shared_ptr<NetObj>
 */
static void ExpandScriptMacro(const wchar_t *scriptName, const Alarm *alarm, const Event *event,
   const shared_ptr<NetObj>& object, const shared_ptr<DCObjectInfo>& dci, StringBuffer *output)
{
   wchar_t name[256];
   wcslcpy(name, scriptName, 256);

   const wchar_t *objName = (object != nullptr) ? object->getName() : L"<no object>";
   uint32_t objId = (object != nullptr) ? object->getId() : 0;

   // Arguments can be provided as script_name(arg1, arg2, ... argN)
   wchar_t *p = wcschr(name, L'(');
   if (p != nullptr)
   {
      size_t l = wcslen(name) - 1;
      if (name[l] != L')')
      {
         nxlog_debug_tag(L"obj.macro", 6, L"ExpandText(%s [%u], %s): missing closing parenthesis in macro \"%%[%s]\"", objName, objId, (event != nullptr) ? event->getName() : L"<no event>", name);
         return;
      }
      name[l] = 0;
      *p = 0;
      Trim(name);
   }

   // Entry point can be given in form script.entry_point or script/entry_point
   char entryPoint[MAX_IDENTIFIER_LENGTH];
   ExtractScriptEntryPoint(name, entryPoint);

   shared_ptr<DCObjectInfo> effectiveDCI(dci);
   if ((effectiveDCI == nullptr) && (event != nullptr) && (event->getDciId() != 0) && (object != nullptr) && object->isDataCollectionTarget())
   {
      shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget*>(object.get())->getDCObjectById(event->getDciId(), 0);
      if (dcObject != nullptr)
         effectiveDCI = dcObject->createDescriptor();
      else
         nxlog_debug_tag(L"obj.macro", 5, L"DCI ID is set to %u for event %s [" UINT64_FMT L"] but no such DCI exists", event->getDciId(), event->getName(), event->getId());
   }
   NXSL_VM *vm = CreateServerScriptVM(name, object, effectiveDCI);
   if (vm != nullptr)
   {
      SetRestrictedSecurityContext(vm);
      if (event != nullptr)
         vm->setGlobalVariable("$event", vm->createValue(vm->createObject(&g_nxslEventClass, event, true)));
      if (alarm != nullptr)
      {
         vm->setGlobalVariable("$alarm", vm->createValue(vm->createObject(&g_nxslAlarmClass, alarm, true)));
         vm->setGlobalVariable("$alarmMessage", vm->createValue(alarm->getMessage()));
         vm->setGlobalVariable("$alarmKey", vm->createValue(alarm->getKey()));
      }

      ObjectRefArray<NXSL_Value> args(16, 16);
      if ((p == nullptr) || ParseValueList(vm, &p, args, true))
      {
         if (vm->run(args, (entryPoint[0] != 0) ? entryPoint : nullptr))
         {
            NXSL_Value *result = vm->getResult();
            const TCHAR *temp = result->getValueAsCString();
            if (temp != nullptr)
            {
               output->append(temp);
               nxlog_debug_tag(L"obj.macro", 6, L"ExpandText(%s [%u], %s): Script \"%s\" executed successfully",
                  objName, objId, (event != nullptr) ? event->getName() : L"<no event>", name);
            }
         }
         else
         {
            nxlog_debug_tag(L"obj.macro", 6, L"ExpandText(%s [%u], %s): Script \"%s\" execution error (%s)",
                  objName, objId, (event != nullptr) ? event->getName() : L"<no event>", name, vm->getErrorText());
            if (object != nullptr)
               ReportScriptError(SCRIPT_CONTEXT_OBJECT, object.get(), 0, vm->getErrorText(), name);
         }
      }
      else
      {
         nxlog_debug_tag(_T("obj.macro"), 6, _T("ExpandText(%s [%u], %s): cannot parse argument list in macro \"%%[%s]\""),
            objName, objId, (event != nullptr) ? event->getName() : _T("<no event>"), scriptName);
      }
      delete vm;
   }
   else
   {
      nxlog_debug_tag(_T("obj.macro"), 6, _T("ExpandText(%s [%u], %s): Cannot find script \"%s\""), objName, objId, (event != nullptr) ? event->getName() : _T("<no event>"), name);
   }
}

/**
 * Expand text with macros
 */
StringBuffer NXCORE_EXPORTABLE ExpandText(const wchar_t *textTemplate, const shared_ptr<NetObj>& object, const Alarm *alarm,
   const Event *event, shared_ptr<DCObjectInfo> dci, const TCHAR *userName,
   const TCHAR *objectName, const TCHAR *instance, const StringMap *inputFields, const StringList *args)
{
   if (textTemplate == nullptr)
      return StringBuffer();

   TCHAR buffer[256];
   int i;

   nxlog_debug_tag(L"obj.macro", 7, L"ExpandText(sourceObject=%u template='%s' alarm=%u event=" UINT64_FMT L" instance='%s')",
             (object != nullptr) ? object->getId() : 0, CHECK_NULL(textTemplate),
             (alarm == nullptr) ? 0 : alarm->getAlarmId(), (event == nullptr) ? 0 : event->getId(),
             CHECK_NULL(instance));

   bool eventNotFound = false;
   Event *loadedEvent = nullptr;
   auto loadEvent = [alarm, &event, &eventNotFound, &loadedEvent]() -> bool
      {
         if ((event == nullptr) && !eventNotFound && (alarm != nullptr))
         {
            event = loadedEvent = LoadEventFromDatabase(alarm->getSourceEventId());
            eventNotFound = (event == nullptr);
         }
         return event != nullptr;
      };

   bool dciNotFound = false;
   auto findDCI = [alarm, event, &dci, &dciNotFound]() -> bool
      {
         if ((dci == nullptr) && !dciNotFound && ((alarm != nullptr) || (event != nullptr)))
         {
            shared_ptr<NetObj> sourceObject;
            uint32_t dciId = 0;
            if (alarm != nullptr)
            {
               if (alarm->getDciId() != 0)
               {
                  dciId = alarm->getDciId();
                  sourceObject = FindObjectById(alarm->getSourceObject());
               }
            }
            else if (event != nullptr)
            {
               if (event->getDciId() != 0)
               {
                  dciId = event->getDciId();
                  sourceObject = FindObjectById(event->getSourceId());
               }
            }
            if (sourceObject != nullptr && sourceObject->isDataCollectionTarget())
            {
               shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget&>(*sourceObject).getDCObjectById(dciId, 0);
               if (dcObject != nullptr)
               {
                  dci = dcObject->createDescriptor();
               }
            }
            dciNotFound = (dci == nullptr);
         }
         return dci != nullptr;
      };

   StringBuffer output;
   for(const wchar_t *curr = textTemplate; *curr != 0; curr++)
   {
      if (*curr != '%')
      {
         output.append(*curr);
         continue;
      }

      curr++;
      if (*curr == 0)
      {
         curr--;
         break;   // Abnormal loop termination
      }

      // Optional "~" modifier requests URL encoding of macro value
      bool urlEncode = false;
      if (*curr == '~')
      {
         curr++;
         if (*curr == 0)
            break;   // Abnormal loop termination
         urlEncode = true;
      }
      size_t valueStart = output.length();

      switch(*curr)
      {
         case '%':
            output.append(_T('%'));
            break;
         case 'a':   // IP address of event source
            if (object != nullptr)
               output.append(object->getPrimaryIpAddress().toString(buffer));
            break;
         case 'A':   // Associated alarm message
            if (alarm != nullptr)
            {
               output.append(alarm->getMessage());
            }
            else if (event != nullptr)
            {
               output.append(event->getLastAlarmMessage());
            }
            break;
         case 'c':   // Event code
            output.append((loadEvent()) ? event->getCode() : 0);
            break;
         case 'C':   // Object comments
            if (object != nullptr)
               output.append(object->getComments().cstr());
            break;
         case 'd':   // DCI description
            if (findDCI())
               output.append(dci->getDescription());
            break;
         case 'D':   // DCI comments
            if (findDCI())
               output.append(dci->getComments());
            break;
         case 'E':   // Concatenated event tags
            if (loadEvent())
            {
               event->getTagsAsList(&output);
            }
            break;
         case 'g':   // Source object's GUID
            if (object != nullptr)
               output.append(object->getGuid());
            break;
         case 'i':   // Source object identifier in form 0xhhhhhhhh
            if (object != nullptr)
               output.append(object->getId(), L"0x%08X");
            else if (event != nullptr)
               output.append(event->getSourceId(), L"0x%08X");
            break;
         case 'I':   // Source object identifier in decimal form
            if (object != nullptr)
               output.append(object->getId());
            else if (event != nullptr)
               output.append(event->getSourceId());
            break;
         case 'K':   // Associated alarm key
            if (alarm != nullptr)
            {
               output.append(alarm->getKey());
            }
            else if (event != nullptr)
            {
               output.append(event->getLastAlarmKey());
            }
            break;
         case 'L':   // Object alias
            if (object != nullptr)
               output.append(object->getAlias().cstr());
            break;
         case 'm':
            if (loadEvent())
            {
               output.append(event->getMessage());
            }
            break;
         case 'M':   // Custom message (usually set by matching script in EPP)
            if (loadEvent())
            {
               output.append(event->getCustomMessage());
            }
            break;
         case 'n':   // Name of event source
            if (objectName != nullptr)
               output.append(objectName);
            else if (object != nullptr)
               output.append(object->getName());
            else
               output.append(L"[unknown]");
            break;
         case 'N':   // Event name
            if (loadEvent())
            {
               output.append(event->getName());
            }
            break;
         case 's':   // Severity code
            if (loadEvent())
            {
               output.append(static_cast<int32_t>(event->getSeverity()));
            }
            break;
         case 'S':   // Severity text
            if (loadEvent())
            {
               output.append(GetStatusAsText(event->getSeverity(), false));
            }
            break;
         case 't':   // Event's timestamp
            output.append(FormatTimestamp((loadEvent()) ? event->getTimestamp() : time(nullptr), buffer));
            break;
         case 'T':   // Event's timestamp as number of seconds since epoch
            output.append(static_cast<int64_t>((loadEvent()) ? event->getTimestamp() : time(nullptr)));
            break;
         case 'u':   // IP address in URL compatible form ([addr] for IPv6, addr for IPv4)
            if (object != nullptr)
            {
               if (object->getPrimaryIpAddress().getFamily() == AF_INET6)
               {
                  output.append(_T('['));
                  output.append(object->getPrimaryIpAddress().toString(buffer));
                  output.append(_T(']'));
               }
               else
               {
                  output.append(object->getPrimaryIpAddress().toString(buffer));
               }
            }
            break;
         case 'U':   // User name
            output.append(userName);
            break;
         case 'v':   // NetXMS server version
            output.append(NETXMS_VERSION_STRING);
            break;
         case 'y': // alarm state
            if (alarm != nullptr)
            {
               output.append(static_cast<int32_t>(alarm->getState()));
            }
            break;
         case 'Y': // alarm ID
            if (alarm != nullptr)
            {
               output.append(alarm->getAlarmId());
            }
            break;
         case 'z':   // Zone UIN
            if (object != nullptr)
               output.append(object->getZoneUIN());
            else
               output.append(static_cast<int32_t>(0));
            break;
         case 'Z':   // Zone name
            if (object != nullptr && IsZoningEnabled())
            {
               shared_ptr<Zone> zone = FindZoneByUIN(object->getZoneUIN());
               if (zone != nullptr)
               {
                  output.append(zone->getName());
               }
               else
               {
                  output.append(_T('['));
                  output.append(object->getZoneUIN());
                  output.append(_T(']'));
               }
            }
            break;
         case '0':
         case '1':
         case '2':
         case '3':
         case '4':
         case '5':
         case '6':
         case '7':
         case '8':
         case '9':
            buffer[0] = *curr;
            if (isdigit(*(curr + 1)))
            {
               curr++;
               buffer[1] = *curr;
               buffer[2] = 0;
            }
            else
            {
               buffer[1] = 0;
            }
            if (loadEvent())
               output.append(event->getParameterList()->get(_tcstol(buffer, nullptr, 10) - 1));
            else if (args != nullptr)
               output.append(args->get(_tcstol(buffer, nullptr, 10) - 1));
            break;
         case '[':   // Script
            for(i = 0, curr++; (*curr != ']') && (*curr != 0) && (i < 255); curr++)
            {
               buffer[i++] = *curr;
            }
            if (*curr == 0)  // no terminating ]
            {
               curr--;
            }
            else
            {
               buffer[i] = 0;
               loadEvent();
               if (object != nullptr)
                  ExpandScriptMacro(buffer, alarm, event, object, dci, &output);
               else
                  nxlog_debug_tag(L"obj.macro", 6, L"ExpandText: skipping script macro \"%s\" - no object context", buffer);
            }
            break;
         case '{':   // Custom attribute
            for(i = 0, curr++; (*curr != '}') && (*curr != 0) && (i < 255); curr++)
            {
               buffer[i++] = *curr;
            }
            if (*curr == 0)  // no terminating }
            {
               curr--;
            }
            else
            {
               buffer[i] = 0;
               wchar_t *defaultValue = wcschr(buffer, L':');
               if (defaultValue != nullptr)
               {
                  *defaultValue = 0;
                  defaultValue++;
               }
               TrimW(buffer);
               wchar_t *v = nullptr;
               if ((object != nullptr) && !IsInternalCustomAttribute(buffer))
               {
                  if (instance != nullptr)
                  {
                     wchar_t tmp[256];
                     nx_swprintf(tmp, 256, L"%s::%s", buffer, instance);
                     tmp[255] = 0;
                     v = object->getCustomAttributeCopy(tmp);
                  }
                  else if (loadEvent())
                  {
                     const StringList *names = event->getParameterNames();
                     int index = names->indexOfIgnoreCase(L"instance");
                     if (index != -1)
                     {
                        wchar_t tmp[256];
                        nx_swprintf(tmp, 256, L"%s::%s", buffer, event->getParameter(index));
                        tmp[255] = 0;
                        v = object->getCustomAttributeCopy(tmp);
                     }
                  }
                  if (v == nullptr)
                     v = object->getCustomAttributeCopy(buffer);
               }
               if (v != nullptr)
                  output.appendPreallocated(v);
               else if (defaultValue != nullptr)
                  output.append(defaultValue);
            }
            break;
         case '(':   // Special macros and input fields
            for(i = 0, curr++; (*curr != ')') && (*curr != 0) && (i < 255); curr++)
            {
               buffer[i++] = *curr;
            }
            if (*curr == 0)  // no terminating )
            {
               curr--;
            }
            else
            {
               buffer[i] = 0;
               Trim(buffer);

               // Built-in special macros
               if (!wcscmp(buffer, L"nl"))
               {
                  output.append(L"\r\n");
               }
               else if (!wcscmp(buffer, L"cr"))
               {
                  output.append(L'\r');
               }
               else if (!wcscmp(buffer, L"lf"))
               {
                  output.append(L'\n');
               }
               else if (!wcscmp(buffer, L"tab"))
               {
                  output.append(L'\t');
               }
               else if (!wcsncmp(buffer, L"in:", 3))
               {
                  // Input field: %(in:fieldname)
                  if (inputFields != nullptr)
                  {
                     output.append(inputFields->get(buffer + 3));
                  }
               }
            }
            break;
         case '<':   // Named parameter
            for(i = 0, curr++; (*curr != '>') && (*curr != 0) && (i < 255); curr++)
            {
               buffer[i++] = *curr;
            }
            if (*curr == 0)  // no terminating >
            {
               curr--;
            }
            else if (loadEvent())
            {
               buffer[i] = 0;
               TCHAR *modifierEnd = _tcschr(buffer, _T('}'));
               StringList *list = nullptr;
               if (buffer[0] == '{' && modifierEnd != nullptr)
               {
                  *modifierEnd = 0;
                  list = new StringList(String::split(buffer + 1, _tcslen(buffer + 1), _T(","), true));
                  memmove(buffer, modifierEnd + 1, sizeof(TCHAR) * (_tcslen(modifierEnd + 1) + 1));
               }
               const TCHAR *defaultValue = _T("");
               TCHAR *tmp = _tcschr(buffer, _T(':'));
               if (tmp != nullptr)
               {
                  *tmp = 0;
                  defaultValue = tmp + 1;
               }
               Trim(buffer);

               const StringList *names = event->getParameterNames();
               shared_ptr<DCObjectInfo> formatDci(dci); // DCI used for formatting value
               if ((list != nullptr) && (formatDci == nullptr) && (event->getDciId() != 0) && (object != nullptr) && object->isDataCollectionTarget())
               {
                  shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget*>(object.get())->getDCObjectById(event->getDciId(), 0);
                  if (dcObject != nullptr)
                     formatDci = dcObject->createDescriptor();
                  else
                     nxlog_debug_tag(_T("obj.macro"), 5, _T("DCI ID is set to %u for event %s [") UINT64_FMT _T("] but no such DCI exists"), event->getDciId(), event->getName(), event->getId());
               }
               if ((list != nullptr) && (formatDci != nullptr))
               {
                  output.append(formatDci->formatValue(event->getParameter(names->indexOfIgnoreCase(buffer), defaultValue), list));
               }
               else
               {
                  output.append(event->getParameter(names->indexOfIgnoreCase(buffer), defaultValue));
               }

               delete list;
            }
            break;
         default:    // All other characters are invalid, ignore
            break;
      }

      if (urlEncode && (output.length() > valueStart))
      {
         String value = output.substring(valueStart, -1);
         output.truncate(valueStart);
         URLEncode(value, &output);
      }
   }
   if (loadedEvent != nullptr)
      delete loadedEvent;
   return output;
}

/**
 * Expand script macro - NetObj method delegating to free function
 */
void NetObj::expandScriptMacro(const wchar_t *scriptName, const Alarm *alarm, const Event *event, const shared_ptr<DCObjectInfo>& dci, StringBuffer *output)
{
   ExpandScriptMacro(scriptName, alarm, event, self(), dci, output);
}

/**
 * Internal function to get inherited list of responsible users for object
 */
void NetObj::getAllResponsibleUsersInternal(StructArray<ResponsibleUser> *list, const TCHAR *tag) const
{
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
   {
      NetObj *obj = getParentList().get(i);
      obj->lockResponsibleUsersList();
      if (obj->m_responsibleUsers != nullptr)
      {
         for(int n = 0; n < obj->m_responsibleUsers->size(); n++)
         {
            ResponsibleUser *r = obj->m_responsibleUsers->get(n);
            if ((tag != nullptr) && _tcscmp(r->tag, tag))
               continue;

            bool found = false;
            for(int m = 0; m < list->size(); m++)
            {
               if (list->get(m)->userId == r->userId)
               {
                  found = true;
                  break;
               }
            }
            if (!found)
            {
               ResponsibleUser inherited = *r;
               inherited.sourceObjectId = obj->getId();
               list->add(inherited);
            }
         }
      }
      obj->unlockResponsibleUsersList();
      getParentList().get(i)->getAllResponsibleUsersInternal(list, tag);
   }
   unlockParentList();
}

/**
 * Get all responsible users for object, including users inherited from ancestors.
 * Object's own entries come first; an inherited entry is skipped when the same user
 * is already in the list, so the nearest assignment wins. Each entry's sourceObjectId
 * is set to the ID of the object that contributed it.
 */
unique_ptr<StructArray<ResponsibleUser>> NetObj::getAllResponsibleUsers(const TCHAR *tag) const
{
   lockResponsibleUsersList();
   auto responsibleUsers = (m_responsibleUsers != nullptr) ?
            ((tag == nullptr) ? new StructArray<ResponsibleUser>(*m_responsibleUsers) : new StructArray<ResponsibleUser>(m_responsibleUsers->size(), 16)) : new StructArray<ResponsibleUser>(0, 16);
   if ((tag != nullptr) && (m_responsibleUsers != nullptr))
   {
      for(int i = 0; i < m_responsibleUsers->size(); i++)
      {
         ResponsibleUser *r = m_responsibleUsers->get(i);
         if (!_tcscmp(r->tag, tag))
            responsibleUsers->add(r);
      }
   }
   unlockResponsibleUsersList();

   for(int i = 0; i < responsibleUsers->size(); i++)
      responsibleUsers->get(i)->sourceObjectId = m_id;

   getAllResponsibleUsersInternal(responsibleUsers, tag);
   return unique_ptr<StructArray<ResponsibleUser>>(responsibleUsers);
}

/**
 * Set responsible users for object
 *
 * @param responsibleUsers new responsible users list, or nullptr to remove all responsible users
 * @param session client session that requested change (for event logging)
 */
void NetObj::setResponsibleUsers(StructArray<ResponsibleUser> *responsibleUsers, GenericClientSession *session)
{
   lockResponsibleUsersList();
   if ((m_responsibleUsers == nullptr) && (responsibleUsers != nullptr))
   {
      for(int i = 0; i < responsibleUsers->size(); i++)
      {
         const ResponsibleUser *user = responsibleUsers->get(i);
         wchar_t userName[MAX_USER_NAME], operatorName[MAX_USER_NAME];
         ResolveUserId(user->userId, userName, true);
         nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"New responsible user %s [%u] tag=%s on object %s [%u]", userName, user->userId, user->tag, m_name, m_id);
         EventBuilder(EVENT_RESPONSIBLE_USER_ADDED, GetServerEventSourceId())
            .param(L"userId", user->userId, EventBuilder::OBJECT_ID_FORMAT)
            .param(L"userName", userName)
            .param(L"tag", user->tag)
            .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
            .param(L"objectName", m_name)
            .param(L"operator", (session != nullptr) ? ResolveUserId(session->getUserId(), operatorName, true) : L"system")
            .post();
      }
   }
   else if ((m_responsibleUsers != nullptr) && (responsibleUsers == nullptr))
   {
      for(int i = 0; i < m_responsibleUsers->size(); i++)
      {
         const ResponsibleUser *user = m_responsibleUsers->get(i);
         wchar_t userName[MAX_USER_NAME], operatorName[MAX_USER_NAME];
         ResolveUserId(user->userId, userName, true);
         nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"Responsible user %s [%u] tag=\"%s\" removed from object %s [%u]", userName, user->userId, user->tag, m_name, m_id);
         EventBuilder(EVENT_RESPONSIBLE_USER_REMOVED, GetServerEventSourceId())
            .param(L"userId", user->userId, EventBuilder::OBJECT_ID_FORMAT)
            .param(L"userName", userName)
            .param(L"tag", user->tag)
            .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
            .param(L"objectName", m_name)
            .param(L"operator", (session != nullptr) ? ResolveUserId(session->getUserId(), operatorName, true) : L"system")
            .post();
      }
   }
   else if ((m_responsibleUsers != nullptr) && (responsibleUsers != nullptr))
   {
      for(int i = 0; i < m_responsibleUsers->size(); i++)
      {
         const ResponsibleUser *oldUser = m_responsibleUsers->get(i);
         bool found = false;
         for(int j = 0; j < responsibleUsers->size(); j++)
         {
            const ResponsibleUser *newUser = responsibleUsers->get(j);
            if (oldUser->userId == newUser->userId)
            {
               found = true;
               break;
            }
         }
         if (!found)
         {
            wchar_t userName[MAX_USER_NAME], operatorName[MAX_USER_NAME];
            ResolveUserId(oldUser->userId, userName, true);
            nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"Responsible user %s [%u] tag=\"%s\" removed from object %s [%u]", userName, oldUser->userId, oldUser->tag, m_name, m_id);
            EventBuilder(EVENT_RESPONSIBLE_USER_REMOVED, GetServerEventSourceId())
               .param(L"userId", oldUser->userId, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"userName", userName)
               .param(L"tag", oldUser->tag)
               .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"objectName", m_name)
               .param(L"operator", (session != nullptr) ? ResolveUserId(session->getUserId(), operatorName, true) : L"system")
               .post();
         }
      }
      for(int i = 0; i < responsibleUsers->size(); i++)
      {
         const ResponsibleUser *newUser = responsibleUsers->get(i);
         bool found = false;
         bool changed = false;
         wchar_t prevTag[MAX_RESPONSIBLE_USER_TAG_LEN];
         for(int j = 0; j < m_responsibleUsers->size(); j++)
         {
            const ResponsibleUser *oldUser = m_responsibleUsers->get(j);
            if (oldUser->userId == newUser->userId)
            {
               found = true;
               if (wcscmp(oldUser->tag, newUser->tag))
               {
                  wcslcpy(prevTag, oldUser->tag, MAX_RESPONSIBLE_USER_TAG_LEN);
                  changed = true;
               }
               break;
            }
         }
         if (!found)
         {
            wchar_t userName[MAX_USER_NAME], operatorName[MAX_USER_NAME];
            ResolveUserId(newUser->userId, userName, true);
            nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"New responsible user %s [%u] tag=%s on object %s [%u]", userName, newUser->userId, newUser->tag, m_name, m_id);
            EventBuilder(EVENT_RESPONSIBLE_USER_ADDED, GetServerEventSourceId())
               .param(L"userId", newUser->userId, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"userName", userName)
               .param(L"tag", newUser->tag)
               .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"objectName", m_name)
               .param(L"operator", (session != nullptr) ? ResolveUserId(session->getUserId(), operatorName, true) : L"system")
               .post();
         }
         else if (changed)
         {
            wchar_t userName[MAX_USER_NAME], operatorName[MAX_USER_NAME];
            ResolveUserId(newUser->userId, userName, true);
            nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"Responsible user %s [%u] tag changed \"%s\" -> \"%s\" on object %s [%u]", userName, newUser->userId, prevTag, newUser->tag, m_name, m_id);
            EventBuilder(EVENT_RESPONSIBLE_USER_MODIFIED, GetServerEventSourceId())
               .param(L"userId", newUser->userId, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"userName", userName)
               .param(L"tag", newUser->tag)
               .param(L"prevTag", prevTag)
               .param(L"objectId", m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(L"objectName", m_name)
               .param(L"operator", (session != nullptr) ? ResolveUserId(session->getUserId(), operatorName, true) : L"system")
               .post();
         }
      }
   }
   ENUMERATE_MODULES(pfOnResponsibleUserListChange)
   {
      CURRENT_MODULE.pfOnResponsibleUserListChange(this, m_responsibleUsers, responsibleUsers, session);
   }
   delete m_responsibleUsers;
   m_responsibleUsers = responsibleUsers;
   unlockResponsibleUsersList();
   markAsModified(MODIFY_RESPONSIBLE_USERS);
}

/**
 * Set list of responsible users from NXCP message
 */
void NetObj::setResponsibleUsersFromMessage(const NXCPMessage& msg, ClientSession *session)
{
   int count = msg.getFieldAsInt32(VID_RESPONSIBLE_USERS_COUNT);
   StructArray<ResponsibleUser> *responsibleUsers = (count > 0) ? new StructArray<ResponsibleUser>(count, 16) : nullptr;

   uint32_t fieldId = VID_RESPONSIBLE_USERS_BASE;
   for(int i = 0; i < count; i++)
   {
      ResponsibleUser *r = responsibleUsers->addPlaceholder();
      r->userId = msg.getFieldAsUInt32(fieldId++);
      msg.getFieldAsString(fieldId++, r->tag, MAX_RESPONSIBLE_USER_TAG_LEN);
      fieldId += 8;
   }

   setResponsibleUsers(responsibleUsers, session);
}

/**
 * Get copy of object's own responsible users list (not including users inherited
 * from parent objects). Returns an empty array if no users are configured.
 */
unique_ptr<StructArray<ResponsibleUser>> NetObj::getResponsibleUsers() const
{
   lockResponsibleUsersList();
   auto responsibleUsers = (m_responsibleUsers != nullptr) ?
            make_unique<StructArray<ResponsibleUser>>(*m_responsibleUsers) : make_unique<StructArray<ResponsibleUser>>(0, 16);
   unlockResponsibleUsersList();
   return responsibleUsers;
}

/**
 * Add or update single responsible user. If user is already in the list its tag
 * is updated, otherwise a new entry is appended. Change events are generated by
 * setResponsibleUsers().
 */
void NetObj::updateResponsibleUser(uint32_t userId, const wchar_t *tag, GenericClientSession *session)
{
   unique_ptr<StructArray<ResponsibleUser>> list = getResponsibleUsers();
   bool found = false;
   for(int i = 0; i < list->size(); i++)
   {
      ResponsibleUser *r = list->get(i);
      if (r->userId == userId)
      {
         wcslcpy(r->tag, CHECK_NULL_EX(tag), MAX_RESPONSIBLE_USER_TAG_LEN);
         found = true;
         break;
      }
   }
   if (!found)
   {
      ResponsibleUser *r = list->addPlaceholder();
      r->userId = userId;
      wcslcpy(r->tag, CHECK_NULL_EX(tag), MAX_RESPONSIBLE_USER_TAG_LEN);
   }
   setResponsibleUsers(list.release(), session);
}

/**
 * Delete single responsible user. Returns true if user was present and removed,
 * false if user was not in the list (list left unchanged). Change events are
 * generated by setResponsibleUsers().
 */
bool NetObj::deleteResponsibleUser(uint32_t userId, GenericClientSession *session)
{
   unique_ptr<StructArray<ResponsibleUser>> list = getResponsibleUsers();
   bool found = false;
   for(int i = 0; i < list->size(); i++)
   {
      if (list->get(i)->userId == userId)
      {
         list->remove(i);
         found = true;
         break;
      }
   }
   if (!found)
      return false;

   // Empty list is represented internally as null
   setResponsibleUsers(list->isEmpty() ? nullptr : list.release(), session);
   return true;
}

/**
 * Set port stop list from NXCP message
 */
void NetObj::setPortStopListFromMessage(const NXCPMessage& msg)
{
   int count = msg.getFieldAsInt32(VID_PORT_STOP_COUNT);

   // Empty list equals null list
   StructArray<PortStopEntry> *newList = nullptr;
   if (count > 0)
   {
      newList = new StructArray<PortStopEntry>(count);
      uint32_t fieldId = VID_PORT_STOP_LIST_BASE;
      for (int i = 0; i < count; i++)
      {
         PortStopEntry *e = newList->addPlaceholder();
         e->port = static_cast<uint16_t>(msg.getFieldAsUInt32(fieldId++));
         e->protocol = static_cast<char>(msg.getFieldAsInt16(fieldId++));
         fieldId += 8;
      }
   }

   lockPortStopList();
   delete m_portStopList;
   m_portStopList = newList;
   unlockPortStopList();

   markAsModified(MODIFY_PORT_STOP_LIST);
}

/**
 * Check if object has its own port stop list configured
 */
bool NetObj::hasOwnPortStopList() const
{
   lockPortStopList();
   bool hasOwn = (m_portStopList != nullptr);
   unlockPortStopList();
   return hasOwn;
}

/**
 * Get effective port stop list with inheritance
 * If object has its own list, use it. Otherwise, merge from all parents up to Zone.
 */
void NetObj::getEffectivePortStopList(IntegerArray<uint16_t> *tcpPorts, IntegerArray<uint16_t> *udpPorts) const
{
   // If this object has its own list, use it exclusively (stops inheritance)
   lockPortStopList();
   if (m_portStopList != nullptr)
   {
      for (int i = 0; i < m_portStopList->size(); i++)
      {
         PortStopEntry *e = m_portStopList->get(i);
         if ((e->protocol == 'T' || e->protocol == 'B') && (tcpPorts != nullptr))
            tcpPorts->add(e->port);
         if ((e->protocol == 'U' || e->protocol == 'B') && (udpPorts != nullptr))
            udpPorts->add(e->port);
      }
      unlockPortStopList();
      return;
   }
   unlockPortStopList();

   // Collect from parents
   HashSet<uint32_t> visited;
   visited.put(m_id);

   unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
   for (int i = 0; i < parents->size(); i++)
   {
      NetObj *parent = parents->get(i);
      int objClass = parent->getObjectClass();
      if ((objClass != OBJECT_CONTAINER) && (objClass != OBJECT_COLLECTOR) &&
          (objClass != OBJECT_FACILITY) && (objClass != OBJECT_POWERDOMAIN) && (objClass != OBJECT_COOLINGZONE) && (objClass != OBJECT_ROOM) &&
          (objClass != OBJECT_CLUSTER) && (objClass != OBJECT_SUBNET))
         continue;
      if (visited.contains(parent->getId()))
         continue;
      visited.put(parent->getId());

      // Get ports from this parent (only if it has its own list)
      parent->lockPortStopList();
      if (parent->m_portStopList != nullptr)
      {
         for (int j = 0; j < parent->m_portStopList->size(); j++)
         {
            PortStopEntry *e = parent->m_portStopList->get(j);
            if ((e->protocol == 'T' || e->protocol == 'B') && (tcpPorts != nullptr))
               tcpPorts->add(e->port);
            if ((e->protocol == 'U' || e->protocol == 'B') && (udpPorts != nullptr))
               udpPorts->add(e->port);
         }
      }
      parent->unlockPortStopList();
   }

   // Add zone-level list
   int32_t zoneUIN = getZoneUIN();
   if (zoneUIN != 0)
   {
      shared_ptr<Zone> zone = FindZoneByUIN(zoneUIN);
      if ((zone != nullptr) && !visited.contains(zone->getId()))
      {
         zone->lockPortStopList();
         if (zone->m_portStopList != nullptr)
         {
            for (int i = 0; i < zone->m_portStopList->size(); i++)
            {
               PortStopEntry *e = zone->m_portStopList->get(i);
               if ((e->protocol == 'T' || e->protocol == 'B') && (tcpPorts != nullptr))
                  tcpPorts->add(e->port);
               if ((e->protocol == 'U' || e->protocol == 'B') && (udpPorts != nullptr))
                  udpPorts->add(e->port);
            }
         }
         zone->unlockPortStopList();
      }
   }
}

/**
 * Check if specific port is blocked for this object (with inheritance)
 */
bool NetObj::isPortBlocked(uint16_t port, bool tcp) const
{
   IntegerArray<uint16_t> ports;
   if (tcp)
      getEffectivePortStopList(&ports, nullptr);
   else
      getEffectivePortStopList(nullptr, &ports);
   return ports.contains(port);
}

/**
 * Get values for virtual attributes
 */
bool NetObj::getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const
{
   ENUMERATE_MODULES(pfGetObjectAttribute)
   {
      if (CURRENT_MODULE.pfGetObjectAttribute(*this, name, value, isAllocated))
         return true;
   }
   return false;
}

/**
 * Add dashboard to associated dashboard list
 */
bool NetObj::addDashboard(uint32_t id)
{
   bool added = false;
   lockProperties();
   if (!m_dashboards.contains(id))
   {
      m_dashboards.add(id);
      setModified(MODIFY_DASHBOARD_LIST);
      added = true;
   }
   unlockProperties();
   return added;
}

/**
 * Remove dashboard from associated dashboard list
 */
bool NetObj::removeDashboard(uint32_t id)
{
   lockProperties();
   int index = m_dashboards.indexOf(id);
   if (index != -1)
   {
      m_dashboards.remove(index);
      setModified(MODIFY_DASHBOARD_LIST);
   }
   unlockProperties();
   return index != -1;
}

/**
 * Replace full list of associated dashboards
 */
void NetObj::setDashboards(const IntegerArray<uint32_t>& dashboards)
{
   lockProperties();
   m_dashboards.clear();
   m_dashboards.addAll(dashboards);
   setModified(MODIFY_DASHBOARD_LIST);
   unlockProperties();
}

/**
 * Get associated URLs as JSON array
 */
json_t *NetObj::getURLsAsJson() const
{
   lockProperties();
   json_t *urls = json_object_array(m_urls);
   unlockProperties();
   return urls;
}

/**
 * Add new associated URL. Server assigns a unique ID. Returns the new URL ID.
 */
uint32_t NetObj::addURL(const char *url, const char *description)
{
   lockProperties();
   uint32_t urlId = 1;
   for(int i = 0; i < m_urls.size(); i++)
   {
      uint32_t id = m_urls.get(i)->getId();
      if (id >= urlId)
         urlId = id + 1;
   }
   m_urls.add(new ObjectUrl(urlId, url, description));
   setModified(MODIFY_OBJECT_URLS);
   unlockProperties();
   return urlId;
}

/**
 * Update existing associated URL. Returns false if URL with given ID does not exist.
 */
bool NetObj::updateURL(uint32_t urlId, const char *url, const char *description)
{
   lockProperties();
   bool found = false;
   for(int i = 0; i < m_urls.size(); i++)
   {
      if (m_urls.get(i)->getId() == urlId)
      {
         m_urls.replace(i, new ObjectUrl(urlId, url, description));
         setModified(MODIFY_OBJECT_URLS);
         found = true;
         break;
      }
   }
   unlockProperties();
   return found;
}

/**
 * Delete associated URL. Returns false if URL with given ID does not exist.
 */
bool NetObj::deleteURL(uint32_t urlId)
{
   lockProperties();
   bool found = false;
   for(int i = 0; i < m_urls.size(); i++)
   {
      if (m_urls.get(i)->getId() == urlId)
      {
         m_urls.remove(i);
         setModified(MODIFY_OBJECT_URLS);
         found = true;
         break;
      }
   }
   unlockProperties();
   return found;
}
