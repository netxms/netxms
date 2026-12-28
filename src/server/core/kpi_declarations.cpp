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
** File: kpi_declarations.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define DEBUG_TAG L"kpi.profile"

extern Mutex g_kpiSnapshotLock;

/**
 * Check that string of given length consists of decimal digits only
 */
static bool IsDigits(const wchar_t *s, size_t length)
{
   for(size_t i = 0; i < length; i++)
      if ((s[i] < L'0') || (s[i] > L'9'))
         return false;
   return true;
}

/**
 * Parse decimal number of given length (digits are expected to be checked)
 */
static int ParseNumber(const wchar_t *s, size_t length)
{
   int n = 0;
   for(size_t i = 0; i < length; i++)
      n = n * 10 + (s[i] - L'0');
   return n;
}

/**
 * Check calendar date
 */
static bool IsValidDate(int year, int month, int day)
{
   static const int daysInMonth[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
   if ((year < 1900) || (year > 9999) || (month < 1) || (month > 12) || (day < 1))
      return false;
   bool leapYear = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
   return day <= daysInMonth[month - 1] + (((month == 2) && leapYear) ? 1 : 0);
}

/**
 * Validator: any text
 */
static bool ValidateText(const wchar_t *value)
{
   return true;
}

/**
 * Validator: NUTS level 3 code (two letter country code followed by three letters or digits)
 */
static bool ValidateNuts3(const wchar_t *value)
{
   if (wcslen(value) != 5)
      return false;
   for(int i = 0; i < 5; i++)
   {
      bool letter = (value[i] >= L'A') && (value[i] <= L'Z');
      bool digit = (value[i] >= L'0') && (value[i] <= L'9');
      if (!letter && ((i < 2) || !digit))
         return false;
   }
   return true;
}

/**
 * Validator: entry into operation - YYYY-MM, YYYY-MM-DD, or DESIGN:YYYY for facility that is not in operation yet
 */
static bool ValidateEntryIntoOperation(const wchar_t *value)
{
   size_t length = wcslen(value);
   if (!wcsncmp(value, L"DESIGN:", 7))
      return (length == 11) && IsDigits(&value[7], 4) && (ParseNumber(&value[7], 4) >= 1900);
   if (((length != 7) && (length != 10)) || !IsDigits(value, 4) || (value[4] != L'-') || !IsDigits(&value[5], 2))
      return false;
   if (length == 7)
      return IsValidDate(ParseNumber(value, 4), ParseNumber(&value[5], 2), 1);
   return (value[7] == L'-') && IsDigits(&value[8], 2) && IsValidDate(ParseNumber(value, 4), ParseNumber(&value[5], 2), ParseNumber(&value[8], 2));
}

/**
 * Validator: certification - NONE, SELF:<scheme>, or THIRD_PARTY:<scheme>
 */
static bool ValidateCertification(const wchar_t *value)
{
   if (!wcscmp(value, L"NONE"))
      return true;
   if (!wcsncmp(value, L"SELF:", 5))
      return value[5] != 0;
   if (!wcsncmp(value, L"THIRD_PARTY:", 12))
      return value[12] != 0;
   return false;
}

/**
 * Validator: YES or NO
 */
static bool ValidateYesNo(const wchar_t *value)
{
   return !wcscmp(value, L"YES") || !wcscmp(value, L"NO");
}

/**
 * Validator: basis of freshwater classification
 */
static bool ValidateFreshwaterBasis(const wchar_t *value)
{
   return !wcscmp(value, L"NATIONAL") || !wcscmp(value, L"REGULATION");
}

/**
 * Validator: granularity of guarantees of origin
 */
static bool ValidateGoGranularity(const wchar_t *value)
{
   return !wcscmp(value, L"ANNUAL") || !wcscmp(value, L"MONTHLY") || !wcscmp(value, L"DAILY") || !wcscmp(value, L"HOURLY");
}

/**
 * Parse emission factor (gCO2eq/kWh): decimal number from 0 to KPI_MAX_EMISSION_FACTOR written with digits and
 * optional decimal point (up to 4 digits before it and up to 6 after it), whatever the locale of the server is.
 * Returns false if value is not such a number.
 */
bool ParseEmissionFactor(const wchar_t *value, double *factor)
{
   size_t integerDigits = 0;
   while((value[integerDigits] >= L'0') && (value[integerDigits] <= L'9'))
      integerDigits++;
   if ((integerDigits == 0) || (integerDigits > 4))
      return false;

   double result = ParseNumber(value, integerDigits);
   const wchar_t *p = &value[integerDigits];
   if (*p == L'.')
   {
      p++;
      size_t fractionDigits = wcslen(p);
      if ((fractionDigits == 0) || (fractionDigits > 6) || !IsDigits(p, fractionDigits))
         return false;
      result += ParseNumber(p, fractionDigits) / pow(10.0, static_cast<double>(fractionDigits));
   }
   else if (*p != 0)
   {
      return false;
   }

   if (result > KPI_MAX_EMISSION_FACTOR)
      return false;
   *factor = result;
   return true;
}

/**
 * Validator: emission factor
 */
static bool ValidateEmissionFactor(const wchar_t *value)
{
   double factor;
   return ParseEmissionFactor(value, &factor);
}

/**
 * Declaration keys. Order is the order of presentation.
 */
static const wchar_t *s_keys[] =
{
   L"reportedName", L"operatorName", L"dcType", L"locationNuts3", L"entryIntoOperation", L"certification",
   L"gridFlexibility", L"wasteHeatReuseReady", L"mixedUseBuilding", L"freshwaterBasis", L"goGranularity",
   L"gridEmissionFactor", L"generatorEmissionFactor", L"emissionFactorBasis"
};

/**
 * Validators of declaration values (index = index of key)
 */
static bool (*s_validators[])(const wchar_t *) =
{
   ValidateText, ValidateText, ValidateText, ValidateNuts3, ValidateEntryIntoOperation, ValidateCertification,
   ValidateYesNo, ValidateYesNo, ValidateYesNo, ValidateFreshwaterBasis, ValidateGoGranularity,
   ValidateEmissionFactor, ValidateEmissionFactor, ValidateText
};

/**
 * Declarations expected from every facility (index = index of key). Emission factors are not: they are needed only for
 * carbon emissions of days with energy from their source, which are not part of reporting under a regulatory
 * definition set, so the gap map lists them only when carbon derivation of its window needs them.
 */
static const bool s_expected[] =
{
   true, true, true, true, true, true, true, true, true, true, true,
   false, false, false
};

/**
 * Value formats of declarations (index = index of key) and allowed values of enumerated formats
 */
static const char *s_formats[] =
{
   "TEXT", "TEXT", "TEXT", "NUTS3", "ENTRY_INTO_OPERATION", "CERTIFICATION", "YES_NO", "YES_NO", "YES_NO", "ENUM", "ENUM",
   "EMISSION_FACTOR", "EMISSION_FACTOR", "TEXT"
};
static const char *s_freshwaterBasisValues[] = { "NATIONAL", "REGULATION", nullptr };
static const char *s_goGranularityValues[] = { "ANNUAL", "MONTHLY", "DAILY", "HOURLY", nullptr };
static const char *s_yesNoValues[] = { "YES", "NO", nullptr };
static const char **s_values[] =
{
   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, s_yesNoValues, s_yesNoValues, s_yesNoValues, s_freshwaterBasisValues, s_goGranularityValues,
   nullptr, nullptr, nullptr
};

/**
 * Create JSON array describing declaration keys in order of presentation: key, value format, and allowed values for
 * enumerated formats (null for others)
 */
json_t *FacilityDeclarationKeysToJson()
{
   json_t *array = json_array();
   for(size_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++)
   {
      json_t *json = json_object();
      json_object_set_new(json, "key", json_string_w(s_keys[i]));
      json_object_set_new(json, "format", json_string(s_formats[i]));
      if (s_values[i] != nullptr)
      {
         json_t *values = json_array();
         for(const char **v = s_values[i]; *v != nullptr; v++)
            json_array_append_new(values, json_string(*v));
         json_object_set_new(json, "values", values);
      }
      else
      {
         json_object_set_new(json, "values", json_null());
      }
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Get list of declaration keys
 */
const wchar_t * const *GetFacilityDeclarationKeys(size_t *count)
{
   *count = sizeof(s_keys) / sizeof(s_keys[0]);
   return s_keys;
}

/**
 * Check if declaration with given key is expected from every facility, so that it is a gap when there is no value in force
 */
bool IsFacilityDeclarationExpected(const wchar_t *key)
{
   for(size_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++)
      if (!wcscmp(s_keys[i], key))
         return s_expected[i];
   return false;
}

/**
 * Get facility-local calendar day (YYYYMMDD) of given moment. Server time zone is used if facility has no time zone.
 */
int32_t GetFacilityLocalDay(const Facility& facility, time_t t)
{
   int year, month, day;
   TimeZoneRule rule;
   if (facility.getTimeZoneRule(&rule))
   {
      rule.toLocalDate(t, &year, &month, &day);
   }
   else
   {
#if HAVE_LOCALTIME_R
      struct tm buffer;
      struct tm *local = localtime_r(&t, &buffer);
#else
      struct tm *local = localtime(&t);
#endif
      year = local->tm_year + 1900;
      month = local->tm_mon + 1;
      day = local->tm_mday;
   }
   return year * 10000 + month * 100 + day;
}

/**
 * Get start of facility-local calendar day (YYYYMMDD) as UNIX time. Server time zone is used if facility has no time zone.
 * Returns -1 if day is not a valid calendar date or its start cannot be represented as time_t.
 */
time_t GetFacilityLocalDayStart(const Facility& facility, int32_t day)
{
   int year = day / 10000, month = (day / 100) % 100, dayOfMonth = day % 100;
   if (!IsValidDate(year, month, dayOfMonth))
      return static_cast<time_t>(-1);

   // 32 bit time_t covers 1901-12-13 to 2038-01-19; incomplete years are rejected as a whole, so that callers can
   // step from returned day start to adjacent days without overflow
   if ((sizeof(time_t) < 8) && ((year < 1902) || (year >= 2038)))
      return static_cast<time_t>(-1);

   TimeZoneRule rule;
   if (facility.getTimeZoneRule(&rule))
      return rule.localDayStart(year, month, dayOfMonth);

   struct tm local;
   memset(&local, 0, sizeof(local));
   local.tm_year = year - 1900;
   local.tm_mon = month - 1;
   local.tm_mday = dayOfMonth;
   local.tm_isdst = -1;
   return mktime(&local);
}

/**
 * Get first day of operation (YYYYMMDD) from value of entryIntoOperation declaration: first day of the month for
 * YYYY-MM, the day itself for YYYY-MM-DD. Returns 0 if value is empty and -1 for facility in design (DESIGN:YYYY).
 */
int32_t ParseEntryIntoOperation(const wchar_t *value)
{
   if (*value == 0)
      return 0;
   if (!wcsncmp(value, L"DESIGN", 6))
      return -1;
   if (!ValidateEntryIntoOperation(value))
      return 0;
   return ParseNumber(value, 4) * 10000 + ParseNumber(&value[5], 2) * 100 + ((value[7] == L'-') ? ParseNumber(&value[8], 2) : 1);
}

/**
 * Read declaration value in force on given day (record with greatest effective_from not after that day).
 * Returns false on database failure; value is empty if key is not declared on that day.
 */
static bool ReadDeclaration(DB_HANDLE hdb, uint32_t facilityId, const wchar_t *key, int32_t day, wchar_t *value, int32_t *effectiveFrom)
{
   value[0] = 0;
   *effectiveFrom = 0;

   // Records are ordered so that the first row is the one in force; number of records per key is small
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT effective_from,decl_value FROM kpi_facility_declarations WHERE facility_id=? AND decl_key=? AND effective_from<=? ORDER BY effective_from DESC");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, key, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, day);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   bool success = (hResult != nullptr);
   if (success)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         *effectiveFrom = DBGetFieldLong(hResult, 0, 0);
         DBGetField(hResult, 0, 1, value, 256);
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Get declaration value in force on given facility-local day (YYYYMMDD). Value is empty if key is not declared on that day.
 * Returns false on database failure.
 */
bool GetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t day, MutableString *value)
{
   wchar_t buffer[256];
   int32_t effectiveFrom;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = ReadDeclaration(hdb, facility.getId(), key, day, buffer, &effectiveFrom);
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u]: cannot read declaration %s in force on day %d", facility.getName(), facility.getId(), key, day);
      return false;
   }
   *value = buffer;
   return true;
}

/**
 * Get clip day of facility: first facility-local day (YYYYMMDD) that belongs to KPI computation and derivation,
 * according to entryIntoOperation declaration in force on given day. Clip day is 0 if there is no clipping
 * and -1 if facility is in design on that day. Returns false on database failure.
 */
bool GetFacilityClipDay(const Facility& facility, int32_t day, int32_t *clipDay)
{
   MutableString value;
   if (!GetFacilityDeclaration(facility, L"entryIntoOperation", day, &value))
      return false;
   *clipDay = ParseEntryIntoOperation(value);
   return true;
}

/**
 * Declare value of given key for facility, effective from given facility-local day (YYYYMMDD). Declarations are
 * insert only: a correction is a new record with a later day. Declaration made again for the same day replaces the record,
 * unless that record is in effect in a reporting year that has an annual snapshot (RCC_INCOMPATIBLE_OPERATION).
 * Session can be null for changes made by the system or from the local server console. Returns RCC.
 */
uint32_t SetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t effectiveFrom, const wchar_t *value, const GenericClientSession *session, StringBuffer *errorText)
{
   size_t keyIndex = 0;
   while((keyIndex < sizeof(s_keys) / sizeof(s_keys[0])) && (wcscmp(s_keys[keyIndex], key) != 0))
      keyIndex++;
   if (keyIndex == sizeof(s_keys) / sizeof(s_keys[0]))
   {
      SetKpiErrorText(errorText, L"Unknown declaration key");
      return RCC_INVALID_ARGUMENT;
   }

   if (!IsValidDate(effectiveFrom / 10000, (effectiveFrom / 100) % 100, effectiveFrom % 100))
   {
      SetKpiErrorText(errorText, L"Invalid effective day");
      return RCC_INVALID_ARGUMENT;
   }

   while(iswspace(*value))
      value++;
   size_t length = wcslen(value);
   while((length > 0) && iswspace(value[length - 1]))
      length--;
   if ((length == 0) || (length > 255))
   {
      SetKpiErrorText(errorText, L"Declared value must be 1 to 255 characters long");
      return RCC_INVALID_ARGUMENT;
   }
   wchar_t trimmedValue[256];
   wcsncpy(trimmedValue, value, length);
   trimmedValue[length] = 0;
   if (!s_validators[keyIndex](trimmedValue))
   {
      SetKpiErrorText(errorText, L"Declared value does not match format of the key");
      return RCC_INVALID_ARGUMENT;
   }

   uint32_t userId = (session != nullptr) ? session->getUserId() : 0;

   // Check against existing snapshots and update are not interleaved with freeze of a snapshot
   LockGuard lockGuard(g_kpiSnapshotLock);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   wchar_t previousValue[256];
   int32_t previousEffectiveFrom;
   bool success = ReadDeclaration(hdb, facility.getId(), key, effectiveFrom, previousValue, &previousEffectiveFrom);
   bool frozen = false;
   if (success && (previousEffectiveFrom == effectiveFrom))
      success = IsFacilityDeclarationFrozen(facility.getId(), key, effectiveFrom, &frozen);
   if (frozen)
   {
      DBConnectionPoolReleaseConnection(hdb);
      SetKpiErrorText(errorText, L"Declaration for this day is in effect in a reporting year with annual snapshot and cannot be replaced; declare correction with a later day");
      return RCC_INCOMPATIBLE_OPERATION;
   }
   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, (previousEffectiveFrom == effectiveFrom) ?
         L"UPDATE kpi_facility_declarations SET decl_value=?,created_at=?,created_by=? WHERE facility_id=? AND decl_key=? AND effective_from=?" :
         L"INSERT INTO kpi_facility_declarations (decl_value,created_at,created_by,facility_id,decl_key,effective_from) VALUES (?,?,?,?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, trimmedValue, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, static_cast<int64_t>(time(nullptr)));
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, userId);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, facility.getId());
         DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, key, DB_BIND_STATIC);
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, effectiveFrom);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: declaration %s effective from %d set to \"%s\"", facility.getName(), facility.getId(), key, effectiveFrom, trimmedValue);
   WriteAuditLogWithValues(AUDIT_OBJECTS, true, userId, (session != nullptr) ? session->getWorkstation() : nullptr, (session != nullptr) ? session->getId() : 0,
      facility.getId(), previousValue, trimmedValue, 'T', L"Declaration %s of facility %s set, effective from %d", key, facility.getName(), effectiveFrom);
   return RCC_SUCCESS;
}

