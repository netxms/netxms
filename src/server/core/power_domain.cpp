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
** File: power_domain.cpp
**
**/

#include "nxcore.h"

/**
 * Power domain type names (index = PowerDomainType value)
 */
static const char *s_domainTypeNames[] = { "GRID_ENTRY", "GENERATOR", "UPS", "PDU", "BUSWAY", "OTHER" };

/**
 * Get symbolic name of power domain type
 */
const char *PowerDomainTypeName(PowerDomainType type)
{
   return s_domainTypeNames[PowerDomainTypeFromInt(type)];
}

/**
 * Convert symbolic name to power domain type. Returns false if name is not recognized.
 */
bool PowerDomainTypeFromName(const char *name, PowerDomainType *type)
{
   for(int i = 0; i <= POWER_DOMAIN_OTHER; i++)
   {
      if (!stricmp(name, s_domainTypeNames[i]))
      {
         *type = static_cast<PowerDomainType>(i);
         return true;
      }
   }
   return false;
}

/**
 * Read power domain type from JSON value: either symbolic name or integer. Returns false if value is invalid.
 */
static bool PowerDomainTypeFromJson(json_t *value, PowerDomainType *type)
{
   if (json_is_string(value))
      return PowerDomainTypeFromName(json_string_value(value), type);
   if (json_is_integer(value))
   {
      json_int_t n = json_integer_value(value);
      if ((n < POWER_DOMAIN_GRID_ENTRY) || (n > POWER_DOMAIN_OTHER))
         return false;
      *type = static_cast<PowerDomainType>(n);
      return true;
   }
   return false;
}

/**
 * Power source kind names (index = PowerSourceKind value)
 */
static const char *s_sourceKindNames[] = { "UNDECLARED", "NON_LOW_EMISSION", "RENEWABLE", "NUCLEAR" };

/**
 * Get symbolic name of power source kind
 */
const char *PowerSourceKindName(PowerSourceKind kind)
{
   return s_sourceKindNames[PowerSourceKindFromInt(kind)];
}

/**
 * Read power source kind from JSON value: either symbolic name or integer. Returns false if value is invalid.
 */
static bool PowerSourceKindFromJson(json_t *value, PowerSourceKind *kind)
{
   if (json_is_string(value))
   {
      for(int i = 0; i <= POWER_SOURCE_NUCLEAR; i++)
      {
         if (!stricmp(json_string_value(value), s_sourceKindNames[i]))
         {
            *kind = static_cast<PowerSourceKind>(i);
            return true;
         }
      }
      return false;
   }
   if (json_is_integer(value))
   {
      json_int_t n = json_integer_value(value);
      if ((n < POWER_SOURCE_UNDECLARED) || (n > POWER_SOURCE_NUCLEAR))
         return false;
      *kind = static_cast<PowerSourceKind>(n);
      return true;
   }
   return false;
}

/**
 * Default constructor
 */
PowerDomain::PowerDomain() : super()
{
   m_domainType = POWER_DOMAIN_OTHER;
   m_feedTag[0] = 0;
   m_ratedPower = 0;
   m_sourceKind = POWER_SOURCE_UNDECLARED;
}

/**
 * Read power domain attributes from JSON object. Attributes with absent properties are left unchanged.
 * Returns false if any property has invalid type or value.
 */
static bool ReadAttributesFromJson(json_t *json, PowerDomainType *domainType, wchar_t *feedTag, int32_t *ratedPower, PowerSourceKind *sourceKind)
{
   json_t *value = json_object_get(json, "domainType");
   if ((value != nullptr) && !PowerDomainTypeFromJson(value, domainType))
      return false;

   value = json_object_get(json, "sourceKind");
   if ((value != nullptr) && !PowerSourceKindFromJson(value, sourceKind))
      return false;

   value = json_object_get(json, "feedTag");
   if (value != nullptr)
   {
      if (json_is_string(value))
         utf8_to_tchar(json_string_value(value), -1, feedTag, 16);
      else if (json_is_null(value))
         feedTag[0] = 0;
      else
         return false;
   }

   int64_t n = *ratedPower;
   if (!json_object_update_integer(json, "ratedPower", &n) || (n < 0) || (n > INT32_MAX))
      return false;
   *ratedPower = static_cast<int32_t>(n);
   return true;
}

