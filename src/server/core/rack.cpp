/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: rack.cpp
**
**/

#include "nxcore.h"

/**
 * Maximum number of passive elements accepted in a single modify request
 */
#define MAX_PASSIVE_ELEMENTS  4096

/**
 * Normalize rotation angle to range 0..359 degrees
 */
static inline int32_t NormalizeRotation(int32_t degrees)
{
   return ((degrees % 360) + 360) % 360;
}

/**
 * Default constructor
 */
Rack::Rack() : super(Pollable::NONE), ContainerBase(this), m_passiveElements(0, 16, Ownership::True)
{
	m_height = 42;
	m_topBottomNumbering = false;
   m_width = DEFAULT_RACK_WIDTH;
   m_depth = DEFAULT_RACK_DEPTH;
   m_roomX = 0;
   m_roomY = 0;
   m_roomRotation = 0;
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;   // No configuration poll, but has instance discovery
}

/**
 * Constructor for creating new object
 */
Rack::Rack(const TCHAR *name, int height, int32_t width, int32_t depth) : super(name, Pollable::NONE), ContainerBase(this), m_passiveElements(0, 16, Ownership::True)
{
	m_height = (height > 0) ? height : 42;
   m_topBottomNumbering = false;
   m_width = (width > 0) ? width : DEFAULT_RACK_WIDTH;
   m_depth = (depth > 0) ? depth : DEFAULT_RACK_DEPTH;
   m_roomX = 0;
   m_roomY = 0;
   m_roomRotation = 0;
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;   // No configuration poll, but has instance discovery
}

/**
 * Create object from database data
 */
bool Rack::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   m_id = id;

   if (!loadCommonProperties(hdb, preparedStatements))
      return false;

	if (!super::loadFromDatabase(hdb, id, preparedStatements))
		return false;

   if (!Pollable::loadFromDatabase(hdb, id))
      return false;

   if (!m_isDeleted)
      ContainerBase::loadFromDatabase(hdb, id);

   // Load DCI and access list
   loadACLFromDB(hdb, preparedStatements);
   loadItemsFromDB(hdb, preparedStatements);
   for(int i = 0; i < m_dcObjects.size(); i++)
      if (!m_dcObjects.get(i)->loadThresholdsFromDB(hdb, preparedStatements))
         return false;
   loadDCIListForCleanup(hdb);

	DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT height,top_bottom_num,width,depth,room_x,room_y,room_rotation FROM racks WHERE id=?"));
	if (hStmt == nullptr)
		return false;

	bool success = false;

	DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
	DB_RESULT hResult = DBSelectPrepared(hStmt);
	if (hResult != nullptr)
	{
		if (DBGetNumRows(hResult) > 0)
		{
			m_height = DBGetFieldLong(hResult, 0, 0);
			m_topBottomNumbering = DBGetFieldLong(hResult, 0, 1) ? true : false;
         m_width = DBGetFieldLong(hResult, 0, 2);
         m_depth = DBGetFieldLong(hResult, 0, 3);
         m_roomX = DBGetFieldLong(hResult, 0, 4);
         m_roomY = DBGetFieldLong(hResult, 0, 5);
         m_roomRotation = DBGetFieldLong(hResult, 0, 6);
			success = true;
		}
		DBFreeResult(hResult);
	}
	DBFreeStatement(hStmt);

	if (success)
	{
      hStmt = DBPrepare(hdb, _T("SELECT id,name,type,position,height,orientation,port_count,image_front,image_rear FROM rack_passive_elements WHERE rack_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               m_passiveElements.add(new RackPassiveElement(hResult, i));
            }
            DBFreeResult(hResult);
         }
         else
         {
            success = false;
         }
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
 * Save object to database
 */
bool Rack::saveToDatabase(DB_HANDLE hdb)
{
	if (!super::saveToDatabase(hdb))
		return false;

	if (!ContainerBase::saveToDatabase(hdb))
		return false;

	DB_STATEMENT hStmt;
	if (IsDatabaseRecordExist(hdb, _T("racks"), _T("id"), m_id))
	{
		hStmt = DBPrepare(hdb, _T("UPDATE racks SET height=?,top_bottom_num=?,width=?,depth=?,room_x=?,room_y=?,room_rotation=? WHERE id=?"));
	}
	else
	{
		hStmt = DBPrepare(hdb, _T("INSERT INTO racks (height,top_bottom_num,width,depth,room_x,room_y,room_rotation,id) VALUES (?,?,?,?,?,?,?,?)"));
	}
	if (hStmt == nullptr)
		return false;

	lockProperties();
	DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_height);
	DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_topBottomNumbering ? _T("1") : _T("0"), DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_width);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_depth);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_roomX);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_roomY);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_roomRotation);
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, m_id);
	bool success = DBExecute(hStmt);
	DBFreeStatement(hStmt);
	if (success)
	{
      success = executeQueryOnObject(hdb, _T("DELETE FROM rack_passive_elements WHERE rack_id=?"));
      for(int i = 0; i < m_passiveElements.size() && success; i++)
         success = m_passiveElements.get(i)->saveToDatabase(hdb, m_id);
	}
	unlockProperties();

	return success;
}

