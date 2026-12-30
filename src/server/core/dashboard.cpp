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
** File: netmap.cpp
**
**/

#include "nxcore.h"

/**
 * Default constructor
 */
DashboardBase::DashboardBase() : super(), Pollable(this, Pollable::AUTOBIND), AutoBindTarget(this), DelegateObject(this), m_elements(0, 16, Ownership::True)
{
   m_numColumns = 1;
   m_status = STATUS_NORMAL;
}

/**
 * Constructor for creating new dashboard object
 */
DashboardBase::DashboardBase(const TCHAR *name) : super(name), Pollable(this, Pollable::AUTOBIND), AutoBindTarget(this), DelegateObject(this), m_elements(0, 16, Ownership::True)
{
   m_numColumns = 1;
   m_status = STATUS_NORMAL;
}

/**
 * Constructor for creating new dashboard object
 */
DashboardBase::DashboardBase(const TCHAR *name, DashboardBase *source) : super(name), Pollable(this, Pollable::AUTOBIND), AutoBindTarget(this), DelegateObject(this), m_elements(0, 16, Ownership::True)
{
   for (auto e : source->m_elements)
   {
      m_elements.add(new DashboardElement(*e));
      updateObjectAndDciList(e);
   }
   m_numColumns = source->m_numColumns;
   m_flags = source->m_flags;
}

/**
 * Update dashboard instance from template
 */
void DashboardBase::updateFromTemplate(DashboardBase *source)
{
   lockProperties();
   m_elements.clear();
   for (auto e : source->m_elements)
   {
      m_elements.add(new DashboardElement(*e));
      updateObjectAndDciList(e);
   }
   m_numColumns = source->m_numColumns;
   unlockProperties();
   setModified(MODIFY_OTHER);
}

/**
 * Redefined status calculation
 */
void DashboardBase::calculateCompoundStatus(bool forcedRecalc)
{
   m_status = STATUS_NORMAL;
}

/**
 * Create object from database
 */
bool DashboardBase::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   if (!super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   if (!AutoBindTarget::loadFromDatabase(hdb, id))
      return false;

   if (!Pollable::loadFromDatabase(hdb, id))
      return false;

   m_status = STATUS_NORMAL;

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT element_type,element_data,layout_data,element_guid FROM dashboard_elements WHERE dashboard_id=%u ORDER BY element_id", id);
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
      return false;

   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      DashboardElement *e = new DashboardElement;
      e->m_type = DBGetFieldInt32(hResult, i, 0);
      e->m_data = DBGetFieldJson(hResult, i, 1);
      e->m_layout = DBGetFieldJson(hResult, i, 2);
      e->m_guid = DBGetFieldGUID(hResult, i, 3);
      m_elements.add(e);
      updateObjectAndDciList(e);
   }

   DBFreeResult(hResult);
   return true;
}

/**
 * Save object to database
 */
bool DashboardBase::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_OTHER))
      success = AutoBindTarget::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_elements WHERE dashboard_id=?");
      lockProperties();
      if (success && !m_elements.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO dashboard_elements (dashboard_id,element_id,element_type,element_data,layout_data,element_guid) VALUES (?,?,?,?,?,?)");
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && (i < m_elements.size()); i++)
            {
               DashboardElement *element = m_elements.get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
               DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, element->m_type);
               DBBind(hStmt, 4, DB_SQLTYPE_TEXT, element->m_data, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_TEXT, element->m_layout, DB_BIND_STATIC);
               DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, element->m_guid);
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

   }
   return success;
}

/**
 * Delete object from database
 */
bool DashboardBase::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_elements WHERE dashboard_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_associations WHERE dashboard_id=?");
   if (success)
      success = AutoBindTarget::deleteFromDatabase(hdb);
   return success;
}

/**
 * Create NXCP message with object's data
 */
void DashboardBase::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);

   msg->setField(VID_NUM_COLUMNS, static_cast<uint16_t>(m_numColumns));
   msg->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(m_elements.size()));

   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < m_elements.size(); i++)
   {
      DashboardElement *element = m_elements.get(i);
      msg->setField(fieldId++, static_cast<uint16_t>(element->m_type));
      msg->setField(fieldId++, element->m_data);
      msg->setField(fieldId++, element->m_layout);
      msg->setField(fieldId++, element->m_guid);
      fieldId += 6;
   }
}