/**
 * Load all declaration records of given facility, ordered by key and day. Returns false on database failure.
 */
bool LoadFacilityDeclarations(uint32_t facilityId, std::vector<FacilityDeclaration> *declarations)
{
   declarations->clear();

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT decl_key,effective_from,decl_value,created_at,created_by FROM kpi_facility_declarations WHERE facility_id=? ORDER BY decl_key,effective_from");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            FacilityDeclaration d;
            DBGetField(hResult, i, 0, d.key, 32);
            d.effectiveFrom = DBGetFieldLong(hResult, i, 1);
            DBGetField(hResult, i, 2, d.value, 256);
            d.createdAt = static_cast<time_t>(DBGetFieldInt64(hResult, i, 3));
            d.createdBy = DBGetFieldULong(hResult, i, 4);
            declarations->push_back(d);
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
 * Lock for allocation of proxy declaration IDs
 */
static Mutex s_proxyDeclarationLock(MutexType::FAST);

#define PROXY_DECLARATION_COLUMNS L"id,facility_id,slot_tag,kind,daily_quantity,valid_from,valid_to,justification,created_by,created_at,superseded_by"

/**
 * Read proxy declaration record from query result
 */
static void ReadProxyDeclaration(DB_RESULT hResult, int row, ProxyDeclarationRecord *r)
{
   r->id = DBGetFieldULong(hResult, row, 0);
   r->facilityId = DBGetFieldULong(hResult, row, 1);
   DBGetField(hResult, row, 2, r->slotTag, MAX_DCI_TAG_LENGTH);
   r->kind = (DBGetFieldLong(hResult, row, 3) == 1) ? ProxyKind::DEDUCT : ProxyKind::ADD;
   r->dailyQuantity = DBGetFieldDouble(hResult, row, 4);
   r->validFrom = DBGetFieldLong(hResult, row, 5);
   r->validTo = DBGetFieldLong(hResult, row, 6);
   DBGetField(hResult, row, 7, r->justification, 1024);
   r->createdBy = DBGetFieldULong(hResult, row, 8);
   r->createdAt = static_cast<time_t>(DBGetFieldInt64(hResult, row, 9));
   r->supersededBy = DBGetFieldULong(hResult, row, 10);
}

/**
 * Load all proxy declarations of given facility (superseded ones included), ordered by ID. Returns false on database failure.
 */
bool LoadProxyDeclarations(uint32_t facilityId, std::vector<ProxyDeclarationRecord> *declarations)
{
   declarations->clear();

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " PROXY_DECLARATION_COLUMNS L" FROM kpi_proxy_declarations WHERE facility_id=? ORDER BY id");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            ProxyDeclarationRecord r;
            ReadProxyDeclaration(hResult, i, &r);
            declarations->push_back(r);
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
 * Get proxy declarations of given facility in force on given facility-local day (YYYYMMDD), ordered by ID,
 * in the form handed to computation providers. Returns false on database failure.
 */
bool GetProxyDeclarationsInForce(uint32_t facilityId, int32_t day, std::vector<ProxyDeclaration> *declarations)
{
   declarations->clear();

   std::vector<ProxyDeclarationRecord> records;
   if (!LoadProxyDeclarations(facilityId, &records))
      return false;

   for(const ProxyDeclarationRecord& r : records)
   {
      if (!r.isInForce(day))
         continue;
      const SlotDefinition *slot = FindSlotDefinition(r.slotTag);
      if (slot == nullptr)
         continue;
      ProxyDeclaration d;
      memset(&d, 0, sizeof(d));
      d.id = r.id;
      wcslcpy(d.slotTag, r.slotTag, MAX_DCI_TAG_LENGTH);
      d.component = static_cast<EnergyComponent>(slot->component);
      d.kind = r.kind;
      d.dailyQuantity = r.dailyQuantity;
      declarations->push_back(d);
   }
   return true;
}

/**
 * Find proxy declaration by ID. Returns false on database failure.
 */
bool FindProxyDeclaration(uint32_t id, ProxyDeclarationRecord *record, bool *found)
{
   *found = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT " PROXY_DECLARATION_COLUMNS L" FROM kpi_proxy_declarations WHERE id=%u", id);
   DB_RESULT hResult = DBSelect(hdb, query);
   bool success = (hResult != nullptr);
   if (success)
   {
      *found = (DBGetNumRows(hResult) > 0);
      if (*found)
         ReadProxyDeclaration(hResult, 0, record);
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Validate content of new proxy declaration record and trim justification
 */
static uint32_t ValidateProxyDeclaration(ProxyDeclarationRecord *r, StringBuffer *errorText)
{
   const SlotDefinition *slot = FindSlotDefinition(r->slotTag);
   if ((slot == nullptr) || (slot->tier != SlotTier::FIRST_CLASS) || (slot->component == -1))
   {
      SetKpiErrorText(errorText, L"Slot does not feed an energy component");
      return RCC_INVALID_ARGUMENT;
   }

   if ((r->kind != ProxyKind::ADD) && (r->kind != ProxyKind::DEDUCT))
   {
      SetKpiErrorText(errorText, L"Invalid proxy kind");
      return RCC_INVALID_ARGUMENT;
   }
   if (!std::isfinite(r->dailyQuantity) || (r->dailyQuantity < 0))
   {
      SetKpiErrorText(errorText, L"Daily quantity must be a non-negative number");
      return RCC_INVALID_ARGUMENT;
   }

   if (!IsValidDate(r->validFrom / 10000, (r->validFrom / 100) % 100, r->validFrom % 100))
   {
      SetKpiErrorText(errorText, L"Invalid first day");
      return RCC_INVALID_ARGUMENT;
   }
   if ((r->validTo != 0) && (!IsValidDate(r->validTo / 10000, (r->validTo / 100) % 100, r->validTo % 100) || (r->validTo < r->validFrom)))
   {
      SetKpiErrorText(errorText, L"Invalid last day (must not be before the first day)");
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
 * Check that slot of given proxy declaration can have such declaration in current metering profile. Deduction needs a
 * metered flow to deduct from, so it is accepted only for slot that is METERED.
 */
static uint32_t CheckProxyDeclarationSlotState(const ProxyDeclarationRecord& r, StringBuffer *errorText)
{
   if (r.kind != ProxyKind::DEDUCT)
      return RCC_SUCCESS;

   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(r.facilityId, &profile))
      return RCC_DB_FAILURE;
   const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, r.slotTag);
   if ((record == nullptr) || (record->state != SlotState::METERED))
   {
      SetKpiErrorText(errorText, L"Deduction is allowed only for slot that is metered in metering profile");
      return RCC_INVALID_ARGUMENT;
   }
   return RCC_SUCCESS;
}

/**
 * Store new proxy declaration record with newly allocated ID. If ID of superseded record is given, that record is
 * marked as superseded by the new one in the same transaction; it must still be current at that moment.
 * Returns RCC; RCC_INVALID_ARGUMENT if record to supersede is not current.
 */
static uint32_t StoreProxyDeclaration(ProxyDeclarationRecord *r, uint32_t supersededId)
{
   LockGuard lockGuard(s_proxyDeclarationLock);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   uint32_t rcc = RCC_DB_FAILURE;
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM kpi_proxy_declarations");
   if (hResult != nullptr)
   {
      r->id = DBGetFieldULong(hResult, 0, 0) + 1;
      DBFreeResult(hResult);

      if (DBBegin(hdb))
      {
         bool success = false;
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO kpi_proxy_declarations (" PROXY_DECLARATION_COLUMNS L") VALUES (?,?,?,?,?,?,?,?,?,?,0)");
         if (hStmt != nullptr)
         {
            wchar_t kind[2] = { (r->kind == ProxyKind::DEDUCT) ? L'1' : L'0', 0 };
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, r->id);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, r->facilityId);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, r->slotTag, DB_BIND_STATIC);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, kind, DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_DOUBLE, r->dailyQuantity);
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, r->validFrom);
            DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, r->validTo);
            DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, r->justification, DB_BIND_STATIC);
            DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, r->createdBy);
            DBBind(hStmt, 10, DB_SQLTYPE_BIGINT, static_cast<int64_t>(r->createdAt));
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }

         bool stale = false;
         if (success && (supersededId != 0))
         {
            // Guarded by current state, so that a record is never superseded twice
            success = false;
            hStmt = DBPrepare(hdb, L"UPDATE kpi_proxy_declarations SET superseded_by=? WHERE id=? AND superseded_by=0");
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, r->id);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, supersededId);
               success = DBExecute(hStmt);
               DBFreeStatement(hStmt);
            }
            if (success)
            {
               wchar_t query[128];
               nx_swprintf(query, 128, L"SELECT superseded_by FROM kpi_proxy_declarations WHERE id=%u", supersededId);
               success = false;
               hResult = DBSelect(hdb, query);
               if (hResult != nullptr)
               {
                  success = true;
                  stale = (DBGetNumRows(hResult) == 0) || (DBGetFieldULong(hResult, 0, 0) != r->id);
                  DBFreeResult(hResult);
               }
            }
         }

         if (success && !stale)
         {
            if (DBCommit(hdb))
               rcc = RCC_SUCCESS;
         }
         else
         {
            DBRollback(hdb);
            if (success)
               rcc = RCC_INVALID_ARGUMENT;
         }
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Write audit record for new proxy declaration. Takes ownership of JSON documents.
 */