/**
 * Delete object from database
 */
bool Rack::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = ContainerBase::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM racks WHERE id=?"));
   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM rack_passive_elements WHERE rack_id=?"));
   for(int i = 0; i < m_passiveElements.size() && success; i++)
      success = m_passiveElements.get(i)->deleteChildren(hdb, m_id);
   return success;
}

/**
 * Enter maintenance mode. Equipment installed in the rack enters maintenance mode together with the rack.
 */
void Rack::enterMaintenanceMode(uint32_t userId, const TCHAR *comments)
{
   super::enterMaintenanceMode(userId, comments);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getStatus() != STATUS_UNMANAGED)
         object->enterMaintenanceMode(userId, comments);
   }
   unlockChildList();
}

/**
 * Leave maintenance mode
 */
void Rack::leaveMaintenanceMode(uint32_t userId)
{
   super::leaveMaintenanceMode(userId);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getStatus() != STATUS_UNMANAGED)
         object->leaveMaintenanceMode(userId);
   }
   unlockChildList();
}

/**
 * Validate binding to given parent. Rack may have at most one cooling zone parent and at most one room parent.
 * Replaced parent is treated as already removed, so rack can be moved from one room or cooling zone to another.
 */
uint32_t Rack::validateParent(const NetObj& parent, const NetObj *replacedParent) const
{
   int parentClass = parent.getObjectClass();
   if ((parentClass != OBJECT_COOLINGZONE) && (parentClass != OBJECT_ROOM))
      return RCC_SUCCESS;

   uint32_t rcc = RCC_SUCCESS;
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
   {
      NetObj *p = getParentList().get(i);
      if ((p->getObjectClass() == parentClass) && (p->getId() != parent.getId()) && ((replacedParent == nullptr) || (p->getId() != replacedParent->getId())))
      {
         rcc = RCC_OBJECT_HIERARCHY_VIOLATION;
         break;
      }
   }
   unlockParentList();
   return rcc;
}

/**
 * Check if rack has room parent other than given one
 */
bool Rack::hasRoomParent(uint32_t ignoredRoomId) const
{
   bool found = false;
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
   {
      NetObj *p = getParentList().get(i);
      if ((p->getObjectClass() == OBJECT_ROOM) && (p->getId() != ignoredRoomId))
      {
         found = true;
         break;
      }
   }
   unlockParentList();
   return found;
}

/**
 * Handler for parent removal. Placement on floor plan is only valid for the room it was made in.
 */
void Rack::onParentRemove(const NetObj& parent)
{
   if ((parent.getObjectClass() == OBJECT_ROOM) && isPlacedInRoom() && !hasRoomParent(parent.getId()))
      clearFlag(RKF_PLACED_IN_ROOM);
   super::onParentRemove(parent);
}

/**
 * Handler for object deletion
 */