/**
 * Fill NXCP message with object's data - stage 2
 * Object's properties are not locked when this method is called. Should be
 * used only to fill data where properties lock is not enough (like data
 * collection configuration).
 */
void DashboardBase::fillMessageUnlocked(NXCPMessage *msg, uint32_t userId)
{
   AutoBindTarget::fillMessage(msg);
}

/**
 * Modify object from NXCP message
 */
uint32_t DashboardBase::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   AutoBindTarget::modifyFromMessage(msg);

   if (msg.isFieldExist(VID_NUM_COLUMNS))
      m_numColumns = msg.getFieldAsInt16(VID_NUM_COLUMNS);

   if (msg.isFieldExist(VID_NUM_ELEMENTS))
   {
      m_elements.clear();
      m_objectSet.clear();
      m_dciSet.clear();

      int32_t count = msg.getFieldAsInt32(VID_NUM_ELEMENTS);
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         DashboardElement *e = new DashboardElement;
         e->m_type = msg.getFieldAsInt16(fieldId++);
         e->m_data = msg.getFieldAsJson(fieldId++);
         e->m_layout = msg.getFieldAsJson(fieldId++);
         uuid guid = msg.getFieldAsGUID(fieldId++);
         if (!guid.isNull())
            e->m_guid = guid;   // keep generated GUID if client did not provide one (older client)
         fieldId += 6;
         m_elements.add(e);
         updateObjectAndDciList(e);
      }
   }

   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Modify object from JSON document - stage 1 (called under property lock).
 * Mirrors modifyFromMessageInternal for the WebAPI JSON path. The "elements"
 * array, when present, fully replaces the dashboard element list.
 */
uint32_t DashboardBase::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   // Number of columns
   if (!json_object_update_integer(json, "numColumns", &m_numColumns))
      return RCC_INVALID_ARGUMENT;

   // Scrollable flag
   uint32_t setFlags = 0, mask = 0;
   if (!json_object_update_flag(json, "scrollable", DBF_SCROLLABLE, &setFlags, &mask))
      return RCC_INVALID_ARGUMENT;
   if (mask != 0)
      updateFlags(setFlags, mask);

   // Dashboard elements (full replacement)
   json_t *elements = json_object_get(json, "elements");
   if (elements != nullptr)
   {
      if (!json_is_array(elements))
         return RCC_INVALID_ARGUMENT;

      // Validate all elements before mutating state
      size_t i;
      json_t *e;
      json_array_foreach(elements, i, e)
      {
         if (!json_is_object(e) || !json_is_integer(json_object_get(e, "type")))
            return RCC_INVALID_ARGUMENT;
      }

      m_elements.clear();
      m_objectSet.clear();
      m_dciSet.clear();

      json_array_foreach(elements, i, e)
      {
         DashboardElement *element = new DashboardElement;
         element->m_type = static_cast<int>(json_integer_value(json_object_get(e, "type")));
         element->m_data = json_deep_copy(json_object_get(e, "data"));
         element->m_layout = json_deep_copy(json_object_get(e, "layout"));
         uuid guid = json_object_get_uuid(e, "guid");
         if (!guid.isNull())
            element->m_guid = guid;   // keep generated GUID if client did not provide one
         m_elements.add(element);
         updateObjectAndDciList(element);
      }
   }

   return super::modifyFromJSONInternal(json, session);
}

/**
 * Scan element data for object and DCI IDs and update corresponding lists
 */
