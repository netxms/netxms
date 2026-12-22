/*
** NetXMS - Network Management System
** Server Library
** Copyright (C) 2003-2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: nobject.cpp
**
**/

#include <nxsrvapi.h>
#include <netxms-regex.h>

/**
 * Bit flag mapping for custom attributes
 */
static FlagNameMapping s_customAttrFlagMapping[] =
{
   { CAF_INHERITABLE, "inheritable" },
   { CAF_REDEFINED, "redefined" },
   { CAF_CONFLICT, "conflict" },
   { CAF_JSON, "json" },
   { 0, nullptr }
};

/**
 * Parse text of structured custom attribute value. Returns JSON object or array,
 * or nullptr if text is not a valid JSON object or array.
 */
static json_t *ParseStructuredValue(const wchar_t *text)
{
   if (text == nullptr)
      return nullptr;

   char *utf8 = UTF8StringFromWideString(text);
   json_error_t error;
   json_t *json = json_loads(utf8, 0, &error);
   MemFree(utf8);

   if ((json != nullptr) && !json_is_object(json) && !json_is_array(json))
   {
      json_decref(json);
      json = nullptr;
   }
   return json;
}

/**
 * Serialize JSON object or array into canonical text form (compact, sorted keys)
 * used for storing structured custom attribute values.
 */
static SharedString SerializeStructuredValue(const json_t *json)
{
   char *text = json_dumps(json, JSON_COMPACT | JSON_SORT_KEYS);
   SharedString value(WideStringFromUTF8String(text), Ownership::True);
   MemFree(text);
   return value;
}

/**
 * Get custom attribute value as JSON: parsed object or array for structured values, string otherwise
 */
json_t *CustomAttribute::valueToJson() const
{
   if (isJson())
   {
      json_t *json = ParseStructuredValue(value);
      if (json != nullptr)
         return json;
   }
   return json_string_t(value);
}

/**
 * Create JSON representation of custom attribute
 */
json_t *CustomAttribute::toJson(const TCHAR *name) const
{
   json_t *root = json_object();
   json_object_set_new(root, "name", json_string_t(name));
   json_object_set_new(root, "value", valueToJson());
   json_object_set_new(root, "flags", json_boolean_object(flags, s_customAttrFlagMapping));
   json_object_set_new(root, "sourceObject", json_integer(sourceObject));
   return root;
}

/**
 * Number of parent list changes on all objects (wraps around)
 */
static VolatileCounter s_parentListChangeCount = 0;

/**
 * Get number of parent list changes on all objects. Value wraps around and is only meaningful
 * for comparison with a previously read value: caches derived from ancestor relations are valid
 * while it stays unchanged.
 */
uint32_t NObject::getParentListChangeCount()
{
   return static_cast<uint32_t>(s_parentListChangeCount);
}

/**
 * Default constructor for the class
 */
NObject::NObject() : m_childList(0, 32), m_parentList(8, 8), m_customAttributes(Ownership::True), m_customAttributeLock(MutexType::FAST)
{
   m_id = 0;
   m_name[0] = 0;
}

/**
 * Destructor
 */
NObject::~NObject()
{
}

/**
 * Clear parent list. Should be called only when parent list is write locked.
 * This method will not check for custom attribute inheritance changes.
 */
void NObject::clearParentList()
{
   m_parentList.clear();
   InterlockedIncrement(&s_parentListChangeCount);
}

/**
 * Clear children list. Should be called only when children list is write locked.
 */
void NObject::clearChildList()
{
   m_childList.clear();
}

/**
 * Add reference to the new child object
 */
void NObject::addChildReference(const shared_ptr<NObject>& object)
{
   if (object->getId() == m_id)
      return;

   writeLockChildList();
   if (isDirectChildInternal(object->getId()))
   {
      unlockChildList();
      return;     // Already in the child list
   }
   m_childList.add(object);
   unlockChildList();

   // Update custom attribute inheritance
   StringObjectMap<CustomAttribute> inheritedAttributes(Ownership::True);
   lockCustomAttributes();
   auto it = m_customAttributes.begin();
   while(it.hasNext())
   {
      KeyValuePair<CustomAttribute> *pair = it.next();
      if (pair->value->isInheritable())
         inheritedAttributes.set(pair->key, new CustomAttribute(pair->value->value, pair->value->flags & CAF_JSON, pair->value->isRedefined() || pair->value->sourceObject == 0 ? m_id : pair->value->sourceObject));
   }
   unlockCustomAttributes();

   inheritedAttributes.forEach(
      [&object] (const TCHAR *name, const CustomAttribute *attr) -> EnumerationCallbackResult
      {
         object->setInheritedCustomAttribute(name, attr->value, attr->flags, attr->sourceObject);
         return _CONTINUE;
      });
}