static void AuditProxyDeclaration(const Facility& facility, const GenericClientSession *session, json_t *oldValue, json_t *newValue, const wchar_t *action, uint32_t id, const wchar_t *slotTag)
{
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, (session != nullptr) ? session->getUserId() : 0, (session != nullptr) ? session->getWorkstation() : nullptr,
      (session != nullptr) ? session->getId() : 0, facility.getId(), oldValue, newValue, L"Proxy declaration [%u] for slot %s of facility %s %s", id, slotTag, facility.getName(), action);
   json_decref(oldValue);
   json_decref(newValue);
}

/**
 * Add operator-declared static proxy for a slot of given facility: flow of given quantity (in canonical unit of
 * the slot per 24 hours) that the slot should contain but no meter sees (ADD) or that a meter sees but the slot
 * must exclude (DEDUCT), valid from first to last facility-local day inclusive (last day 0 = open).
 * Declarations are append only; overlapping declarations on one slot are allowed. Session can be null for
 * changes made by the system or from the local server console. Returns RCC and ID of the new declaration.
 */
uint32_t AddProxyDeclaration(const Facility& facility, const wchar_t *slotTag, ProxyKind kind, double dailyQuantity,
      int32_t validFrom, int32_t validTo, const wchar_t *justification, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   if (wcslen(justification) > 1023)
   {
      SetKpiErrorText(errorText, L"Justification is too long (at most 1023 characters)");
      return RCC_INVALID_ARGUMENT;
   }

   ProxyDeclarationRecord r;
   memset(&r, 0, sizeof(r));
   r.facilityId = facility.getId();
   wcslcpy(r.slotTag, slotTag, MAX_DCI_TAG_LENGTH);
   r.kind = kind;
   r.dailyQuantity = dailyQuantity;
   r.validFrom = validFrom;
   r.validTo = validTo;
   wcslcpy(r.justification, justification, 1024);
   r.createdBy = (session != nullptr) ? session->getUserId() : 0;
   r.createdAt = time(nullptr);

   uint32_t rcc = ValidateProxyDeclaration(&r, errorText);
   if (rcc == RCC_SUCCESS)
      rcc = CheckProxyDeclarationSlotState(r, errorText);
   if (rcc == RCC_SUCCESS)
      rcc = StoreProxyDeclaration(&r, 0);
   if (rcc != RCC_SUCCESS)
      return rcc;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: proxy declaration [%u] added for slot %s", facility.getName(), facility.getId(), r.id, r.slotTag);
   AuditProxyDeclaration(facility, session, nullptr, ProxyDeclarationToJson(r), L"added", r.id, r.slotTag);
   *id = r.id;
   return RCC_SUCCESS;
}