void DashboardBase::updateObjectAndDciList(DashboardElement *e)
{
   if (e->m_data == nullptr)
      return;

   std::function<void (json_t *)> scan = [this, &scan](json_t *node) -> void
   {
      if (json_is_object(node))
      {
         const char *key;
         json_t *value;
         json_object_foreach(node, key, value)
         {
            if (json_is_integer(value))
            {
               if (!strcmp(key, "nodeId") || !strcmp(key, "objectId") || !strcmp(key, "baseObjectId") ||
                   !strcmp(key, "rootObjectId") || !strcmp(key, "rootObject") || !strcmp(key, "contextObjectId") ||
                   !strcmp(key, "scriptContextObjectId"))
               {
                  m_objectSet.put(static_cast<uint32_t>(json_integer_value(value)));
               }
               else if (!strcmp(key, "dciId"))
               {
                  m_dciSet.put(static_cast<uint32_t>(json_integer_value(value)));
               }
            }
            else if (json_is_object(value) || json_is_array(value))
            {
               scan(value);
            }
         }
      }
      else if (json_is_array(node))
      {
         size_t index;
         json_t *value;
         json_array_foreach(node, index, value)
         {
            if (json_is_object(value) || json_is_array(value))
            {
               scan(value);
            }
         }
      }
   };

   scan(e->m_data);
}

/**
 * Called by client session handler to check if threshold summary should be shown for this object.
 */
bool DashboardBase::showThresholdSummary() const
{
   return false;
}

/**
 * Serialize object to JSON
 */
json_t *DashboardBase::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);
   AutoBindTarget::toJson(root);

   lockProperties();
   json_object_set_new(root, "numColumns", json_integer(m_numColumns));
   json_object_set_new(root, "scrollable", json_boolean((m_flags & DBF_SCROLLABLE) != 0));
   json_object_set_new(root, "elements", json_object_array(m_elements));
   unlockProperties();

   return root;
}

/**
 * Check if given dashboard element type is script driven (status indicator, scripted bar chart, scripted pie chart, scripted gauge,
 * scripted status indicator)
 */
static inline bool IsScriptedElementType(int type)
{
   return (type == 6) || (type == 30) || (type == 31) || (type == 33) || (type == 35);
}

/**
 * Get element script
 */
String DashboardBase::getElementScript(int index) const
{
   StringBuffer script;
   lockProperties();
   if ((index >= 0) && (index < m_elements.size()))
   {
      DashboardElement *e = m_elements.get(index);
      if (IsScriptedElementType(e->m_type) && json_is_object(e->m_data))
      {
         const char *source = json_object_get_string_utf8(e->m_data, "script", "");
         script.appendUtf8String(source);
      }
      else
      {
         nxlog_debug_tag(_T("dashboard"), 1, _T("Dashboard::getElementScript(%s [%u]): Incorrect %d element type %d"), m_name, m_id, index, e->m_type);
      }
   }
   else
   {
      nxlog_debug_tag(_T("dashboard"), 1, _T("Dashboard::getElementScript(%s [%u]): invalid element index %d"), m_name, m_id, index);
   }
   unlockProperties();
   return script;
}

/**
 * Check if given object is configured as script context object for given element
 */
bool DashboardBase::isElementContextObject(int index, uint32_t contextObject) const
{
   bool isContextObject = false;
   lockProperties();
   if ((index >= 0) && (index < m_elements.size()))
   {
      DashboardElement *e = m_elements.get(index);
      if (IsScriptedElementType(e->m_type) && json_is_object(e->m_data))
      {
         // Status indicator keeps script context object in separate field ("objectId" is legacy single object reference)
         uint32_t objectId = json_object_get_uint32(e->m_data, (e->m_type == 6) ? "scriptContextObjectId" : "objectId", 0);
         isContextObject = (objectId == contextObject);
      }
      else
      {
         nxlog_debug_tag(_T("dashboard"), 1, _T("Dashboard::isElementContextObject(%s [%u]): not supported %d element type %d"), m_name, m_id, index, e->m_type);
      }
   }
   else
   {
      nxlog_debug_tag(_T("dashboard"), 1, _T("Dashboard::isElementContextObject(%s [%u]): invalid element index %d"), m_name, m_id, index);
   }
   unlockProperties();
   return isContextObject;
}

/**
 * Set number of columns (used by AI assistant dashboard-building skill)
 */
void DashboardBase::setColumnCount(int columns)
{
   lockProperties();
   m_numColumns = columns;
   unlockProperties();
   setModified(MODIFY_OTHER);
}

/**
 * Add new element to dashboard at given position (used by AI assistant dashboard-building skill). Element is added to the end
 * of the list if position is negative or beyond the end of the list.
 * Takes ownership of provided data and layout JSON documents. Returns GUID of created element.
 */
