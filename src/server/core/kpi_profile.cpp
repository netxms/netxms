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
** File: kpi_profile.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG L"kpi.profile"

/**
 * Get name of slot state
 */
const wchar_t *SlotStateName(SlotState state)
{
   static const wchar_t *names[] = { L"METERED", L"PROXIED", L"ABSENT", L"NOT_APPLICABLE", L"LEVEL_AMBIGUOUS" };
   size_t index = static_cast<size_t>(state);
   return (index < sizeof(names) / sizeof(names[0])) ? names[index] : L"UNKNOWN";
}

/**
 * Load metering profile of given facility, ordered by slot tag. Returns false on database failure.
 */
bool LoadMeteringProfile(uint32_t facilityId, std::vector<MeteringProfileRecord> *profile)
{
   profile->clear();

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT slot_tag,state,expected_bindings,summing_class,summing_domain_type,comments FROM kpi_metering_profiles WHERE facility_id=? ORDER BY slot_tag");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            MeteringProfileRecord r;
            DBGetField(hResult, i, 0, r.slotTag, MAX_DCI_TAG_LENGTH);
            r.state = static_cast<SlotState>(DBGetFieldLong(hResult, i, 1));
            r.expectedBindings = DBGetFieldLong(hResult, i, 2);
            r.summingClass = DBGetFieldLong(hResult, i, 3);
            r.summingDomainType = DBGetFieldLong(hResult, i, 4);
            DBGetField(hResult, i, 5, r.comments, 256);
            profile->push_back(r);
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Validate metering profile record. Reason is written to errorText (if not null) for record that is not valid.
 */
static bool ValidateMeteringProfileRecord(const MeteringProfileRecord& r, StringBuffer *errorText)
{
   const SlotDefinition *slot = FindSlotDefinition(r.slotTag);
   if ((slot == nullptr) || (slot->tier != SlotTier::FIRST_CLASS))
      return SetKpiErrorText(errorText, L"Slot is not configurable (unknown, context, deferred or retired slot)");

   switch(r.state)
   {
      case SlotState::METERED:
         if (r.expectedBindings < 1)
            return SetKpiErrorText(errorText, L"Metered slot requires expected number of bindings");
         break;
      case SlotState::NOT_APPLICABLE:
         // IT energy and total energy exist at every facility and cannot be a declared zero
         if ((slot->component == static_cast<int16_t>(EnergyComponent::EIT)) || (slot->component == static_cast<int16_t>(EnergyComponent::EDC_GROSS)))
            return SetKpiErrorText(errorText, L"IT energy and total energy slots cannot be declared not applicable");
         break;
      case SlotState::PROXIED:
      case SlotState::ABSENT:
         break;
      default:
         return SetKpiErrorText(errorText, L"Invalid slot state");
   }
   if (r.expectedBindings < 0)
      return SetKpiErrorText(errorText, L"Expected number of bindings cannot be negative");

   if (r.summingClass == 0)
      return (r.summingDomainType == -1) || SetKpiErrorText(errorText, L"Power domain type is given without summing level");

   if ((slot->bindableClasses & SlotBindingClassBit(r.summingClass)) == 0)
      return SetKpiErrorText(errorText, L"Slot cannot be bound at given summing level");

   if (r.summingClass != OBJECT_POWERDOMAIN)
      return (r.summingDomainType == -1) || SetKpiErrorText(errorText, L"Power domain type is allowed only for power domain summing level");
   if ((r.summingDomainType < POWER_DOMAIN_GRID_ENTRY) || (r.summingDomainType > POWER_DOMAIN_OTHER))
      return SetKpiErrorText(errorText, L"Invalid power domain type");
   return (slot->domainTypeMask == 0) || ((slot->domainTypeMask & (1 << r.summingDomainType)) != 0) ||
      SetKpiErrorText(errorText, L"Slot cannot be bound at power domains of given type");
}

/**
 * Write audit record for metering profile change. Takes ownership of JSON documents.
 */
static void AuditMeteringProfileChange(const Facility& facility, const GenericClientSession *session, const wchar_t *slotTag, json_t *oldValue, json_t *newValue)
{
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, (session != nullptr) ? session->getUserId() : 0, (session != nullptr) ? session->getWorkstation() : nullptr,
      (session != nullptr) ? session->getId() : 0, facility.getId(), oldValue, newValue,
      (newValue != nullptr) ? L"Metering profile of facility %s changed for slot %s" : L"Metering profile of facility %s cleared for slot %s", facility.getName(), slotTag);
   json_decref(oldValue);
   json_decref(newValue);
}