/**
 * Add reference to parent object
 */
void NObject::addParentReference(const shared_ptr<NObject>& object)
{
   if (object->getId() == m_id)
      return;

   writeLockParentList();
   if (isDirectParentInternal(object->getId()))
   {
      unlockParentList();
      return;     // Already in the parents list
   }
   m_parentList.add(object);
   unlockParentList();
   InterlockedIncrement(&s_parentListChangeCount);
}

/**
 * Delete reference to child object
 */
void NObject::deleteChildReference(uint32_t objectId)
{
   writeLockChildList();
   for(int i = 0; i < m_childList.size(); i++)
      if (m_childList.get(i)->getId() == objectId)
      {
         m_childList.remove(i);
         break;
      }
   unlockChildList();
}

/**
 * Delete reference to parent object
 */
void NObject::deleteParentReference(uint32_t objectId)
{
   writeLockParentList();
   bool success = false;
   for(int i = 0; i < m_parentList.size(); i++)
      if (m_parentList.get(i)->getId() == objectId)
      {
         m_parentList.remove(i);
         success = true;
         break;
      }
   unlockParentList();

   if (success)
   {
      InterlockedIncrement(&s_parentListChangeCount);

      // Attribute can be inherited through removed parent from any of its ancestors, so all inherited attributes should be checked
      StringList inheritedAttributes;
      lockCustomAttributes();
      auto it = m_customAttributes.begin();
      while(it.hasNext())
      {
         KeyValuePair<CustomAttribute> *pair = it.next();
         if (pair->value->isInherited())
            inheritedAttributes.add(pair->key);
      }
      unlockCustomAttributes();

      for(int i = 0; i < inheritedAttributes.size(); i++)
         updateInheritedCustomAttribute(inheritedAttributes.get(i));
   }
}

/**
 * Check if given object is an our child (possibly indirect, i.e child of child)
 *
 * @param id object ID to test
 */
bool NObject::isChild(uint32_t id) const
{
   bool result = isDirectChild(id);

   // If given object is not in child list, check if it is indirect child
   if (!result)
   {
      readLockChildList();
      for(int i = 0; i < m_childList.size(); i++)
         if (m_childList.get(i)->isChild(id))
         {
            result = true;
            break;
         }
      unlockChildList();
   }

   return result;
}

/**
 * Check if given object is our direct child
 *
 * @param id object ID to test
 */
bool NObject::isDirectChild(uint32_t id) const
{
   readLockChildList();
   bool result = isDirectChildInternal(id);
   unlockChildList();
   return result;
}

/**
 * Check if given object is an our parent (possibly indirect, i.e parent of parent)
 *
 * @param id object ID to test
 */
bool NObject::isParent(uint32_t id) const
{
   bool result = isDirectParent(id);

   // If given object is not in parent list, check if it is indirect parent
   if (!result)
   {
      readLockParentList();
      for(int i = 0; i < m_parentList.size(); i++)
         if (m_parentList.get(i)->isParent(id))
         {
            result = true;
            break;
         }
      unlockParentList();
   }

   return result;
}

/**
 * Check if given object is our direct parent
 *
 * @param id object ID to test
 */
bool NObject::isDirectParent(uint32_t id) const
{
   readLockParentList();
   bool result = isDirectParentInternal(id);
   unlockParentList();
   return result;
}

/**
 * Get inheritable custom attribute provided by direct parents. If parents provide attribute from different sources, conflict
 * is set to true, and attribute defined by preferred source is returned if it is still provided (attribute from first
 * providing parent otherwise). In returned attribute sourceObject is set to ID of the object where attribute is defined,
 * or to 0 if attribute is not provided by any parent.
 */
CustomAttribute NObject::getCustomAttributeFromParents(const wchar_t *name, uint32_t preferredSource, bool *conflict) const
{
   CustomAttribute result;
   *conflict = false;
   readLockParentList();
   for(int i = 0; i < m_parentList.size(); i++)
   {
      const NObject *parent = m_parentList.get(i);
      CustomAttribute attr = parent->getInheritableCustomAttribute(name);
      if (attr.value.isNull())
         continue;

      if (!attr.isInherited() || attr.isRedefined())
         attr.sourceObject = parent->m_id;

      if (result.sourceObject == 0)
      {
         result = attr;
      }
      else if (attr.sourceObject != result.sourceObject)
      {
         *conflict = true;
         if (attr.sourceObject == preferredSource)
            result = attr;
      }
   }
   unlockParentList();
   return result;
}

