/*
** NetXMS - Network Management System
** Driver for Waystream switches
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
** File: waystream.cpp
**
**/

#include "waystream.h"
#include <nms_agent.h>

/**
 * Root of iBOS management objects (WAYSTREAM-MIB::ibos)
 */
static const uint32_t s_ibosRoot[] = { 1, 3, 6, 1, 4, 1, 9303, 4, 1 };
#define IBOS_ROOT_LENGTH (sizeof(s_ibosRoot) / sizeof(uint32_t))

/**
 * Conversion of raw SNMP value into metric value
 */
enum class ValueConversion
{
   INTEGER,          // Integer value as is
   DIVIDE,           // Integer value divided by divisor, reported as floating point number
   KBYTES_TO_BYTES,  // Value in kilobytes reported in bytes
   IDLE_TO_USAGE     // CPU idle time in tenths of percent reported as CPU usage in percent
};

/**
 * Metric provided by driver
 */
struct WaystreamMetric
{
   const wchar_t *name;          // Metric name without instance part
   const wchar_t *description;
   int dataType;
   bool hasInstance;             // Metric has table row index as single argument
   uint32_t oid[4];              // OID relative to iBOS root, without instance
   size_t oidLength;
   ValueConversion conversion;
   int divisor;
   bool transceiverMeasurement;  // Value is valid only if transceiver status is OK
};

/**
 * Metrics provided by driver
 */
static const WaystreamMetric s_metrics[] =
{
   { L"System.CPU.Usage", L"CPU usage", DCI_DT_FLOAT, false, { 1, 20, 0 }, 3, ValueConversion::IDLE_TO_USAGE, 1, false },
   { L"System.Memory.Physical.Available", L"Available physical memory", DCI_DT_UINT64, false, { 1, 14, 0 }, 3, ValueConversion::KBYTES_TO_BYTES, 1, false },
   { L"System.Memory.Physical.FreePerc", L"Percentage of free physical memory", DCI_DT_FLOAT, false, { 1, 15, 0 }, 3, ValueConversion::DIVIDE, 10, false },
   { L"System.Memory.Physical.Total", L"Total physical memory", DCI_DT_UINT64, false, { 1, 10, 0 }, 3, ValueConversion::KBYTES_TO_BYTES, 1, false },
   { L"System.Memory.Physical.Used", L"Used physical memory", DCI_DT_UINT64, false, { 1, 12, 0 }, 3, ValueConversion::KBYTES_TO_BYTES, 1, false },
   { L"Environment.FanSpeed", L"Fan {instance}: speed (RPM)", DCI_DT_INT, true, { 2, 3, 1, 2 }, 4, ValueConversion::INTEGER, 1, false },
   { L"Environment.Temperature", L"Temperature sensor {instance}: temperature (degrees C)", DCI_DT_FLOAT, true, { 2, 1, 1, 2 }, 4, ValueConversion::DIVIDE, 100, false },
   { L"Environment.Temperature.Status", L"Temperature sensor {instance}: status (-1 = failed, 0 = OK, 1 = high, 2 = low, 4 = disabled)", DCI_DT_INT, true, { 2, 1, 1, 7 }, 4, ValueConversion::INTEGER, 1, false },
   { L"Environment.Voltage", L"Voltage channel {instance}: voltage (V)", DCI_DT_FLOAT, true, { 2, 2, 1, 3 }, 4, ValueConversion::DIVIDE, 1000, false },
   { L"Environment.Voltage.Nominal", L"Voltage channel {instance}: nominal voltage (V)", DCI_DT_FLOAT, true, { 2, 2, 1, 2 }, 4, ValueConversion::DIVIDE, 1000, false },
   { L"Environment.Voltage.Status", L"Voltage channel {instance}: status (-3 = not available, -1 = failed, 0 = OK, 1 = high, 2 = low, 3 = not present, 4 = disabled)", DCI_DT_INT, true, { 2, 2, 1, 6 }, 4, ValueConversion::INTEGER, 1, false },
   { L"Transceiver.RxPower", L"Transceiver {instance}: RX power (dBm)", DCI_DT_FLOAT, true, { 4, 1, 23 }, 3, ValueConversion::DIVIDE, 1000, true },
   { L"Transceiver.Status", L"Transceiver {instance}: status (0 = OK, 1 = missing, 2 = invalid)", DCI_DT_INT, true, { 4, 1, 2 }, 3, ValueConversion::INTEGER, 1, false },
   { L"Transceiver.Temperature", L"Transceiver {instance}: temperature (degrees C)", DCI_DT_INT, true, { 4, 1, 12 }, 3, ValueConversion::INTEGER, 1, true },
   { L"Transceiver.TxPower", L"Transceiver {instance}: TX power (dBm)", DCI_DT_FLOAT, true, { 4, 1, 22 }, 3, ValueConversion::DIVIDE, 1000, true },
   { L"Transceiver.Voltage", L"Transceiver {instance}: supply voltage (V)", DCI_DT_FLOAT, true, { 4, 1, 14 }, 3, ValueConversion::DIVIDE, 1000, true }
};

