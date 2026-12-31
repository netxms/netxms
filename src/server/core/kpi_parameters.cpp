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
** File: kpi_parameters.cpp
**
**/

#include "nxcore.h"
#include <algorithm>
#include <cmath>

#define DEBUG_TAG L"kpi.parameters"

/**
 * Lock for changes of model parameter sets (check against existing sets and allocation of ID)
 */
static Mutex s_parameterSetLock(MutexType::FAST);

#define PARAMETER_SET_COLUMNS L"id,facility_id,provider_id,object_id,effective_from,justification,created_by,created_at,superseded_by"

/**
 * Order model parameters by name
 */
static inline bool CompareParameterNames(const ModelParameterValue& v1, const ModelParameterValue& v2)
{
   return wcscmp(v1.name, v2.name) < 0;
}

/**
 * Load all sets of model parameters of given facility (for all providers, superseded ones included), ordered by ID.
 * Returns false on database failure.
 */
bool LoadModelParameterSets(uint32_t facilityId, std::vector<ModelParameterSetRecord> *sets)
{
   sets->clear();

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT " PARAMETER_SET_COLUMNS L" FROM kpi_model_parameter_sets WHERE facility_id=%u ORDER BY id", facilityId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   bool success = (hResult != nullptr);
   if (success)
   {
      int count = DBGetNumRows(hResult);
      sets->reserve(count);
      for(int i = 0; i < count; i++)
      {
         sets->emplace_back();
         ModelParameterSetRecord& r = sets->back();
         r.id = DBGetFieldULong(hResult, i, 0);
         r.facilityId = DBGetFieldULong(hResult, i, 1);
         DBGetField(hResult, i, 2, r.providerId, 64);
         r.objectId = DBGetFieldULong(hResult, i, 3);
         r.effectiveFrom = DBGetFieldLong(hResult, i, 4);
         DBGetField(hResult, i, 5, r.justification, 1024);
         r.createdBy = DBGetFieldULong(hResult, i, 6);
         r.createdAt = static_cast<time_t>(DBGetFieldInt64(hResult, i, 7));
         r.supersededBy = DBGetFieldULong(hResult, i, 8);
      }
      DBFreeResult(hResult);
   }

   if (success && !sets->empty())
   {
      // Set is stored in one transaction, so sets read above have all their values; values of a set added since then are skipped
      nx_swprintf(query, 256, L"SELECT set_id,param_name,param_value FROM kpi_model_parameter_values WHERE set_id IN (SELECT id FROM kpi_model_parameter_sets WHERE facility_id=%u) ORDER BY set_id", facilityId);
      hResult = DBSelect(hdb, query);
      success = (hResult != nullptr);
      if (success)
      {
         int count = DBGetNumRows(hResult);
         size_t index = 0;
         for(int i = 0; i < count; i++)
         {
            uint32_t id = DBGetFieldULong(hResult, i, 0);
            while((index < sets->size()) && (sets->at(index).id < id))
               index++;
            if ((index == sets->size()) || (sets->at(index).id != id))
               continue;
            ModelParameterValue v;
            DBGetField(hResult, i, 1, v.name, MAX_MODEL_PARAMETER_NAME);
            v.value = DBGetFieldDouble(hResult, i, 2);
            sets->at(index).values.push_back(v);
         }
         DBFreeResult(hResult);

         // Order of names in the database depends on collation
         for(ModelParameterSetRecord& r : *sets)
            std::sort(r.values.begin(), r.values.end(), CompareParameterNames);
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Select sets of model parameters for given provider in force on given facility-local day (YYYYMMDD): for each object the
 * current set with the latest effective day that is not after given day. Object whose latest set has no values is left out.
 */
std::vector<const ModelParameterSetRecord*> GetModelParameterSetsInForce(const std::vector<ModelParameterSetRecord>& sets, const wchar_t *providerId, int32_t day)
{
   std::vector<const ModelParameterSetRecord*> selected;
   for(const ModelParameterSetRecord& r : sets)
   {
      if ((r.supersededBy != 0) || (r.effectiveFrom > day) || wcscmp(r.providerId, providerId))
         continue;
      auto it = std::find_if(selected.begin(), selected.end(), [&r] (const ModelParameterSetRecord *s) { return s->objectId == r.objectId; });
      if (it == selected.end())
         selected.push_back(&r);
      else if (r.effectiveFrom > (*it)->effectiveFrom)
         *it = &r;
   }
   selected.erase(std::remove_if(selected.begin(), selected.end(), [] (const ModelParameterSetRecord *s) { return s->values.empty(); }), selected.end());
   return selected;
}

/**
 * Check if parameter with given definition can be part of a set for given object. Set of the facility can have values of
 * power domain parameters as well: provider decides if it uses them for domains without own set.
 */
static inline bool IsParameterAllowed(const ModelParameterDefinition& p, uint32_t objectId)
{
   return (objectId == 0) || (p.scope == ModelParameterScope::POWER_DOMAIN);
}

/**
 * Get sets of model parameters that given provider can use: sets stored for that provider, without those of objects that
 * are not power domains within the facility now, and with only those values the provider declares. Nothing is read if
 * provider declares no parameters. Returns false on database failure.
 */
bool GetModelParameterInputs(const Facility& facility, const ComputationProvider& provider, std::vector<ModelParameterSetRecord> *sets)
{
   sets->clear();
   std::vector<ModelParameterDefinition> definitions = provider.modelParameters();
   if (definitions.empty())
      return true;

   std::vector<ModelParameterSetRecord> stored;
   if (!LoadModelParameterSets(facility.getId(), &stored))
      return false;

   HashSet<uint32_t> subtree;
   CollectKpiSubtree(facility, &subtree);
   for(ModelParameterSetRecord& r : stored)
   {
      if (wcscmp(r.providerId, provider.id()))
         continue;
      if ((r.objectId != 0) && (!subtree.contains(r.objectId) || (FindObjectById(r.objectId, OBJECT_POWERDOMAIN) == nullptr)))
         continue;
      uint32_t objectId = r.objectId;
      r.values.erase(std::remove_if(r.values.begin(), r.values.end(),
         [&definitions, objectId] (const ModelParameterValue& v)
         {
            return std::none_of(definitions.begin(), definitions.end(),
               [&v, objectId] (const ModelParameterDefinition& p) { return !wcscmp(p.name, v.name) && IsParameterAllowed(p, objectId); });
         }), r.values.end());
      sets->push_back(r);
   }
   return true;
}

/**
 * Set reason of failure that includes a name
 */
static uint32_t InvalidParameter(StringBuffer *errorText, const wchar_t *format, const wchar_t *name)
{
   if (errorText != nullptr)
   {
      errorText->clear();
      errorText->appendFormattedString(format, name);
   }
   return RCC_INVALID_ARGUMENT;
}

/**
 * Validate values of new set against parameters declared by the provider: values are finite numbers, each of them is
 * declared for the kind of object the set belongs to and given once, and the set is complete, because it represents one
 * fit of the model. Set of the facility needs all facility parameters and either all or none of power domain parameters.
 */
static uint32_t ValidateParameterValues(const Facility& facility, const ModelParameterSetRecord& r, StringBuffer *errorText)
{
   shared_ptr<ComputationProvider> provider = FindComputationProvider(r.providerId);
   if (provider == nullptr)
      return InvalidParameter(errorText, L"Computation provider \"%s\" is not registered", r.providerId);

   if (r.objectId != 0)
   {
      HashSet<uint32_t> subtree;
      CollectKpiSubtree(facility, &subtree);
      if (!subtree.contains(r.objectId) || (FindObjectById(r.objectId, OBJECT_POWERDOMAIN) == nullptr))
      {
         SetKpiErrorText(errorText, L"Object is not a power domain within the facility");
         return RCC_INVALID_ARGUMENT;
      }
   }

   std::vector<ModelParameterDefinition> definitions = provider->modelParameters();
   bool domainParameters = (r.objectId != 0);
   for(size_t i = 0; i < r.values.size(); i++)
   {
      const ModelParameterValue& v = r.values[i];
      auto p = std::find_if(definitions.begin(), definitions.end(), [&v] (const ModelParameterDefinition& d) { return !wcscmp(d.name, v.name); });
      if (p == definitions.end())
         return InvalidParameter(errorText, L"Computation provider does not declare model parameter \"%s\"", v.name);
      if (!IsParameterAllowed(*p, r.objectId))
         return InvalidParameter(errorText, L"Model parameter \"%s\" can be set only for the facility as a whole", v.name);
      if (!std::isfinite(v.value))
         return InvalidParameter(errorText, L"Value of model parameter \"%s\" is not a number", v.name);
      if ((i > 0) && !wcscmp(v.name, r.values[i - 1].name))   // values are ordered by name
         return InvalidParameter(errorText, L"Model parameter \"%s\" is given more than once", v.name);
      if (p->scope == ModelParameterScope::POWER_DOMAIN)
         domainParameters = true;
   }

   for(const ModelParameterDefinition& p : definitions)
   {
      if ((p.scope == ModelParameterScope::POWER_DOMAIN) ? !domainParameters : (r.objectId != 0))
         continue;
      if (std::none_of(r.values.begin(), r.values.end(), [&p] (const ModelParameterValue& v) { return !wcscmp(p.name, v.name); }))
         return InvalidParameter(errorText, L"Value of model parameter \"%s\" is missing (all parameters must be given together)", p.name);
   }
   return RCC_SUCCESS;
}

/**
 * Validate new set of model parameters except its values, and trim justification
 */
static uint32_t ValidateParameterSet(ModelParameterSetRecord *r, StringBuffer *errorText)
{
   if ((r->effectiveFrom < 19000101) || (r->effectiveFrom > 99991231) || (AddDaysToKpiDay(r->effectiveFrom, 0) == 0))
   {
      SetKpiErrorText(errorText, L"Invalid effective day");
      return RCC_INVALID_ARGUMENT;
   }
   TrimW(r->justification);
   if (r->justification[0] == 0)
   {
      SetKpiErrorText(errorText, L"Justification is mandatory");
      return RCC_INVALID_ARGUMENT;
   }
   return RCC_SUCCESS;
}

/**
 * Insert set of model parameters with its values, and mark given set (if ID is not 0) as superseded by it
 */
static bool InsertParameterSet(DB_HANDLE hdb, const ModelParameterSetRecord& r, uint32_t supersededId)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO kpi_model_parameter_sets (" PARAMETER_SET_COLUMNS L") VALUES (?,?,?,?,?,?,?,?,0)");
   if (hStmt == nullptr)
      return false;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, r.id);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, r.facilityId);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, r.providerId, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, r.objectId);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, r.effectiveFrom);
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, r.justification, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, r.createdBy);
   DBBind(hStmt, 8, DB_SQLTYPE_BIGINT, static_cast<int64_t>(r.createdAt));
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);

   if (success && !r.values.empty())
   {
      hStmt = DBPrepare(hdb, L"INSERT INTO kpi_model_parameter_values (set_id,param_name,param_value) VALUES (?,?,?)", r.values.size() > 1);
      if (hStmt == nullptr)
         return false;
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, r.id);
      for(size_t i = 0; (i < r.values.size()) && success; i++)
      {
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, r.values[i].name, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_DOUBLE, r.values[i].value);
         success = DBExecute(hStmt);
      }
      DBFreeStatement(hStmt);
   }

   if (success && (supersededId != 0))
   {
      wchar_t query[128];
      nx_swprintf(query, 128, L"UPDATE kpi_model_parameter_sets SET superseded_by=%u WHERE id=%u", r.id, supersededId);
      success = DBQuery(hdb, query);
   }
   return success;
}