/**
 * Get inheritable custom attribute value from parent by name
 */
bool NObject::checkCustomAttributeInConflict(const TCHAR *name, uint32_t newParent)
{
   uint32_t sourceId = newParent;
   bool inConflict = false;
   readLockParentList();
   for(int i = 0; i < m_parentList.size(); i++)
   {
      uint32_t tmp = m_parentList.get(i)->getInheritableCustomAttributeParent(name);
      if (tmp != 0)
      {
         if (sourceId != 0 && sourceId != tmp)
         {
            inConflict = true;
            break;
         }
         sourceId = tmp;
      }
   }
   unlockParentList();
   return inConflict;
}

/**
 * Convert object list to string
 */
static StringBuffer ObjectListToString(const SharedObjectArray<NObject>& list)
{
   StringBuffer buffer;
   for(int i = 0; i < list.size(); i++)
   {
      if (!buffer.isEmpty())
         buffer.append(_T(" "));
      buffer.append(list.get(i)->getId());
   }
   return buffer;
}

/**
 * Get children IDs in printable form
 */
StringBuffer NObject::dbgGetChildList() const
{
   readLockChildList();
   StringBuffer list = ObjectListToString(m_childList);
   unlockChildList();
   return list;
}

/**
 * Get parents IDs in printable form
 */
StringBuffer NObject::dbgGetParentList() const
{
   readLockParentList();
   StringBuffer list = ObjectListToString(m_parentList);
   unlockParentList();
   return list;
}

/**
 * Calculate custom attribute flag change based on state change and flag value
 */
static inline uint32_t CalculateFlagChange(uint32_t flags, StateChange change, uint32_t flag)
{
   if (change == StateChange::IGNORE)
      return flags;
   if (change == StateChange::CLEAR)
      return flags & ~flag;
   return flags | flag;
}

/**
 * Set custom attribute from JSON object or array
 */
void NObject::setCustomAttribute(const wchar_t *name, const json_t *value, StateChange inheritable)
{
   setCustomAttribute(name, SerializeStructuredValue(value), CAF_JSON, inheritable);
}

/**
 * Set custom attribute. Value flags can contain CAF_JSON to mark structured value.
 */
void NObject::setCustomAttribute(const wchar_t *name, const SharedString& value, uint32_t valueFlags, StateChange inheritable)
{
   lockCustomAttributes();
   CustomAttribute *curr = m_customAttributes.get(name);
   bool propagateRemove = false;

   if (curr == nullptr)
   {
      curr = new CustomAttribute(value, CalculateFlagChange(0, inheritable, CAF_INHERITABLE) | valueFlags);
      m_customAttributes.set(name, curr);
      onCustomAttributeChange(name, value);
   }
   else if (_tcscmp(curr->value, value) || ((curr->flags & CAF_JSON) != valueFlags) ||
            (curr->flags != CalculateFlagChange(curr->flags, inheritable, CAF_INHERITABLE)) || (curr->isInherited() && !curr->isRedefined()))
   {
      propagateRemove = (curr->flags != CalculateFlagChange(curr->flags, inheritable, CAF_INHERITABLE));
      curr->value = value;
      if (curr->isInherited())
         curr->flags = CAF_INHERITABLE | CAF_REDEFINED | valueFlags;
      else
         curr->flags = (CalculateFlagChange(curr->flags, inheritable, CAF_INHERITABLE) & ~CAF_JSON) | valueFlags;
      onCustomAttributeChange(name, value);
   }

   bool inherit = curr->isInheritable();
   uint32_t source = (curr->isRedefined() || !curr->isInherited()) ? m_id : curr->sourceObject;
   unlockCustomAttributes();

   if (inherit)
      propagateCustomAttributeChange(name, value, valueFlags, source);
   else if (propagateRemove)
      propagateCustomAttributeRemove(name);
}

/**
 * Set custom attribute inherited from parent object. When called for propagation of a change from direct parent,
 * directParent is ID of that parent, and the change is ignored if this object is no longer linked to it; otherwise
 * directParent is 0. The check is done with attributes locked: deleteParentReference() removes parent from the list
 * before it locks attributes for cleanup, so an update that is not ignored here is always seen by that cleanup.
 */