uuid DashboardBase::addElement(int type, json_t *data, json_t *layout, int position)
{
   DashboardElement *e = new DashboardElement();
   e->m_type = type;
   e->m_data = data;
   e->m_layout = layout;
   uuid guid = e->m_guid;

   lockProperties();
   if ((position >= 0) && (position < m_elements.size()))
      m_elements.insert(position, e);
   else
      m_elements.add(e);
   updateObjectAndDciList(e);
   unlockProperties();

   setModified(MODIFY_OTHER);
   return guid;
}

/**
 * Apply merge patch to JSON document of dashboard element
 */
static void PatchElementDocument(json_t **document, json_t *changes)
{
   if (changes == nullptr)
      return;

   if (!json_is_object(*document))
   {
      json_decref(*document);
      *document = json_object();
   }
   json_object_merge_patch(*document, changes);
}

/**
 * Update configuration and layout of an existing element identified by GUID (used by AI assistant dashboard-building skill).
 * Changes are applied as JSON merge patch; either document can be nullptr if corresponding part should not be changed.
 * Ownership of provided JSON documents remains with the caller. Returns true if element was found and updated.
 */
bool DashboardBase::updateElement(const uuid& guid, json_t *dataChanges, json_t *layoutChanges)
{
   bool updated = false;
   lockProperties();
   for(int i = 0; i < m_elements.size(); i++)
   {
      DashboardElement *e = m_elements.get(i);
      if (e->m_guid.equals(guid))
      {
         PatchElementDocument(&e->m_data, dataChanges);
         PatchElementDocument(&e->m_layout, layoutChanges);
         m_objectSet.clear();
         m_dciSet.clear();
         for(int j = 0; j < m_elements.size(); j++)
            updateObjectAndDciList(m_elements.get(j));
         updated = true;
         break;
      }
   }
   unlockProperties();

   if (updated)
      setModified(MODIFY_OTHER);
   return updated;
}

/**
 * Remove element identified by GUID (used by AI assistant dashboard-building skill).
 * Returns true if element was found and removed.
 */
bool DashboardBase::removeElement(const uuid& guid)
{
   bool removed = false;
   lockProperties();
   for(int i = 0; i < m_elements.size(); i++)
   {
      if (m_elements.get(i)->m_guid.equals(guid))
      {
         m_elements.remove(i);
         m_objectSet.clear();
         m_dciSet.clear();
         for(int j = 0; j < m_elements.size(); j++)
            updateObjectAndDciList(m_elements.get(j));
         removed = true;
         break;
      }
   }
   unlockProperties();

   if (removed)
      setModified(MODIFY_OTHER);
   return removed;
}

/**
 * Move element identified by GUID to a new position (used by AI assistant dashboard-building skill).
 * Position is clamped to valid range. Returns true if element was found and moved.
 */
bool DashboardBase::moveElement(const uuid& guid, int newPosition)
{
   bool moved = false;
   lockProperties();
   int currentPosition = -1;
   for(int i = 0; i < m_elements.size(); i++)
   {
      if (m_elements.get(i)->m_guid.equals(guid))
      {
         currentPosition = i;
         break;
      }
   }
   if (currentPosition != -1)
   {
      if (newPosition < 0)
         newPosition = 0;
      else if (newPosition >= m_elements.size())
         newPosition = m_elements.size() - 1;

      if (newPosition != currentPosition)
      {
         DashboardElement *e = m_elements.get(currentPosition);
         m_elements.unlink(currentPosition);
         m_elements.insert(newPosition, e);
      }
      moved = true;
   }
   unlockProperties();

   if (moved)
      setModified(MODIFY_OTHER);
   return moved;
}

/**
 * Get ordered list of elements as JSON array (used by AI assistant dashboard-building skill).
 * Each entry contains element position index, GUID, type code, layout, and configuration.
 */
json_t *DashboardBase::getElementsAsJson()
{
   json_t *elements = json_array();
   lockProperties();
   for(int i = 0; i < m_elements.size(); i++)
   {
      DashboardElement *e = m_elements.get(i);
      json_t *entry = json_object();
      json_object_set_new(entry, "index", json_integer(i));
      json_object_set_new(entry, "guid", e->m_guid.toJson());
      json_object_set_new(entry, "type", json_integer(e->m_type));
      json_object_set_new(entry, "layout", json_deep_copy(e->m_layout));
      json_object_set_new(entry, "config", json_deep_copy(e->m_data));
      json_array_append_new(elements, entry);
   }
   unlockProperties();
   return elements;
}