/**
 * Validate power domain attributes in NXCP message (object creation or modification request)
 */
bool PowerDomain::validateAttributes(const NXCPMessage& msg)
{
   if (msg.isFieldExist(VID_DOMAIN_TYPE))
   {
      int32_t domainType = msg.getFieldAsInt32(VID_DOMAIN_TYPE);
      if ((domainType < POWER_DOMAIN_GRID_ENTRY) || (domainType > POWER_DOMAIN_OTHER))
         return false;
   }
   if (msg.isFieldExist(VID_SOURCE_KIND))
   {
      int32_t sourceKind = msg.getFieldAsInt32(VID_SOURCE_KIND);
      if ((sourceKind < POWER_SOURCE_UNDECLARED) || (sourceKind > POWER_SOURCE_NUCLEAR))
         return false;
   }
   return msg.getFieldAsInt32(VID_RATED_POWER) >= 0;
}

/**
 * Validate power domain attributes in JSON definition (object creation request)
 */
bool PowerDomain::validateAttributes(json_t *json)
{
   PowerDomainType domainType = POWER_DOMAIN_OTHER;
   wchar_t feedTag[16] = L"";
   int32_t ratedPower = 0;
   PowerSourceKind sourceKind = POWER_SOURCE_UNDECLARED;
   return ReadAttributesFromJson(json, &domainType, feedTag, &ratedPower, &sourceKind);
}

/**
 * Constructor from NXCP message (object creation request). Request is expected to be checked with validateAttributes().
 */
PowerDomain::PowerDomain(const TCHAR *name, const NXCPMessage& request) : super(name)
{
   m_domainType = request.isFieldExist(VID_DOMAIN_TYPE) ? PowerDomainTypeFromInt(request.getFieldAsInt32(VID_DOMAIN_TYPE)) : POWER_DOMAIN_OTHER;
   request.getFieldAsString(VID_FEED_TAG, m_feedTag, 16);
   m_ratedPower = request.getFieldAsInt32(VID_RATED_POWER);
   m_sourceKind = PowerSourceKindFromInt(request.getFieldAsInt32(VID_SOURCE_KIND));
}

/**
 * Constructor from JSON definition (REST API). Definition is expected to be checked with validateAttributes().
 */
PowerDomain::PowerDomain(const TCHAR *name, json_t *json) : super(name)
{
   m_domainType = POWER_DOMAIN_OTHER;
   m_feedTag[0] = 0;
   m_ratedPower = 0;
   m_sourceKind = POWER_SOURCE_UNDECLARED;
   ReadAttributesFromJson(json, &m_domainType, m_feedTag, &m_ratedPower, &m_sourceKind);
}

/**
 * Load from database
 */
bool PowerDomain::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   if (!super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT domain_type,feed_tag,rated_power,source_kind FROM power_domains WHERE id=?"));
   if (hStmt == nullptr)
      return false;

   bool success = false;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         m_domainType = PowerDomainTypeFromInt(DBGetFieldLong(hResult, 0, 0));
         DBGetField(hResult, 0, 1, m_feedTag, 16);
         m_ratedPower = DBGetFieldLong(hResult, 0, 2);
         m_sourceKind = PowerSourceKindFromInt(DBGetFieldLong(hResult, 0, 3));
         success = true;
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Save to database
 */
bool PowerDomain::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const TCHAR *columns[] = { _T("domain_type"), _T("feed_tag"), _T("rated_power"), _T("source_kind"), nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, _T("power_domains"), _T("id"), m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_domainType));
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_feedTag, DB_BIND_TRANSIENT);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_ratedPower);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_sourceKind));
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_id);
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
 * Delete from database
 */
bool PowerDomain::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM power_domains WHERE id=?"));
   return success;
}

/**
 * Fill message with object fields
 */
void PowerDomain::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   msg->setField(VID_DOMAIN_TYPE, static_cast<int16_t>(m_domainType));
   msg->setField(VID_FEED_TAG, m_feedTag);
   msg->setField(VID_RATED_POWER, m_ratedPower);
   msg->setField(VID_SOURCE_KIND, static_cast<int16_t>(m_sourceKind));
}

/**
 * Modify object from message
 */
