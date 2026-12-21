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
** File: kpi_json.cpp
**
**/

#include "nxcore.h"
#include <cmath>

/**
 * JSON documents of KPI entities. These are the only representation of KPI data outside the server: WebAPI returns
 * them as is, NXCP carries them in a single field, NXSL returns them as JSON objects, and annual snapshots store them.
 * Facility-local days are "YYYY-MM-DD" strings, points in time are ISO 8601 strings, enumerations are symbolic.
 */

static const char *s_roleNames[] = { "PRIMARY", "AUXILIARY" };
static const char *s_kindNames[] = { "RATE", "COUNTER", "INTERVAL" };

/**
 * Create JSON string from facility-local day (YYYYMMDD) in form "YYYY-MM-DD". Returns null for day 0.
 */
json_t *KpiDayToJson(int32_t day)
{
   if (day <= 0)
      return json_null();
   char text[32];
   snprintf(text, sizeof(text), "%04d-%02d-%02d", day / 10000, (day / 100) % 100, day % 100);
   return json_string(text);
}

/**
 * Parse facility-local day given as "YYYY-MM-DD". Returns false if text is not a valid calendar date.
 */
bool ParseKpiDay(const char *text, int32_t *day)
{
   if ((text == nullptr) || (strlen(text) != 10) || (text[4] != '-') || (text[7] != '-'))
      return false;
   for(int i = 0; i < 10; i++)
      if ((i != 4) && (i != 7) && !isdigit(static_cast<unsigned char>(text[i])))
         return false;
   int32_t value = atoi(text) * 10000 + atoi(&text[5]) * 100 + atoi(&text[8]);
   int32_t number;
   if (!GetKpiDayNumber(value, &number))
      return false;
   *day = value;
   return true;
}

/**
 * Parse facility-local day given as "YYYY-MM-DD" (wide character version)
 */
bool ParseKpiDay(const wchar_t *text, int32_t *day)
{
   if (text == nullptr)
      return false;
   char buffer[16];
   size_t bytes = wchar_to_utf8(text, -1, buffer, sizeof(buffer) - 1);
   buffer[bytes] = 0;
   return (wcslen(text) == 10) && ParseKpiDay(buffer, day);
}

/**
 * Get facility-local day from JSON string "YYYY-MM-DD" in given element of JSON object. Returns false if element
 * is missing or is not a valid day.
 */
bool KpiDayFromJson(json_t *json, const char *key, int32_t *day)
{
   json_t *element = json_object_get(json, key);
   return json_is_string(element) && ParseKpiDay(json_string_value(element), day);
}

/**
 * Create JSON number or null for value that is not a number
 */
static inline json_t *NumberToJson(double value)
{
   return std::isfinite(value) ? json_real(value) : json_null();
}

/**
 * Set element of JSON object with key given as wide character string
 */
static void SetNamedElement(json_t *object, const wchar_t *name, json_t *value)
{
   char key[64];
   size_t bytes = wchar_to_utf8(name, -1, key, sizeof(key) - 1);
   key[bytes] = 0;
   json_object_set_new(object, key, value);
}

/**
 * Create JSON description of level (object class and power domain type)
 */
json_t *KpiLevelToJson(int32_t objectClass, int32_t domainType)
{
   if (objectClass == 0)
      return json_null();
   json_t *level = json_object();
   json_object_set_new(level, "class", json_string(NetObj::getObjectClassNameA(objectClass)));
   json_object_set_new(level, "domainType", (domainType != -1) ? json_string(PowerDomainTypeName(static_cast<PowerDomainType>(domainType))) : json_null());
   return level;
}

/**
 * Add object ID and name to JSON object. Name is null if object does not exist or given user has no read access to it.
 * Returns true if name is included.
 */
static bool SetObjectReference(json_t *json, const char *idKey, const char *nameKey, uint32_t id, uint32_t userId)
{
   json_object_set_new(json, idKey, json_integer(id));
   shared_ptr<NetObj> object = (id != 0) ? FindObjectById(id) : shared_ptr<NetObj>();
   bool accessible = (object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ);
   json_object_set_new(json, nameKey, accessible ? json_string_w(object->getName()) : json_null());
   return accessible;
}