/**
 * Find current proxy declaration of given facility by ID. Returns RCC (RCC_INVALID_ARGUMENT if facility has no such
 * declaration or it is already superseded).
 */
static uint32_t FindCurrentProxyDeclaration(const Facility& facility, uint32_t id, ProxyDeclarationRecord *record, StringBuffer *errorText)
{
   bool found;
   if (!FindProxyDeclaration(id, record, &found))
      return RCC_DB_FAILURE;
   if (!found || (record->facilityId != facility.getId()))
   {
      SetKpiErrorText(errorText, L"Facility has no proxy declaration with given ID");
      return RCC_INVALID_ARGUMENT;
   }
   if (record->supersededBy != 0)
   {
      SetKpiErrorText(errorText, L"Proxy declaration is already superseded");
      return RCC_INVALID_ARGUMENT;
   }
   return RCC_SUCCESS;
}

/**
 * Replace current proxy declaration with given record (slot and kind should be the same). ID, author, and creation time
 * of the new record are set by this function. Returns RCC and ID of the new declaration.
 */
static uint32_t ReplaceProxyDeclaration(const Facility& facility, const ProxyDeclarationRecord& current, ProxyDeclarationRecord *r,
      const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   r->createdBy = (session != nullptr) ? session->getUserId() : 0;
   r->createdAt = time(nullptr);
   r->supersededBy = 0;

   uint32_t rcc = ValidateProxyDeclaration(r, errorText);
   if (rcc == RCC_SUCCESS)
   {
      rcc = StoreProxyDeclaration(r, current.id);
      if (rcc == RCC_INVALID_ARGUMENT)
         SetKpiErrorText(errorText, L"Proxy declaration is already superseded");
   }
   if (rcc != RCC_SUCCESS)
      return rcc;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: proxy declaration [%u] superseded by [%u]", facility.getName(), facility.getId(), current.id, r->id);
   AuditProxyDeclaration(facility, session, ProxyDeclarationToJson(current), ProxyDeclarationToJson(*r), L"superseded", current.id, r->slotTag);
   *newId = r->id;
   return RCC_SUCCESS;
}