uint32_t PowerDomain::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (!validateAttributes(msg))
      return RCC_INVALID_ARGUMENT;

   if (msg.isFieldExist(VID_DOMAIN_TYPE))
      m_domainType = PowerDomainTypeFromInt(msg.getFieldAsInt32(VID_DOMAIN_TYPE));
   if (msg.isFieldExist(VID_FEED_TAG))
      msg.getFieldAsString(VID_FEED_TAG, m_feedTag, 16);
   if (msg.isFieldExist(VID_RATED_POWER))
      m_ratedPower = msg.getFieldAsInt32(VID_RATED_POWER);
   if (msg.isFieldExist(VID_SOURCE_KIND))
      m_sourceKind = PowerSourceKindFromInt(msg.getFieldAsInt32(VID_SOURCE_KIND));
   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Build "powerDomain" property group
 */
json_t *PowerDomain::powerDomainConfigToJson()
{
   json_t *group = json_object();
   lockProperties();
   json_object_set_new(group, "domainType", json_string(PowerDomainTypeName(m_domainType)));
   json_object_set_new(group, "feedTag", json_string_t(m_feedTag));
   json_object_set_new(group, "ratedPower", json_integer(m_ratedPower));
   json_object_set_new(group, "sourceKind", json_string(PowerSourceKindName(m_sourceKind)));
   unlockProperties();
   return group;
}

/**
 * Serialize object to JSON
 */
json_t *PowerDomain::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);
   json_object_set_new(root, "powerDomain", powerDomainConfigToJson());
   return root;
}

/**
 * Modify object from JSON document (WebAPI path). Handles the "powerDomain" property group;
 * all other fields are delegated to the base class implementation. Property group is applied
 * only if the whole document is accepted.
 */
uint32_t PowerDomain::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   PowerDomainType domainType = m_domainType;
   wchar_t feedTag[16];
   wcscpy(feedTag, m_feedTag);
   int32_t ratedPower = m_ratedPower;
   PowerSourceKind sourceKind = m_sourceKind;

   json_t *group = json_object_get(json, "powerDomain");
   if ((group != nullptr) && (!json_is_object(group) || !ReadAttributesFromJson(group, &domainType, feedTag, &ratedPower, &sourceKind)))
      return RCC_INVALID_ARGUMENT;

   uint32_t rcc = super::modifyFromJSONInternal(json, session);
   if (rcc == RCC_SUCCESS)
   {
      m_domainType = domainType;
      wcscpy(m_feedTag, feedTag);
      m_ratedPower = ratedPower;
      m_sourceKind = sourceKind;
   }
   return rcc;
}

/**
 * Context of a pending binding: the edge child -> parent is treated as existing
 * while the hierarchy rule is evaluated, before the objects are actually linked.
 * When the binding replaces an existing parent of the child (object move), the edge
 * child -> replacedParent is treated as already removed.
 */
struct PendingBinding
{
   const NetObj *child;
   const NetObj *parent;
   const NetObj *replacedParent;
};

/**
 * Get direct parents of given class of given object, without the parent replaced by pending binding.
 * The new parent of pending binding is not included.
 */
static unique_ptr<SharedObjectArray<NetObj>> GetParents(const NetObj& object, int objectClass, const PendingBinding& binding)
{
   unique_ptr<SharedObjectArray<NetObj>> parents = object.getParents(objectClass);
   if ((binding.replacedParent != nullptr) && (binding.child->getId() == object.getId()))
   {
      for(int i = 0; i < parents->size(); i++)
      {
         if (parents->get(i)->getId() == binding.replacedParent->getId())
         {
            parents->remove(i);
            break;
         }
      }
   }
   return parents;
}

/**
 * Check if given object has facility with given ID among its direct parents,
 * taking pending binding into account.
 */
static bool HasDirectFacilityParent(const NetObj& object, uint32_t facilityId, const PendingBinding& binding)
{
   if ((binding.child->getId() == object.getId()) && (binding.parent->getObjectClass() == OBJECT_FACILITY) && (binding.parent->getId() == facilityId))
      return true;

   unique_ptr<SharedObjectArray<NetObj>> parents = GetParents(object, OBJECT_FACILITY, binding);
   for(int i = 0; i < parents->size(); i++)
      if (parents->get(i)->getId() == facilityId)
         return true;
   return false;
}