void Rack::onObjectDelete(const NetObj& object)
{
   if ((object.getObjectClass() == OBJECT_ROOM) && isPlacedInRoom() && !hasRoomParent(object.getId()))
      clearFlag(RKF_PLACED_IN_ROOM);
   super::onObjectDelete(object);
}

/**
 * Post-load hook
 */
void Rack::postLoad()
{
   super::postLoad();
   ContainerBase::postLoad();
}

/**
 * Calculate status for compound object based on children status. Rack with no children
 * gets NORMAL status instead of UNKNOWN.
 */
void Rack::calculateCompoundStatus(bool forcedRecalc)
{
   super::calculateCompoundStatus(forcedRecalc);

   lockProperties();
   if ((m_status == STATUS_UNKNOWN) && (getChildCount() == 0))
   {
      m_status = STATUS_NORMAL;
      setModified(MODIFY_RUNTIME);
   }
   unlockProperties();
}

/**
 * Get instances for instance discovery DCO
 */
StringMap *Rack::getInstanceList(DCObject *dco)
{
   return getInstanceListFromSourceNodeOrSelf(dco);
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Rack::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslRackClass, new shared_ptr<Rack>(self())));
}

/**
 * Create NXCP message with object's data
 */
void Rack::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   msg->setField(VID_HEIGHT, static_cast<uint16_t>(m_height));
   msg->setField(VID_TOP_BOTTOM, m_topBottomNumbering);
   msg->setField(VID_WIDTH, m_width);
   msg->setField(VID_DEPTH, m_depth);
   msg->setField(VID_ROOM_X, m_roomX);
   msg->setField(VID_ROOM_Y, m_roomY);
   msg->setField(VID_ROTATION, m_roomRotation);
   msg->setField(VID_NUM_ELEMENTS, m_passiveElements.size());
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < m_passiveElements.size(); i++)
   {
      m_passiveElements.get(i)->fillMessage(msg, fieldId);
      fieldId += 10;
   }
}

/**
 * Modify object from message
 */
uint32_t Rack::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
	if (msg.isFieldExist(VID_HEIGHT))
		m_height = msg.getFieldAsUInt16(VID_HEIGHT);

   if (msg.isFieldExist(VID_TOP_BOTTOM))
      m_topBottomNumbering = msg.getFieldAsBoolean(VID_TOP_BOTTOM);

   if (msg.isFieldExist(VID_WIDTH))
   {
      int32_t width = msg.getFieldAsInt32(VID_WIDTH);
      if (width <= 0)
         return RCC_INVALID_ARGUMENT;
      m_width = width;
   }

   if (msg.isFieldExist(VID_DEPTH))
   {
      int32_t depth = msg.getFieldAsInt32(VID_DEPTH);
      if (depth <= 0)
         return RCC_INVALID_ARGUMENT;
      m_depth = depth;
   }

   if (msg.isFieldExist(VID_ROOM_X))
      m_roomX = msg.getFieldAsInt32(VID_ROOM_X);
   if (msg.isFieldExist(VID_ROOM_Y))
      m_roomY = msg.getFieldAsInt32(VID_ROOM_Y);
   if (msg.isFieldExist(VID_ROTATION))
      m_roomRotation = NormalizeRotation(msg.getFieldAsInt32(VID_ROTATION));

   if (msg.isFieldExist(VID_NUM_ELEMENTS))
   {
      int count = msg.getFieldAsInt32(VID_NUM_ELEMENTS);
      if ((count < 0) || (count > MAX_PASSIVE_ELEMENTS))
         return RCC_INVALID_ARGUMENT;
      ObjectArray<RackPassiveElement> newElements(count);
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         newElements.add(new RackPassiveElement(msg, fieldId));
         fieldId += 10;
      }

      for(int i = 0; i < m_passiveElements.size(); i++) //delete links for deleted patch panels
      {
         RackPassiveElement *e = m_passiveElements.get(i);
         if (e->getType() == RackElementType::PATCH_PANEL)
         {
            int j;
            for(j = 0; j < newElements.size(); j++)
               if (e->getId() == newElements.get(j)->getId())
                  break;
            if (j == newElements.size())
               DeletePatchPanelFromPhysicalLinks(m_id, e->getId());
         }
      }

      m_passiveElements.clear();
      for(int i = 0; i < count; i++)
      {
         m_passiveElements.add(newElements.get(i));
      }
   }

   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Prepare object for deleiton
 */
