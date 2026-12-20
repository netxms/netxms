/*
** NetXMS - Network Management System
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
** File: names.cpp
**
**/

#include "libnxbacnet.h"

/**
 * Object type names and abbreviations
 */
struct ObjectTypeName
{
   uint16_t type;
   const TCHAR *name;
   const TCHAR *abbreviation;
};
static ObjectTypeName s_objectTypes[] =
{
   { 0, _T("analog-input"), _T("AI") },
   { 1, _T("analog-output"), _T("AO") },
   { 2, _T("analog-value"), _T("AV") },
   { 3, _T("binary-input"), _T("BI") },
   { 4, _T("binary-output"), _T("BO") },
   { 5, _T("binary-value"), _T("BV") },
   { 6, _T("calendar"), _T("CAL") },
   { 7, _T("command"), _T("CMD") },
   { 8, _T("device"), _T("DEV") },
   { 9, _T("event-enrollment"), _T("EE") },
   { 10, _T("file"), _T("FILE") },
   { 11, _T("group"), _T("GRP") },
   { 12, _T("loop"), _T("LOOP") },
   { 13, _T("multi-state-input"), _T("MSI") },
   { 14, _T("multi-state-output"), _T("MSO") },
   { 15, _T("notification-class"), _T("NC") },
   { 16, _T("program"), _T("PRG") },
   { 17, _T("schedule"), _T("SCHED") },
   { 18, _T("averaging"), _T("AVG") },
   { 19, _T("multi-state-value"), _T("MSV") },
   { 20, _T("trend-log"), _T("TL") },
   { 21, _T("life-safety-point"), _T("LSP") },
   { 22, _T("life-safety-zone"), _T("LSZ") },
   { 23, _T("accumulator"), _T("ACC") },
   { 24, _T("pulse-converter"), _T("PC") },
   { 25, _T("event-log"), _T("ELOG") },
   { 26, _T("global-group"), _T("GG") },
   { 27, _T("trend-log-multiple"), _T("TLM") },
   { 28, _T("load-control"), _T("LC") },
   { 29, _T("structured-view"), _T("SV") },
   { 30, _T("access-door"), _T("AD") },
   { 31, _T("timer"), _T("TMR") },
   { 32, _T("access-credential"), _T("ACR") },
   { 33, _T("access-point"), _T("AP") },
   { 34, _T("access-rights"), _T("AR") },
   { 35, _T("access-user"), _T("AU") },
   { 36, _T("access-zone"), _T("AZ") },
   { 37, _T("credential-data-input"), _T("CDI") },
   { 39, _T("bitstring-value"), _T("BSV") },
   { 40, _T("characterstring-value"), _T("CSV") },
   { 41, _T("date-pattern-value"), _T("DPV") },
   { 42, _T("date-value"), _T("DV") },
   { 43, _T("datetime-pattern-value"), _T("DTPV") },
   { 44, _T("datetime-value"), _T("DTV") },
   { 45, _T("integer-value"), _T("IV") },
   { 46, _T("large-analog-value"), _T("LAV") },
   { 47, _T("octetstring-value"), _T("OSV") },
   { 48, _T("positive-integer-value"), _T("PIV") },
   { 49, _T("time-pattern-value"), _T("TPV") },
   { 50, _T("time-value"), _T("TV") },
   { 51, _T("notification-forwarder"), _T("NF") },
   { 52, _T("alert-enrollment"), _T("AE") },
   { 53, _T("channel"), _T("CH") },
   { 54, _T("lighting-output"), _T("LO") },
   { 55, _T("binary-lighting-output"), _T("BLO") },
   { 56, _T("network-port"), _T("NP") },
   { 57, _T("elevator-group"), _T("EG") },
   { 58, _T("escalator"), _T("ESC") },
   { 59, _T("lift"), _T("LIFT") },
   { 60, _T("staging"), _T("STG") },
   { 0, nullptr, nullptr }
};

/**
 * Property identifier names
 */
