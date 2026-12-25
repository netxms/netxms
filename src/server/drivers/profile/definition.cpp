/*
** NetXMS - Network Management System
** Data driven network device driver (device profiles)
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: definition.cpp
**
** Profile file format, validation and value processing. This file does not
** communicate with devices and is compiled into unit tests as well.
**
**/

#include "profile.h"
#include <math.h>

/**
 * Scalar metrics of normalized vocabulary
 */
static const MetricClass s_scalarMetrics[] =
{
   { L"Device.CPU.Usage", L"CPU usage", L"%", DCI_DT_FLOAT },
   { L"Device.Memory.Usage", L"Memory usage", L"%", DCI_DT_FLOAT },
   { L"Device.Memory.Used", L"Used memory", L"bytes", DCI_DT_UINT64 },
   { L"Device.Memory.Total", L"Total memory", L"bytes", DCI_DT_UINT64 },
   { L"Device.Temperature", L"Device temperature", L"degrees C", DCI_DT_FLOAT },
   { L"Device.Power", L"Power consumption", L"W", DCI_DT_FLOAT },
   { L"Device.Sessions", L"Active sessions", L"", DCI_DT_UINT64 },
   { L"Wireless.Clients", L"Wireless clients", L"", DCI_DT_UINT },
   { L"Printer.PageCount", L"Printed pages", L"", DCI_DT_UINT64 },
   { L"UPS.Battery.Charge", L"UPS battery charge", L"%", DCI_DT_FLOAT },
   { L"UPS.Battery.RuntimeRemaining", L"UPS battery runtime remaining", L"seconds", DCI_DT_UINT },
   { L"UPS.Battery.Temperature", L"UPS battery temperature", L"degrees C", DCI_DT_FLOAT },
   { L"UPS.Battery.Voltage", L"UPS battery voltage", L"V", DCI_DT_FLOAT },
   { L"UPS.Input.Voltage", L"UPS input voltage", L"V", DCI_DT_FLOAT },
   { L"UPS.Input.Frequency", L"UPS input frequency", L"Hz", DCI_DT_FLOAT },
   { L"UPS.Output.Voltage", L"UPS output voltage", L"V", DCI_DT_FLOAT },
   { L"UPS.Output.Frequency", L"UPS output frequency", L"Hz", DCI_DT_FLOAT },
   { L"UPS.Output.Current", L"UPS output current", L"A", DCI_DT_FLOAT },
   { L"UPS.Output.Power", L"UPS output power", L"W", DCI_DT_FLOAT },
   { L"UPS.Output.Load", L"UPS output load", L"%", DCI_DT_FLOAT },
   { L"UPS.OnBattery", L"UPS is on battery (0 = no, 1 = yes)", L"", DCI_DT_INT }
};

/**
 * Sensor classes of normalized vocabulary
 */
static const MetricClass s_sensorClasses[] =
{
   { L"Temperature", L"Temperature", L"degrees C", DCI_DT_FLOAT },
   { L"Humidity", L"Humidity", L"%", DCI_DT_FLOAT },
   { L"Voltage", L"Voltage", L"V", DCI_DT_FLOAT },
   { L"Current", L"Current", L"A", DCI_DT_FLOAT },
   { L"Power", L"Power", L"W", DCI_DT_FLOAT },
   { L"FanSpeed", L"Fan speed", L"RPM", DCI_DT_FLOAT },
   { L"Frequency", L"Frequency", L"Hz", DCI_DT_FLOAT },
   { L"Load", L"Load", L"%", DCI_DT_FLOAT },
   { L"Charge", L"Charge", L"%", DCI_DT_FLOAT },
   { L"Runtime", L"Runtime", L"seconds", DCI_DT_INT64 },
   { L"OpticalRxPower", L"Optical RX power", L"dBm", DCI_DT_FLOAT },
   { L"OpticalTxPower", L"Optical TX power", L"dBm", DCI_DT_FLOAT },
   { L"Signal", L"Signal", L"dBm", DCI_DT_FLOAT },
   { L"Count", L"Count", L"", DCI_DT_INT64 },
   { L"State", L"State", L"0 = ok, 1 = warning, 2 = critical, 3 = unknown", DCI_DT_INT }
};

/**
 * Device classes
 */
static const char *s_deviceClasses[] =
{
   "switch", "router", "firewall", "wireless", "ups", "pdu", "environment", "printer", "storage", "server",
   "optical", "radio", "voip", "loadbalancer", "power", "camera", "other"
};

/**
 * Find scalar metric of normalized vocabulary by name
 */
const MetricClass *FindScalarMetricClass(const wchar_t *name)
{
   for(size_t i = 0; i < sizeof(s_scalarMetrics) / sizeof(MetricClass); i++)
      if (!wcsicmp(s_scalarMetrics[i].name, name))
         return &s_scalarMetrics[i];
   return nullptr;
}

/**
 * Find sensor class by name (without "Sensor." prefix)
 */
const MetricClass *FindSensorClass(const wchar_t *name)
{
   for(size_t i = 0; i < sizeof(s_sensorClasses) / sizeof(MetricClass); i++)
      if (!wcsicmp(s_sensorClasses[i].name, name))
         return &s_sensorClasses[i];
   return nullptr;
}

/**
 * Compile regular expression. On failure error description is appended to given buffer.
 */
bool Regex::compile(const wchar_t *expression, bool caseInsensitive, StringBuffer *error)
{
   const char *errptr;
   int erroffset;
   m_handle = _pcre_compile_w(reinterpret_cast<const PCRE_WCHAR*>(expression),
      caseInsensitive ? PCRE_COMMON_FLAGS_W | PCRE_CASELESS : PCRE_COMMON_FLAGS_W, &errptr, &erroffset, nullptr);
   if (m_handle == nullptr)
   {
      error->appendFormattedString(L"invalid regular expression \"%s\" (%hs at offset %d)", expression, errptr, erroffset);
      return false;
   }
   return true;
}

/**
 * Match text against regular expression. Returns number of captured substrings plus one, or negative value if text does not match.
 */
int Regex::match(const wchar_t *text, int *offsets, int offsetCount) const
{
   if (m_handle == nullptr)
      return -1;
   int rc = _pcre_exec_w(m_handle, nullptr, reinterpret_cast<const PCRE_WCHAR*>(text), static_cast<int>(wcslen(text)), 0, 0, offsets, offsetCount);
   return (rc == 0) ? offsetCount / 3 : rc;
}

/**
 * Check if given SNMP object ID does not identify vendor of the device: it is outside of enterprises subtree,
 * or belongs to SNMP agent software used by many vendors (NET-SNMP, UCD-SNMP, Microsoft).
 */
bool IsSharedObjectId(const SNMP_ObjectId& oid)
{
   if ((oid.length() < 7) || !oid.startsWith({ 1, 3, 6, 1, 4, 1 }))
      return true;
   uint32_t enterprise = oid.getElement(6);
   return (enterprise == 8072) || (enterprise == 2021) || (enterprise == 311);
}

/**
 * Clean up string value read from device: control characters are replaced with spaces, surrounding white space
 * and quotes are removed.
 */
void CleanupStringValue(StringBuffer *value)
{
   wchar_t *text = MemCopyStringW(value->cstr());
   for(wchar_t *p = text; *p != 0; p++)
      if (*p < L' ')
         *p = L' ';
   TrimW(text);
   size_t length = wcslen(text);
   wchar_t *start = text;
   while((length >= 2) && ((*start == L'"') || (*start == L'\'')) && (start[length - 1] == *start))
   {
      start[length - 1] = 0;
      start++;
      length -= 2;
      TrimW(start);
      length = wcslen(start);
   }
   value->clear();
   value->append(start);
   MemFree(text);
}

/**
 * Process raw value read from device: apply regular expression, format and value map.
 * Returns false if value is not usable (empty, does not match regular expression or is not in the map).
 */