void Rack::prepareForDeletion()
{
   DeleteObjectFromPhysicalLinks(m_id);
   super::prepareForDeletion();
}

/**
 * Serialize object to JSON
 */
json_t *Rack::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();
   json_object_set_new(root, "height", json_integer(m_height));
   json_object_set_new(root, "topBottomNumbering", json_boolean(m_topBottomNumbering));
   json_object_set_new(root, "frontSideOnly", json_boolean((m_flags & RKF_FRONT_SIDE_ONLY) != 0));
   json_object_set_new(root, "width", json_integer(m_width));
   json_object_set_new(root, "depth", json_integer(m_depth));
   json_t *passiveElements = json_array();
   for(int i = 0; i < m_passiveElements.size(); i++)
   {
      json_array_append_new(passiveElements, m_passiveElements.get(i)->toJson());
   }
   json_object_set_new(root, "passiveElements", passiveElements);
   unlockProperties();

   json_object_set_new(root, "roomPlacement", roomPlacementToJson());
   return root;
}

/**
 * Build "roomPlacement" property group
 */
json_t *Rack::roomPlacementToJson()
{
   json_t *group = json_object();
   lockProperties();
   json_object_set_new(group, "placed", json_boolean((m_flags & RKF_PLACED_IN_ROOM) != 0));
   json_object_set_new(group, "x", json_integer(m_roomX));
   json_object_set_new(group, "y", json_integer(m_roomY));
   json_object_set_new(group, "rotation", json_integer(m_roomRotation));
   unlockProperties();
   return group;
}

/**
 * Modify object from JSON document (WebAPI path). Handles rack footprint and the "roomPlacement" property group;
 * all other fields are delegated to the base class implementation.
 */
uint32_t Rack::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   int32_t width = m_width, depth = m_depth;
   uint32_t setFlags = 0, flagMask = 0;
   if (!json_object_update_integer(json, "width", &width) || !json_object_update_integer(json, "depth", &depth) || (width <= 0) || (depth <= 0) ||
       !json_object_update_flag(json, "frontSideOnly", RKF_FRONT_SIDE_ONLY, &setFlags, &flagMask))
      return RCC_INVALID_ARGUMENT;
   m_width = width;
   m_depth = depth;
   if (flagMask != 0)
      updateFlags(setFlags, flagMask);

   json_t *group = json_object_get(json, "roomPlacement");
   if (group != nullptr)
   {
      if (!json_is_object(group))
         return RCC_INVALID_ARGUMENT;

      uint32_t flags = 0, mask = 0;
      int32_t rotation = m_roomRotation;
      if (!json_object_update_integer(group, "x", &m_roomX) ||
          !json_object_update_integer(group, "y", &m_roomY) ||
          !json_object_update_integer(group, "rotation", &rotation) ||
          !json_object_update_flag(group, "placed", RKF_PLACED_IN_ROOM, &flags, &mask))
         return RCC_INVALID_ARGUMENT;
      m_roomRotation = NormalizeRotation(rotation);
      if (mask != 0)
         updateFlags(flags, mask);
   }
   return super::modifyFromJSONInternal(json, session);
}

/**
 * Build compact rack layout: rack metadata, passive elements, and placed child
 * objects (nodes/chassis) with their placement geometry. Child objects are
 * filtered by the requesting user's read access and by valid rack position.
 */