/**
 * Build full OID of iBOS object. Returns OID length.
 */
static size_t BuildIbosOid(const uint32_t *suffix, size_t suffixLength, uint32_t instance, bool hasInstance, uint32_t *oid)
{
   memcpy(oid, s_ibosRoot, sizeof(s_ibosRoot));
   memcpy(&oid[IBOS_ROOT_LENGTH], suffix, suffixLength * sizeof(uint32_t));
   size_t length = IBOS_ROOT_LENGTH + suffixLength;
   if (hasInstance)
      oid[length++] = instance;
   return length;
}

/**
 * Get driver name
 */
const wchar_t *WaystreamDriver::getName()
{
   return L"WAYSTREAM";
}

/**
 * Get driver version
 */
const wchar_t *WaystreamDriver::getVersion()
{
   return NETXMS_VERSION_STRING;
}

/**
 * Check if given device can be potentially supported by driver
 *
 * @param oid Device OID
 */
int WaystreamDriver::isPotentialDevice(const SNMP_ObjectId& oid)
{
   return oid.startsWith({ 1, 3, 6, 1, 4, 1, 9303, 1 }) ? 127 : 0;
}

/**
 * Check if given device is supported by driver
 *
 * @param context device context
 * @param oid Device OID
 */
bool WaystreamDriver::isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid)
{
   return true;
}

/**
 * Get string value of response variable. Returns false if variable is not a string.
 */
static bool GetResponseString(SNMP_PDU *response, int index, wchar_t *buffer, size_t size)
{
   const SNMP_Variable *v = response->getVariable(index);
   if ((v == nullptr) || (v->getType() != ASN_OCTET_STRING))
      return false;
   v->getValueAsString(buffer, size);
   TrimW(buffer);
   return buffer[0] != 0;
}

/**
 * Get hardware information from device. Product model, hardware revision and serial number are taken
 * from WAYSTREAM-MIB::wsSystem; product model falls back to first part of sysDescr ("MS8048-AC, iBOS Version ...").
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param hwInfo pointer to hardware information structure to fill
 * @return true if hardware information is available
 */
bool WaystreamDriver::getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return false;

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 9303, 4, 1, 1, 8, 0 }));    // wsProductModel
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 9303, 4, 1, 1, 9, 0 }));    // wsHardwareRevision
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 9303, 4, 1, 1, 22, 0 }));   // wsSerialNumber
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));                // sysDescr

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) != SNMP_ERR_SUCCESS)
      return false;

   wcscpy(hwInfo->vendor, L"Waystream");
   if (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS)
   {
      wchar_t buffer[1024];
      if (GetResponseString(response, 0, buffer, 1024))
      {
         wcslcpy(hwInfo->productName, buffer, 128);
      }
      else if (GetResponseString(response, 3, buffer, 1024))
      {
         wchar_t *separator = wcschr(buffer, L',');
         if (separator != nullptr)
         {
            *separator = 0;
            TrimW(buffer);
            wcslcpy(hwInfo->productName, buffer, 128);
         }
      }

      if (GetResponseString(response, 1, buffer, 1024))
         wcslcpy(hwInfo->productVersion, buffer, 16);

      if (GetResponseString(response, 2, buffer, 1024))
         wcslcpy(hwInfo->serialNumber, buffer, 128);
   }

   delete response;
   return true;
}

/**
 * Find iBOS version number in text reported by device ("ibos-cma-7.7.21-ED-R", "7.7.21"). Version number is the
 * first sequence of digits and dots with at least one dot that starts at the beginning of the text or after hyphen
 * or whitespace. On failure output buffer contains empty string.
 */
static bool ExtractVersionNumber(const wchar_t *text, wchar_t *version, size_t size)
{
   for(const wchar_t *p = text; *p != 0; p++)
   {
      if (!iswdigit(*p) || ((p != text) && (p[-1] != L'-') && !iswspace(p[-1])))
         continue;

      const wchar_t *end = p;
      while (iswdigit(*end) || (*end == L'.'))
         end++;
      while ((end > p) && (end[-1] == L'.'))
         end--;

      size_t length = end - p;
      if ((wmemchr(p, L'.', length) != nullptr) && (length < 64))
      {
         wchar_t number[64];
         memcpy(number, p, length * sizeof(wchar_t));
         number[length] = 0;
         return NormalizeIntDotFirmwareVersion(number, version, size);
      }
   }
   version[0] = 0;
   return false;
}