bool ValueSource::process(const wchar_t *raw, StringBuffer *result) const
{
   StringBuffer text(raw);
   CleanupStringValue(&text);

   StringBuffer groups[10];
   int groupCount = 1;
   if (regex.isDefined())
   {
      int offsets[30];
      int rc = regex.match(text, offsets, 30);
      if (rc < 0)
         return false;
      groupCount = std::min(rc, 10);
      for(int i = 0; i < groupCount; i++)
         if (offsets[i * 2] >= 0)
            groups[i].append(&text.cstr()[offsets[i * 2]], offsets[i * 2 + 1] - offsets[i * 2]);
   }
   else
   {
      groups[0] = text;
   }

   result->clear();
   if (!format.isEmpty())
   {
      for(const wchar_t *p = format; *p != 0; p++)
      {
         if ((*p == L'$') && iswdigit(p[1]))
         {
            p++;
            result->append(groups[*p - L'0']);
         }
         else
         {
            result->append(*p);
         }
      }
   }
   else
   {
      result->append(groups[((groupCount > 1) && !groups[1].isEmpty()) ? 1 : 0]);
   }
   CleanupStringValue(result);

   if (hasMap)
   {
      const wchar_t *mapped = map.get(result->cstr());
      if (mapped == nullptr)
         mapped = map.get(L"*");
      if (mapped == nullptr)
         return false;
      wchar_t *copy = MemCopyStringW(mapped);
      result->clear();
      result->appendPreallocated(copy);
   }
   return !result->isEmpty();
}

/**
 * Find text for given SNMP object ID of the device (entry with longest matching prefix wins)
 */
const wchar_t *ValueSource::lookupSysOid(const SNMP_ObjectId& sysOid) const
{
   const SysOidMapEntry *best = nullptr;
   for(int i = 0; i < oidMap.size(); i++)
   {
      const SysOidMapEntry *e = oidMap.get(i);
      if (sysOid.startsWith(e->oid.value(), e->oid.length()) && ((best == nullptr) || (e->oid.length() > best->oid.length())))
         best = e;
   }
   return (best != nullptr) ? best->text.cstr() : nullptr;
}

/**
 * Apply unit conversion
 */
double ApplyUnitConversion(double value, UnitConversion conversion)
{
   switch(conversion)
   {
      case UnitConversion::F_TO_C:
         return (value - 32.0) * 5.0 / 9.0;
      case UnitConversion::K_TO_C:
         return value - 273.15;
      case UnitConversion::MW_TO_DBM:
         return 10.0 * log10(value);
      case UnitConversion::DBM_TO_MW:
         return pow(10.0, value / 10.0);
      default:
         return value;
   }
}

/**
 * Apply scale and unit conversion to raw numeric value. Returns false if value cannot be converted.
 */
bool NumericTransform::applyScale(double raw, double *result) const
{
   double v = raw * multiply / divide + offset;
   if ((conversion == UnitConversion::MW_TO_DBM) && (v <= 0))
      return false;
   *result = ApplyUnitConversion(v, conversion);
   return true;
}

/**
 * Transform raw value read from device into metric value. Returns false if value means "not present"
 * or is not usable.
 */
bool NumericTransform::apply(const wchar_t *raw, double *result) const
{
   while(iswspace(*raw))
      raw++;

   if (hasMap)
   {
      StringBuffer key(raw);
      key.trim();
      const wchar_t *mapped = map.get(key);
      if (mapped != nullptr)
      {
         *result = wcstod(mapped, nullptr);
         return true;
      }
      if (hasMapDefault)
      {
         *result = mapDefault;
         return true;
      }
      return false;
   }

   wchar_t *eptr;
   double v = wcstod(raw, &eptr);
   if ((eptr == raw) || std::isnan(v) || std::isinf(v))
      return false;

   for(int i = 0; i < skip.size(); i++)
      if (v == static_cast<double>(skip.get(i)))
         return false;
   if (hasRange && ((v < rangeMin) || (v > rangeMax)))
      return false;

   return applyScale(v, result);
}

/**
 * Get multiplier for value of sensor that reports scale and precision the way ENTITY-SENSOR-MIB does
 * (scale: 1 = yocto ... 9 = units ... 17 = yotta; precision: number of decimal places in the value)
 */
double GetEntitySensorMultiplier(int32_t scale, int32_t precision)
{
   if ((scale < 1) || (scale > 17))
      scale = 9;
   if ((precision < -8) || (precision > 9))
      precision = 0;
   return pow(10.0, (scale - 9) * 3 - precision);
}

/**
 * Compute memory metric from available operands (any two of used, free, total). Returns false if
 * value cannot be computed.
 */
bool ComputeMemoryValue(MemoryValue what, bool hasUsed, double used, bool hasFree, double free, bool hasTotal, double total, double *result)
{
   if (!hasTotal)
   {
      if (!hasUsed || !hasFree)
         return false;
      total = used + free;
   }
   else if (!hasUsed)
   {
      if (!hasFree)
         return false;
      used = total - free;
   }
   else if (!hasFree)
   {
      free = total - used;
   }

   if ((total < 0) || (used < 0))
      return false;

   switch(what)
   {
      case MemoryValue::USAGE:
         if (total <= 0)
            return false;
         *result = used * 100.0 / total;
         break;
      case MemoryValue::USED:
         *result = used;
         break;
      case MemoryValue::FREE:
         *result = free;
         break;
      case MemoryValue::TOTAL:
         *result = total;
         break;
   }
   return true;
}

/**
 * Format metric value according to data type. For floating point values precision is number of decimal places;
 * with negative precision up to 3 decimal places are used and trailing zeroes are removed.
 */
void FormatMetricValue(double value, int dataType, int precision, wchar_t *buffer, size_t size)
{
   if (dataType != DCI_DT_FLOAT)
   {
      nx_swprintf(buffer, size, INT64_FMT, static_cast<int64_t>(llround(value)));
      return;
   }

   nx_swprintf(buffer, size, L"%.*f", (precision >= 0) ? std::min(precision, 9) : 3, value);
   if ((precision < 0) && (wcschr(buffer, L'.') != nullptr))
   {
      size_t length = wcslen(buffer);
      while(buffer[length - 1] == L'0')
         length--;
      if (buffer[length - 1] == L'.')
         length--;
      buffer[length] = 0;
   }
   if (!wcscmp(buffer, L"-0"))
      wcscpy(buffer, L"0");
}

/**
 * Parse name of sensor metric: Sensor.<class>(<instance>), Sensor.Limit.High(<class>,<instance>) or
 * Sensor.Limit.Low(<class>,<instance>). Limit is set to 0 for sensor value, 1 for high limit and -1 for low limit.
 */
bool ParseSensorMetricName(const wchar_t *name, wchar_t *sensorClass, size_t classSize, wchar_t *instance, size_t instanceSize, int *limit)
{
   if (wcsnicmp(name, L"Sensor.", 7))
      return false;

   const wchar_t *open = wcschr(name, L'(');
   size_t length = wcslen(name);
   if ((open == nullptr) || (name[length - 1] != L')'))
      return false;

   const wchar_t *args = open + 1;
   size_t argsLength = length - (args - name) - 1;
   size_t prefixLength = open - name;
   if ((prefixLength == 17) && !wcsnicmp(name, L"Sensor.Limit.High", 17))
      *limit = 1;
   else if ((prefixLength == 16) && !wcsnicmp(name, L"Sensor.Limit.Low", 16))
      *limit = -1;
   else
      *limit = 0;

   if (*limit != 0)
   {
      const wchar_t *separator = wmemchr(args, L',', argsLength);
      if (separator == nullptr)
         return false;
      size_t classLength = separator - args;
      if ((classLength == 0) || (classLength >= classSize))
         return false;
      memcpy(sensorClass, args, classLength * sizeof(wchar_t));
      sensorClass[classLength] = 0;
      argsLength -= classLength + 1;
      args = separator + 1;
   }
   else
   {
      size_t classLength = prefixLength - 7;
      if ((classLength == 0) || (classLength >= classSize))
         return false;
      memcpy(sensorClass, &name[7], classLength * sizeof(wchar_t));
      sensorClass[classLength] = 0;
   }

   if ((argsLength == 0) || (argsLength >= instanceSize))
      return false;
   memcpy(instance, args, argsLength * sizeof(wchar_t));
   instance[argsLength] = 0;
   TrimW(sensorClass);
   TrimW(instance);
   return instance[0] != 0;
}

/**
 * Get priority of this block for device with given SNMP object ID (0 if block is not for such device).
 * Object IDs that identify the vendor give 100 + number of elements in matched prefix (at most 20), plus
 * one for exact match, which is always below priority of compiled drivers. Shared and missing object IDs
 * give fixed priority above generic NET-SNMP driver. Block without object IDs is for devices that do not
 * report object ID or report 0.0 (also with more zeroes or other elements after it).
 */