json_t *Rack::getRackLayout(uint32_t userId)
{
   json_t *root = json_object();

   lockProperties();
   json_object_set_new(root, "rackId", json_integer(m_id));
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "height", json_integer(m_height));
   json_object_set_new(root, "topBottomNumbering", json_boolean(m_topBottomNumbering));
   json_object_set_new(root, "frontSideOnly", json_boolean((m_flags & RKF_FRONT_SIDE_ONLY) != 0));
   json_t *passiveElements = json_array();
   for(int i = 0; i < m_passiveElements.size(); i++)
      json_array_append_new(passiveElements, m_passiveElements.get(i)->toJson());
   json_object_set_new(root, "passiveElements", passiveElements);
   unlockProperties();

   json_t *objects = json_array();
   readLockChildList();
   const SharedObjectArray<NetObj>& children = getChildList();
   for(int i = 0; i < children.size(); i++)
   {
      NetObj *child = children.get(i);
      if (!child->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      json_t *object = json_object();
      if (child->getRackPlacement(object) >= 1)
      {
         json_object_set_new(object, "id", json_integer(child->getId()));
         json_object_set_new(object, "objectClass", json_integer(child->getObjectClass()));
         json_object_set_new(object, "name", json_string_t(child->getName()));
         json_object_set_new(object, "status", json_integer(child->getStatus()));
         json_array_append_new(objects, object);
      }
      else
      {
         json_decref(object);
      }
   }
   unlockChildList();
   json_object_set_new(root, "objects", objects);

   return root;
}

/**
 * Validate common passive rack element fields present in a JSON document.
 * Returns true if all present fields hold acceptable values.
 */
static bool ValidatePassiveElementJson(json_t *json)
{
   json_t *type = json_object_get(json, "type");
   if ((type != nullptr) && (!json_is_integer(type) || (json_integer_value(type) < 0) || (json_integer_value(type) > static_cast<json_int_t>(RackElementType::PDU))))
      return false;

   json_t *orientation = json_object_get(json, "orientation");
   if ((orientation != nullptr) && (!json_is_integer(orientation) || (json_integer_value(orientation) < FILL) || (json_integer_value(orientation) > REAR)))
      return false;

   return true;
}

/**
 * Create a new passive element from JSON document. On success returns
 * RCC_SUCCESS and stores the JSON representation of the created element (with
 * its server-assigned identifier) in *element. Returns RCC_INVALID_ARGUMENT if
 * the document contains invalid field values.
 */
uint32_t Rack::createPassiveElementFromJson(json_t *json, json_t **element)
{
   if (!ValidatePassiveElementJson(json))
      return RCC_INVALID_ARGUMENT;

   RackPassiveElement *e = new RackPassiveElement(json);

   lockProperties();
   m_passiveElements.add(e);
   *element = e->toJson();
   setModified(MODIFY_OTHER);
   unlockProperties();

   return RCC_SUCCESS;
}

/**
 * Update an existing passive element from JSON document using merge-patch
 * semantics. On success returns RCC_SUCCESS and stores the updated JSON
 * representation in *element. Returns RCC_INVALID_OBJECT_ID if no element with
 * the given identifier exists, or RCC_INVALID_ARGUMENT for invalid field values.
 */
uint32_t Rack::updatePassiveElementFromJson(uint32_t elementId, json_t *json, json_t **element)
{
   if (!ValidatePassiveElementJson(json))
      return RCC_INVALID_ARGUMENT;

   lockProperties();

   RackPassiveElement *e = nullptr;
   for(int i = 0; i < m_passiveElements.size(); i++)
   {
      if (m_passiveElements.get(i)->getId() == elementId)
      {
         e = m_passiveElements.get(i);
         break;
      }
   }
   if (e == nullptr)
   {
      unlockProperties();
      return RCC_INVALID_OBJECT_ID;
   }

   e->updateFromJson(json);
   *element = e->toJson();
   setModified(MODIFY_OTHER);
   unlockProperties();

   return RCC_SUCCESS;
}

/**
 * Delete passive element by identifier. Returns RCC_SUCCESS if the element was
 * removed or RCC_INVALID_OBJECT_ID if no element with the given identifier
 * exists. Removing a patch panel also drops its physical link inventory.
 */