/*****************************************************************
 * Dashboard class
 *****************************************************************/


/**
 * Default constructor
 */
Dashboard::Dashboard() : super()
{
   m_displayPriority = 0;
   m_forcedContextObjectId = 0;
}

/**
 * Constructor for creating new dashboard object
 */
Dashboard::Dashboard(const TCHAR *name) : super(name)
{
	m_displayPriority = 0;
	m_forcedContextObjectId = 0;
}

/**
 * Constructor for creating new dashboard object
 */
Dashboard::Dashboard(const TCHAR *name, uint32_t contextId, DashboardBase *source) : super(name, source)
{
   m_displayPriority = 0;
   m_forcedContextObjectId = contextId;
}

/**
 * Create object from database
 */
bool Dashboard::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
	if (!super::loadFromDatabase(hdb, id, preparedStatements))
		return false;

	wchar_t query[256];
	nx_swprintf(query, 256, L"SELECT num_columns,display_priority,forced_context_object_id FROM dashboards WHERE id=%u", id);
	DB_RESULT hResult = DBSelect(hdb, query);
	if (hResult == nullptr)
		return false;
	if (DBGetNumRows(hResult) > 0)
	{
		m_numColumns = DBGetFieldLong(hResult, 0, 0);
      m_displayPriority = DBGetFieldLong(hResult, 0, 1);
      m_forcedContextObjectId = DBGetFieldULong(hResult, 0, 2);
	}
	DBFreeResult(hResult);
	return true;
}

/**
 * Save object to database
 */
bool Dashboard::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const wchar_t *columns[] = { L"num_columns", L"display_priority", L"forced_context_object_id", nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"dashboards", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_numColumns);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_displayPriority);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_forcedContextObjectId);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_id);
         unlockProperties();
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }
   return success;
}

/**
 * Delete object from database
 */
bool Dashboard::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboards WHERE id=?");
   return success;
}

/**
 * Create NXCP message with object's data
 */
void Dashboard::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);

   msg->setField(VID_DISPLAY_PRIORITY, m_displayPriority);
   msg->setField(VID_FORCED_CONTEXT_OBJECT, m_forcedContextObjectId);
}

/**
 * Modify object from NXCP message
 */
uint32_t Dashboard::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (msg.isFieldExist(VID_DISPLAY_PRIORITY))
      m_displayPriority = msg.getFieldAsInt32(VID_DISPLAY_PRIORITY);

   if (msg.isFieldExist(VID_FORCED_CONTEXT_OBJECT))
      m_forcedContextObjectId = msg.getFieldAsUInt32(VID_FORCED_CONTEXT_OBJECT);

	return super::modifyFromMessageInternal(msg, session);
}

/**
 * Modify object from JSON document - stage 1 (called under property lock).
 * Mirrors modifyFromMessageInternal for the WebAPI JSON path.
 */
uint32_t Dashboard::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   if (!json_object_update_integer(json, "displayPriority", &m_displayPriority))
      return RCC_INVALID_ARGUMENT;

   if (!json_object_update_integer(json, "forcedContextObjectId", &m_forcedContextObjectId))
      return RCC_INVALID_ARGUMENT;

   // Flags that control how clients present the dashboard
   uint32_t setFlags = 0, mask = 0;
   if (!json_object_update_flag(json, "showAsObjectView", DBF_SHOW_AS_OBJECT_VIEW, &setFlags, &mask) ||
       !json_object_update_flag(json, "showContextSelector", DBF_SHOW_CONTEXT_SELECTOR, &setFlags, &mask))
      return RCC_INVALID_ARGUMENT;
   if (mask != 0)
      updateFlags(setFlags, mask);

   return super::modifyFromJSONInternal(json, session);
}

/**
 * Serialize object to JSON
 */