int MatchBlock::getPriority(const SNMP_ObjectId& oid) const
{
   if (sysObjectIds.isEmpty())
      return ((oid.length() == 0) || oid.startsWith({ 0, 0 })) ? SHARED_OID_PRIORITY : 0;

   int priority = 0;
   for(int i = 0; i < sysObjectIds.size(); i++)
   {
      const SNMP_ObjectId *prefix = sysObjectIds.get(i);
      if (exact ? !oid.equals(*prefix) : !oid.startsWith(prefix->value(), prefix->length()))
         continue;
      int p = IsSharedObjectId(*prefix) ? SHARED_OID_PRIORITY : 100 + std::min(static_cast<int>(prefix->length()), 20) + (exact ? 1 : 0);
      if (p > priority)
         priority = p;
   }
   return priority;
}

/**
 * Set error message
 */
static bool SetError(StringBuffer *error, const char *location, const wchar_t *format, ...)
{
   error->clear();
   error->appendFormattedString(L"%hs: ", location);
   va_list args;
   va_start(args, format);
   error->appendFormattedStringV(format, args);
   va_end(args);
   return false;
}

/**
 * Check that JSON element is an object that has only known keys ("comment" is accepted everywhere)
 */
static bool CheckKeys(json_t *object, const char *location, std::initializer_list<const char*> allowed, StringBuffer *error)
{
   if (!json_is_object(object))
      return SetError(error, location, L"JSON object expected");

   const char *key;
   json_t *value;
   json_object_foreach(object, key, value)
   {
      if (!strcmp(key, "comment"))
         continue;
      bool found = false;
      for(const char *a : allowed)
      {
         if (!strcmp(a, key))
         {
            found = true;
            break;
         }
      }
      if (!found)
         return SetError(error, location, L"unknown field \"%hs\"", key);
   }
   return true;
}

/**
 * Parse OID given as JSON string
 */
static bool ParseOid(json_t *value, const char *location, SNMP_ObjectId *oid, StringBuffer *error)
{
   if (!json_is_string(value))
      return SetError(error, location, L"OID in text form expected");

   const char *text = json_string_value(value);
   if (*text == '.')
      text++;
   bool valid = (*text != 0);
   for(const char *p = text; valid && (*p != 0); p++)
      valid = isdigit(static_cast<unsigned char>(*p)) || ((*p == '.') && (p != text) && (p[1] != '.') && (p[1] != 0));
   if (valid)
   {
      *oid = SNMP_ObjectId::parseA(text);
      valid = (oid->length() >= 2);
   }
   if (!valid)
      return SetError(error, location, L"invalid OID \"%hs\"", json_string_value(value));
   return true;
}

/**
 * Parse regular expression given as JSON string
 */
static bool ParseRegex(json_t *value, const char *location, Regex *regex, StringBuffer *error)
{
   if (!json_is_string(value))
      return SetError(error, location, L"regular expression expected");
   String expression(json_string_value(value), "utf8");
   StringBuffer details;
   if (!regex->compile(expression, false, &details))
      return SetError(error, location, L"%s", details.cstr());
   return true;
}

/**
 * Parse text element into given string. Returns false if element is present but is not a non-empty string.
 */
static bool ParseText(json_t *object, const char *tag, const char *location, bool mandatory, MutableString *text, StringBuffer *error)
{
   json_t *value = json_object_get(object, tag);
   if (value == nullptr)
      return mandatory ? SetError(error, location, L"field \"%hs\" is missing", tag) : true;
   if (!json_is_string(value) || (*json_string_value(value) == 0))
      return SetError(error, location, L"field \"%hs\" should be non-empty string", tag);
   *text = String(json_string_value(value), "utf8");
   return true;
}

/**
 * Parse string value source
 */
static bool ParseValueSource(json_t *json, const char *location, ValueSource *source, StringBuffer *error)
{
   if (!CheckKeys(json, location, { "oid", "sysDescr", "walk", "pick", "value", "sysObjectIdMap", "regex", "format", "map" }, error))
      return false;

   json_t *oid = json_object_get(json, "oid");
   json_t *sysDescr = json_object_get(json, "sysDescr");
   json_t *walk = json_object_get(json, "walk");
   json_t *literal = json_object_get(json, "value");
   json_t *oidMap = json_object_get(json, "sysObjectIdMap");
   int count = (oid != nullptr ? 1 : 0) + (sysDescr != nullptr ? 1 : 0) + (walk != nullptr ? 1 : 0) + (literal != nullptr ? 1 : 0) + (oidMap != nullptr ? 1 : 0);
   if (count != 1)
      return SetError(error, location, L"exactly one of \"oid\", \"sysDescr\", \"walk\", \"value\", \"sysObjectIdMap\" expected");

   json_t *regex = json_object_get(json, "regex");
   if (oid != nullptr)
   {
      source->type = ValueSourceType::OID;
      if (!ParseOid(oid, location, &source->oid, error))
         return false;
   }
   else if (sysDescr != nullptr)
   {
      source->type = ValueSourceType::OID;
      source->oid = SNMP_ObjectId({ 1, 3, 6, 1, 2, 1, 1, 1, 0 });
      if (regex != nullptr)
         return SetError(error, location, L"\"regex\" cannot be used together with \"sysDescr\" (\"sysDescr\" is the regular expression)");
      regex = sysDescr;
   }
   else if (walk != nullptr)
   {
      source->type = ValueSourceType::WALK;
      if (!ParseOid(walk, location, &source->oid, error))
         return false;
      const char *pick = json_object_get_string_utf8(json, "pick", "first-non-empty");
      if (!strncmp(pick, "index ", 6))
      {
         source->walkRow = strtol(&pick[6], nullptr, 10);
         if (source->walkRow < 1)
            return SetError(error, location, L"invalid row number in \"pick\"");
      }
      else if (strcmp(pick, "first-non-empty"))
      {
         return SetError(error, location, L"\"pick\" should be \"first-non-empty\" or \"index N\"");
      }
   }
   else if (literal != nullptr)
   {
      source->type = ValueSourceType::LITERAL;
      if (!json_is_string(literal) || (*json_string_value(literal) == 0))
         return SetError(error, location, L"\"value\" should be non-empty string");
      source->literal = String(json_string_value(literal), "utf8");
      if ((regex != nullptr) || (json_object_get(json, "format") != nullptr) || (json_object_get(json, "map") != nullptr))
         return SetError(error, location, L"\"regex\", \"format\" and \"map\" cannot be used with \"value\"");
   }
   else
   {
      source->type = ValueSourceType::SYS_OID_MAP;
      if (!json_is_object(oidMap) || (json_object_size(oidMap) == 0))
         return SetError(error, location, L"\"sysObjectIdMap\" should be non-empty object");
      const char *key;
      json_t *value;
      json_object_foreach(oidMap, key, value)
      {
         auto entry = new SysOidMapEntry();
         source->oidMap.add(entry);
         json_t *keyAsJson = json_string(key);
         bool success = ParseOid(keyAsJson, location, &entry->oid, error);
         json_decref(keyAsJson);
         if (!success)
            return false;
         if (!json_is_string(value) || (*json_string_value(value) == 0))
            return SetError(error, location, L"value for %hs in \"sysObjectIdMap\" should be non-empty string", key);
         entry->text = String(json_string_value(value), "utf8");
      }
      if ((regex != nullptr) || (json_object_get(json, "format") != nullptr) || (json_object_get(json, "map") != nullptr))
         return SetError(error, location, L"\"regex\", \"format\" and \"map\" cannot be used with \"sysObjectIdMap\"");
   }

   if ((regex != nullptr) && !ParseRegex(regex, location, &source->regex, error))
      return false;
   if (!ParseText(json, "format", location, false, &source->format, error))
      return false;

   json_t *map = json_object_get(json, "map");
   if (map != nullptr)
   {
      if (!json_is_object(map) || (json_object_size(map) == 0))
         return SetError(error, location, L"\"map\" should be non-empty object");
      const char *key;
      json_t *value;
      json_object_foreach(map, key, value)
      {
         if (!json_is_string(value))
            return SetError(error, location, L"value for \"%hs\" in \"map\" should be string", key);
         source->map.set(String(key, "utf8"), String(json_string_value(value), "utf8"));
      }
      source->hasMap = true;
   }
   return true;
}

/**
 * Parse list of value sources (single source or array of them)
 */