uint32_t Rack::deletePassiveElement(uint32_t elementId)
{
   lockProperties();

   int index = -1;
   RackElementType type = RackElementType::FILLER_PANEL;
   for(int i = 0; i < m_passiveElements.size(); i++)
   {
      if (m_passiveElements.get(i)->getId() == elementId)
      {
         index = i;
         type = m_passiveElements.get(i)->getType();
         break;
      }
   }
   if (index == -1)
   {
      unlockProperties();
      return RCC_INVALID_OBJECT_ID;
   }

   m_passiveElements.remove(index);
   setModified(MODIFY_OTHER);
   unlockProperties();

   if (type == RackElementType::PATCH_PANEL)
      DeletePatchPanelFromPhysicalLinks(m_id, elementId);

   return RCC_SUCCESS;
}

/**
 * Get description for passive element
 */
String Rack::getRackPasiveElementDescription(uint32_t id)
{
   LockGuard lockGuard(m_mutexProperties);

   const RackPassiveElement *e = nullptr;
   for(int i = 0; i < m_passiveElements.size(); i++)
   {
      if (m_passiveElements.get(i)->getId() == id)
      {
         e = m_passiveElements.get(i);
         break;
      }
   }

   if (e != nullptr)
   {
      return e->toString();
   }

   StringBuffer description;
   description.append(_T("["));
   description.append(id);
   description.append(_T("]"));
   return description;
}

/**
 * Create rack passive element form database
 */
RackPassiveElement::RackPassiveElement(DB_RESULT hResult, int row)
{
   m_id = DBGetFieldLong(hResult, row, 0);
   m_name = DBGetField(hResult, row, 1, nullptr, 0);
   m_type = static_cast<RackElementType>(DBGetFieldLong(hResult, row, 2));
   m_position = static_cast<uint16_t>(DBGetFieldLong(hResult, row, 3));
   m_height = static_cast<uint16_t>(DBGetFieldLong(hResult, row, 4));
   m_orientation = static_cast<RackOrientation>(DBGetFieldLong(hResult, row, 5));
   m_portCount = DBGetFieldLong(hResult, row, 6);
   m_imageFront = DBGetFieldGUID(hResult, row, 7);
   m_imageRear = DBGetFieldGUID(hResult, row, 8);
}

/**
 * Create passive rack element from NXCP message
 */
RackPassiveElement::RackPassiveElement(const NXCPMessage& request, uint32_t base)
{
   m_id = request.getFieldAsInt32(base++);
   if (m_id == 0)
   {
      m_id = CreateUniqueId(IDG_RACK_ELEMENT);
   }
   m_name = request.getFieldAsString(base++);
   m_type = (RackElementType)request.getFieldAsInt16(base++);
   m_position = request.getFieldAsInt16(base++);
   m_height = request.getFieldAsInt16(base++);
   m_orientation = (RackOrientation)request.getFieldAsInt16(base++);
   m_portCount = request.getFieldAsInt32(base++);
   m_imageFront = request.getFieldAsGUID(base++);
   m_imageRear = request.getFieldAsGUID(base++);
}

/**
 * Create passive rack element from JSON document. A new unique identifier is
 * always assigned; any "id" field in the document is ignored.
 */
RackPassiveElement::RackPassiveElement(json_t *json)
{
   m_id = CreateUniqueId(IDG_RACK_ELEMENT);
   m_name = json_object_get_string_t(json, "name", L"");
   m_type = static_cast<RackElementType>(json_object_get_int32(json, "type", static_cast<int32_t>(RackElementType::FILLER_PANEL)));
   m_position = static_cast<uint16_t>(json_object_get_int32(json, "position", 0));
   m_height = static_cast<uint16_t>(json_object_get_int32(json, "height", 1));
   m_orientation = static_cast<RackOrientation>(json_object_get_int32(json, "orientation", FILL));
   m_portCount = json_object_get_int32(json, "portCount", 0);
   m_imageFront = json_object_get_uuid(json, "imageFront");
   m_imageRear = json_object_get_uuid(json, "imageRear");
}

/**
 * Update mutable fields of a passive rack element from a JSON document using
 * merge-patch semantics: only fields present in the document are changed. The
 * element identifier and its type are immutable and never changed here.
 */