/**
 * Check if given user can read given object
 */
bool IsKpiObjectAccessible(uint32_t objectId, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectById(objectId);
   return (object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ);
}

/**
 * Create JSON description of valid binding for given user (0 for full description). Names are those of the objects
 * and the DCI as they are now; names of objects the user cannot read and of DCIs on such objects are null.
 */
json_t *ResolvedBindingToJson(const ResolvedBinding& b, const DCItem *dci, uint32_t userId)
{
   json_t *json = json_object();
   json_object_set_new(json, "dciId", json_integer(b.dciId));
   bool ownerAccessible = SetObjectReference(json, "ownerId", "ownerName", b.ownerId, userId);
   json_object_set_new(json, "dciName", ((dci != nullptr) && ownerAccessible) ? json_string_w(dci->getName().cstr()) : json_null());
   SetObjectReference(json, "bindingObjectId", "bindingObjectName", b.bindingObjectId, userId);
   json_object_set_new(json, "qualifier", (b.qualifier[0] != 0) ? json_string_w(b.qualifier) : json_null());
   json_object_set_new(json, "role", json_string(s_roleNames[static_cast<int>(b.role)]));
   json_object_set_new(json, "kind", json_string(s_kindNames[static_cast<int>(b.kind)]));
   json_object_set_new(json, "unitFactor", json_real(b.unitFactor));
   json_object_set_new(json, "nominalInterval", json_integer(b.nominalInterval));
   json_object_set_new(json, "measurementBasis", (b.measurementBasis != -1) ? json_integer(b.measurementBasis) : json_null());
   json_object_set_new(json, "ratedPower", (b.ratedPower > 0) ? json_integer(b.ratedPower) : json_null());
   return json;
}

/**
 * Create JSON description of rejected candidate binding for given user (0 for full description)
 */
json_t *RejectedBindingToJson(const RejectedBinding& r, uint32_t userId)
{
   json_t *json = json_object();
   json_object_set_new(json, "systemTag", json_string_w(r.systemTag));
   json_object_set_new(json, "dciId", json_integer(r.dciId));
   SetObjectReference(json, "ownerId", "ownerName", r.ownerId, userId);
   SetObjectReference(json, "bindingObjectId", "bindingObjectName", r.bindingObjectId, userId);
   json_object_set_new(json, "reason", json_string(BindingReasonName(r.reason)));
   return json;
}

/**
 * Create JSON document from binding set: valid bindings, rejected candidates, and summing levels
 */
json_t *BindingSetToJson(const BindingSet& bindings)
{
   json_t *root = json_object();

   json_t *list = json_array();
   for(const ResolvedBinding& b : bindings.bindings)
   {
      shared_ptr<DCItem> dci = FindKpiBoundItem(b.ownerId, b.dciId);
      json_t *json = ResolvedBindingToJson(b, dci.get(), 0);
      json_object_set_new(json, "slot", json_string_w(b.slotTag));
      json_object_set_new(json, "component", (static_cast<int>(b.component) >= 0) ? json_string_w(EnergyComponentName(b.component)) : json_null());
      json_object_set_new(json, "bindingObjectClass", json_string(NetObj::getObjectClassNameA(b.bindingObjectClass)));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "valid", list);

   list = json_array();
   for(const RejectedBinding& r : bindings.rejected)
      json_array_append_new(list, RejectedBindingToJson(r, 0));
   json_object_set_new(root, "rejected", list);

   list = json_array();
   for(const SlotLevel& l : bindings.levels)
   {
      json_t *json = json_object();
      json_object_set_new(json, "slot", json_string_w(l.slot->tag));
      json_object_set_new(json, "declared", json_boolean(l.declared));
      json_object_set_new(json, "ambiguous", json_boolean(l.ambiguous));
      json_object_set_new(json, "profileContradiction", json_boolean(l.profileContradiction));
      json_object_set_new(json, "basisBelowMinimum", json_boolean(l.basisBelowMinimum));
      json_object_set_new(json, "waterUnclassified", json_boolean(l.waterUnclassified));
      json_object_set_new(json, "nuclearUnmetered", json_boolean(l.nuclearUnmetered));
      json_object_set_new(json, "summingLevel", l.ambiguous ? json_null() : KpiLevelToJson(l.summingClass, l.summingDomainType));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "levels", list);
   return root;
}