json_t *Dashboard::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();
   json_object_set_new(root, "displayPriority", json_integer(m_displayPriority));
   json_object_set_new(root, "forcedContextObjectId", json_integer(m_forcedContextObjectId));
   json_object_set_new(root, "showAsObjectView", json_boolean((m_flags & DBF_SHOW_AS_OBJECT_VIEW) != 0));
   json_object_set_new(root, "showContextSelector", json_boolean((m_flags & DBF_SHOW_CONTEXT_SELECTOR) != 0));
   unlockProperties();

   return root;
}

/**
 * Perform automatic assignment to objects
 */
void Dashboard::autobindPoll(PollerInfo *poller, PollOutputWriter *output)
{
   poller->setStatus(_T("wait for lock"));
   pollerLock(autobind, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Starting autobind poll of dashboard %s [%u]"), m_name, m_id);
   poller->setStatus(_T("checking objects"));

   if (!isAutoBindEnabled())
   {
      sendPollerMsg(_T("Automatic object binding is disabled"));
      nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of dashboard %s [%u])"), m_name, m_id);
      pollerUnlock();
      return;
   }

   NXSL_VM *cachedFilterVM = nullptr;
   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [] (NetObj *object, void *context) -> bool
      {
         if (object->isDataCollectionTarget())
            return true;
         int objectClass = object->getObjectClass();
         return (objectClass == OBJECT_NETWORK) || (objectClass == OBJECT_SERVICEROOT) || (objectClass == OBJECT_SUBNET) || (objectClass == OBJECT_ZONE) || (objectClass == OBJECT_CONDITION) || (objectClass == OBJECT_CONTAINER) || (objectClass == OBJECT_COLLECTOR) || (objectClass == OBJECT_FACILITY) || (objectClass == OBJECT_POWERDOMAIN) || (objectClass == OBJECT_COOLINGZONE) || (objectClass == OBJECT_ROOM);
      }, nullptr);

   for (int i = 0; i < objects->size(); i++)
   {
      shared_ptr<NetObj> object = objects->getShared(i);

      AutoBindDecision decision = isApplicable(&cachedFilterVM, object, this);
      if ((decision == AutoBindDecision_Ignore) || ((decision == AutoBindDecision_Unbind) && !isAutoUnbindEnabled()))
         continue;   // Decision cannot affect checks

      if (decision == AutoBindDecision_Bind)
      {
         if (object->addDashboard(m_id))
         {
            StringBuffer cn(object->getObjectClassName());
            cn.toLowercase();
            sendPollerMsg(_T("   Adding to %s %s"), cn.cstr(), object->getName());
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Dashboard::autobindPoll(): adding dashboard \"%s\" [%u] to %s \"%s\" [%u]"), m_name, m_id, cn.cstr(), object->getName(), object->getId());
         }
      }
      else if (decision == AutoBindDecision_Unbind)
      {
         if (object->removeDashboard(m_id))
         {
            StringBuffer cn(object->getObjectClassName());
            cn.toLowercase();
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Dashboard::autobindPoll(): removing dashboard \"%s\" [%u] from %s \"%s\" [%u]"), m_name, m_id, cn.cstr(), object->getName(), object->getId());
            sendPollerMsg(_T("   Removing from %s %s"), cn.cstr(), object->getName());
         }
      }
   }
   delete cachedFilterVM;

   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of dashboard %s [%u])"), m_name, m_id);
}

/*****************************************************************
 * DashboardTemplate class
 *****************************************************************/

/**
 * Default constructor
 */
DashboardTemplate::DashboardTemplate() : super()
{
}

/**
 * Constructor for creating new dashboard object
 */
DashboardTemplate::DashboardTemplate(const TCHAR *name) : super(name)
{
}

/**
 * Create object from database
 */
bool DashboardTemplate::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   if (!super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT num_columns,name_template FROM dashboard_templates WHERE id=%u"), id);
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
      return false;
   if (DBGetNumRows(hResult) > 0)
   {
      m_numColumns = DBGetFieldLong(hResult, 0, 0);
      m_nameTemplate = DBGetFieldAsSharedString(hResult, 0, 1);
   }
   DBFreeResult(hResult);

   _sntprintf(query, 256, _T("SELECT instance_object_id,instance_dashboard_id FROM dashboard_template_instances WHERE dashboard_template_id=%u"), id);
   hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
      return false;
   int count = DBGetNumRows(hResult);
   if (count > 0)
   {
      for (int i = 0; i < count; i++)
         m_instanceDashboards[DBGetFieldLong(hResult, i, 0)] = DBGetFieldLong(hResult, i, 1);
   }
   DBFreeResult(hResult);

   return true;
}