void NObject::setInheritedCustomAttribute(const wchar_t *name, const SharedString& value, uint32_t valueFlags, uint32_t parent, uint32_t directParent)
{
   lockCustomAttributes();

   if ((directParent != 0) && !isDirectParent(directParent))
   {
      unlockCustomAttributes();
      return;
   }

   CustomAttribute *curr = m_customAttributes.get(name);
   bool propagateChanges = true;
   bool conflictStateChanged = false;

   if (curr != nullptr && !curr->isRedefined())
   {
      bool conflict = (curr->sourceObject != 0) && checkCustomAttributeInConflict(name, parent);
      if (conflict != curr->isConflict())
      {
         curr->flags ^= CAF_CONFLICT;
         conflictStateChanged = true;
      }
   }

   if (curr == nullptr)
   {
      curr = new CustomAttribute(value, CAF_INHERITABLE | valueFlags, parent);
      m_customAttributes.set(name, curr);
      onCustomAttributeChange(name, value);
   }
   else if (_tcscmp(curr->value, value) || ((curr->flags & CAF_JSON) != valueFlags) || (curr->sourceObject != parent))
   {
      propagateChanges = (curr->isInheritable() && !curr->isRedefined()) || !curr->isInherited();
      curr->flags |= CAF_INHERITABLE;
      if (curr->sourceObject == 0) //If already defined, but not by inheritance
         curr->flags |= CAF_REDEFINED;

      if (!curr->isRedefined())
      {
         curr->value = value;
         curr->flags = (curr->flags & ~CAF_JSON) | valueFlags;
      }

      curr->sourceObject = parent;
      onCustomAttributeChange(name, value);
   }
   else if (conflictStateChanged)
   {
      onCustomAttributeChange(name, curr->value);
   }

   uint32_t source = parent;
   SharedString effectiveValue = value;
   uint32_t effectiveValueFlags = valueFlags;
   if (curr->isRedefined())
   {
      source = m_id;
      effectiveValue = curr->value;
      effectiveValueFlags = curr->flags & CAF_JSON;
   }

   unlockCustomAttributes();

   if (propagateChanges)
      propagateCustomAttributeChange(name, effectiveValue, effectiveValueFlags, source);
}

/**
 * Get copy of child list
 */
SharedObjectArray<NObject> NObject::copyChildList() const
{
   readLockChildList();
   SharedObjectArray<NObject> children(m_childList);
   unlockChildList();
   return children;
}

/**
 * Update inherited custom attribute for child node. Child list is not locked while children are updated:
 * each child reads its own parent list, and object relation changes can lock these lists in opposite order.
 */
void NObject::propagateCustomAttributeChange(const TCHAR *name, const SharedString& value, uint32_t valueFlags, uint32_t source)
{
   SharedObjectArray<NObject> children = copyChildList();
   for(const shared_ptr<NObject>& child : children)
      child->setInheritedCustomAttribute(name, value, valueFlags, source, m_id);
}

/**
 * Update child objects after custom attribute was removed from this object or is no longer inheritable. Child list is not
 * locked while children are updated (see propagateCustomAttributeChange()).
 */
void NObject::propagateCustomAttributeRemove(const wchar_t *name)
{
   SharedObjectArray<NObject> children = copyChildList();
   for(const shared_ptr<NObject>& child : children)
      child->updateInheritedCustomAttribute(name);
}

/**
 * Set custom attributes from database query
 */
void NObject::setCustomAttributesFromDatabase(DB_RESULT hResult)
{
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      TCHAR *name = DBGetField(hResult, i, 0, nullptr, 0);
      if (name != nullptr)
      {
         TCHAR *value = DBGetField(hResult, i, 1, nullptr, 0);
         if (value != nullptr)
         {
            CustomAttribute *curr = new CustomAttribute(value, DBGetFieldULong(hResult, i, 2));
            m_customAttributes.setPreallocated(name, curr);
            MemFree(value);
         }
         else
         {
            MemFree(name);
         }
      }
   }
}

/**
 * Set custom attributes from NXCP message. Attributes marked as structured (CAF_JSON) are validated
 * and re-serialized in canonical form; returns RCC_INVALID_ARGUMENT if any of them is not a JSON object or array.
 */
