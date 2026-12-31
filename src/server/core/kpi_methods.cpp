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
** File: kpi_methods.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG L"kpi"

/**
 * Lock for method and provider registration
 */
static Mutex s_registrationLock;

/**
 * Registered computation provider with its method registry ID
 */
struct RegisteredProvider
{
   shared_ptr<ComputationProvider> provider;
   uint32_t methodId;
};

/**
 * Registered computation providers by method ID
 */
static StringObjectMap<RegisteredProvider> s_providers(Ownership::True);

/**
 * Find registered computation method by method ID and version. Returns 0 if method is not registered.
 */
static uint32_t FindComputationMethod(DB_HANDLE hdb, const MethodDescriptor& method)
{
   uint32_t id = 0;
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT id FROM kpi_methods WHERE method_id=? AND version=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, method.methodId, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, method.version, DB_BIND_STATIC);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
            id = DBGetFieldULong(hResult, 0, 0);
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   return id;
}

/**
 * Register computation method. Method is identified by method ID and version; record in method registry is created
 * if it does not exist yet. Registry records are never deleted, so ID stored with sample attributes can always be resolved.
 *
 * @return ID of method in registry or 0 on failure
 */
uint32_t NXCORE_EXPORTABLE RegisterComputationMethod(const MethodDescriptor& method)
{
   LockGuard lockGuard(s_registrationLock);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   uint32_t id = FindComputationMethod(hdb, method);
   if (id == 0)
   {
      DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM kpi_methods");
      if (hResult != nullptr)
      {
         id = DBGetFieldULong(hResult, 0, 0) + 1;
         DBFreeResult(hResult);

         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO kpi_methods (id,method_id,version,engine,display_name,tier,coverage_level,registered_at) VALUES (?,?,?,?,?,?,?,?)");
         if (hStmt != nullptr)
         {
            wchar_t tier[2] = { static_cast<wchar_t>(method.tier), 0 };
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, method.methodId, DB_BIND_STATIC, 63);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, method.version, DB_BIND_STATIC, 31);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, method.engine, DB_BIND_STATIC, 63);
            DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, method.displayName, DB_BIND_STATIC, 255);
            DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, tier, DB_BIND_STATIC);
            DBBind(hStmt, 7, DB_SQLTYPE_DOUBLE, method.coverageLevel);
            DBBind(hStmt, 8, DB_SQLTYPE_BIGINT, static_cast<int64_t>(time(nullptr)));
            if (!DBExecute(hStmt))
               id = 0;
            DBFreeStatement(hStmt);
         }
         else
         {
            id = 0;
         }
      }

      if (id != 0)
         nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"Computation method %s version %s registered with ID %u", method.methodId, method.version, id);
      else
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Cannot register computation method %s version %s", method.methodId, method.version);
   }

   DBConnectionPoolReleaseConnection(hdb);
   return id;
}

/**
 * Check if given name can be used as name of model parameter
 */
static bool IsValidModelParameterName(const wchar_t *name)
{
   size_t length = wcslen(name);
   return (length > 0) && (length < MAX_MODEL_PARAMETER_NAME) &&
      (wcsspn(name, L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.") == length);
}

/**
 * Check additional inputs declared by computation provider: context slots must be known slots that feed no component,
 * model parameters must have valid names, and nothing can be declared twice.
 */
static bool ValidateProviderInputs(const ComputationProvider& provider)
{
   std::vector<const wchar_t*> slots = provider.contextSlots();
   for(size_t i = 0; i < slots.size(); i++)
   {
      const SlotDefinition *slot = FindSlotDefinition(slots[i]);
      bool valid = (slot != nullptr) && (slot->tier != SlotTier::RETIRED) && (slot->component < 0);
      for(size_t j = 0; (j < i) && valid; j++)
         valid = (wcscmp(slots[i], slots[j]) != 0);
      if (!valid)
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Computation provider %s cannot be registered (invalid or duplicate context slot \"%s\")", provider.id(), slots[i]);
         return false;
      }
   }

   std::vector<ModelParameterDefinition> parameters = provider.modelParameters();
   for(size_t i = 0; i < parameters.size(); i++)
   {
      bool valid = IsValidModelParameterName(parameters[i].name);
      for(size_t j = 0; (j < i) && valid; j++)
         valid = (wcscmp(parameters[i].name, parameters[j].name) != 0);
      if (!valid)
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Computation provider %s cannot be registered (invalid or duplicate model parameter \"%s\")", provider.id(), parameters[i].name);
         return false;
      }
   }
   return true;
}