/**
 * Check new set against stored ones and store it with newly allocated ID. If ID of superseded set is given, provider and
 * object of the new set are taken from it. Superseded set is returned via given pointer. Returns RCC.
 */
static uint32_t StoreParameterSet(const Facility& facility, ModelParameterSetRecord *r, uint32_t supersededId, ModelParameterSetRecord *superseded, StringBuffer *errorText)
{
   LockGuard lockGuard(s_parameterSetLock);

   std::vector<ModelParameterSetRecord> sets;
   if (!LoadModelParameterSets(r->facilityId, &sets))
      return RCC_DB_FAILURE;

   if (supersededId != 0)
   {
      auto it = std::find_if(sets.begin(), sets.end(), [supersededId] (const ModelParameterSetRecord& s) { return s.id == supersededId; });
      if (it == sets.end())
      {
         SetKpiErrorText(errorText, L"Facility has no set of model parameters with given ID");
         return RCC_INVALID_ARGUMENT;
      }
      if (it->supersededBy != 0)
      {
         SetKpiErrorText(errorText, L"Set of model parameters is already superseded");
         return RCC_INVALID_ARGUMENT;
      }
      *superseded = *it;
      wcscpy(r->providerId, superseded->providerId);
      r->objectId = superseded->objectId;
   }

   if (!r->values.empty())
   {
      uint32_t rcc = ValidateParameterValues(facility, *r, errorText);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   for(const ModelParameterSetRecord& s : sets)
      if ((s.supersededBy == 0) && (s.id != supersededId) && (s.objectId == r->objectId) && (s.effectiveFrom == r->effectiveFrom) && !wcscmp(s.providerId, r->providerId))
      {
         SetKpiErrorText(errorText, L"Object already has a set of model parameters with the same effective day (it can be superseded)");
         return RCC_INVALID_ARGUMENT;
      }

   if (r->values.empty() && (supersededId == 0))
   {
      std::vector<const ModelParameterSetRecord*> inForce = GetModelParameterSetsInForce(sets, r->providerId, r->effectiveFrom);
      if (std::none_of(inForce.begin(), inForce.end(), [r] (const ModelParameterSetRecord *s) { return s->objectId == r->objectId; }))
      {
         SetKpiErrorText(errorText, L"Object has no set of model parameters in force that can be ended");
         return RCC_INVALID_ARGUMENT;
      }
   }

   uint32_t rcc = RCC_DB_FAILURE;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM kpi_model_parameter_sets");
   if (hResult != nullptr)
   {
      r->id = DBGetFieldULong(hResult, 0, 0) + 1;
      DBFreeResult(hResult);
      if (DBBegin(hdb))
      {
         if (InsertParameterSet(hdb, *r, supersededId))
         {
            if (DBCommit(hdb))
               rcc = RCC_SUCCESS;
         }
         else
         {
            DBRollback(hdb);
         }
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Fill new record, validate, store, and write audit record
 */
static uint32_t CreateParameterSet(const Facility& facility, const wchar_t *providerId, uint32_t objectId, uint32_t supersededId, int32_t effectiveFrom,
      const std::vector<ModelParameterValue>& values, const wchar_t *justification, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   if (wcslen(justification) > 1023)
   {
      SetKpiErrorText(errorText, L"Justification is too long (at most 1023 characters)");
      return RCC_INVALID_ARGUMENT;
   }

   ModelParameterSetRecord r;
   r.facilityId = facility.getId();
   wcslcpy(r.providerId, providerId, 64);
   r.objectId = objectId;
   r.effectiveFrom = effectiveFrom;
   r.values = values;
   std::sort(r.values.begin(), r.values.end(), CompareParameterNames);
   wcslcpy(r.justification, justification, 1024);
   r.createdBy = (session != nullptr) ? session->getUserId() : 0;
   r.createdAt = time(nullptr);
   r.supersededBy = 0;

   ModelParameterSetRecord superseded;
   uint32_t rcc = ValidateParameterSet(&r, errorText);
   if (rcc == RCC_SUCCESS)
      rcc = StoreParameterSet(facility, &r, supersededId, &superseded, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;

   json_t *oldValue = nullptr;
   StringBuffer action;
   if (supersededId != 0)
   {
      oldValue = ModelParameterSetToJson(superseded);
      action.append(L"superseded by [").append(r.id).append(L"]");
   }
   else
   {
      action.append(L"added");
   }
   uint32_t subject = (supersededId != 0) ? supersededId : r.id;
   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: set of model parameters [%u] for provider %s and object [%u] %s", facility.getName(), facility.getId(),
      subject, r.providerId, r.objectId, action.cstr());

   json_t *newValue = ModelParameterSetToJson(r);
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, r.createdBy, (session != nullptr) ? session->getWorkstation() : nullptr, (session != nullptr) ? session->getId() : 0,
      facility.getId(), oldValue, newValue, L"Set of model parameters [%u] for computation provider %s of facility %s %s", subject, r.providerId, facility.getName(), action.cstr());
   json_decref(oldValue);
   json_decref(newValue);

   *id = r.id;
   return RCC_SUCCESS;
}

/**
 * Add set of model parameters for given computation provider. Object is a power domain within the facility, or 0 for the
 * facility as a whole. The set is in force from given facility-local day (YYYYMMDD) until the effective day of the next
 * set of the same object. Set without values ends the set in force from that day; it needs neither the provider nor the
 * object to exist. Sets are append only. Session can be null for changes made by the system or from the local server
 * console. Returns RCC and ID of the new set.
 */
uint32_t AddModelParameterSet(const Facility& facility, const wchar_t *providerId, uint32_t objectId, int32_t effectiveFrom,
      const std::vector<ModelParameterValue>& values, const wchar_t *justification, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   return CreateParameterSet(facility, providerId, objectId, 0, effectiveFrom, values, justification, session, id, errorText);
}

/**
 * Supersede current set of model parameters of given facility with a new one for the same provider and object. Effective
 * day can be changed. New set without values also ends the earlier set of the object from its effective day. Returns RCC
 * and ID of the new set; RCC_INVALID_ARGUMENT if facility has no such set, it is already superseded, or new content is
 * not valid.
 */
uint32_t SupersedeModelParameterSet(const Facility& facility, uint32_t id, int32_t effectiveFrom, const std::vector<ModelParameterValue>& values,
      const wchar_t *justification, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   if (id == 0)
   {
      SetKpiErrorText(errorText, L"Facility has no set of model parameters with given ID");
      return RCC_INVALID_ARGUMENT;
   }
   return CreateParameterSet(facility, L"", 0, id, effectiveFrom, values, justification, session, newId, errorText);
}