/**
 * Get firmware information from device. Version is taken from WAYSTREAM-MIB::wsVersionString, or from sysDescr
 * ("..., iBOS Version ibos-cma-7.7.21-ED-R  Copyright ...") if device does not report it.
 */
bool WaystreamDriver::getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware)
{
   SNMP_Transport *snmp = context->getSNMPTransport();

   wchar_t raw[256];
   if (!ReadFirmwareVersion(snmp, { 1, 3, 6, 1, 4, 1, 9303, 4, 1, 1, 5, 0 }, raw, 256))   // wsVersionString
      return false;

   if (raw[0] == 0)
   {
      wchar_t sysDescr[1024];
      if (!ReadFirmwareVersion(snmp, { 1, 3, 6, 1, 2, 1, 1, 1, 0 }, sysDescr, 1024))
         return false;
      const wchar_t *start = wcsstr(sysDescr, L"iBOS Version ");
      if (start == nullptr)
         return NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);
      start += 13;
      size_t length = wcscspn(start, L" \t\r\n");
      if ((length == 0) || (length >= 256))
         return NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);
      memcpy(raw, start, length * sizeof(wchar_t));
      raw[length] = 0;
   }

   wchar_t version[64];
   ExtractVersionNumber(raw, version, 64);
   AddFirmwareInfo(firmware, FirmwareRole::MAIN, L"iBOS", L"ibos", version, raw);
   return true;
}

/**
 * Parse interface name in form ethernet<module>/<port>
 */
static bool ParsePortName(const wchar_t *name, uint32_t *module, uint32_t *port)
{
   if (wcsnicmp(name, L"ethernet", 8) || !iswdigit(name[8]))
      return false;

   wchar_t *eptr;
   *module = wcstoul(&name[8], &eptr, 10);
   if ((*eptr != L'/') || !iswdigit(eptr[1]))
      return false;

   *port = wcstoul(eptr + 1, &eptr, 10);
   return (*eptr == 0) && (*port > 0);
}

/**
 * Get list of interfaces for given node. iBOS names physical ports ethernet<module>/<port> (ethernet0/1 - ethernet0/4
 * and ethernet1/1 - ethernet1/48 on MS8048), which is used as physical location.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data
 * @param useIfXTable if true, usage of ifXTable is allowed
 */
InterfaceList *WaystreamDriver::getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable)
{
   InterfaceList *ifList = NetworkDeviceDriver::getInterfaces(context, node, driverData, useIfXTable);
   if (ifList == nullptr)
      return nullptr;

   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      uint32_t module, port;
      if (ParsePortName(iface->name, &module, &port))
         iface->setPhysicalLocation(1, module, 0, port);
   }

   return ifList;
}

/**
 * Get port layout of given module
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param module Module number
 * @param layout Layout structure to fill
 */
void WaystreamDriver::getModuleLayout(DeviceContext *context, NObject *node, DriverData *driverData, int module, NDD_MODULE_LAYOUT *layout)
{
   layout->numberingScheme = NDD_PN_UD_LR;
   layout->rows = 2;
}

/**
 * Check if driver can provide additional metrics
 */
bool WaystreamDriver::hasMetrics()
{
   return true;
}

/**
 * Get list of metrics supported by driver
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of metrics supported by driver
 */
ObjectArray<AgentParameterDefinition> *WaystreamDriver::getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData)
{
   auto metrics = new ObjectArray<AgentParameterDefinition>(32, 16, Ownership::True);
   for(size_t i = 0; i < sizeof(s_metrics) / sizeof(WaystreamMetric); i++)
   {
      const WaystreamMetric *m = &s_metrics[i];
      if (m->hasInstance)
      {
         StringBuffer name(m->name);
         name.append(L"(*)");
         metrics->add(new AgentParameterDefinition(name, m->description, m->dataType));
      }
      else
      {
         metrics->add(new AgentParameterDefinition(m->name, m->description, m->dataType));
      }
   }
   return metrics;
}

/**
 * Find metric definition by metric name
 */