/**
 * Find record for given slot in loaded profile. Returns nullptr if there is no record for the slot.
 */
const MeteringProfileRecord *FindMeteringProfileRecord(const std::vector<MeteringProfileRecord>& profile, const wchar_t *slotTag)
{
   for(const MeteringProfileRecord& r : profile)
      if (!wcscmp(r.slotTag, slotTag))
         return &r;
   return nullptr;
}

/**
 * Set metering profile record for a slot (create or replace). Session can be null for changes made by the system
 * or from the local server console. Returns RCC.
 */
uint32_t SetMeteringProfileRecord(const Facility& facility, const MeteringProfileRecord& record, const GenericClientSession *session, StringBuffer *errorText)
{
   if (!ValidateMeteringProfileRecord(record, errorText))
      return RCC_INVALID_ARGUMENT;

   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(facility.getId(), &profile))
      return RCC_DB_FAILURE;
   const MeteringProfileRecord *current = FindMeteringProfileRecord(profile, record.slotTag);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, (current != nullptr) ?
      L"UPDATE kpi_metering_profiles SET state=?,expected_bindings=?,summing_class=?,summing_domain_type=?,comments=? WHERE facility_id=? AND slot_tag=?" :
      L"INSERT INTO kpi_metering_profiles (state,expected_bindings,summing_class,summing_domain_type,comments,facility_id,slot_tag) VALUES (?,?,?,?,?,?,?)");
   bool success = false;
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int32_t>(record.state));
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, record.expectedBindings);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, record.summingClass);
      DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, record.summingDomainType);
      DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, record.comments, DB_BIND_STATIC);
      DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, facility.getId());
      DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, record.slotTag, DB_BIND_STATIC);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Metering profile of facility %s [%u]: slot %s set to %s (expected bindings %d, summing class %d, domain type %d)",
      facility.getName(), facility.getId(), record.slotTag, SlotStateName(record.state), record.expectedBindings, record.summingClass, record.summingDomainType);
   AuditMeteringProfileChange(facility, session, record.slotTag, (current != nullptr) ? MeteringProfileRecordToJson(*current) : nullptr, MeteringProfileRecordToJson(record));
   return RCC_SUCCESS;
}

/**
 * Delete metering profile record for a slot. Returns RCC (RCC_INVALID_ARGUMENT if there is no record for the slot).
 */
uint32_t DeleteMeteringProfileRecord(const Facility& facility, const wchar_t *slotTag, const GenericClientSession *session, StringBuffer *errorText)
{
   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(facility.getId(), &profile))
      return RCC_DB_FAILURE;
   const MeteringProfileRecord *current = FindMeteringProfileRecord(profile, slotTag);
   if (current == nullptr)
   {
      SetKpiErrorText(errorText, L"Facility has no metering profile record for the slot");
      return RCC_INVALID_ARGUMENT;
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"DELETE FROM kpi_metering_profiles WHERE facility_id=? AND slot_tag=?");
   bool success = false;
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facility.getId());
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, slotTag, DB_BIND_STATIC);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Metering profile of facility %s [%u]: record for slot %s deleted", facility.getName(), facility.getId(), slotTag);
   AuditMeteringProfileChange(facility, session, slotTag, MeteringProfileRecordToJson(*current), nullptr);
   return RCC_SUCCESS;
}