static bool ParseValueSourceList(json_t *object, const char *tag, const char *parentLocation, ValueSourceList *list, StringBuffer *error)
{
   json_t *json = json_object_get(object, tag);
   if (json == nullptr)
      return true;

   char location[256];
   if (json_is_array(json))
   {
      if (json_array_size(json) == 0)
      {
         snprintf(location, 256, "%s.%s", parentLocation, tag);
         return SetError(error, location, L"list of value sources is empty");
      }
      size_t i;
      json_t *element;
      json_array_foreach(json, i, element)
      {
         snprintf(location, 256, "%s.%s[%d]", parentLocation, tag, static_cast<int>(i));
         auto source = new ValueSource();
         list->add(source);
         if (!ParseValueSource(element, location, source, error))
            return false;
      }
      return true;
   }

   snprintf(location, 256, "%s.%s", parentLocation, tag);
   auto source = new ValueSource();
   list->add(source);
   return ParseValueSource(json, location, source, error);
}

/**
 * Parse numeric element
 */
static bool ParseNumber(json_t *object, const char *tag, const char *location, double *number, StringBuffer *error)
{
   json_t *value = json_object_get(object, tag);
   if (value == nullptr)
      return true;
   if (!json_is_number(value))
      return SetError(error, location, L"field \"%hs\" should be number", tag);
   *number = json_number_value(value);
   return true;
}

/**
 * Keys of numeric transformation
 */
#define TRANSFORM_KEYS "multiply", "divide", "offset", "precision", "convert", "skip", "range", "map"

/**
 * Parse numeric transformation from fields of given object
 */
static bool ParseTransform(json_t *json, const char *location, NumericTransform *transform, StringBuffer *error)
{
   if (!ParseNumber(json, "multiply", location, &transform->multiply, error) ||
       !ParseNumber(json, "divide", location, &transform->divide, error) ||
       !ParseNumber(json, "offset", location, &transform->offset, error))
      return false;
   if (transform->divide == 0)
      return SetError(error, location, L"\"divide\" cannot be 0");

   json_t *precision = json_object_get(json, "precision");
   if (precision != nullptr)
   {
      if (!json_is_integer(precision) || (json_integer_value(precision) < 0) || (json_integer_value(precision) > 9))
         return SetError(error, location, L"\"precision\" should be integer in range 0..9");
      transform->precision = static_cast<int>(json_integer_value(precision));
   }

   json_t *convert = json_object_get(json, "convert");
   if (convert != nullptr)
   {
      const char *name = json_is_string(convert) ? json_string_value(convert) : "";
      if (!strcmp(name, "f-to-c"))
         transform->conversion = UnitConversion::F_TO_C;
      else if (!strcmp(name, "k-to-c"))
         transform->conversion = UnitConversion::K_TO_C;
      else if (!strcmp(name, "mw-to-dbm"))
         transform->conversion = UnitConversion::MW_TO_DBM;
      else if (!strcmp(name, "dbm-to-mw"))
         transform->conversion = UnitConversion::DBM_TO_MW;
      else
         return SetError(error, location, L"\"convert\" should be one of \"f-to-c\", \"k-to-c\", \"mw-to-dbm\", \"dbm-to-mw\"");
   }

   json_t *skip = json_object_get(json, "skip");
   if (skip != nullptr)
   {
      if (!json_is_array(skip))
         return SetError(error, location, L"\"skip\" should be array of integers");
      size_t i;
      json_t *element;
      json_array_foreach(skip, i, element)
      {
         if (!json_is_integer(element))
            return SetError(error, location, L"\"skip\" should be array of integers");
         transform->skip.add(json_integer_value(element));
      }
   }

   json_t *range = json_object_get(json, "range");
   if (range != nullptr)
   {
      if (!json_is_array(range) || (json_array_size(range) != 2) || !json_is_number(json_array_get(range, 0)) || !json_is_number(json_array_get(range, 1)))
         return SetError(error, location, L"\"range\" should be array of two numbers (minimum and maximum of raw value)");
      transform->hasRange = true;
      transform->rangeMin = json_number_value(json_array_get(range, 0));
      transform->rangeMax = json_number_value(json_array_get(range, 1));
   }

   json_t *map = json_object_get(json, "map");
   if (map != nullptr)
   {
      if (!json_is_object(map) || (json_object_size(map) == 0))
         return SetError(error, location, L"\"map\" should be non-empty object");
      transform->map.setIgnoreCase(true);
      const char *key;
      json_t *value;
      json_object_foreach(map, key, value)
      {
         if (!json_is_number(value))
            return SetError(error, location, L"value for \"%hs\" in \"map\" should be number", key);
         if (!strcmp(key, "*"))
         {
            transform->hasMapDefault = true;
            transform->mapDefault = json_number_value(value);
         }
         else
         {
            wchar_t number[64];
            nx_swprintf(number, 64, L"%f", json_number_value(value));
            transform->map.set(String(key, "utf8"), number);
         }
      }
      transform->hasMap = true;
   }
   return true;
}

/**
 * Parse data type name
 */