/**
 * Register computation provider. Registers provider's method in method registry and makes provider available
 * for selection by Facility.provider_id. Second registration under same ID and registration of provider with invalid
 * declaration of additional inputs are rejected.
 *
 * @return true on success
 */
bool NXCORE_EXPORTABLE RegisterComputationProvider(const shared_ptr<ComputationProvider>& provider)
{
   if (!ValidateProviderInputs(*provider))
      return false;

   MethodDescriptor method;
   method.methodId = provider->id();
   method.version = provider->version();
   method.engine = L"kpi";
   method.displayName = provider->displayName();
   method.tier = provider->isCommercial() ? MethodTier::COMMERCIAL : MethodTier::OPEN;
   method.coverageLevel = provider->coverageLevel();

   uint32_t methodId = RegisterComputationMethod(method);
   if (methodId == 0)
      return false;

   LockGuard lockGuard(s_registrationLock);
   if (s_providers.contains(provider->id()))
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Computation provider %s is already registered", provider->id());
      return false;
   }

   auto rp = new RegisteredProvider();
   rp->provider = provider;
   rp->methodId = methodId;
   s_providers.set(provider->id(), rp);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"Computation provider %s version %s registered", provider->id(), provider->version());
   return true;
}

/**
 * Find registered computation provider by ID. Method registry ID of the provider is returned via methodId if provided.
 *
 * @return provider or null pointer if provider with given ID is not registered
 */
shared_ptr<ComputationProvider> NXCORE_EXPORTABLE FindComputationProvider(const wchar_t *id, uint32_t *methodId)
{
   LockGuard lockGuard(s_registrationLock);
   RegisteredProvider *rp = s_providers.get(id);
   if (rp == nullptr)
      return shared_ptr<ComputationProvider>();
   if (methodId != nullptr)
      *methodId = rp->methodId;
   return rp->provider;
}

/**
 * Create JSON array describing model parameters declared by given computation provider
 */
static json_t *ModelParametersToJson(const ComputationProvider& provider)
{
   json_t *array = json_array();
   for(const ModelParameterDefinition& p : provider.modelParameters())
   {
      json_t *json = json_object();
      json_object_set_new(json, "name", json_string_w(p.name));
      json_object_set_new(json, "unit", (*p.unit != 0) ? json_string_w(p.unit) : json_null());
      json_object_set_new(json, "description", json_string_w(p.description));
      json_object_set_new(json, "scope", json_string((p.scope == ModelParameterScope::POWER_DOMAIN) ? "POWER_DOMAIN" : "FACILITY"));
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Create JSON array describing registered computation providers, ordered by ID
 */
json_t *ComputationProvidersToJson()
{
   json_t *array = json_array();
   LockGuard lockGuard(s_registrationLock);
   StringList keys = s_providers.keys();
   keys.sort(true, true);
   for(int i = 0; i < keys.size(); i++)
   {
      const ComputationProvider *p = s_providers.get(keys.get(i))->provider.get();
      json_t *json = json_object();
      json_object_set_new(json, "id", json_string_w(p->id()));
      json_object_set_new(json, "version", json_string_w(p->version()));
      json_object_set_new(json, "displayName", json_string_w(p->displayName()));
      json_object_set_new(json, "commercial", json_boolean(p->isCommercial()));
      json_object_set_new(json, "coverageLevel", (p->coverageLevel() > 0) ? json_real(p->coverageLevel()) : json_null());
      json_t *contextSlots = json_array();
      for(const wchar_t *tag : p->contextSlots())
         json_array_append_new(contextSlots, json_string_w(tag));
      json_object_set_new(json, "contextSlots", contextSlots);
      json_object_set_new(json, "modelParameters", ModelParametersToJson(*p));
      json_array_append_new(array, json);
   }
   return array;
}