static CodeLookupElement s_propertyNames[] =
{
   { 0, _T("acked-transitions") },
   { 1, _T("ack-required") },
   { 4, _T("active-text") },
   { 11, _T("apdu-timeout") },
   { 12, _T("application-software-version") },
   { 17, _T("notification-class") },
   { 22, _T("cov-increment") },
   { 25, _T("deadband") },
   { 28, _T("description") },
   { 30, _T("device-address-binding") },
   { 31, _T("device-type") },
   { 35, _T("event-enable") },
   { 36, _T("event-state") },
   { 44, _T("firmware-revision") },
   { 45, _T("high-limit") },
   { 46, _T("inactive-text") },
   { 52, _T("limit-enable") },
   { 56, _T("local-date") },
   { 57, _T("local-time") },
   { 58, _T("location") },
   { 59, _T("low-limit") },
   { 62, _T("max-apdu-length-accepted") },
   { 65, _T("max-pres-value") },
   { 69, _T("min-pres-value") },
   { 70, _T("model-name") },
   { 73, _T("number-of-apdu-retries") },
   { 74, _T("number-of-states") },
   { 75, _T("object-identifier") },
   { 76, _T("object-list") },
   { 77, _T("object-name") },
   { 79, _T("object-type") },
   { 81, _T("out-of-service") },
   { 84, _T("polarity") },
   { 85, _T("present-value") },
   { 87, _T("priority-array") },
   { 98, _T("protocol-version") },
   { 103, _T("reliability") },
   { 104, _T("relinquish-default") },
   { 106, _T("resolution") },
   { 107, _T("segmentation-supported") },
   { 110, _T("state-text") },
   { 111, _T("status-flags") },
   { 112, _T("system-status") },
   { 113, _T("time-delay") },
   { 117, _T("units") },
   { 119, _T("utc-offset") },
   { 120, _T("vendor-identifier") },
   { 121, _T("vendor-name") },
   { 131, _T("log-buffer") },
   { 139, _T("protocol-revision") },
   { 141, _T("record-count") },
   { 155, _T("database-revision") },
   { 167, _T("max-segments-accepted") },
   { 196, _T("last-restart-reason") },
   { 203, _T("time-of-device-restart") },
   { 371, _T("property-list") },
   { 372, _T("serial-number") },
   { 0, nullptr }
};

/**
 * Error class names
 */
static CodeLookupElement s_errorClassNames[] =
{
   { 0, _T("device") },
   { 1, _T("object") },
   { 2, _T("property") },
   { 3, _T("resources") },
   { 4, _T("security") },
   { 5, _T("services") },
   { 6, _T("vt") },
   { 7, _T("communication") },
   { 0, nullptr }
};

/**
 * Error code names
 */
static CodeLookupElement s_errorCodeNames[] =
{
   { 0, _T("other") },
   { 2, _T("configuration-in-progress") },
   { 3, _T("device-busy") },
   { 9, _T("invalid-data-type") },
   { 16, _T("missing-required-parameter") },
   { 25, _T("operational-problem") },
   { 27, _T("read-access-denied") },
   { 29, _T("service-request-denied") },
   { 30, _T("timeout") },
   { 31, _T("unknown-object") },
   { 32, _T("unknown-property") },
   { 36, _T("unsupported-object-type") },
   { 37, _T("value-out-of-range") },
   { 41, _T("character-set-not-supported") },
   { 42, _T("invalid-array-index") },
   { 45, _T("optional-functionality-not-supported") },
   { 47, _T("datatype-not-supported") },
   { 50, _T("property-is-not-an-array") },
   { 0, nullptr }
};

/**
 * Reject reason names
 */
static CodeLookupElement s_rejectReasonNames[] =
{
   { 0, _T("other") },
   { 1, _T("buffer-overflow") },
   { 2, _T("inconsistent-parameters") },
   { 3, _T("invalid-parameter-data-type") },
   { 4, _T("invalid-tag") },
   { 5, _T("missing-required-parameter") },
   { 6, _T("parameter-out-of-range") },
   { 7, _T("too-many-arguments") },
   { 8, _T("undefined-enumeration") },
   { 9, _T("unrecognized-service") },
   { 0, nullptr }
};

/**
 * Abort reason names
 */
static CodeLookupElement s_abortReasonNames[] =
{
   { 0, _T("other") },
   { 1, _T("buffer-overflow") },
   { 2, _T("invalid-apdu-in-this-state") },
   { 3, _T("preempted-by-higher-priority-task") },
   { 4, _T("segmentation-not-supported") },
   { 5, _T("security-error") },
   { 6, _T("insufficient-security") },
   { 7, _T("window-size-out-of-range") },
   { 8, _T("application-exceeded-reply-time") },
   { 9, _T("out-of-resources") },
   { 10, _T("tsm-timeout") },
   { 11, _T("apdu-too-long") },
   { 0, nullptr }
};

/**
 * Device system status names
 */
static CodeLookupElement s_systemStatusNames[] =
{
   { 0, _T("operational") },
   { 1, _T("operational-read-only") },
   { 2, _T("download-required") },
   { 3, _T("download-in-progress") },
   { 4, _T("non-operational") },
   { 5, _T("backup-in-progress") },
   { 0, nullptr }
};

/**
 * Segmentation support names
 */