uint32_t NObject::setCustomAttributesFromMessage(const NXCPMessage& msg)
{
   int count = msg.getFieldAsUInt32(VID_NUM_CUSTOM_ATTRIBUTES);
   StringObjectMap<CustomAttribute> newAttributes(Ownership::True);
   uint32_t fieldId = VID_CUSTOM_ATTRIBUTES_BASE;
   for(int i = 0; i < count; i++, fieldId += 3)
   {
      TCHAR name[128];
      msg.getFieldAsString(fieldId, name, 128);
      if (name[0] == '$')
         continue;

      TCHAR *value = msg.getFieldAsString(fieldId + 1);
      if (value == nullptr)
         continue;

      uint32_t flags = msg.getFieldAsUInt32(fieldId + 2) & (CAF_INHERITABLE | CAF_JSON);
      if (flags & CAF_JSON)
      {
         json_t *json = ParseStructuredValue(value);
         MemFree(value);
         if (json == nullptr)
         {
            nxlog_debug_tag(L"obj.attr", 4, L"NObject::setCustomAttributesFromMessage(%s [%u]): value of custom attribute \"%s\" marked as structured is not a valid JSON object or array", m_name, m_id, name);
            return RCC_INVALID_ARGUMENT;
         }
         newAttributes.set(name, new CustomAttribute(SerializeStructuredValue(json), flags));
         json_decref(json);
      }
      else
      {
         newAttributes.set(name, new CustomAttribute(SharedString(value, Ownership::True), flags));
      }
   }

   StringList existingAttibutes;
   StringList deletionList;
   StringList updateList;

   newAttributes.forEach(
      [this, &existingAttibutes] (const TCHAR *name, const CustomAttribute *attr) -> EnumerationCallbackResult
      {
         setCustomAttribute(name, attr->value, attr->flags & CAF_JSON, attr->isInheritable() ? StateChange::SET : StateChange::CLEAR);
         existingAttibutes.add(name);
         return _CONTINUE;
      });

   lockCustomAttributes();
   auto it = m_customAttributes.begin();
   while(it.hasNext())
   {
      KeyValuePair<CustomAttribute> *pair = it.next();
      if (pair->key[0] == '$')
         continue;

      if (pair->value->isRedefined() && !pair->value->isInherited())
      {
         // This inherited attribute was redefined, but parent attribute since gone - reset "redefined" flag
         pair->value->flags &= ~CAF_REDEFINED;
      }
      if ((pair->value->isInherited() == pair->value->isRedefined()) && !existingAttibutes.contains(pair->key))
      {
         if (pair->value->isRedefined())
         {
            pair->value->cancelRedefinition(m_id);
            updateList.add(pair->key);
         }
         else
         {
            if (pair->value->isInheritable())
               deletionList.add(pair->key);
            onCustomAttributeChange(pair->key, nullptr);
            it.remove();
         }
      }
   }
   unlockCustomAttributes();

   for(int i = 0; i < deletionList.size(); i++)
      propagateCustomAttributeRemove(deletionList.get(i));

   for(int i = 0; i < updateList.size(); i++)
      updateInheritedCustomAttribute(updateList.get(i));

   return RCC_SUCCESS;
}

/**
 * Delete custom attribute. If attribute redefines inherited one, inherited value is restored.
 */
void NObject::deleteCustomAttribute(const TCHAR *name)
{
   bool propagateRemove = false;
   bool restoreInherited = false;

   lockCustomAttributes();
   CustomAttribute *ca = m_customAttributes.get(name);
   if (ca != nullptr)
   {
      if (ca->isRedefined())
      {
         ca->cancelRedefinition(m_id);
         restoreInherited = true;
      }
      else if (!ca->isInherited())
      {
         propagateRemove = ca->isInheritable();
         m_customAttributes.remove(name);
         onCustomAttributeChange(name, nullptr);
      }
   }
   unlockCustomAttributes();

   if (propagateRemove)
      propagateCustomAttributeRemove(name);
   else if (restoreInherited)
      updateInheritedCustomAttribute(name);
}

/**
 * Update inherited custom attribute from current state of direct parents: attribute is kept while at least one of them
 * provides it, and removed otherwise. Redefined attribute keeps its value and becomes object's own attribute when it is
 * no longer provided by any parent. Should be called when parent is removed or stops providing the attribute. Does nothing
 * if attribute is not inherited or is up to date. Parents are read with attributes locked, so concurrent calls
 * cannot apply outdated state.
 */