/**
 * Supersede current proxy declaration of given facility with a new one for the same slot and kind. Returns RCC and ID
 * of the new declaration; RCC_INVALID_ARGUMENT if facility has no such declaration, it is already superseded, or new
 * content is not valid.
 */
uint32_t SupersedeProxyDeclaration(const Facility& facility, uint32_t id, double dailyQuantity, int32_t validFrom, int32_t validTo,
      const wchar_t *justification, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   if (wcslen(justification) > 1023)
   {
      SetKpiErrorText(errorText, L"Justification is too long (at most 1023 characters)");
      return RCC_INVALID_ARGUMENT;
   }

   ProxyDeclarationRecord current;
   uint32_t rcc = FindCurrentProxyDeclaration(facility, id, &current, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;

   ProxyDeclarationRecord r = current;
   r.dailyQuantity = dailyQuantity;
   r.validFrom = validFrom;
   r.validTo = validTo;
   wcslcpy(r.justification, justification, 1024);

   rcc = CheckProxyDeclarationSlotState(r, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;
   return ReplaceProxyDeclaration(facility, current, &r, session, newId, errorText);
}

/**
 * End current proxy declaration of given facility on given facility-local day (last day it is in force). Stored
 * records are never changed, so declaration is superseded by a copy with given last day. Deduction can be ended even if
 * its slot is not metered anymore. Returns RCC and ID of the new declaration.
 */
uint32_t EndProxyDeclaration(const Facility& facility, uint32_t id, int32_t lastDay, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   if (lastDay == 0)
   {
      SetKpiErrorText(errorText, L"Last day is mandatory");
      return RCC_INVALID_ARGUMENT;
   }

   ProxyDeclarationRecord current;
   uint32_t rcc = FindCurrentProxyDeclaration(facility, id, &current, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;

   if ((current.validTo != 0) && (lastDay > current.validTo))
   {
      rcc = CheckProxyDeclarationSlotState(current, errorText);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   ProxyDeclarationRecord r = current;
   r.validTo = lastDay;
   return ReplaceProxyDeclaration(facility, current, &r, session, newId, errorText);
}