static const WaystreamMetric *FindMetric(const wchar_t *name)
{
   for(size_t i = 0; i < sizeof(s_metrics) / sizeof(WaystreamMetric); i++)
   {
      const WaystreamMetric *m = &s_metrics[i];
      if (m->hasInstance)
      {
         size_t length = wcslen(m->name);
         if (!wcsnicmp(name, m->name, length) && (name[length] == L'('))
            return m;
      }
      else if (!wcsicmp(name, m->name))
      {
         return m;
      }
   }
   return nullptr;
}

/**
 * Check if response variable indicates missing object or instance
 */
static inline bool IsMissingValue(const SNMP_Variable *v)
{
   return (v->getType() == ASN_NO_SUCH_OBJECT) || (v->getType() == ASN_NO_SUCH_INSTANCE) || (v->getType() == ASN_END_OF_MIBVIEW) || (v->getType() == ASN_NULL);
}

/**
 * Get value of given metric
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param name metric name
 * @param value buffer for metric value (size at least MAX_RESULT_LENGTH)
 * @param size buffer size
 * @return data collection error code
 */
DataCollectionError WaystreamDriver::getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const wchar_t *name, wchar_t *value, size_t size)
{
   const WaystreamMetric *metric = FindMetric(name);
   if (metric == nullptr)
      return DCE_NOT_SUPPORTED;

   uint32_t instance = 0;
   if (metric->hasInstance && !AgentGetMetricArgAsUInt32(name, 1, &instance))
      return DCE_NOT_SUPPORTED;

   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return DCE_COLLECTION_ERROR;

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   uint32_t oid[MAX_OID_LEN];
   size_t oidLength = BuildIbosOid(metric->oid, metric->oidLength, instance, metric->hasInstance, oid);
   request.bindVariable(new SNMP_Variable(oid, oidLength));
   if (metric->transceiverMeasurement)
   {
      static const uint32_t statusOid[] = { 4, 1, 2 };   // wsSFPStatus
      oidLength = BuildIbosOid(statusOid, 3, instance, true, oid);
      request.bindVariable(new SNMP_Variable(oid, oidLength));
   }

   SNMP_PDU *response;
   uint32_t rc = snmp->doRequest(&request, &response);
   if (rc != SNMP_ERR_SUCCESS)
      return (rc == SNMP_ERR_TIMEOUT) ? DCE_COMM_ERROR : DCE_COLLECTION_ERROR;

   DataCollectionError result = DCE_SUCCESS;
   const SNMP_Variable *v = response->getVariable(0);
   if (response->getErrorCode() == SNMP_PDU_ERR_NO_SUCH_NAME)
   {
      result = metric->hasInstance ? DCE_NO_SUCH_INSTANCE : DCE_NOT_SUPPORTED;
   }
   else if ((response->getErrorCode() != SNMP_PDU_ERR_SUCCESS) || (v == nullptr))
   {
      result = DCE_COLLECTION_ERROR;
   }
   else if (IsMissingValue(v))
   {
      result = metric->hasInstance ? DCE_NO_SUCH_INSTANCE : DCE_NOT_SUPPORTED;
   }
   else if (metric->transceiverMeasurement)
   {
      // Measurements of missing or invalid transceiver are meaningless
      const SNMP_Variable *status = response->getVariable(1);
      if ((status == nullptr) || IsMissingValue(status) || (status->getValueAsInt() != 0))
         result = DCE_NO_SUCH_INSTANCE;
   }

   if (result == DCE_SUCCESS)
   {
      switch(metric->conversion)
      {
         case ValueConversion::INTEGER:
            IntegerToString(v->getValueAsInt(), value);
            break;
         case ValueConversion::DIVIDE:
            {
               static const wchar_t *formats[] = { L"%.0f", L"%.1f", L"%.2f", L"%.3f" };
               int decimals = 0;
               for(int d = metric->divisor; (d > 1) && (decimals < 3); d /= 10)
                  decimals++;
               nx_swprintf(value, size, formats[decimals], static_cast<double>(v->getValueAsInt()) / metric->divisor);
            }
            break;
         case ValueConversion::KBYTES_TO_BYTES:
            IntegerToString(static_cast<uint64_t>(v->getValueAsUInt()) * 1024, value);
            break;
         case ValueConversion::IDLE_TO_USAGE:
            {
               uint32_t idle = v->getValueAsUInt();
               nx_swprintf(value, size, L"%.1f", (idle < 1000) ? static_cast<double>(1000 - idle) / 10 : 0.0);
            }
            break;
      }
   }

   delete response;
   return result;
}

/**
 * Driver entry point
 */
DECLARE_NDD_ENTRY_POINT(WaystreamDriver);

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

#endif