void NObject::updateInheritedCustomAttribute(const wchar_t *name)
{
   lockCustomAttributes();
   CustomAttribute *ca = m_customAttributes.get(name);
   if ((ca == nullptr) || !ca->isInherited())
   {
      unlockCustomAttributes();
      return;
   }

   bool propagateChange = false;
   bool propagateRemove = false;
   bool conflict;
   CustomAttribute parentAttr = getCustomAttributeFromParents(name, ca->sourceObject, &conflict);
   if (ca->isRedefined())
   {
      if (ca->sourceObject != parentAttr.sourceObject)
      {
         ca->sourceObject = parentAttr.sourceObject;
         if (!ca->isInherited())
            ca->flags &= ~CAF_REDEFINED;
         onCustomAttributeChange(name, ca->value);
      }
   }
   else if (parentAttr.isInherited())
   {
      propagateChange = (ca->sourceObject != parentAttr.sourceObject) || (ca->isJson() != parentAttr.isJson()) || (wcscmp(ca->value, parentAttr.value) != 0);
      if (propagateChange || (ca->isConflict() != conflict))
      {
         ca->sourceObject = parentAttr.sourceObject;
         ca->copyValue(parentAttr);
         if (conflict)
            ca->flags |= CAF_CONFLICT;
         else
            ca->flags &= ~CAF_CONFLICT;
         onCustomAttributeChange(name, ca->value);
      }
   }
   else
   {
      m_customAttributes.remove(name);
      propagateRemove = true;
      onCustomAttributeChange(name, nullptr);
   }
   unlockCustomAttributes();

   if (propagateRemove)
      propagateCustomAttributeRemove(name);
   else if (propagateChange)
      propagateCustomAttributeChange(name, parentAttr.value, parentAttr.flags & CAF_JSON, parentAttr.sourceObject);
}

/**
 * Get named object attribute. Allows subclasses to create virtual custom attributes - those not set directly
 * in custom attribute list but provided by class implementation. Returns true if attribute was retrieved.
 * Parameter isAllocated will be set to true if returned value should be freed by MemFree().
 * Returns true if attribute was retrieved. Default implementation always returns false.
 */
bool NObject::getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const
{
   return false;
}

/**
 * Get custom attribute into buffer
 */
TCHAR *NObject::getCustomAttribute(const TCHAR *name, TCHAR *buffer, size_t size) const
{
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr)
   {
      _tcslcpy(buffer, attr->value, size);
      unlockCustomAttributes();
      return buffer;
   }
   unlockCustomAttributes();

   TCHAR *value, *result;
   bool isAllocated;
   if (getObjectAttribute(name, &value, &isAllocated))
   {
      _tcslcpy(buffer, value, size);
      if (isAllocated)
         MemFree(value);
      result = buffer;
   }
   else
   {
      result = nullptr;
   }
   return result;
}

/**
 * Get custom attribute into buffer
 */
SharedString NObject::getCustomAttribute(const TCHAR *name) const
{
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr)
   {
      SharedString result(attr->value);
      unlockCustomAttributes();
      return result;
   }
   unlockCustomAttributes();

   TCHAR *value;
   bool isAllocated;
   if (getObjectAttribute(name, &value, &isAllocated))
   {
      SharedString result(value);
      if (isAllocated)
         MemFree(value);
      return result;
   }

   return SharedString();
}

/**
 * Get custom attribute into buffer
 */
uint32_t NObject::getInheritableCustomAttributeParent(const TCHAR *name) const
{
   uint32_t parent = 0;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr && attr->isInheritable())
   {
      if (attr->sourceObject == 0 || attr->isRedefined())
         parent = m_id;
      else
         parent = attr->sourceObject;
   }
   unlockCustomAttributes();
   return parent;
}

/**
 * Get custom attribute into buffer
 */
CustomAttribute NObject::getInheritableCustomAttribute(const TCHAR *name) const
{
   CustomAttribute result;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr && attr->isInheritable())
      result = *attr;
   unlockCustomAttributes();
   return result;
}

/**
 * Get copy of custom attribute. Returned value must be freed by caller
 */
TCHAR *NObject::getCustomAttributeCopy(const TCHAR *name) const
{
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr)
   {
      TCHAR *result = MemCopyString(attr->value);
      unlockCustomAttributes();
      return result;
   }
   unlockCustomAttributes();

   TCHAR *value;
   bool isAllocated;
   if (getObjectAttribute(name, &value, &isAllocated))
      return isAllocated ? value : MemCopyString(value);

   return nullptr;
}

/**
 * Get custom attribute value by key as INT32
 */