/**
 * Save object to database
 */
bool DashboardTemplate::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const wchar_t *columns[] = { L"num_columns", L"name_template", nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"dashboard_templates", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_numColumns);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_nameTemplate, DB_BIND_STATIC, 255);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_id);
         unlockProperties();
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }

      if (success)
      {
         success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_template_instances WHERE dashboard_template_id=?");
         lockProperties();
         if (success && (m_instanceDashboards.size() != 0))
         {
            DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO dashboard_template_instances (dashboard_template_id,instance_object_id,instance_dashboard_id) VALUES (?,?,?)", m_instanceDashboards.size() > 1);
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
               for (std::pair<uint32_t, uint32_t> instance : m_instanceDashboards)
               {
                  DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, instance.first);
                  DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, instance.second);
                  success = DBExecute(hStmt);
                  if (!success)
                     break;
               }
               DBFreeStatement(hStmt);
            }
            else
            {
               success = false;
            }
         }
         unlockProperties();
      }
   }
   return success;
}

/**
 * Delete object from database
 */
bool DashboardTemplate::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_templates WHERE id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM dashboard_template_instances WHERE dashboard_template_id=?");
   return success;
}

/**
 * Create NXCP message with object's data
 */
void DashboardTemplate::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);

   msg->setField(VID_DASHBOARD_NAME_TEMPLATE, m_nameTemplate);
}

/**
 * Modify object from NXCP message
 */
uint32_t DashboardTemplate::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (msg.isFieldExist(VID_DASHBOARD_NAME_TEMPLATE))
      m_nameTemplate = msg.getFieldAsSharedString(VID_DASHBOARD_NAME_TEMPLATE);

   uint32_t result = super::modifyFromMessageInternal(msg, session);

   if (msg.isFieldExist(VID_NUM_ELEMENTS) || msg.isFieldExist(VID_NUM_COLUMNS))
   {
      // If elements or layout are changed - need to update all instances
      for (std::pair<uint32_t, uint32_t> instance : m_instanceDashboards)
      {
         shared_ptr<Dashboard> dashboard = static_pointer_cast<Dashboard>(FindObjectById(instance.second, OBJECT_DASHBOARD));
         if (dashboard != nullptr)
         {
            dashboard->updateFromTemplate(this);
         }
      }
   }
   return result;
}

/**
 * Serialize object to JSON
 */
json_t *DashboardTemplate::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();
   json_object_set_new(root, "nameTemplate", json_string_t(m_nameTemplate.cstr()));
   unlockProperties();

   return root;
}

/**
 * Perform automatic assignment to objects
 */