static CodeLookupElement s_segmentationNames[] =
{
   { 0, _T("segmented-both") },
   { 1, _T("segmented-transmit") },
   { 2, _T("segmented-receive") },
   { 3, _T("no-segmentation") },
   { 0, nullptr }
};

/**
 * Client status names
 */
static CodeLookupElement s_statusNames[] =
{
   { static_cast<int32_t>(BACnetStatus::SUCCESS), _T("success") },
   { static_cast<int32_t>(BACnetStatus::TIMEOUT), _T("timeout") },
   { static_cast<int32_t>(BACnetStatus::DEVICE_ERROR), _T("error") },
   { static_cast<int32_t>(BACnetStatus::REJECT), _T("reject") },
   { static_cast<int32_t>(BACnetStatus::ABORT), _T("abort") },
   { static_cast<int32_t>(BACnetStatus::COMM_FAILURE), _T("communication failure") },
   { static_cast<int32_t>(BACnetStatus::MALFORMED_RESPONSE), _T("malformed response") },
   { static_cast<int32_t>(BACnetStatus::INVALID_ARGUMENT), _T("invalid argument") },
   { 0, nullptr }
};

/**
 * Get object type name (nullptr if not a known standard type)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeName(uint32_t type)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (s_objectTypes[i].type == type)
         return s_objectTypes[i].name;
   return nullptr;
}

/**
 * Get object type abbreviation (nullptr if not a known standard type)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeAbbreviation(uint32_t type)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (s_objectTypes[i].type == type)
         return s_objectTypes[i].abbreviation;
   return nullptr;
}

/**
 * Parse decimal number that must span whole text. Returns -1 on error.
 */
static int64_t ParseNumber(const TCHAR *text, uint64_t maxValue)
{
   if ((*text < _T('0')) || (*text > _T('9')))
      return -1;
   TCHAR *eptr;
   uint64_t v = _tcstoull(text, &eptr, 10);
   if ((*eptr != 0) || (v > maxValue))
      return -1;
   return static_cast<int64_t>(v);
}

/**
 * Get object type from name, abbreviation or number. Returns -1 if text is not valid.
 */
int32_t LIBNXBACNET_EXPORTABLE BACnetObjectTypeFromText(const TCHAR *text)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (!_tcsicmp(s_objectTypes[i].abbreviation, text) || !_tcsicmp(s_objectTypes[i].name, text))
         return s_objectTypes[i].type;
   return static_cast<int32_t>(ParseNumber(text, BACNET_OBJECT_MAX));
}

/**
 * Get property name (nullptr if not known)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetPropertyName(uint32_t property)
{
   return CodeToText(static_cast<int32_t>(property), s_propertyNames, nullptr);
}

/**
 * Get property identifier from name or number. Returns -1 if text is not valid.
 */
int64_t LIBNXBACNET_EXPORTABLE BACnetPropertyFromText(const TCHAR *text)
{
   int code = CodeFromText(text, s_propertyNames, -1);
   if (code != -1)
      return code;
   return ParseNumber(text, 4194303);   // property identifier is 22 bit value
}

/**
 * Get error class name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorClassName(uint32_t errorClass)
{
   return CodeToText(static_cast<int32_t>(errorClass), s_errorClassNames, _T("unknown"));
}

/**
 * Get error code name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorCodeName(uint32_t errorCode)
{
   return CodeToText(static_cast<int32_t>(errorCode), s_errorCodeNames, _T("unknown"));
}

/**
 * Get reject reason name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetRejectReasonName(uint8_t reason)
{
   return CodeToText(reason, s_rejectReasonNames, _T("unknown"));
}

/**
 * Get abort reason name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetAbortReasonName(uint8_t reason)
{
   return CodeToText(reason, s_abortReasonNames, _T("unknown"));
}

/**
 * Get system status name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSystemStatusName(int32_t status)
{
   return CodeToText(status, s_systemStatusNames, _T("unknown"));
}

/**
 * Get segmentation support name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSegmentationName(int32_t segmentation)
{
   return CodeToText(segmentation, s_segmentationNames, _T("unknown"));
}

/**
 * Get client status name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetStatusName(BACnetStatus status)
{
   return CodeToText(static_cast<int32_t>(status), s_statusNames, _T("unknown"));
}

/**
 * Convert max APDU length code to length in octets
 */
uint32_t LIBNXBACNET_EXPORTABLE BACnetDecodeMaxApdu(uint8_t code)
{
   static const uint32_t lengths[] = { 50, 128, 206, 480, 1024, 1476 };
   return (code < 6) ? lengths[code] : 1476;
}

/**
 * Text form of operation result
 */