/**
 * Walk power domain ancestors of given object (through power domain parent edges only,
 * pending binding included) and check whether any of them is a direct member of a facility
 * that the domain being checked is not itself a direct member of. Returns true if such
 * facility is found. Visited set is used to guard against loops.
 */
static bool HasConflictingFacilityViaPowerDomains(const NetObj& domain, const NetObj& object, const PendingBinding& binding, HashSet<uint32_t> *visited)
{
   if (visited->contains(object.getId()))
      return false;
   visited->put(object.getId());

   // Facilities of this ancestor (object != domain) must all be facilities of the domain itself
   if (object.getId() != domain.getId())
   {
      if ((binding.child->getId() == object.getId()) && (binding.parent->getObjectClass() == OBJECT_FACILITY) &&
          !HasDirectFacilityParent(domain, binding.parent->getId(), binding))
         return true;

      unique_ptr<SharedObjectArray<NetObj>> facilities = GetParents(object, OBJECT_FACILITY, binding);
      for(int i = 0; i < facilities->size(); i++)
         if (!HasDirectFacilityParent(domain, facilities->get(i)->getId(), binding))
            return true;
   }

   if ((binding.child->getId() == object.getId()) && (binding.parent->getObjectClass() == OBJECT_POWERDOMAIN) &&
       HasConflictingFacilityViaPowerDomains(domain, *binding.parent, binding, visited))
      return true;

   unique_ptr<SharedObjectArray<NetObj>> parents = GetParents(object, OBJECT_POWERDOMAIN, binding);
   for(int i = 0; i < parents->size(); i++)
      if (HasConflictingFacilityViaPowerDomains(domain, *parents->get(i), binding, visited))
         return true;
   return false;
}

/**
 * Check hierarchy rule for single power domain: a power domain may not have a facility
 * parent and a power domain parent (direct or through a chain of power domains) from a
 * different facility. Membership in two facilities directly is not an error here.
 */
static bool IsPowerDomainHierarchyValid(const NetObj& domain, const PendingBinding& binding)
{
   bool hasFacilityParent = ((binding.child->getId() == domain.getId()) && (binding.parent->getObjectClass() == OBJECT_FACILITY)) ||
         (GetParents(domain, OBJECT_FACILITY, binding)->size() > 0);
   if (!hasFacilityParent)
      return true;   // Facility membership is inherited through power domain parents only, no conflict possible

   HashSet<uint32_t> visited;
   return !HasConflictingFacilityViaPowerDomains(domain, domain, binding, &visited);
}

/**
 * Validate binding to given parent. New facility or power domain parent changes facility
 * lineage of this domain and of every power domain below it, so the rule is checked for
 * this object and all its power domain descendants. Replaced parent is treated as already
 * removed. Removal of a parent alone never creates a conflict, so only bindings to a facility
 * or power domain are checked.
 */
uint32_t PowerDomain::validateParent(const NetObj& parent, const NetObj *replacedParent) const
{
   if ((parent.getObjectClass() != OBJECT_FACILITY) && (parent.getObjectClass() != OBJECT_POWERDOMAIN))
      return RCC_SUCCESS;

   PendingBinding binding = { this, &parent, replacedParent };
   if (!IsPowerDomainHierarchyValid(*this, binding))
      return RCC_OBJECT_HIERARCHY_VIOLATION;

   HashSet<uint32_t> visited;
   visited.put(m_id);
   unique_ptr<SharedObjectArray<NetObj>> queue = getChildren(OBJECT_POWERDOMAIN);
   while(queue->size() > 0)
   {
      shared_ptr<NetObj> domain = queue->getShared(queue->size() - 1);
      queue->remove(queue->size() - 1);
      if (visited.contains(domain->getId()))
         continue;
      visited.put(domain->getId());

      if (!IsPowerDomainHierarchyValid(*domain, binding))
         return RCC_OBJECT_HIERARCHY_VIOLATION;

      unique_ptr<SharedObjectArray<NetObj>> children = domain->getChildren(OBJECT_POWERDOMAIN);
      for(int i = 0; i < children->size(); i++)
         queue->add(children->getShared(i));
   }
   return RCC_SUCCESS;
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *PowerDomain::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslPowerDomainClass, new shared_ptr<PowerDomain>(self())));
}