/**
 * Create JSON description of computation diagnostic
 */
json_t *ComputationDiagnosticToJson(const ComputationDiagnostic& d)
{
   json_t *json = json_object();
   json_object_set_new(json, "code", json_string_w(ComputationDiagnosticCodeName(d.code)));
   json_object_set_new(json, "component", (d.component >= 0) ? json_string_w(EnergyComponentName(static_cast<EnergyComponent>(d.component))) : json_null());
   json_object_set_new(json, "dciId", (d.dciId != 0) ? json_integer(d.dciId) : json_null());
   json_object_set_new(json, "from", json_time_string(d.from));
   json_object_set_new(json, "to", json_time_string(d.to));
   json_object_set_new(json, "detail", std::isnan(d.detail) ? json_null() : json_real(d.detail));
   return json;
}

/**
 * Create JSON document from metering profile record
 */
json_t *MeteringProfileRecordToJson(const MeteringProfileRecord& r)
{
   json_t *json = json_object();
   json_object_set_new(json, "slot", json_string_w(r.slotTag));
   json_object_set_new(json, "state", json_string_w(SlotStateName(r.state)));
   json_object_set_new(json, "expectedBindings", json_integer(r.expectedBindings));
   json_object_set_new(json, "summingLevel", KpiLevelToJson(r.summingClass, r.summingDomainType));
   json_object_set_new(json, "comments", json_string_w(r.comments));
   return json;
}

/**
 * Create JSON document from effective metering profile entry
 */
json_t *MeteringProfileEntryToJson(const MeteringProfileEntry& e)
{
   json_t *json = json_object();
   json_object_set_new(json, "slot", json_string_w(e.slotTag));
   json_object_set_new(json, "state", json_string_w(SlotStateName(e.state)));
   json_object_set_new(json, "expectedBindings", json_integer(e.expectedBindings));
   json_object_set_new(json, "summingLevel", KpiLevelToJson(e.summingClass, e.summingDomainType));
   json_object_set_new(json, "measurementBasis", (e.measurementBasis != -1) ? json_integer(e.measurementBasis) : json_null());
   return json;
}

/**
 * Create JSON document from facility declaration record
 */
json_t *FacilityDeclarationToJson(const FacilityDeclaration& d)
{
   json_t *json = json_object();
   json_object_set_new(json, "key", json_string_w(d.key));
   json_object_set_new(json, "effectiveFrom", KpiDayToJson(d.effectiveFrom));
   json_object_set_new(json, "value", json_string_w(d.value));
   json_object_set_new(json, "createdAt", json_time_string(d.createdAt));
   json_object_set_new(json, "createdBy", json_integer(d.createdBy));
   return json;
}

/**
 * Create JSON document from proxy declaration record
 */
json_t *ProxyDeclarationToJson(const ProxyDeclarationRecord& r)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(r.id));
   json_object_set_new(json, "slot", json_string_w(r.slotTag));
   json_object_set_new(json, "kind", json_string((r.kind == ProxyKind::DEDUCT) ? "DEDUCT" : "ADD"));
   json_object_set_new(json, "dailyQuantity", json_real(r.dailyQuantity));
   json_object_set_new(json, "validFrom", KpiDayToJson(r.validFrom));
   json_object_set_new(json, "validTo", KpiDayToJson(r.validTo));
   json_object_set_new(json, "justification", json_string_w(r.justification));
   json_object_set_new(json, "createdBy", json_integer(r.createdBy));
   json_object_set_new(json, "createdAt", json_time_string(r.createdAt));
   json_object_set_new(json, "supersededBy", (r.supersededBy != 0) ? json_integer(r.supersededBy) : json_null());
   return json;
}

/**
 * Create JSON document from ledger entry
 */