int32_t NObject::getCustomAttributeAsInt32(const TCHAR *key, int32_t defaultValue) const
{
   int32_t result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
      result = _tcstol(attr->value, nullptr, 0);
   unlockCustomAttributes();
   return result;
}

/**
 * Get custom attribute value by key as UINT32
 */
uint32_t NObject::getCustomAttributeAsUInt32(const TCHAR *key, uint32_t defaultValue) const
{
   uint32_t result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
      result = _tcstoul(attr->value, nullptr, 0);
   unlockCustomAttributes();
   return result;
}

/**
 * Get custom attribute value by key as INT64
 */
int64_t NObject::getCustomAttributeAsInt64(const TCHAR *key, int64_t defaultValue) const
{
   int64_t result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
      result = _tcstoll(attr->value, nullptr, 0);
   unlockCustomAttributes();
   return result;

}

/**
 * Get custom attribute value by key as UINT64
 */
uint64_t NObject::getCustomAttributeAsUInt64(const TCHAR *key, uint64_t defaultValue) const
{
   uint64_t result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
      result = _tcstoull(attr->value, nullptr, 0);
   unlockCustomAttributes();
   return result;
}

/**
 * Get custom attribute value by key as double
 */
double NObject::getCustomAttributeAsDouble(const TCHAR *key, double defaultValue) const
{
   double result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
      result = _tcstod(attr->value, nullptr);
   unlockCustomAttributes();
   return result;

}

/**
 * Get custom attribute value by key as bool
 */
bool NObject::getCustomAttributeAsBoolean(const TCHAR *key, bool defaultValue) const
{
   bool result = defaultValue;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(key);
   if (attr != nullptr)
   {
      if (!_tcsicmp(attr->value, _T("false")))
         result = false;
      else if (!_tcsicmp(attr->value, _T("true")))
         result = true;
      else
         result = (_tcstoul(attr->value, nullptr, 0) != 0) ? true : false;
   }
   unlockCustomAttributes();
   return result;
}

/**
 * Get all custom attributes matching given filter. Filter can be NULL to return all attributes.
 * Filter arguments: attribute name, attribute value, context
 */
StringMap *NObject::getCustomAttributes(bool (*filter)(const wchar_t *, const CustomAttribute *, void *), void *context) const
{
   StringMap *attributes = new StringMap();
   lockCustomAttributes();
   StructArray<KeyValuePair<CustomAttribute>> *filtered = m_customAttributes.toArray(filter, context);
   for(int i = 0; i < filtered->size(); i++)
      attributes->set(filtered->get(i)->key, filtered->get(i)->value->value);
   delete filtered;
   unlockCustomAttributes();
   return attributes;
}

/**
 * Callback filter for matching attribute name by regular expression
 */
static bool RegExpAttrFilter(const wchar_t *name, const CustomAttribute *value, PCRE *preg)
{
   int ovector[30];
   return _pcre_exec_w(preg, nullptr, reinterpret_cast<const PCRE_WCHAR*>(name), static_cast<int>(wcslen(name)), 0, 0, ovector, 30) >= 0;
}

/**
 * Get all custom attributes matching given regular expression. Regular expression can be NULL to return all attributes.
 * Filter arguments: attribute name, attribute value, context
 */
StringMap *NObject::getCustomAttributes(const wchar_t *regexp) const
{
   if (regexp == nullptr)
      return getCustomAttributes(nullptr, nullptr);

   const char *eptr;
   int eoffset;
   PCRE *preg = _pcre_compile_w(reinterpret_cast<const PCRE_WCHAR*>(regexp), PCRE_COMMON_FLAGS, &eptr, &eoffset, nullptr);
   if (preg == nullptr)
      return new StringMap();

   StringMap *attributes = new StringMap();
   lockCustomAttributes();
   StructArray<KeyValuePair<CustomAttribute>> *filtered = m_customAttributes.toArray(RegExpAttrFilter, preg);
   for(int i = 0; i < filtered->size(); i++)
      attributes->set(filtered->get(i)->key, filtered->get(i)->value->value);
   delete filtered;
   unlockCustomAttributes();
   _pcre_free_t(preg);
   return attributes;
}

/**
 * Get all custom attributes matching given filter as JSON object. Filter can be NULL to return all attributes.
 * Filter arguments: attribute name, attribute value, context
 */