void RackPassiveElement::updateFromJson(json_t *json)
{
   if (json_object_get(json, "name") != nullptr)
   {
      MemFree(m_name);
      m_name = json_object_get_string_t(json, "name", L"");
   }
   if (json_object_get(json, "position") != nullptr)
      m_position = static_cast<uint16_t>(json_object_get_int32(json, "position", m_position));
   if (json_object_get(json, "height") != nullptr)
      m_height = static_cast<uint16_t>(json_object_get_int32(json, "height", m_height));
   if (json_object_get(json, "orientation") != nullptr)
      m_orientation = static_cast<RackOrientation>(json_object_get_int32(json, "orientation", m_orientation));
   if (json_object_get(json, "portCount") != nullptr)
      m_portCount = json_object_get_int32(json, "portCount", m_portCount);
   if (json_object_get(json, "imageFront") != nullptr)
      m_imageFront = json_object_get_uuid(json, "imageFront");
   if (json_object_get(json, "imageRear") != nullptr)
      m_imageRear = json_object_get_uuid(json, "imageRear");
}

/**
 * To JSON method for rack passive element
 */
json_t *RackPassiveElement::toJson() const
{
   json_t *root = json_object();
   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "type", json_integer(static_cast<int32_t>(m_type)));
   json_object_set_new(root, "position", json_integer(m_position));
   json_object_set_new(root, "height", json_integer(m_height));
   json_object_set_new(root, "orientation", json_integer(m_orientation));
   if (m_type == RackElementType::PATCH_PANEL)
      json_object_set_new(root, "portCount", json_integer(m_portCount));
   if (!m_imageFront.isNull())
      json_object_set_new(root, "imageFront", json_string_t(m_imageFront.toString()));
   if (!m_imageRear.isNull())
      json_object_set_new(root, "imageRear", json_string_t(m_imageRear.toString()));
   return root;
}

/**
 * Saves rack passive element to database
 */
bool RackPassiveElement::saveToDatabase(DB_HANDLE hdb, uint32_t parentId) const
{
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO rack_passive_elements (id,rack_id,name,type,position,height,orientation,port_count,image_front,image_rear) VALUES (?,?,?,?,?,?,?,?,?,?)"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, parentId);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_type));
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_position);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_height);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_orientation);
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, (m_type == RackElementType::PATCH_PANEL) ? m_portCount  : 0);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, m_imageFront);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, m_imageRear);

   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);

   return success;
}

/**
 * Delete child objects from database like patch panel port inventory
 */
bool RackPassiveElement::deleteChildren(DB_HANDLE hdb, uint32_t parentId)
{
   if (m_type == RackElementType::PATCH_PANEL)
      DeletePatchPanelFromPhysicalLinks(parentId, m_id);
   return true;
}

/**
 * Fill message for rack passive element
 */
void RackPassiveElement::fillMessage(NXCPMessage *msg, uint32_t base) const
{
   msg->setField(base++, m_id);
   msg->setField(base++, m_name);
   msg->setField(base++, static_cast<uint16_t>(m_type));
   msg->setField(base++, m_position);
   msg->setField(base++, m_height);
   msg->setField(base++, static_cast<uint16_t>(m_orientation));
   msg->setField(base++, m_portCount);
   msg->setField(base++, m_imageFront);
   msg->setField(base++, m_imageRear);
}

static const TCHAR *s_passiveElementTypeLabel[] = {
    _T("FILL"),
    _T("FRONT"),
    _T("REAR")
};

/**
 * Rack Passive element representation
 */
String RackPassiveElement::toString() const
{
   StringBuffer sb;
   sb.append(s_passiveElementTypeLabel[m_orientation]);
   sb.append(_T(" "));
   sb.append(m_position);
   sb.append(_T("/"));
   sb.append(m_height);
   sb.append(_T(" ("));
   sb.append(m_name);
   sb.append(_T(")"));
   return sb;
}

/**
 * Called by client session handler to check if threshold summary should be shown for this object.
 */
bool Rack::showThresholdSummary() const
{
   return true;
}
