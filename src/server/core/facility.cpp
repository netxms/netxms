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
** File: facility.cpp
**
**/

#include "nxcore.h"

#define DEFAULT_SETTLEMENT_LAG 5

/**
 * Default constructor
 */
Facility::Facility() : super()
{
   m_settlementLag = DEFAULT_SETTLEMENT_LAG;
}

/**
 * Constructor for new object with given name and default settings
 */
Facility::Facility(const TCHAR *name) : super(name)
{
   m_settlementLag = DEFAULT_SETTLEMENT_LAG;
}

/**
 * Read facility attributes from JSON object. Attributes with absent properties are left unchanged.
 * Returns false if any property has invalid type or value.
 */
static bool ReadAttributesFromJson(json_t *json, int32_t *settlementLag, SharedString *providerId)
{
   int64_t n = *settlementLag;
   if (!json_object_update_integer(json, "settlementLag", &n) || (n < 0) || (n > INT32_MAX))
      return false;
   *settlementLag = static_cast<int32_t>(n);

   json_t *value = json_object_get(json, "providerId");
   if (value != nullptr)
   {
      if (json_is_string(value))
         *providerId = String(json_string_value(value), "utf8");
      else if (json_is_null(value))
         *providerId = nullptr;
      else
         return false;
   }
   return true;
}

/**
 * Validate facility attributes in NXCP message (object creation or modification request)
 */
bool Facility::validateAttributes(const NXCPMessage& msg)
{
   return msg.getFieldAsInt32(VID_SETTLEMENT_LAG) >= 0;
}

/**
 * Validate facility attributes in JSON definition (object creation request)
 */
bool Facility::validateAttributes(json_t *json)
{
   int32_t settlementLag = DEFAULT_SETTLEMENT_LAG;
   SharedString providerId;
   return ReadAttributesFromJson(json, &settlementLag, &providerId);
}

/**
 * Constructor from NXCP message (object creation request). Request is expected to be checked with validateAttributes().
 */
Facility::Facility(const TCHAR *name, const NXCPMessage& request) : super(name)
{
   m_settlementLag = request.isFieldExist(VID_SETTLEMENT_LAG) ? request.getFieldAsInt32(VID_SETTLEMENT_LAG) : DEFAULT_SETTLEMENT_LAG;
   m_providerId = request.getFieldAsSharedString(VID_PROVIDER_ID, 63);
}

/**
 * Constructor from JSON definition (REST API). Definition is expected to be checked with validateAttributes().
 */
Facility::Facility(const TCHAR *name, json_t *json) : super(name)
{
   m_settlementLag = DEFAULT_SETTLEMENT_LAG;
   ReadAttributesFromJson(json, &m_settlementLag, &m_providerId);
}

/**
 * Load from database
 */
bool Facility::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   if (!super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT settlement_lag,provider_id FROM facilities WHERE id=?"));
   if (hStmt == nullptr)
      return false;

   bool success = false;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         m_settlementLag = DBGetFieldLong(hResult, 0, 0);
         m_providerId = DBGetFieldAsSharedString(hResult, 0, 1);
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
bool Facility::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const TCHAR *columns[] = { _T("settlement_lag"), _T("provider_id"), nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, _T("facilities"), _T("id"), m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_settlementLag);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_providerId, DB_BIND_TRANSIENT, 63);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_id);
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
bool Facility::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM facilities WHERE id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM kpi_metering_profiles WHERE facility_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM kpi_coverage_edges WHERE facility_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM kpi_daily_records WHERE facility_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM kpi_daily_diagnostics WHERE facility_id=?");
   return success;
}

/**
 * Fill message with object fields
 */
void Facility::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   msg->setField(VID_SETTLEMENT_LAG, m_settlementLag);
   msg->setField(VID_PROVIDER_ID, m_providerId);
}

/**
 * Modify object from message
 */
uint32_t Facility::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (!validateAttributes(msg))
      return RCC_INVALID_ARGUMENT;

   if (msg.isFieldExist(VID_SETTLEMENT_LAG))
      m_settlementLag = msg.getFieldAsInt32(VID_SETTLEMENT_LAG);
   if (msg.isFieldExist(VID_PROVIDER_ID))
      m_providerId = msg.getFieldAsSharedString(VID_PROVIDER_ID, 63);
   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Build "facility" property group (settlement lag and provider selection)
 */
json_t *Facility::facilityConfigToJson()
{
   json_t *group = json_object();
   lockProperties();
   json_object_set_new(group, "settlementLag", json_integer(m_settlementLag));
   json_object_set_new(group, "providerId", json_string_t(m_providerId));
   json_object_set_new(group, "engineEnabled", json_boolean(!m_providerId.isEmpty()));
   unlockProperties();
   return group;
}

/**
 * Serialize object to JSON
 */
json_t *Facility::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);
   json_object_set_new(root, "facility", facilityConfigToJson());
   return root;
}

/**
 * Modify object from JSON document (WebAPI path). Handles the "facility" property group;
 * all other fields are delegated to the base class implementation. Property group is applied
 * only if the whole document is accepted.
 */
uint32_t Facility::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   int32_t settlementLag = m_settlementLag;
   SharedString providerId = m_providerId;

   json_t *group = json_object_get(json, "facility");
   if ((group != nullptr) && (!json_is_object(group) || !ReadAttributesFromJson(group, &settlementLag, &providerId)))
      return RCC_INVALID_ARGUMENT;

   uint32_t rcc = super::modifyFromJSONInternal(json, session);
   if (rcc == RCC_SUCCESS)
   {
      m_settlementLag = settlementLag;
      m_providerId = providerId;
   }
   return rcc;
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Facility::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslFacilityClass, new shared_ptr<Facility>(self())));
}