String BACnetResult::toString() const
{
   StringBuffer sb(BACnetStatusName(status));
   switch(status)
   {
      case BACnetStatus::DEVICE_ERROR:
         sb.append(_T(" ("));
         sb.append(BACnetErrorClassName(errorClass));
         sb.append(_T(": "));
         sb.append(BACnetErrorCodeName(errorCode));
         sb.append(_T(" ["));
         sb.append(errorClass);
         sb.append(_T(':'));
         sb.append(errorCode);
         sb.append(_T("])"));
         break;
      case BACnetStatus::REJECT:
         sb.append(_T(" ("));
         sb.append(BACnetRejectReasonName(reason));
         sb.append(_T(')'));
         break;
      case BACnetStatus::ABORT:
         sb.append(_T(" ("));
         sb.append(BACnetAbortReasonName(reason));
         sb.append(_T(')'));
         break;
      default:
         break;
   }
   return sb;
}

/**
 * Text form of object identifier (abbreviation or type number, colon, instance)
 */
String BACnetObjectId::toString() const
{
   StringBuffer sb;
   const TCHAR *abbreviation = BACnetObjectTypeAbbreviation(type);
   if (abbreviation != nullptr)
      sb.append(abbreviation);
   else
      sb.append(static_cast<uint32_t>(type));
   sb.append(_T(':'));
   sb.append(instance);
   return sb;
}

/**
 * Set remote network and MAC address
 */
void BACnetAddress::setRemote(uint16_t _network, const uint8_t *_mac, size_t _macLength)
{
   network = _network;
   macLength = static_cast<uint8_t>(std::min(_macLength, static_cast<size_t>(BACNET_MAX_MAC_LENGTH)));
   memcpy(mac, _mac, macLength);
}

/**
 * Text form of address: ip:port, followed by /network:mac for routed devices
 */
String BACnetAddress::toString() const
{
   StringBuffer sb;
   TCHAR buffer[64];
   sb.append(ip.toString(buffer));
   sb.append(_T(':'));
   sb.append(static_cast<uint32_t>(port));
   if (network != 0)
   {
      sb.append(_T('/'));
      sb.append(static_cast<uint32_t>(network));
      if (macLength > 0)
      {
         sb.append(_T(':'));
         sb.appendAsHexString(mac, macLength);
      }
   }
   return sb;
}

/**
 * Parse property reference in form [device:]object-type:instance[.property][[index]]
 */
bool LIBNXBACNET_EXPORTABLE BACnetParsePropertyReference(const TCHAR *text, uint32_t *device, BACnetObjectId *object, uint32_t *property, uint32_t *index)
{
   TCHAR buffer[256];
   _tcslcpy(buffer, text, 256);
   Trim(buffer);

   // Array index
   *index = BACNET_NO_INDEX;
   TCHAR *p = _tcschr(buffer, _T('['));
   if (p != nullptr)
   {
      TCHAR *end = _tcschr(p, _T(']'));
      if ((end == nullptr) || (end[1] != 0))
         return false;
      *end = 0;
      int64_t n = ParseNumber(p + 1, 0xFFFFFFFE);
      if (n < 0)
         return false;
      *index = static_cast<uint32_t>(n);
      *p = 0;
   }

   // Property
   *property = BACNET_PROP_PRESENT_VALUE;
   p = _tcschr(buffer, _T('.'));
   if (p != nullptr)
   {
      *p = 0;
      int64_t n = BACnetPropertyFromText(p + 1);
      if (n < 0)
         return false;
      *property = static_cast<uint32_t>(n);
   }

   // Device, object type and instance
   TCHAR *parts[3];
   int count = 0;
   parts[count++] = buffer;
   for(p = buffer; *p != 0; p++)
   {
      if (*p == _T(':'))
      {
         if (count == 3)
            return false;
         *p = 0;
         parts[count++] = p + 1;
      }
   }
   if (count < 2)
      return false;

   int typeIndex = 0;
   if (count == 3)
   {
      if (device == nullptr)
         return false;
      int64_t n = ParseNumber(parts[0], BACNET_WILDCARD_INSTANCE);
      if (n < 0)
         return false;
      *device = static_cast<uint32_t>(n);
      typeIndex = 1;
   }

   int32_t type = BACnetObjectTypeFromText(parts[typeIndex]);
   if (type < 0)
      return false;
   int64_t instance = ParseNumber(parts[typeIndex + 1], BACNET_WILDCARD_INSTANCE);
   if (instance < 0)
      return false;
   object->type = static_cast<uint16_t>(type);
   object->instance = static_cast<uint32_t>(instance);
   return true;
}

#ifdef _WIN32

/**
 * DLL entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
   if (dwReason == DLL_PROCESS_ATTACH)
      DisableThreadLibraryCalls(hInstance);
   return TRUE;
}

#endif   /* _WIN32 */
