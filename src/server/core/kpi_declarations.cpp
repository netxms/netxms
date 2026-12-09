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

#define DEBUG_TAG L"kpi.profile"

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
 * Declaration keys. Order is the order of presentation.
 */
static const wchar_t *s_keys[] =
{
   L"reportedName", L"operatorName", L"dcType", L"locationNuts3", L"entryIntoOperation", L"certification",
   L"gridFlexibility", L"wasteHeatReuseReady", L"mixedUseBuilding", L"freshwaterBasis", L"goGranularity"
};

/**
 * Validators of declaration values (index = index of key)
 */
static bool (*s_validators[])(const wchar_t *) =
{
   ValidateText, ValidateText, ValidateText, ValidateNuts3, ValidateEntryIntoOperation, ValidateCertification,
   ValidateYesNo, ValidateYesNo, ValidateYesNo, ValidateFreshwaterBasis, ValidateGoGranularity
};

/**
 * Get list of declaration keys
 */
const wchar_t * const *GetFacilityDeclarationKeys(size_t *count)
{
   *count = sizeof(s_keys) / sizeof(s_keys[0]);
   return s_keys;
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
 * Get declaration value in force on given facility-local day (YYYYMMDD). Returns empty string if key is not declared on that day.
 */
String GetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t day)
{
   wchar_t value[256];
   int32_t effectiveFrom;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   ReadDeclaration(hdb, facility.getId(), key, day, value, &effectiveFrom);
   DBConnectionPoolReleaseConnection(hdb);
   return String(value);
}

/**
 * Declare value of given key for facility, effective from given facility-local day (YYYYMMDD). Declarations are
 * insert only: a correction is a new record with a later day. Declaration made again for the same day replaces the record.
 * Session can be null for changes made by the system or from server console. Returns RCC.
 */
uint32_t SetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t effectiveFrom, const wchar_t *value, ClientSession *session)
{
   size_t keyIndex = 0;
   while((keyIndex < sizeof(s_keys) / sizeof(s_keys[0])) && (wcscmp(s_keys[keyIndex], key) != 0))
      keyIndex++;
   if (keyIndex == sizeof(s_keys) / sizeof(s_keys[0]))
      return RCC_INVALID_ARGUMENT;

   if (!IsValidDate(effectiveFrom / 10000, (effectiveFrom / 100) % 100, effectiveFrom % 100))
      return RCC_INVALID_ARGUMENT;

   while(iswspace(*value))
      value++;
   size_t length = wcslen(value);
   while((length > 0) && iswspace(value[length - 1]))
      length--;
   if ((length == 0) || (length > 255))
      return RCC_INVALID_ARGUMENT;
   wchar_t trimmedValue[256];
   wcsncpy(trimmedValue, value, length);
   trimmedValue[length] = 0;
   if (!s_validators[keyIndex](trimmedValue))
      return RCC_INVALID_ARGUMENT;

   uint32_t userId = (session != nullptr) ? session->getUserId() : 0;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   wchar_t previousValue[256];
   int32_t previousEffectiveFrom;
   bool success = ReadDeclaration(hdb, facility.getId(), key, effectiveFrom, previousValue, &previousEffectiveFrom);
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