json_t *NObject::getCustomAttributesAsJson(bool (*filter)(const TCHAR *, const CustomAttribute *, void *), void *context) const
{
   json_t *attributes = json_object();
   lockCustomAttributes();
   StructArray<KeyValuePair<CustomAttribute>> *filtered = m_customAttributes.toArray(filter, context);
   for(int i = 0; i < filtered->size(); i++)
   {
      if (IsInternalCustomAttribute(filtered->get(i)->key))
         continue;
      char keyBuffer[256];
      wchar_to_utf8(filtered->get(i)->key, -1, keyBuffer, 256);
      json_object_set_new(attributes, keyBuffer, filtered->get(i)->value->valueToJson());
   }
   delete filtered;
   unlockCustomAttributes();
   return attributes;
}

/**
 * Create NXSL value from structured custom attribute. Returns nullptr if attribute is not structured
 * or its text cannot be parsed as JSON object or array.
 */
static NXSL_Value *StructuredValueToNXSL(NXSL_VM *vm, const CustomAttribute *attr)
{
   if (!attr->isJson())
      return nullptr;

   json_t *json = ParseStructuredValue(attr->value);
   if (json == nullptr)
      return nullptr;

   NXSL_Value *value = vm->createValueFromJson(json);
   json_decref(json);
   return value;
}

/**
 * Get custom attribute as NXSL value
 */
NXSL_Value *NObject::getCustomAttributeForNXSL(NXSL_VM *vm, const TCHAR *name) const
{
   if (IsInternalCustomAttribute(name))
      return nullptr;

   NXSL_Value *value = nullptr;
   lockCustomAttributes();
   const CustomAttribute *attr = m_customAttributes.get(name);
   if (attr != nullptr)
   {
      value = StructuredValueToNXSL(vm, attr);
      if (value == nullptr)
      {
         // Handle "true" and "false" strings as boolean value
         if (!_tcscmp(attr->value.cstr(), _T("true")))
            value = vm->createValue(true);
         else if (!_tcscmp(attr->value.cstr(), _T("false")))
            value = vm->createValue(false);
         else
            value = vm->createValue(attr->value);
      }
   }
   else
   {
      TCHAR *v;
      bool isAllocated;
      if (getObjectAttribute(name, &v, &isAllocated))
      {
         value = vm->createValue(v);
         if (isAllocated)
            MemFree(v);
      }
   }
   unlockCustomAttributes();
   return value;
}

/**
 * Get all custom attributes as NXSL hash map
 */
NXSL_Value *NObject::getCustomAttributesForNXSL(NXSL_VM *vm) const
{
   NXSL_HashMap *map = new NXSL_HashMap(vm);
   lockCustomAttributes();
   StructArray<KeyValuePair<CustomAttribute>> *attributes = m_customAttributes.toArray();
   for(int i = 0; i < attributes->size(); i++)
   {
      KeyValuePair<CustomAttribute> *p = attributes->get(i);
      if (IsInternalCustomAttribute(p->key))
         continue;
      NXSL_Value *value = StructuredValueToNXSL(vm, p->value);
      map->set(p->key, (value != nullptr) ? value : vm->createValue(p->value->value));
   }
   unlockCustomAttributes();
   delete attributes;
   return vm->createValue(map);
}

/**
 * Hook method called after change in custom attributes
 */
void NObject::onCustomAttributeChange(const TCHAR *name, const TCHAR *value)
{
}

/**
 * Will remove custom attributes from current node if it's inherited and duplicate key+value from parent node
 */
void NObject::pruneCustomAttributes()
{
   StringList deletionList;
   lockCustomAttributes();
   StructArray<KeyValuePair<CustomAttribute>> *attributes = m_customAttributes.toArray();
   for(int i = 0; i < attributes->size(); i++)
   {
      KeyValuePair<CustomAttribute> *p = attributes->get(i);
      if (p->value->isRedefined())
      {
         bool conflict;
         CustomAttribute parentAttr = getCustomAttributeFromParents(p->key, p->value->sourceObject, &conflict);
         if (!parentAttr.isInherited())
         {
            CustomAttribute *ca = m_customAttributes.get(p->key);
            ca->flags &= ~CAF_REDEFINED;
            ca->sourceObject = 0;
            onCustomAttributeChange(p->key, ca->value);
         }
         else if (!_tcscmp(p->value->value, parentAttr.value) && (p->value->isJson() == parentAttr.isJson()))
         {
            deletionList.add(p->key);
         }
      }
   }
   delete attributes;
   unlockCustomAttributes();

   for (int i = 0; i < deletionList.size(); i++)
   {
      deleteCustomAttribute(deletionList.get(i));
   }
}