void DashboardTemplate::autobindPoll(PollerInfo *poller, PollOutputWriter *output)
{
   poller->setStatus(_T("wait for lock"));
   pollerLock(autobind, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Starting autobind poll of dashboard template %s [%u]"), m_name, m_id);
   poller->setStatus(_T("checking objects"));

   if (!isAutoBindEnabled())
   {
      sendPollerMsg(_T("Automatic object binding is disabled"));
      nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of dashboard template %s [%u])"), m_name, m_id);
      pollerUnlock();
      return;
   }

   NXSL_VM *cachedFilterVM = nullptr;
   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [] (NetObj *object, void *context) -> bool
      {
         if (object->isDataCollectionTarget())
            return true;
         int objectClass = object->getObjectClass();
         return (objectClass == OBJECT_NETWORK) || (objectClass == OBJECT_SERVICEROOT) || (objectClass == OBJECT_SUBNET) || (objectClass == OBJECT_ZONE) || (objectClass == OBJECT_CONDITION) || (objectClass == OBJECT_CONTAINER) || (objectClass == OBJECT_COLLECTOR) || (objectClass == OBJECT_FACILITY) || (objectClass == OBJECT_POWERDOMAIN) || (objectClass == OBJECT_COOLINGZONE) || (objectClass == OBJECT_ROOM);
      }, nullptr);

   bool modified = false;
   IntegerArray<uint32_t> discoveredInstances;
   for (int i = 0; i < objects->size(); i++)
   {
      shared_ptr<NetObj> object = objects->getShared(i);

      AutoBindDecision decision = isApplicable(&cachedFilterVM, object, this);
      if ((decision == AutoBindDecision_Ignore) || ((decision == AutoBindDecision_Unbind) && !isAutoUnbindEnabled()))
         continue;

      uint32_t dashboardId = m_instanceDashboards[object->getId()];
      if (decision == AutoBindDecision_Bind)
      {
         StringBuffer objectName = object->expandText(m_nameTemplate);
         if (objectName.isEmpty())
            objectName = object->getName();

         bool found = (dashboardId != 0);
         if (dashboardId != 0)
         {
            shared_ptr<Dashboard> dashboard = static_pointer_cast<Dashboard>(FindObjectById(dashboardId, OBJECT_DASHBOARD));
            if (dashboard == nullptr)
            {
               // Instance was deleted, need to create a new one
               found = false;
            }
            else if (!objectName.equals(dashboard->getName()))
            {
               sendPollerMsg(_T("   Renaming dashboard instance %s to %s for object %s"), dashboard->getName(), objectName.cstr(), object->getName());
               nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("DashboardTemplate::autobindPoll(): renaming dashboard instance \"%s\" [%u] to \"%s\" for object \"%s\" [%u]"), dashboard->getName(), dashboard->getId(), objectName.cstr(), object->getName(), object->getId());
               dashboard->setName(objectName);
            }

         }
         if (!found)
         {
            shared_ptr<Dashboard> dashboard = make_shared<Dashboard>(objectName, object->getId(), this);
            dashboard->setComments(getCommentsSource());
            NetObjInsert(dashboard, true, false);
            unique_ptr<SharedObjectArray<NetObj>> parents = this->getParents();
            if (parents->size() == 0)
            {
               parents->add(g_dashboardRoot);
            }
            NetObj::linkObjects(parents->getShared(0), dashboard);
            dashboard->publish();
            dashboard->calculateCompoundStatus();
            m_instanceDashboards[object->getId()] = dashboard->getId();
            modified = true;

            sendPollerMsg(_T("   Creating dashboard instance %s for object %s"), objectName.cstr(), object->getName());
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("DashboardTemplate::autobindPoll(): creating dashboard instance \"%s\" for object \"%s\" [%u]"), objectName.cstr(), object->getName(), object->getId());
         }
      }
      else if (decision == AutoBindDecision_Unbind)
      {
         m_instanceDashboards.erase(object->getId());
         modified = true;
         if (dashboardId != 0)
         {
            shared_ptr<Dashboard> dashboard = static_pointer_cast<Dashboard>(FindObjectById(dashboardId, OBJECT_DASHBOARD));
            if (dashboard != nullptr)
            {
               sendPollerMsg(_T("   Deleting dashboard instance %s for object %s"), dashboard->getName(), object->getName());
               nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("DashboardTemplate::autobindPoll(): deleting dashboard instance \"%s\" [%u] for object \"%s\" [%u]"), dashboard->getName(), dashboard->getId(), object->getName(), object->getId());
               ThreadPoolExecute(g_mainThreadPool, [dashboard] () { dashboard->deleteObject(); });
            }
         }
      }
   }
   delete cachedFilterVM;

   if (modified)
      setModified(MODIFY_OTHER);

   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of dashboard template %s [%u])"), m_name, m_id);
}

/*****************************************************************
 * DashboardGroup class
 *****************************************************************/

/**
 * Post-load hook
 */
void DashboardGroup::postLoad()
{
   super::postLoad();
   m_status = STATUS_NORMAL;
}

/**
 * Redefined status calculation for dashboard group
 */
void DashboardGroup::calculateCompoundStatus(bool forcedRecalc)
{
   m_status = STATUS_NORMAL;
}

/**
 * Called by client session handler to check if threshold summary should be shown for this object.
 */
bool DashboardGroup::showThresholdSummary() const
{
   return false;
}