static bool ParseDataType(const char *name, int *dataType)
{
   static const struct
   {
      const char *name;
      int dataType;
   } types[] =
   {
      { "int", DCI_DT_INT }, { "uint", DCI_DT_UINT }, { "int64", DCI_DT_INT64 }, { "uint64", DCI_DT_UINT64 },
      { "float", DCI_DT_FLOAT }, { "string", DCI_DT_STRING }, { "counter32", DCI_DT_COUNTER32 }, { "counter64", DCI_DT_COUNTER64 }
   };
   for(size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
   {
      if (!strcmp(types[i].name, name))
      {
         *dataType = types[i].dataType;
         return true;
      }
   }
   return false;
}

/**
 * Parse memory operand (OID as string, or object with OID and own scale)
 */
static bool ParseMemoryOperand(json_t *object, const char *tag, const char *location, MemoryOperand *operand, StringBuffer *error)
{
   json_t *json = json_object_get(object, tag);
   if (json == nullptr)
      return true;

   operand->defined = true;
   if (json_is_string(json))
      return ParseOid(json, location, &operand->oid, error);

   char operandLocation[256];
   snprintf(operandLocation, 256, "%s.%s", location, tag);
   if (!CheckKeys(json, operandLocation, { "oid", "multiply", "divide" }, error) ||
       !ParseOid(json_object_get(json, "oid"), operandLocation, &operand->oid, error) ||
       !ParseNumber(json, "multiply", operandLocation, &operand->multiply, error) ||
       !ParseNumber(json, "divide", operandLocation, &operand->divide, error))
      return false;
   if (operand->divide == 0)
      return SetError(error, operandLocation, L"\"divide\" cannot be 0");
   return true;
}

/**
 * Parse scalar metric definition
 */
static bool ParseScalarMetric(json_t *json, const char *location, ScalarMetric *metric, StringBuffer *error)
{
   if (!CheckKeys(json, location, { "name", "description", "type", "oid", "walk", "aggregate", "used", "free", "total", "units", "row", TRANSFORM_KEYS }, error) ||
       !ParseText(json, "name", location, true, &metric->name, error) ||
       !ParseText(json, "description", location, false, &metric->description, error))
      return false;

   const MetricClass *metricClass = FindScalarMetricClass(metric->name);
   json_t *type = json_object_get(json, "type");
   if (metricClass != nullptr)
   {
      metric->name = metricClass->name;   // Use canonical character case
      metric->dataType = metricClass->dataType;
      if (metric->description.isEmpty())
         metric->description = metricClass->description;
      if (type != nullptr)
         return SetError(error, location, L"\"type\" cannot be set for metric %s (it is always %hs)", metricClass->name,
            (metricClass->dataType == DCI_DT_FLOAT) ? "float" : "integer");
   }
   else
   {
      if (wcsncmp(metric->name, L"Vendor.", 7))
         return SetError(error, location, L"unknown metric \"%s\" (metrics that are not part of the vocabulary should have names starting with \"Vendor.\")", metric->name.cstr());
      if ((metric->name.length() < 8) || (metric->name.length() > 127))
         return SetError(error, location, L"invalid length of metric name \"%s\"", metric->name.cstr());
      for(const wchar_t *p = metric->name; *p != 0; p++)
         if (!iswalnum(*p) && (*p != L'.') && (*p != L'_') && (*p != L'-'))
            return SetError(error, location, L"invalid character in metric name \"%s\"", metric->name.cstr());
      if (metric->description.isEmpty())
         return SetError(error, location, L"\"description\" is mandatory for metric %s", metric->name.cstr());
      if ((type != nullptr) && (!json_is_string(type) || !ParseDataType(json_string_value(type), &metric->dataType)))
         return SetError(error, location, L"\"type\" should be one of \"int\", \"uint\", \"int64\", \"uint64\", \"float\", \"string\", \"counter32\", \"counter64\"");
   }

   if (!ParseTransform(json, location, &metric->transform, error))
      return false;

   json_t *oid = json_object_get(json, "oid");
   json_t *walk = json_object_get(json, "walk");
   bool memory = (json_object_get(json, "used") != nullptr) || (json_object_get(json, "free") != nullptr) || (json_object_get(json, "total") != nullptr);
   if ((oid != nullptr ? 1 : 0) + (walk != nullptr ? 1 : 0) + (memory ? 1 : 0) != 1)
      return SetError(error, location, L"exactly one of \"oid\", \"walk\", or pair of \"used\" / \"free\" / \"total\" expected");

   if (oid != nullptr)
   {
      metric->mode = ScalarMode::GET;
      if (!ParseOid(oid, location, &metric->oid, error))
         return false;
   }
   else if (walk != nullptr)
   {
      metric->mode = ScalarMode::AGGREGATE;
      if (!ParseOid(walk, location, &metric->oid, error))
         return false;
      const char *aggregate = json_object_get_string_utf8(json, "aggregate", "");
      if (!strcmp(aggregate, "avg"))
         metric->aggregation = ColumnAggregation::AVG;
      else if (!strcmp(aggregate, "max"))
         metric->aggregation = ColumnAggregation::MAX;
      else if (!strcmp(aggregate, "min"))
         metric->aggregation = ColumnAggregation::MIN;
      else if (!strcmp(aggregate, "sum"))
         metric->aggregation = ColumnAggregation::SUM;
      else
         return SetError(error, location, L"\"aggregate\" (one of \"avg\", \"max\", \"min\", \"sum\") is mandatory with \"walk\"");
      if (metric->dataType == DCI_DT_STRING)
         return SetError(error, location, L"string metric cannot be aggregated");
   }
   else
   {
      metric->mode = ScalarMode::MEMORY;
      if (!wcsicmp(metric->name, L"Device.Memory.Usage"))
         metric->memoryValue = MemoryValue::USAGE;
      else if (!wcsicmp(metric->name, L"Device.Memory.Used"))
         metric->memoryValue = MemoryValue::USED;
      else if (!wcsicmp(metric->name, L"Device.Memory.Total"))
         metric->memoryValue = MemoryValue::TOTAL;
      else
         return SetError(error, location, L"\"used\" / \"free\" / \"total\" can be used only for metrics Device.Memory.Usage, Device.Memory.Used and Device.Memory.Total");
      if (!ParseMemoryOperand(json, "used", location, &metric->used, error) ||
          !ParseMemoryOperand(json, "free", location, &metric->free, error) ||
          !ParseMemoryOperand(json, "total", location, &metric->total, error))
         return false;
      if ((metric->used.defined ? 1 : 0) + (metric->free.defined ? 1 : 0) + (metric->total.defined ? 1 : 0) < 2)
         return SetError(error, location, L"at least two of \"used\", \"free\", \"total\" are required");
      json_t *units = json_object_get(json, "units");
      if ((units != nullptr) && !ParseOid(units, location, &metric->unitsOid, error))
         return false;
   }

   if ((json_object_get(json, "aggregate") != nullptr) && (walk == nullptr))
      return SetError(error, location, L"\"aggregate\" can be used only with \"walk\"");
   if ((json_object_get(json, "units") != nullptr) && !memory)
      return SetError(error, location, L"\"units\" can be used only with \"used\" / \"free\" / \"total\"");

   json_t *row = json_object_get(json, "row");
   if (row != nullptr)
   {
      char rowLocation[256];
      snprintf(rowLocation, 256, "%s.row", location);
      if (walk != nullptr)
         return SetError(error, rowLocation, L"\"row\" cannot be used with \"walk\"");
      if (!CheckKeys(row, rowLocation, { "oid", "value", "regex" }, error) ||
          !ParseOid(json_object_get(row, "oid"), rowLocation, &metric->row.oid, error) ||
          !ParseText(row, "value", rowLocation, false, &metric->row.value, error))
         return false;
      json_t *regex = json_object_get(row, "regex");
      if ((regex != nullptr) == !metric->row.value.isEmpty())
         return SetError(error, rowLocation, L"exactly one of \"value\" and \"regex\" expected");
      if ((regex != nullptr) && !ParseRegex(regex, rowLocation, &metric->row.regex, error))
         return false;
      metric->row.defined = true;
   }
   return true;
}

/**
 * Parse sensor limit (number, OID of table column as string, or object with OID and own scale)
 */
static bool ParseSensorLimit(json_t *object, const char *tag, const char *location, SensorLimit *limit, StringBuffer *error)
{
   json_t *json = json_object_get(object, tag);
   if (json == nullptr)
      return true;

   limit->defined = true;
   if (json_is_number(json))
   {
      limit->constant = true;
      limit->value = json_number_value(json);
      return true;
   }
   if (json_is_string(json))
      return ParseOid(json, location, &limit->oid, error);

   char limitLocation[256];
   snprintf(limitLocation, 256, "%s.%s", location, tag);
   if (!CheckKeys(json, limitLocation, { "oid", "multiply", "divide" }, error) ||
       !ParseOid(json_object_get(json, "oid"), limitLocation, &limit->oid, error) ||
       !ParseNumber(json, "multiply", limitLocation, &limit->multiply, error) ||
       !ParseNumber(json, "divide", limitLocation, &limit->divide, error))
      return false;
   if (limit->divide == 0)
      return SetError(error, limitLocation, L"\"divide\" cannot be 0");
   limit->ownScale = true;
   return true;
}

/**
 * Parse sensor table definition
 */
static bool ParseSensorTable(json_t *json, const char *location, SensorTable *table, StringBuffer *error)
{
   if (!CheckKeys(json, location, { "class", "id", "oid", "description", "index", "where", "high", "low", "percentOf",
            "entitySensorScale", "entitySensorPrecision", TRANSFORM_KEYS }, error))
      return false;

   MutableString className;
   if (!ParseText(json, "class", location, true, &className, error))
      return false;
   table->sensorClass = FindSensorClass(className);
   if (table->sensorClass == nullptr)
      return SetError(error, location, L"unknown sensor class \"%s\"", className.cstr());

   if (!ParseText(json, "id", location, false, &table->id, error))
      return false;
   if (table->id.length() > 16)
      return SetError(error, location, L"\"id\" is longer than 16 characters");
   for(const wchar_t *p = table->id; *p != 0; p++)
      if (!((*p >= L'a') && (*p <= L'z')) && !iswdigit(*p) && (*p != L'-'))
         return SetError(error, location, L"\"id\" can contain only lowercase letters, digits and hyphen");
   if (!table->id.isEmpty() && iswdigit(table->id.cstr()[0]))
      return SetError(error, location, L"\"id\" cannot start with digit");

   json_t *oid = json_object_get(json, "oid");
   if (oid == nullptr)
      return SetError(error, location, L"field \"oid\" is missing");
   if (!ParseOid(oid, location, &table->oid, error) || !ParseTransform(json, location, &table->transform, error))
      return false;
   if (!wcscmp(table->sensorClass->name, L"State") && !table->transform.hasMap)
      return SetError(error, location, L"\"map\" is mandatory for sensors of class State (raw value to 0 = ok, 1 = warning, 2 = critical, 3 = unknown)");

   static const char *columns[] = { "percentOf", "entitySensorScale", "entitySensorPrecision" };
   SNMP_ObjectId *columnOids[] = { &table->percentOf, &table->scaleOid, &table->precisionOid };
   for(int i = 0; i < 3; i++)
   {
      json_t *column = json_object_get(json, columns[i]);
      if ((column != nullptr) && !ParseOid(column, location, columnOids[i], error))
         return false;
   }

   char elementLocation[256];
   json_t *description = json_object_get(json, "description");
   size_t descriptionCount = json_is_array(description) ? json_array_size(description) : ((description != nullptr) ? 1 : 0);
   for(size_t i = 0; i < descriptionCount; i++)
   {
      json_t *element = json_is_array(description) ? json_array_get(description, i) : description;
      if (json_is_array(description))
         snprintf(elementLocation, 256, "%s.description[%d]", location, static_cast<int>(i));
      else
         snprintf(elementLocation, 256, "%s.description", location);
      if (!CheckKeys(element, elementLocation, { "oid", "value", "regex", "format", "map", "indexLength" }, error))
         return false;

      auto source = new SensorDescription();
      table->descriptions.add(source);
      json_t *indexLength = json_object_get(element, "indexLength");
      if (indexLength != nullptr)
      {
         if (!json_is_integer(indexLength) || (json_integer_value(indexLength) < 1) || (json_integer_value(indexLength) > 64))
            return SetError(error, elementLocation, L"\"indexLength\" should be positive integer");
         source->indexLength = static_cast<int>(json_integer_value(indexLength));
      }
      json_t *definition = json_copy(element);
      json_object_del(definition, "indexLength");
      bool success = ParseValueSource(definition, elementLocation, source, error);
      json_decref(definition);
      if (!success)
         return false;
   }

   json_t *index = json_object_get(json, "index");
   if (index != nullptr)
   {
      snprintf(elementLocation, 256, "%s.index", location);
      if (!ParseRegex(index, elementLocation, &table->indexFilter, error))
         return false;
   }

   json_t *where = json_object_get(json, "where");
   if (where != nullptr)
   {
      if (!json_is_array(where))
         return SetError(error, location, L"\"where\" should be array of objects");
      size_t i;
      json_t *element;
      json_array_foreach(where, i, element)
      {
         snprintf(elementLocation, 256, "%s.where[%d]", location, static_cast<int>(i));
         auto filter = new RowFilter();
         table->filters.add(filter);
         if (!CheckKeys(element, elementLocation, { "oid", "values", "regex", "not", "indexLength" }, error) ||
             !ParseOid(json_object_get(element, "oid"), elementLocation, &filter->oid, error))
            return false;
         filter->negate = json_object_get_boolean(element, "not", false);
         filter->indexLength = json_object_get_int32(element, "indexLength", 0);
         if (filter->indexLength < 0)
            return SetError(error, elementLocation, L"\"indexLength\" should be positive integer");
         json_t *values = json_object_get(element, "values");
         json_t *regex = json_object_get(element, "regex");
         if ((values != nullptr) == (regex != nullptr))
            return SetError(error, elementLocation, L"exactly one of \"values\" and \"regex\" expected");
         if (regex != nullptr)
         {
            if (!ParseRegex(regex, elementLocation, &filter->regex, error))
               return false;
         }
         else
         {
            if (!json_is_array(values) || (json_array_size(values) == 0))
               return SetError(error, elementLocation, L"\"values\" should be non-empty array of strings or integers");
            size_t j;
            json_t *v;
            json_array_foreach(values, j, v)
            {
               if (json_is_string(v))
               {
                  filter->values.add(String(json_string_value(v), "utf8"));
               }
               else if (json_is_integer(v))
               {
                  wchar_t number[32];
                  filter->values.add(IntegerToString(static_cast<int64_t>(json_integer_value(v)), number));
               }
               else
               {
                  return SetError(error, elementLocation, L"\"values\" should be non-empty array of strings or integers");
               }
            }
         }
      }
   }

   return ParseSensorLimit(json, "high", location, &table->high, error) && ParseSensorLimit(json, "low", location, &table->low, error);
}

/**
 * Parse interface rule
 */
static bool ParseInterfaceRule(json_t *json, const char *location, bool physical, InterfaceRule *rule, StringBuffer *error)
{
   if (physical ? !CheckKeys(json, location, { "ifType", "name", "chassis", "module", "pic", "port" }, error) : !CheckKeys(json, location, { "ifType", "name" }, error))
      return false;

   json_t *ifType = json_object_get(json, "ifType");
   if (ifType != nullptr)
   {
      if (!json_is_array(ifType) || (json_array_size(ifType) == 0))
         return SetError(error, location, L"\"ifType\" should be non-empty array of integers");
      size_t i;
      json_t *element;
      json_array_foreach(ifType, i, element)
      {
         if (!json_is_integer(element))
            return SetError(error, location, L"\"ifType\" should be non-empty array of integers");
         rule->ifTypes.add(static_cast<uint32_t>(json_integer_value(element)));
      }
   }

   json_t *name = json_object_get(json, "name");
   if ((name != nullptr) && !ParseRegex(name, location, &rule->name, error))
      return false;
   if ((name == nullptr) && (ifType == nullptr))
      return SetError(error, location, L"at least one of \"ifType\" and \"name\" is required");

   static const char *groups[] = { "chassis", "module", "pic", "port" };
   int *groupNumbers[] = { &rule->chassisGroup, &rule->moduleGroup, &rule->picGroup, &rule->portGroup };
   for(int i = 0; i < 4; i++)
   {
      json_t *group = json_object_get(json, groups[i]);
      if (group == nullptr)
         continue;
      if (!json_is_integer(group) || (json_integer_value(group) < 1) || (json_integer_value(group) > 9))
         return SetError(error, location, L"\"%hs\" should be number of capture group (1..9) in \"name\"", groups[i]);
      if (name == nullptr)
         return SetError(error, location, L"\"%hs\" requires \"name\" with capture groups", groups[i]);
      *groupNumbers[i] = static_cast<int>(json_integer_value(group));
   }
   return true;
}

/**
 * Parse match block
 */
static bool ParseMatchBlock(json_t *json, const char *location, MatchBlock *block, StringBuffer *error)
{
   if (!CheckKeys(json, location, { "sysObjectId", "exact", "sysDescr", "probe" }, error))
      return false;

   json_t *sysObjectId = json_object_get(json, "sysObjectId");
   if (json_is_string(sysObjectId))
   {
      auto oid = new SNMP_ObjectId();
      block->sysObjectIds.add(oid);
      if (!ParseOid(sysObjectId, location, oid, error))
         return false;
   }
   else if (json_is_array(sysObjectId) && (json_array_size(sysObjectId) > 0))
   {
      size_t i;
      json_t *element;
      json_array_foreach(sysObjectId, i, element)
      {
         auto oid = new SNMP_ObjectId();
         block->sysObjectIds.add(oid);
         if (!ParseOid(element, location, oid, error))
            return false;
      }
   }
   else if (sysObjectId != nullptr)
   {
      return SetError(error, location, L"\"sysObjectId\" should be OID prefix or non-empty array of OID prefixes");
   }

   json_t *exact = json_object_get(json, "exact");
   if (exact != nullptr)
   {
      if (!json_is_boolean(exact))
         return SetError(error, location, L"\"exact\" should be true or false");
      block->exact = json_is_true(exact);
   }

   json_t *sysDescr = json_object_get(json, "sysDescr");
   if ((sysDescr != nullptr) && !ParseRegex(sysDescr, location, &block->sysDescr, error))
      return false;

   json_t *probes = json_object_get(json, "probe");
   if (probes != nullptr)
   {
      if (!json_is_array(probes) || (json_array_size(probes) == 0))
         return SetError(error, location, L"\"probe\" should be non-empty array");
      size_t i;
      json_t *element;
      json_array_foreach(probes, i, element)
      {
         char probeLocation[256];
         snprintf(probeLocation, 256, "%s.probe[%d]", location, static_cast<int>(i));
         auto probe = new MatchProbe();
         probe->subtree = false;
         block->probes.add(probe);
         if (json_is_string(element))
         {
            if (!ParseOid(element, probeLocation, &probe->oid, error))
               return false;
            continue;
         }
         if (!CheckKeys(element, probeLocation, { "oid", "subtree", "regex" }, error))
            return false;
         json_t *oid = json_object_get(element, "oid");
         json_t *subtree = json_object_get(element, "subtree");
         if ((oid != nullptr) == (subtree != nullptr))
            return SetError(error, probeLocation, L"exactly one of \"oid\" and \"subtree\" expected");
         probe->subtree = (subtree != nullptr);
         if (!ParseOid(probe->subtree ? subtree : oid, probeLocation, &probe->oid, error))
            return false;
         json_t *regex = json_object_get(element, "regex");
         if ((regex != nullptr) && !ParseRegex(regex, probeLocation, &probe->regex, error))
            return false;
      }
   }

   for(int i = 0; i < block->sysObjectIds.size(); i++)
   {
      const SNMP_ObjectId *oid = block->sysObjectIds.get(i);
      if (oid->startsWith({ 0, 0 }))
         return SetError(error, location, L"to match devices without valid SNMP object ID omit \"sysObjectId\" and use \"sysDescr\" or \"probe\"");
      if (IsSharedObjectId(*oid))
         block->shared = true;
   }
   if (block->sysObjectIds.isEmpty())
   {
      block->shared = true;
      if (!block->sysDescr.isDefined() && block->probes.isEmpty())
         return SetError(error, location, L"block without \"sysObjectId\" (for devices that do not report valid SNMP object ID) requires \"sysDescr\" or \"probe\"");
   }
   else if (block->shared && !block->sysDescr.isDefined() && block->probes.isEmpty())
   {
      return SetError(error, location, L"SNMP object ID outside of vendor's own enterprise subtree (NET-SNMP, UCD-SNMP, Microsoft, non-enterprise) requires \"sysDescr\" or \"probe\"");
   }
   return true;
}

/**
 * Constructor
 */
DeviceProfile::DeviceProfile() : m_match(0, 4, Ownership::True), m_productName(0, 4, Ownership::True), m_productCode(0, 4, Ownership::True),
   m_productVersion(0, 4, Ownership::True), m_serialNumber(0, 4, Ownership::True), m_firmwareVersion(0, 4, Ownership::True),
   m_physicalPortRules(0, 4, Ownership::True), m_ignoredInterfaceRules(0, 4, Ownership::True), m_metrics(0, 16, Ownership::True),
   m_sensors(0, 16, Ownership::True)
{
}

/**
 * Create profile from JSON definition. Returns nullptr and sets error message if definition is not valid.
 */
DeviceProfile *DeviceProfile::createFromJson(json_t *json, const FragmentProvider& fragmentProvider, StringBuffer *error)
{
   auto profile = new DeviceProfile();
   if (!profile->parse(json, fragmentProvider, error))
      delete_and_null(profile);
   return profile;
}

/**
 * Parse "metrics" and "sensors" of profile or shared fragment
 */
bool DeviceProfile::parseMetricDefinitions(json_t *json, const char *location, StringBuffer *error)
{
   char elementLocation[256];
   size_t i;
   json_t *element;

   json_t *metrics = json_object_get(json, "metrics");
   if (metrics != nullptr)
   {
      if (!json_is_array(metrics))
      {
         snprintf(elementLocation, 256, "%smetrics", location);
         return SetError(error, elementLocation, L"array expected");
      }
      json_array_foreach(metrics, i, element)
      {
         snprintf(elementLocation, 256, "%smetrics[%d]", location, static_cast<int>(i));
         auto metric = new ScalarMetric();
         m_metrics.add(metric);
         if (!ParseScalarMetric(element, elementLocation, metric, error))
            return false;
      }
   }

   json_t *sensors = json_object_get(json, "sensors");
   if (sensors != nullptr)
   {
      if (!json_is_array(sensors))
      {
         snprintf(elementLocation, 256, "%ssensors", location);
         return SetError(error, elementLocation, L"array expected");
      }
      json_array_foreach(sensors, i, element)
      {
         snprintf(elementLocation, 256, "%ssensors[%d]", location, static_cast<int>(i));
         auto table = new SensorTable();
         if (!ParseSensorTable(element, elementLocation, table, error))
         {
            delete table;
            return false;
         }
         for(int j = 0; j < m_sensors.size(); j++)
         {
            const SensorTable *other = m_sensors.get(j);
            if ((other->sensorClass == table->sensorClass) && !wcscmp(other->id, table->id))
            {
               SetError(error, elementLocation, table->id.isEmpty() ?
                  L"another sensor table of class %s without \"id\" already exists (set different \"id\" for each table of same class)" :
                  L"another sensor table of class %s with same \"id\" already exists", table->sensorClass->name);
               delete table;
               return false;
            }
         }
         m_sensors.add(table);
      }
   }
   return true;
}

/**
 * Parse profile
 */
bool DeviceProfile::parse(json_t *json, const FragmentProvider& fragmentProvider, StringBuffer *error)
{
   if (!CheckKeys(json, "profile", { "name", "vendor", "class", "description", "include", "match", "hardware", "firmware", "interfaces", "metrics", "sensors" }, error) ||
       !ParseText(json, "name", "profile", true, &m_name, error))
      return false;

   if (m_name.length() > 32)
      return SetError(error, "name", L"driver name is longer than 32 characters");
   for(const wchar_t *p = m_name; *p != 0; p++)
      if (!((*p >= L'A') && (*p <= L'Z')) && !((*p >= L'0') && (*p <= L'9')) && (*p != L'-'))
         return SetError(error, "name", L"driver name can contain only uppercase Latin letters, digits and hyphen");

   if (!ParseText(json, "vendor", "profile", true, &m_vendor, error) ||
       !ParseText(json, "class", "profile", true, &m_deviceClass, error) ||
       !ParseText(json, "description", "profile", false, &m_description, error))
      return false;
   if (m_vendor.length() > 127)
      return SetError(error, "vendor", L"vendor name is longer than 127 characters");

   bool validClass = false;
   const char *deviceClass = json_object_get_string_utf8(json, "class", "");
   for(size_t i = 0; (i < sizeof(s_deviceClasses) / sizeof(const char*)) && !validClass; i++)
      validClass = !strcmp(deviceClass, s_deviceClasses[i]);
   if (!validClass)
      return SetError(error, "class", L"unknown device class \"%hs\"", deviceClass);

   // Match blocks
   char location[256];
   json_t *match = json_object_get(json, "match");
   if (json_is_object(match))
   {
      auto block = new MatchBlock();
      m_match.add(block);
      if (!ParseMatchBlock(match, "match", block, error))
         return false;
   }
   else if (json_is_array(match) && (json_array_size(match) > 0))
   {
      size_t i;
      json_t *element;
      json_array_foreach(match, i, element)
      {
         snprintf(location, 256, "match[%d]", static_cast<int>(i));
         auto block = new MatchBlock();
         m_match.add(block);
         if (!ParseMatchBlock(element, location, block, error))
            return false;
      }
   }
   else
   {
      return SetError(error, "match", L"match block or non-empty array of match blocks expected");
   }

   // Hardware information
   json_t *hardware = json_object_get(json, "hardware");
   if (hardware != nullptr)
   {
      if (!CheckKeys(hardware, "hardware", { "productName", "productCode", "productVersion", "serialNumber" }, error) ||
          !ParseValueSourceList(hardware, "productName", "hardware", &m_productName, error) ||
          !ParseValueSourceList(hardware, "productCode", "hardware", &m_productCode, error) ||
          !ParseValueSourceList(hardware, "productVersion", "hardware", &m_productVersion, error) ||
          !ParseValueSourceList(hardware, "serialNumber", "hardware", &m_serialNumber, error))
         return false;
   }

   // Firmware information
   json_t *firmware = json_object_get(json, "firmware");
   if (firmware != nullptr)
   {
      if (!CheckKeys(firmware, "firmware", { "version", "name", "platform" }, error) ||
          !ParseValueSourceList(firmware, "version", "firmware", &m_firmwareVersion, error) ||
          !ParseText(firmware, "name", "firmware", false, &m_firmwareName, error) ||
          !ParseText(firmware, "platform", "firmware", false, &m_firmwarePlatform, error))
         return false;
      if (m_firmwareVersion.isEmpty())
         return SetError(error, "firmware", L"field \"version\" is missing");
      if (m_firmwareName.length() > 63)
         return SetError(error, "firmware.name", L"firmware name is longer than 63 characters");
      if (!m_firmwarePlatform.isEmpty())
      {
         const FirmwarePlatform *platform = FindFirmwarePlatform(m_firmwarePlatform);
         if (platform == nullptr)
            return SetError(error, "firmware.platform", L"firmware platform \"%s\" is not registered (omit \"platform\" if there is no suitable one)", m_firmwarePlatform.cstr());
         if ((platform->scheme != FirmwareVersionScheme::INTDOT) && (platform->scheme != FirmwareVersionScheme::EXACT))
            return SetError(error, "firmware.platform", L"version scheme of firmware platform \"%s\" is not supported by profiles", m_firmwarePlatform.cstr());
      }
   }

   // Interface rules
   json_t *interfaces = json_object_get(json, "interfaces");
   if (interfaces != nullptr)
   {
      if (!CheckKeys(interfaces, "interfaces", { "physical", "ignore" }, error))
         return false;
      static const char *tags[] = { "physical", "ignore" };
      ObjectArray<InterfaceRule> *lists[] = { &m_physicalPortRules, &m_ignoredInterfaceRules };
      for(int n = 0; n < 2; n++)
      {
         json_t *rules = json_object_get(interfaces, tags[n]);
         if (rules == nullptr)
            continue;
         snprintf(location, 256, "interfaces.%s", tags[n]);
         if (!json_is_array(rules))
            return SetError(error, location, L"array of rules expected");
         size_t i;
         json_t *element;
         json_array_foreach(rules, i, element)
         {
            snprintf(location, 256, "interfaces.%s[%d]", tags[n], static_cast<int>(i));
            auto rule = new InterfaceRule();
            lists[n]->add(rule);
            if (!ParseInterfaceRule(element, location, n == 0, rule, error))
               return false;
         }
      }
   }

   // Own metrics take precedence over metrics from shared fragments
   if (!parseMetricDefinitions(json, "", error))
      return false;

   json_t *include = json_object_get(json, "include");
   if (include != nullptr)
   {
      if (!json_is_array(include))
         return SetError(error, "include", L"array of fragment names expected");
      size_t i;
      json_t *element;
      json_array_foreach(include, i, element)
      {
         if (!json_is_string(element))
            return SetError(error, "include", L"array of fragment names expected");
         const char *name = json_string_value(element);
         json_t *fragment = fragmentProvider(name);
         if (fragment == nullptr)
            return SetError(error, "include", L"shared fragment \"%hs\" not found or not valid", name);
         snprintf(location, 256, "include/%s.json: ", name);
         if (!CheckKeys(fragment, location, { "description", "metrics", "sensors" }, error) || !parseMetricDefinitions(fragment, location, error))
            return false;
      }
   }
   return true;
}

/**
 * Get priority of this profile for device with given SNMP object ID (0 if profile is not for such device)
 */
int DeviceProfile::getPriority(const SNMP_ObjectId& oid) const
{
   int priority = 0;
   for(int i = 0; i < m_match.size(); i++)
   {
      int p = m_match.get(i)->getPriority(oid);
      if (p > priority)
         priority = p;
   }
   return priority;
}

/**
 * Check if profile has match block that accepts device by SNMP object ID only
 */
bool DeviceProfile::isUnconditional() const
{
   for(int i = 0; i < m_match.size(); i++)
   {
      const MatchBlock *block = m_match.get(i);
      if (!block->sysDescr.isDefined() && block->probes.isEmpty())
         return true;
   }
   return false;
}

/**
 * Read all JSON files from given directory (in order of names). Files that cannot be parsed are reported and skipped.
 */
static void ReadJsonFiles(const wchar_t *directory, StringList *names, ObjectArray<json_t> *documents, int *errorCount)
{
   DIRHANDLEW *dir = OpenDirW(directory);
   if (dir == nullptr)
      return;

   StringList files;
   DIRENTRYW *e;
   while((e = ReadDirW(dir)) != nullptr)
   {
      if (MatchStringW(L"*.json", e->d_name, false))
         files.add(e->d_name);
   }
   CloseDirW(dir);
   files.sort();

   for(int i = 0; i < files.size(); i++)
   {
      StringBuffer path(directory);
      path.append(FS_PATH_SEPARATOR);
      path.append(files.get(i));

      char *content = LoadFileAsUTF8String(path);
      bool readable = (content != nullptr);
      json_error_t jsonError;
      json_t *json = readable ? json_loads(content, 0, &jsonError) : nullptr;
      MemFree(content);
      if (json == nullptr)
      {
         if (readable)
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profile file %s ignored (JSON syntax error at line %d column %d: %hs)", path.cstr(), jsonError.line, jsonError.column, jsonError.text);
         else
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profile file %s ignored (cannot read file)", path.cstr());
         (*errorCount)++;
         continue;
      }
      names->add(files.get(i));
      documents->add(json);
   }
}

/**
 * Compare profiles for ordering: profiles that always check the device (system description or probes in every match block)
 * go first, so with equal priorities they are tried before profiles that accept device by SNMP object ID only.
 */
static int CompareProfiles(const DeviceProfile **p1, const DeviceProfile **p2)
{
   int u1 = (*p1)->isUnconditional() ? 1 : 0, u2 = (*p2)->isUnconditional() ? 1 : 0;
   return (u1 != u2) ? u1 - u2 : wcscmp((*p1)->getName(), (*p2)->getName());
}

/**
 * Load device profiles from given directory. Shared fragments are read from subdirectory "include".
 * Profiles from files named custom-*.json replace profiles with same name from other files. Invalid
 * files and profiles are written to log and counted.
 */
void LoadDeviceProfiles(const wchar_t *directory, ObjectArray<DeviceProfile> *profiles, int *errorCount)
{
   *errorCount = 0;

   // Shared fragments
   StringBuffer includeDirectory(directory);
   includeDirectory.append(FS_PATH_SEPARATOR);
   includeDirectory.append(L"include");
   StringList fragmentNames;
   ObjectArray<json_t> fragments(0, 16, Ownership::False);
   ReadJsonFiles(includeDirectory, &fragmentNames, &fragments, errorCount);
   FragmentProvider fragmentProvider =
      [&fragmentNames, &fragments] (const char *name) -> json_t*
      {
         StringBuffer fileName;
         fileName.appendUtf8String(name);
         fileName.append(L".json");
         int index = fragmentNames.indexOf(fileName);
         return (index != -1) ? fragments.get(index) : nullptr;
      };

   StringList fileNames;
   ObjectArray<json_t> documents(0, 64, Ownership::False);
   ReadJsonFiles(directory, &fileNames, &documents, errorCount);

   // Custom files are processed after all other files
   for(int pass = 0; pass < 2; pass++)
   {
      for(int i = 0; i < documents.size(); i++)
      {
         const wchar_t *fileName = fileNames.get(i);
         bool custom = !wcsnicmp(fileName, L"custom-", 7);
         if (custom != (pass == 1))
            continue;

         json_t *document = documents.get(i);
         json_t *list = json_object_get(document, "profiles");
         if ((list != nullptr) && (!json_is_array(list) || (json_object_size(document) != (json_object_get(document, "comment") != nullptr ? 2 : 1))))
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profile file %s ignored (file with several profiles should contain only array \"profiles\")", fileName);
            (*errorCount)++;
            continue;
         }

         size_t count = (list != nullptr) ? json_array_size(list) : 1;
         for(size_t j = 0; j < count; j++)
         {
            json_t *definition = (list != nullptr) ? json_array_get(list, j) : document;
            StringBuffer error;
            DeviceProfile *profile = DeviceProfile::createFromJson(definition, fragmentProvider, &error);
            if (profile == nullptr)
            {
               String name(json_object_get_string_utf8(definition, "name", "?"), "utf8");
               nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profile %s in file %s ignored (%s)", name.cstr(), fileName, error.cstr());
               (*errorCount)++;
               continue;
            }

            int existing = -1;
            for(int k = 0; (k < profiles->size()) && (existing == -1); k++)
               if (!wcscmp(profiles->get(k)->getName(), profile->getName()))
                  existing = k;
            if (existing != -1)
            {
               if (!custom)
               {
                  nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profile %s in file %s ignored (profile with this name is already defined)", profile->getName(), fileName);
                  (*errorCount)++;
                  delete profile;
                  continue;
               }
               nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"Device profile %s replaced by definition from file %s", profile->getName(), fileName);
               profiles->remove(existing);
            }
            profiles->add(profile);
         }
      }
   }

   for(int i = 0; i < documents.size(); i++)
      json_decref(documents.get(i));
   for(int i = 0; i < fragments.size(); i++)
      json_decref(fragments.get(i));

   profiles->sort(CompareProfiles);

   // Report profiles that claim same SNMP object ID without further checks: only one of them can be selected
   StringMap claims;
   for(int i = 0; i < profiles->size(); i++)
   {
      const DeviceProfile *profile = profiles->get(i);
      const ObjectArray<MatchBlock>& blocks = profile->getMatchBlocks();
      for(int j = 0; j < blocks.size(); j++)
      {
         const MatchBlock *block = blocks.get(j);
         if (block->sysDescr.isDefined() || !block->probes.isEmpty())
            continue;
         for(int k = 0; k < block->sysObjectIds.size(); k++)
         {
            StringBuffer key = block->sysObjectIds.get(k)->toString();
            if (block->exact)
               key.append(L"=");
            const wchar_t *owner = claims.get(key);
            if ((owner != nullptr) && wcscmp(owner, profile->getName()))
            {
               nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Device profiles %s and %s both claim SNMP object ID %s without checking system description or probing (%s will never be selected for it)",
                  owner, profile->getName(), block->sysObjectIds.get(k)->toString().cstr(), profile->getName());
               (*errorCount)++;
            }
            else if (owner == nullptr)
            {
               claims.set(key, profile->getName());
            }
         }
      }
   }
}