json_t *LedgerEntryToJson(const LedgerEntry& e)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(e.id));
   json_object_set_new(json, "kind", json_string_w(LedgerEntryKindName(e.kind)));
   json_object_set_new(json, "energyType", json_string((e.energyType == LedgerEnergyType::NUCLEAR) ? "NUCLEAR" : "RENEWABLE"));
   json_object_set_new(json, "quantity", json_real(e.quantity));
   json_object_set_new(json, "periodFrom", KpiDayToJson(e.periodFrom));
   json_object_set_new(json, "periodTo", KpiDayToJson(e.periodTo));
   json_object_set_new(json, "assetCommissioned", KpiDayToJson(e.assetCommissioned));
   json_object_set_new(json, "productionFrom", KpiDayToJson(e.productionFrom));
   json_object_set_new(json, "productionTo", KpiDayToJson(e.productionTo));
   json_object_set_new(json, "externalRef", json_string_w(e.externalRef));
   json_object_set_new(json, "justification", json_string_w(e.justification));
   json_object_set_new(json, "createdBy", json_integer(e.createdBy));
   json_object_set_new(json, "createdAt", json_time_string(e.createdAt));
   json_object_set_new(json, "supersededBy", (e.supersededBy != 0) ? json_integer(e.supersededBy) : json_null());
   return json;
}

/**
 * Create JSON array from contributions of ledger entries to a window
 */
json_t *LedgerContributionsToJson(const std::vector<LedgerContribution>& contributions)
{
   json_t *array = json_array();
   for(const LedgerContribution& c : contributions)
   {
      json_t *json = json_object();
      json_object_set_new(json, "entry", LedgerEntryToJson(c.entry));
      json_object_set_new(json, "reportYear", json_integer(c.reportYear));
      json_object_set_new(json, "qualifies", json_boolean(c.qualification.quantity != -1));
      json_object_set_new(json, "quantity", (c.qualification.quantity != -1) ? json_string_w(RegQuantityName(static_cast<RegQuantity>(c.qualification.quantity))) : json_null());
      json_object_set_new(json, "newCapacity", json_boolean(c.qualification.newCapacity));
      json_object_set_new(json, "volume", json_real(c.qualification.volume));
      json_object_set_new(json, "reason", json_string_w(LedgerReasonName(c.qualification.reason)));
      json_object_set_new(json, "reasonCode", json_integer(static_cast<int>(c.qualification.reason)));
      json_object_set_new(json, "windowVolume", json_real(c.windowVolume));
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Create JSON document from derived quantity or KPI
 */
static json_t *KpiValueToJson(const KpiValue& v)
{
   static const char *reasons[] = { "", "MISSING_INPUT", "ZERO_DENOMINATOR", "NOT_IN_SET" };
   bool defined = (v.undefined == Undefined::NONE);
   json_t *json = json_object();
   json_object_set_new(json, "value", defined ? NumberToJson(v.value) : json_null());
   json_object_set_new(json, "undefined", defined ? json_null() : json_string(reasons[static_cast<int>(v.undefined)]));
   json_object_set_new(json, "lower", (defined && v.bounded) ? NumberToJson(v.lower) : json_null());
   json_object_set_new(json, "upper", (defined && v.bounded) ? NumberToJson(v.upper) : json_null());
   return json;
}

/**
 * Create JSON document from rating class
 */
static json_t *RatingClassToJson(const RatingClass& c)
{
   if (!c.defined)
      return json_null();
   json_t *json = json_object();
   json_object_set_new(json, "value", json_stringn(&c.value, 1));
   json_object_set_new(json, "low", json_stringn(&c.low, 1));
   json_object_set_new(json, "high", json_stringn(&c.high, 1));
   json_object_set_new(json, "margin", NumberToJson(c.margin));
   return json;
}

/**
 * Create JSON document from IT energy measurement basis of computed values
 */
static json_t *EitBasisToJson(const EitBasis& basis)
{
   json_t *json = json_object();
   json_object_set_new(json, "lowest", (basis.lowest >= 0) ? json_integer(basis.lowest) : json_null());
   json_t *shares = json_array();
   for(int i = 0; i < 4; i++)
      json_array_append_new(shares, NumberToJson(basis.share[i]));
   json_object_set_new(json, "shares", shares);
   return json;
}

/**
 * Create JSON document from KPI window
 */
json_t *KpiWindowToJson(const KpiWindow& w)
{
   json_t *json = json_object();
   json_object_set_new(json, "dayFrom", KpiDayToJson(w.dayFrom));
   json_object_set_new(json, "dayTo", KpiDayToJson(w.dayTo));
   json_object_set_new(json, "setId", json_string_w(w.setId));
   json_object_set_new(json, "setVersion", json_string_w(w.setVersion));

   json_t *components = json_object();
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      const ComponentTotal& c = w.components[i];
      json_t *component = json_object();
      json_object_set_new(component, "value", NumberToJson(c.value));
      json_object_set_new(component, "quality", json_string_w(SampleQualityName(c.quality)));
      json_object_set_new(component, "lower", c.bounded ? NumberToJson(c.lower) : json_null());
      json_object_set_new(component, "upper", c.bounded ? NumberToJson(c.upper) : json_null());
      json_object_set_new(component, "completeness", NumberToJson(c.completeness));
      json_object_set_new(component, "daysTotal", json_integer(c.daysTotal));
      json_object_set_new(component, "daysMissing", json_integer(c.daysMissing));
      SetNamedElement(components, EnergyComponentName(static_cast<EnergyComponent>(i)), component);
   }
   json_object_set_new(json, "components", components);

   json_t *quantities = json_object();
   for(int i = 0; i < REG_QUANTITY_COUNT; i++)
      SetNamedElement(quantities, RegQuantityName(static_cast<RegQuantity>(i)), KpiValueToJson(w.quantities[i]));
   json_object_set_new(json, "quantities", quantities);

   json_t *kpis = json_object();
   for(int i = 0; i < KPI_COUNT; i++)
      SetNamedElement(kpis, KpiName(static_cast<KpiId>(i)), KpiValueToJson(w.kpis[i]));
   json_object_set_new(json, "kpis", kpis);

   json_object_set_new(json, "eitBasis", EitBasisToJson(w.eitBasis));
   json_object_set_new(json, "nonConformantBasis", json_boolean(w.nonConformantBasis));
   json_object_set_new(json, "classApplicable", json_boolean(w.classApplicable));
   json_object_set_new(json, "pueClass", RatingClassToJson(w.pueClass));
   json_object_set_new(json, "wueClass", RatingClassToJson(w.wueClass));
   json_object_set_new(json, "ledger", LedgerContributionsToJson(w.ledger));

   json_t *ids = json_array();
   for(uint32_t id : w.ledgerEntryIds)
      json_array_append_new(ids, json_integer(id));
   json_object_set_new(json, "ledgerEntryIds", ids);
   return json;
}

/**
 * Create JSON array from daily records (ordered by day and component) and their diagnostics (ordered by day): one
 * element per day. Diagnostics are not included if nullptr is given. IDs of computation methods the records refer
 * to are added to given set if it is not nullptr.
 */
json_t *KpiDailyRecordsToJson(const std::vector<KpiDailyRecord>& records, const std::vector<std::pair<int32_t, ComputationDiagnostic>> *diagnostics,
      std::set<uint32_t> *methods)
{
   json_t *days = json_array();
   json_t *components = nullptr;
   int32_t day = 0;
   size_t diagnosticIndex = 0;
   for(const KpiDailyRecord& r : records)
   {
      if (r.day != day)
      {
         day = r.day;
         json_t *json = json_object();
         json_object_set_new(json, "day", KpiDayToJson(r.day));
         json_object_set_new(json, "state", json_string((r.state == KpiDayState::SETTLED) ? "SETTLED" : "PROVISIONAL"));
         json_object_set_new(json, "inputDigest", json_string(r.inputDigest));
         json_object_set_new(json, "computedAt", json_time_string(r.computedAt));
         components = json_object();
         json_object_set_new(json, "components", components);

         if (diagnostics != nullptr)
         {
            while((diagnosticIndex < diagnostics->size()) && (diagnostics->at(diagnosticIndex).first < day))
               diagnosticIndex++;
            json_t *list = json_array();
            for(; (diagnosticIndex < diagnostics->size()) && (diagnostics->at(diagnosticIndex).first == day); diagnosticIndex++)
               json_array_append_new(list, ComputationDiagnosticToJson(diagnostics->at(diagnosticIndex).second));
            json_object_set_new(json, "diagnostics", list);
         }

         json_array_append_new(days, json);
      }

      json_t *component = json_object();
      json_object_set_new(component, "value", NumberToJson(r.value));
      json_object_set_new(component, "quality", json_string_w(SampleQualityName(r.attributes.quality)));
      json_object_set_new(component, "lower", r.attributes.bounded ? NumberToJson(r.attributes.lower) : json_null());
      json_object_set_new(component, "upper", r.attributes.bounded ? NumberToJson(r.attributes.upper) : json_null());
      json_object_set_new(component, "completeness", NumberToJson(r.attributes.completeness));
      json_object_set_new(component, "methodId", json_integer(r.attributes.methodId));
      if (r.component == EnergyComponent::EIT)
         json_object_set_new(component, "basis", EitBasisToJson(r.basis));
      SetNamedElement(components, EnergyComponentName(r.component), component);
      if (methods != nullptr)
         methods->insert(r.attributes.methodId);
   }
   return days;
}

/**
 * Describe component of daily record for audit log
 */
json_t *KpiDailyRecordToAuditJson(const KpiDailyRecord *record)
{
   if (record == nullptr)
      return json_null();
   json_t *json = json_object();
   json_object_set_new(json, "value", (record->attributes.quality != SampleQuality::MISSING) ? json_real(record->value) : json_null());
   json_object_set_new(json, "quality", json_string_w(SampleQualityName(record->attributes.quality)));
   return json;
}

/**
 * Describe state of the engine for facility
 */
json_t *KpiEngineStatusToJson(const KpiEngineStatus& status)
{
   json_t *json = json_object();
   json_object_set_new(json, "enabled", json_boolean(status.enabled));
   json_object_set_new(json, "providerId", status.enabled ? json_string_w(status.providerId) : json_null());
   json_object_set_new(json, "methodVersion", (status.methodId != 0) ? json_string_w(status.methodVersion) : json_null());
   json_object_set_new(json, "skipReason", (status.enabled && (status.skipReason != KpiSkipReason::NONE)) ? json_string_w(KpiSkipReasonName(status.skipReason)) : json_null());
   json_object_set_new(json, "inDesign", json_boolean(status.clipDay == -1));
   json_object_set_new(json, "clipDay", KpiDayToJson(status.clipDay));
   json_object_set_new(json, "lastComputedDay", KpiDayToJson(status.lastComputedDay));
   json_object_set_new(json, "lastSettledDay", KpiDayToJson(status.lastSettledDay));
   json_object_set_new(json, "provisionalDays", json_integer(status.provisionalDays));
   return json;
}

/**
 * Create JSON document from state of annual snapshot of a reporting year
 */
json_t *KpiSnapshotStatusToJson(int32_t year, const KpiSnapshotStatus& status)
{
   bool frozen = (status.state == KpiSnapshotState::FROZEN);
   json_t *json = json_object();
   json_object_set_new(json, "year", json_integer(year));
   json_object_set_new(json, "status", json_string_w(KpiSnapshotStateName(status.state)));
   json_object_set_new(json, "snapshotId", frozen ? json_integer(status.snapshotId) : json_null());
   json_object_set_new(json, "version", frozen ? json_integer(status.version) : json_null());
   json_object_set_new(json, "frozenAt", frozen ? json_time_string(status.frozenAt) : json_null());
   json_object_set_new(json, "stale", frozen ? json_boolean(status.stale) : json_null());
   json_object_set_new(json, "firstUnsettledDay", KpiDayToJson(status.firstUnsettledDay));
   return json;
}

/**
 * Create JSON document from snapshot header
 */
json_t *KpiSnapshotInfoToJson(const KpiSnapshotInfo& s)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(s.id));
   json_object_set_new(json, "reportingYear", json_integer(s.reportingYear));
   json_object_set_new(json, "version", json_integer(s.version));
   json_object_set_new(json, "supersedes", (s.supersedes != 0) ? json_integer(s.supersedes) : json_null());
   json_object_set_new(json, "setId", json_string_w(s.setId));
   json_object_set_new(json, "setVersion", json_string_w(s.setVersion));
   json_object_set_new(json, "frozenAt", json_time_string(s.frozenAt));
   json_object_set_new(json, "frozenBy", json_integer(s.frozenBy));
   json_object_set_new(json, "reason", json_string_w(s.reason));
   return json;
}
