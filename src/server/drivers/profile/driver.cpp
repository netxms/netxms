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
** File: driver.cpp
**
**/

#include "profile.h"
#include <netxms-version.h>

/**
 * Well known objects
 */
static const SNMP_ObjectId s_sysDescr { 1, 3, 6, 1, 2, 1, 1, 1, 0 };
static const SNMP_ObjectId s_sysObjectId { 1, 3, 6, 1, 2, 1, 1, 2, 0 };

/**
 * Maximum number of rows read from one table column
 */
#define MAX_TABLE_ROWS  4096

/**
 * Time to keep values read during driver selection (milliseconds)
 */
#define SELECTION_CACHE_TTL   20000

/**
 * Values read from one device during driver selection. Shared by all profiles that are candidates for the device,
 * so system description and each probe are requested once.
 */
struct SelectionCacheEntry
{
   int64_t expirationTime;
   StringMap values;
   StringSet missing;
};

static StringObjectMap<SelectionCacheEntry> s_selectionCache(Ownership::True);
static Mutex s_selectionCacheLock(MutexType::FAST);

/**
 * Row of table column
 */
struct WalkRow
{
   SNMP_ObjectId index;
   MutableString value;
};
typedef ObjectArray<WalkRow> WalkResult;

/**
 * Driver data
 */
class ProfileDriverData : public DriverData
{
public:
   Mutex m_mutex;
   SNMP_ObjectId m_sysObjectId;
   bool m_hardwareValid;
   DeviceHardwareInfo m_hardware;   // Last hardware information successfully read from device
   StringMap m_selectedMetrics;     // Metric name to position of definition that works on this device
   StringMap m_selectedRows;        // Position of metric definition to index of selected table row

   ProfileDriverData() : DriverData(), m_mutex(MutexType::FAST)
   {
      m_hardwareValid = false;
      memset(&m_hardware, 0, sizeof(m_hardware));
   }
};

/**
 * Convert value of SNMP variable to text. Octet strings with binary content are converted to hexadecimal form.
 * Returns false if variable does not have a value.
 */
static bool VariableToText(const SNMP_Variable *v, StringBuffer *text)
{
   uint32_t type = v->getType();
   if ((type == ASN_NO_SUCH_OBJECT) || (type == ASN_NO_SUCH_INSTANCE) || (type == ASN_END_OF_MIBVIEW) || (type == ASN_NULL))
      return false;

   wchar_t buffer[1024];
   if (type == ASN_OCTET_STRING)
   {
      const BYTE *raw = v->getValue();
      size_t length = v->getValueLength();
      while((length > 0) && (raw[length - 1] == 0))
         length--;
      size_t binary = 0;
      for(size_t i = 0; i < length; i++)
         if ((raw[i] < 0x20) && (raw[i] != '\t') && (raw[i] != '\r') && (raw[i] != '\n'))
            binary++;
      if (binary * 5 > length)
         BinToStrW(raw, std::min(length, static_cast<size_t>(500)), buffer);
      else
         v->getValueAsString(buffer, 1024);
   }
   else
   {
      v->getValueAsString(buffer, 1024);
   }
   *text = buffer;
   return true;
}

/**
 * Read several objects with one request. For each object "present" is set to true and value is stored if device has it.
 * If device rejects the request as a whole (SNMP version 1 agent that does not have one of the objects), objects
 * are read one by one. Returns SNMP error code (success if device answered, even if it has none of the objects).
 */
static uint32_t ReadObjects(SNMP_Transport *snmp, const SNMP_ObjectId *oids, int count, StringBuffer *values, bool *present)
{
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   for(int i = 0; i < count; i++)
      request.bindVariable(new SNMP_Variable(oids[i]));

   SNMP_PDU *response;
   uint32_t rc = snmp->doRequest(&request, &response);
   if (rc != SNMP_ERR_SUCCESS)
      return rc;

   if ((response->getErrorCode() == SNMP_PDU_ERR_SUCCESS) && (response->getNumVariables() == count))
   {
      for(int i = 0; i < count; i++)
         present[i] = VariableToText(response->getVariable(i), &values[i]);
      delete response;
      return SNMP_ERR_SUCCESS;
   }
   delete response;

   if (count == 1)
   {
      present[0] = false;
      return SNMP_ERR_SUCCESS;
   }

   for(int i = 0; i < count; i++)
   {
      rc = ReadObjects(snmp, &oids[i], 1, &values[i], &present[i]);
      if (rc != SNMP_ERR_SUCCESS)
         return rc;
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Read table column. Returns SNMP error code (success if device does not have this column).
 */
static uint32_t ReadColumn(SNMP_Transport *snmp, const SNMP_ObjectId& column, WalkResult *rows)
{
   uint32_t rc = SnmpWalk(snmp, column,
      [&column, rows] (SNMP_Variable *v) -> uint32_t
      {
         StringBuffer text;
         if ((rows->size() < MAX_TABLE_ROWS) && (v->getName().length() > column.length()) && VariableToText(v, &text))
         {
            auto row = new WalkRow();
            row->index = SNMP_ObjectId(v->getName().value() + column.length(), v->getName().length() - column.length());
            row->value = text;
            rows->add(row);
         }
         return SNMP_ERR_SUCCESS;
      });
   return (rc == SNMP_ERR_NO_OBJECT) ? SNMP_ERR_SUCCESS : rc;
}

/**
 * Find row with given index. If index length is not 0, row is identified by that number of leading index elements.
 * Row at expected position is checked first, because columns of one table normally have same rows in same order.
 */
static const WalkRow *FindRow(const WalkResult *rows, const SNMP_ObjectId& index, int indexLength, int expectedPosition)
{
   size_t length = ((indexLength > 0) && (static_cast<size_t>(indexLength) < index.length())) ? indexLength : index.length();
   if ((expectedPosition < rows->size()) && rows->get(expectedPosition)->index.equals(index.value(), length))
      return rows->get(expectedPosition);
   for(int i = 0; i < rows->size(); i++)
   {
      const WalkRow *row = rows->get(i);
      if (row->index.equals(index.value(), length))
         return row;
   }
   return nullptr;
}

/**
 * SNMP reader that requests each object and each table column only once during its lifetime. Reader created
 * for driver selection also shares values between all profiles checked against the same device.
 */
class SnmpReader
{
private:
   SNMP_Transport *m_snmp;
   StringMap m_values;
   StringSet m_missing;
   StringObjectMap<WalkResult> m_columns;
   wchar_t m_selectionCacheKey[80];
   bool m_failed;

   bool findInSelectionCache(const wchar_t *key, StringBuffer *value, bool *present);
   void addToSelectionCache(const wchar_t *key, const wchar_t *value);
   void store(const wchar_t *key, const wchar_t *value);

public:
   SnmpReader(SNMP_Transport *snmp, bool forSelection) : m_columns(Ownership::True)
   {
      m_snmp = snmp;
      m_failed = false;
      m_selectionCacheKey[0] = 0;
      if (forSelection)
      {
         wchar_t address[64];
         nx_swprintf(m_selectionCacheKey, 80, L"%s:%u", snmp->getPeerIpAddress().toString(address), snmp->getPort());
      }
   }

   bool get(const SNMP_ObjectId& oid, StringBuffer *value);
   bool getNext(const SNMP_ObjectId& root, StringBuffer *value);
   const WalkResult *walk(const SNMP_ObjectId& column);

   /**
    * Check if any request failed because of communication problem (missing objects are not failures)
    */
   bool isFailed() const { return m_failed; }
};

/**
 * Find object in selection cache. Returns true if cache has information about the object.
 */
bool SnmpReader::findInSelectionCache(const wchar_t *key, StringBuffer *value, bool *present)
{
   if (m_selectionCacheKey[0] == 0)
      return false;

   bool found = false;
   s_selectionCacheLock.lock();
   SelectionCacheEntry *entry = s_selectionCache.get(m_selectionCacheKey);
   if ((entry != nullptr) && (entry->expirationTime > GetCurrentTimeMs()))
   {
      const wchar_t *v = entry->values.get(key);
      if (v != nullptr)
      {
         *value = v;
         *present = true;
         found = true;
      }
      else if (entry->missing.contains(key))
      {
         *present = false;
         found = true;
      }
   }
   s_selectionCacheLock.unlock();
   return found;
}

/**
 * Add object to selection cache (null value for object that device does not have)
 */
void SnmpReader::addToSelectionCache(const wchar_t *key, const wchar_t *value)
{
   if (m_selectionCacheKey[0] == 0)
      return;

   int64_t now = GetCurrentTimeMs();
   s_selectionCacheLock.lock();
   SelectionCacheEntry *entry = s_selectionCache.get(m_selectionCacheKey);
   if ((entry != nullptr) && (entry->expirationTime <= now))
   {
      s_selectionCache.remove(m_selectionCacheKey);
      entry = nullptr;
   }
   if (entry == nullptr)
   {
      // Remove expired entries of other devices
      StringList expired;
      s_selectionCache.forEach(
         [&expired, now] (const wchar_t *k, const SelectionCacheEntry *e) -> EnumerationCallbackResult
         {
            if (e->expirationTime <= now)
               expired.add(k);
            return _CONTINUE;
         });
      for(int i = 0; i < expired.size(); i++)
         s_selectionCache.remove(expired.get(i));

      entry = new SelectionCacheEntry();
      entry->expirationTime = now + SELECTION_CACHE_TTL;
      s_selectionCache.set(m_selectionCacheKey, entry);
   }
   if (value != nullptr)
      entry->values.set(key, value);
   else
      entry->missing.add(key);
   s_selectionCacheLock.unlock();
}

/**
 * Store result of request (null value for object that device does not have)
 */
void SnmpReader::store(const wchar_t *key, const wchar_t *value)
{
   if (value != nullptr)
      m_values.set(key, value);
   else
      m_missing.add(key);
   addToSelectionCache(key, value);
}

/**
 * Get value of single object. Returns false if device does not have it or cannot be read.
 */
bool SnmpReader::get(const SNMP_ObjectId& oid, StringBuffer *value)
{
   wchar_t key[1024];
   oid.toString(key, 1024);

   const wchar_t *known = m_values.get(key);
   if (known != nullptr)
   {
      *value = known;
      return true;
   }
   if (m_missing.contains(key))
      return false;

   bool present;
   if (findInSelectionCache(key, value, &present))
      return present;

   if (m_failed)
      return false;   // Do not wait for timeout on every object

   if (ReadObjects(m_snmp, &oid, 1, value, &present) != SNMP_ERR_SUCCESS)
   {
      m_failed = true;
      return false;
   }
   store(key, present ? value->cstr() : nullptr);
   return present;
}

/**
 * Get value of first object under given root. Returns false if device does not have such objects or cannot be read.
 */
bool SnmpReader::getNext(const SNMP_ObjectId& root, StringBuffer *value)
{
   wchar_t key[1024];
   key[0] = L'>';
   root.toString(&key[1], 1023);

   const wchar_t *known = m_values.get(key);
   if (known != nullptr)
   {
      *value = known;
      return true;
   }
   if (m_missing.contains(key))
      return false;

   bool present;
   if (findInSelectionCache(key, value, &present))
      return present;

   if (m_failed)
      return false;

   SNMP_PDU request(SNMP_GET_NEXT_REQUEST, SnmpNewRequestId(), m_snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable(root));
   SNMP_PDU *response;
   if (m_snmp->doRequest(&request, &response) != SNMP_ERR_SUCCESS)
   {
      m_failed = true;
      return false;
   }

   present = false;
   if ((response->getErrorCode() == SNMP_PDU_ERR_SUCCESS) && (response->getNumVariables() > 0))
   {
      const SNMP_Variable *v = response->getVariable(0);
      present = (v->getName().length() > root.length()) && v->getName().startsWith(root.value(), root.length()) && VariableToText(v, value);
   }
   delete response;
   store(key, present ? value->cstr() : nullptr);
   return present;
}

/**
 * Read table column. Returns empty list if device does not have this column or cannot be read.
 */
const WalkResult *SnmpReader::walk(const SNMP_ObjectId& column)
{
   wchar_t key[1024];
   column.toString(key, 1024);
   WalkResult *rows = m_columns.get(key);
   if (rows != nullptr)
      return rows;

   rows = new WalkResult(0, 64, Ownership::True);
   m_columns.set(key, rows);
   if (!m_failed && (ReadColumn(m_snmp, column, rows) != SNMP_ERR_SUCCESS))
      m_failed = true;
   return rows;
}

/**
 * Get string value from first source that provides non-empty one
 */
static void ResolveValue(const ValueSourceList& sources, SnmpReader *reader, const SNMP_ObjectId& sysObjectId, wchar_t *buffer, size_t size)
{
   buffer[0] = 0;
   for(int i = 0; i < sources.size(); i++)
   {
      const ValueSource *source = sources.get(i);
      StringBuffer raw, value;
      switch(source->type)
      {
         case ValueSourceType::OID:
            if (reader->get(source->oid, &raw))
               source->process(raw, &value);
            break;
         case ValueSourceType::WALK:
            {
               const WalkResult *rows = reader->walk(source->oid);
               if (source->walkRow > 0)
               {
                  if (source->walkRow <= rows->size())
                     source->process(rows->get(source->walkRow - 1)->value, &value);
               }
               else
               {
                  for(int j = 0; (j < rows->size()) && value.isEmpty(); j++)
                     if (!source->process(rows->get(j)->value, &value))
                        value.clear();
               }
            }
            break;
         case ValueSourceType::LITERAL:
            value = source->literal;
            break;
         case ValueSourceType::SYS_OID_MAP:
            value = source->lookupSysOid(sysObjectId);
            break;
      }
      if (!value.isEmpty())
      {
         wcslcpy(buffer, value, size);
         return;
      }
   }
}

/**
 * Get SNMP object ID of the device: from driver data if available, otherwise from device
 */
static SNMP_ObjectId GetDeviceObjectId(ProfileDriverData *data, SnmpReader *reader)
{
   if (data != nullptr)
   {
      LockGuard lockGuard(data->m_mutex);
      return data->m_sysObjectId;
   }
   StringBuffer text;
   return reader->get(s_sysObjectId, &text) ? SNMP_ObjectId::parse(text) : SNMP_ObjectId();
}

/**
 * Get driver name
 */
const wchar_t *ProfileDriver::getName()
{
   return m_profile->getName();
}

/**
 * Get driver version
 */
const wchar_t *ProfileDriver::getVersion()
{
   return NETXMS_VERSION_STRING;
}

/**
 * Check if given device can be potentially supported by driver
 *
 * @param oid Device OID
 */
int ProfileDriver::isPotentialDevice(const SNMP_ObjectId& oid)
{
   return m_profile->getPriority(oid);
}

/**
 * Check if given device is supported by driver: at least one match block for device's SNMP object ID should
 * have all its conditions (system description, probes) satisfied.
 *
 * @param context device context
 * @param oid Device OID
 */
bool ProfileDriver::isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return false;

   SnmpReader reader(snmp, true);
   const ObjectArray<MatchBlock>& blocks = m_profile->getMatchBlocks();
   for(int i = 0; i < blocks.size(); i++)
   {
      const MatchBlock *block = blocks.get(i);
      if (block->getPriority(oid) == 0)
         continue;

      bool match = true;
      if (block->sysDescr.isDefined())
      {
         StringBuffer sysDescr;
         match = reader.get(s_sysDescr, &sysDescr) && block->sysDescr.matches(sysDescr);
      }
      for(int j = 0; match && (j < block->probes.size()); j++)
      {
         const MatchProbe *probe = block->probes.get(j);
         StringBuffer value;
         match = probe->subtree ? reader.getNext(probe->oid, &value) : reader.get(probe->oid, &value);
         if (match && probe->regex.isDefined())
            match = probe->regex.matches(value);
      }
      if (match)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, L"Device profile %s accepted device at %s (match block %d)", m_profile->getName(), snmp->getPeerIpAddress().toString().cstr(), i + 1);
         return true;
      }
   }
   return false;
}

/**
 * Do additional checks on the device required by driver. Sets custom attribute "device.class"
 * to device class from the profile.
 *
 * @param context device context
 * @param oid Device OID
 * @param node Node
 * @param driverData pointer to pointer to driver-specific data
 */
void ProfileDriver::analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData)
{
   if (*driverData == nullptr)
      *driverData = new ProfileDriverData();

   auto data = static_cast<ProfileDriverData*>(*driverData);
   data->m_mutex.lock();
   data->m_sysObjectId = oid;
   data->m_mutex.unlock();

   if (wcscmp(node->getCustomAttribute(L"device.class").cstr(), m_profile->getDeviceClass()))
      node->setCustomAttribute(L"device.class", m_profile->getDeviceClass());
}

/**
 * Get hardware information from device. Vendor is always taken from the profile. Other fields are filled from
 * sources defined in the profile and left empty when device does not provide the value, so server fills them
 * from ENTITY MIB when device supports it. If device stops responding while information is read, information
 * from last successful read is returned.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param hwInfo pointer to hardware information structure to fill
 * @return true if hardware information is available
 */
bool ProfileDriver::getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return false;

   auto data = static_cast<ProfileDriverData*>(driverData);
   SnmpReader reader(snmp, false);
   SNMP_ObjectId sysObjectId = GetDeviceObjectId(data, &reader);

   wcslcpy(hwInfo->vendor, m_profile->getVendor(), 128);
   ResolveValue(m_profile->getProductName(), &reader, sysObjectId, hwInfo->productName, 128);
   ResolveValue(m_profile->getProductCode(), &reader, sysObjectId, hwInfo->productCode, 32);
   ResolveValue(m_profile->getProductVersion(), &reader, sysObjectId, hwInfo->productVersion, 16);
   ResolveValue(m_profile->getSerialNumber(), &reader, sysObjectId, hwInfo->serialNumber, 128);

   if (data == nullptr)
      return !reader.isFailed();

   LockGuard lockGuard(data->m_mutex);
   if (reader.isFailed())
   {
      if (!data->m_hardwareValid)
         return false;
      memcpy(hwInfo, &data->m_hardware, sizeof(DeviceHardwareInfo));
   }
   else
   {
      memcpy(&data->m_hardware, hwInfo, sizeof(DeviceHardwareInfo));
      data->m_hardwareValid = true;
   }
   return true;
}

/**
 * Get firmware information from device. Version is taken from sources defined in the profile; generic
 * implementation is used if profile does not define them or device does not provide the value.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param firmware list of firmware to fill
 * @return true if device was read successfully, false if device cannot be read
 */
bool ProfileDriver::getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return false;

   if (m_profile->getFirmwareVersion().isEmpty())
      return NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);

   SnmpReader reader(snmp, false);
   wchar_t raw[256];
   ResolveValue(m_profile->getFirmwareVersion(), &reader, GetDeviceObjectId(static_cast<ProfileDriverData*>(driverData), &reader), raw, 256);
   if (reader.isFailed())
      return false;
   if (raw[0] == 0)
      return NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);

   wchar_t version[64] = L"";
   const wchar_t *platformId = m_profile->getFirmwarePlatform();
   if (platformId[0] != 0)
   {
      const FirmwarePlatform *platform = FindFirmwarePlatform(platformId);
      if ((platform != nullptr) && (platform->scheme == FirmwareVersionScheme::INTDOT))
         NormalizeIntDotFirmwareVersion(raw, version, 64);
      else if (platform != nullptr)
         NormalizeExactFirmwareVersion(raw, version, 64);
   }
   AddFirmwareInfo(firmware, FirmwareRole::MAIN, m_profile->getFirmwareName(), platformId, version, raw);
   return true;
}

/**
 * Check if interface matches rule. For rule with name expression, interface name is checked first, then
 * interface description. On match with name expression matched text and capture group offsets are returned.
 */
static bool MatchInterface(const InterfaceRule *rule, const InterfaceInfo *iface, const wchar_t **text, int *offsets, int *groupCount)
{
   if (!rule->ifTypes.isEmpty() && !rule->ifTypes.contains(iface->type))
      return false;

   *groupCount = 0;
   if (!rule->name.isDefined())
      return true;

   *text = iface->name;
   *groupCount = rule->name.match(iface->name, offsets, 30);
   if (*groupCount < 0)
   {
      *text = iface->description;
      *groupCount = rule->name.match(iface->description, offsets, 30);
   }
   return *groupCount >= 0;
}

/**
 * Get number from capture group (0 if group is not set by the rule, did not participate in match or is not a number)
 */
static uint32_t GetLocationElement(int group, const wchar_t *text, const int *offsets, int groupCount)
{
   if ((group <= 0) || (group >= groupCount) || (offsets[group * 2] < 0))
      return 0;
   return wcstoul(&text[offsets[group * 2]], nullptr, 10);
}

/**
 * Get list of interfaces for given node. Interface rules from the profile are applied to the list built by
 * generic implementation: interfaces matching "ignore" rules are removed, interfaces matching "physical" rules
 * are marked as physical ports with location taken from capture groups of interface name expression (port number
 * is position of the interface among interfaces matched by the rule when expression does not provide it).
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data
 * @param useIfXTable if true, usage of ifXTable is allowed
 */
InterfaceList *ProfileDriver::getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable)
{
   InterfaceList *ifList = NetworkDeviceDriver::getInterfaces(context, node, driverData, useIfXTable);
   if (ifList == nullptr)
      return nullptr;

   const wchar_t *text;
   int offsets[30], groupCount;

   const ObjectArray<InterfaceRule>& ignoreRules = m_profile->getIgnoredInterfaceRules();
   for(int i = ifList->size() - 1; (i >= 0) && !ignoreRules.isEmpty(); i--)
   {
      for(int j = 0; j < ignoreRules.size(); j++)
      {
         if (MatchInterface(ignoreRules.get(j), ifList->get(i), &text, offsets, &groupCount))
         {
            ifList->remove(i);
            break;
         }
      }
   }

   const ObjectArray<InterfaceRule>& physicalRules = m_profile->getPhysicalPortRules();
   if (!physicalRules.isEmpty())
   {
      Buffer<uint32_t, 256> counters(physicalRules.size());
      memset(counters, 0, physicalRules.size() * sizeof(uint32_t));
      for(int i = 0; i < ifList->size(); i++)
      {
         InterfaceInfo *iface = ifList->get(i);
         if (iface->isPhysicalPort)
            continue;
         for(int j = 0; j < physicalRules.size(); j++)
         {
            const InterfaceRule *rule = physicalRules.get(j);
            if (!MatchInterface(rule, iface, &text, offsets, &groupCount))
               continue;
            counters[j]++;
            iface->setPhysicalLocation(
               GetLocationElement(rule->chassisGroup, text, offsets, groupCount),
               GetLocationElement(rule->moduleGroup, text, offsets, groupCount),
               GetLocationElement(rule->picGroup, text, offsets, groupCount),
               (rule->portGroup != 0) ? GetLocationElement(rule->portGroup, text, offsets, groupCount) : counters[j]);
            break;
         }
      }
   }
   return ifList;
}

/**
 * Check if driver can provide additional metrics
 */
bool ProfileDriver::hasMetrics()
{
   return !m_profile->getMetrics().isEmpty() || !m_profile->getSensors().isEmpty();
}

/**
 * Parse numeric value read from device
 */
static bool ParseNumber(const wchar_t *text, double *value)
{
   wchar_t *eptr;
   *value = wcstod(text, &eptr);
   return eptr != text;
}

/**
 * Find index of table row selected for given metric. Index is remembered in driver data.
 */
static DataCollectionError SelectRow(SNMP_Transport *snmp, ProfileDriverData *data, int position, const ScalarMetric *metric, SNMP_ObjectId *index)
{
   wchar_t key[16];
   IntegerToString(position, key);
   if (data != nullptr)
   {
      LockGuard lockGuard(data->m_mutex);
      const wchar_t *text = data->m_selectedRows.get(key);
      if (text != nullptr)
      {
         *index = SNMP_ObjectId::parse(text);
         return DCE_SUCCESS;
      }
   }

   WalkResult rows(0, 64, Ownership::True);
   if (ReadColumn(snmp, metric->row.oid, &rows) != SNMP_ERR_SUCCESS)
      return DCE_COMM_ERROR;
   for(int i = 0; i < rows.size(); i++)
   {
      StringBuffer value(rows.get(i)->value);
      CleanupStringValue(&value);
      if (metric->row.matches(value))
      {
         *index = rows.get(i)->index;
         if (data != nullptr)
         {
            LockGuard lockGuard(data->m_mutex);
            data->m_selectedRows.set(key, index->toString());
         }
         return DCE_SUCCESS;
      }
   }
   return DCE_NOT_SUPPORTED;
}

/**
 * Read value of scalar metric using given definition
 */
static DataCollectionError ReadScalarMetric(SNMP_Transport *snmp, ProfileDriverData *data, int position, const ScalarMetric *metric, wchar_t *value, size_t size)
{
   SNMP_ObjectId rowIndex;
   if (metric->row.defined)
   {
      DataCollectionError rc = SelectRow(snmp, data, position, metric, &rowIndex);
      if (rc != DCE_SUCCESS)
         return rc;
   }

   double result;
   if (metric->mode == ScalarMode::GET)
   {
      SNMP_ObjectId oid(metric->oid);
      oid.extend(rowIndex.value(), rowIndex.length());
      StringBuffer raw;
      bool present;
      if (ReadObjects(snmp, &oid, 1, &raw, &present) != SNMP_ERR_SUCCESS)
         return DCE_COMM_ERROR;
      if (!present)
         return DCE_NOT_SUPPORTED;
      if (metric->dataType == DCI_DT_STRING)
      {
         CleanupStringValue(&raw);
         wcslcpy(value, raw, size);
         return DCE_SUCCESS;
      }
      if (!metric->transform.apply(raw, &result))
         return DCE_COLLECTION_ERROR;
   }
   else if (metric->mode == ScalarMode::AGGREGATE)
   {
      int count = 0;
      double sum = 0, min = 0, max = 0;
      const NumericTransform *transform = &metric->transform;
      uint32_t rc = SnmpWalk(snmp, metric->oid,
         [transform, &count, &sum, &min, &max] (SNMP_Variable *v) -> uint32_t
         {
            StringBuffer raw;
            double n;
            if (VariableToText(v, &raw) && transform->apply(raw, &n))
            {
               if ((count == 0) || (n < min))
                  min = n;
               if ((count == 0) || (n > max))
                  max = n;
               sum += n;
               count++;
            }
            return SNMP_ERR_SUCCESS;
         });
      if ((rc != SNMP_ERR_SUCCESS) && (rc != SNMP_ERR_NO_OBJECT))
         return DCE_COMM_ERROR;
      if (count == 0)
         return DCE_NOT_SUPPORTED;
      switch(metric->aggregation)
      {
         case ColumnAggregation::AVG:
            result = sum / count;
            break;
         case ColumnAggregation::MAX:
            result = max;
            break;
         case ColumnAggregation::MIN:
            result = min;
            break;
         default:
            result = sum;
            break;
      }
   }
   else
   {
      const MemoryOperand *operands[] = { &metric->used, &metric->free, &metric->total };
      SNMP_ObjectId oids[4];
      int operandPosition[3];
      int count = 0;
      for(int i = 0; i < 3; i++)
      {
         operandPosition[i] = -1;
         if (operands[i]->defined)
         {
            oids[count] = operands[i]->oid;
            oids[count].extend(rowIndex.value(), rowIndex.length());
            operandPosition[i] = count++;
         }
      }
      int unitsPosition = -1;
      if (metric->unitsOid.isValid())
      {
         oids[count] = metric->unitsOid;
         oids[count].extend(rowIndex.value(), rowIndex.length());
         unitsPosition = count++;
      }

      StringBuffer raw[4];
      bool present[4];
      if (ReadObjects(snmp, oids, count, raw, present) != SNMP_ERR_SUCCESS)
         return DCE_COMM_ERROR;

      double units = 1;
      if ((unitsPosition != -1) && (!present[unitsPosition] || !ParseNumber(raw[unitsPosition], &units)))
         return DCE_NOT_SUPPORTED;

      bool available[3];
      double numbers[3] = { 0, 0, 0 };
      int availableCount = 0;
      for(int i = 0; i < 3; i++)
      {
         int p = operandPosition[i];
         available[i] = (p != -1) && present[p] && ParseNumber(raw[p], &numbers[i]);
         if (available[i])
         {
            numbers[i] = numbers[i] * operands[i]->multiply / operands[i]->divide * units;
            availableCount++;
         }
      }
      if (availableCount < 2)
         return DCE_NOT_SUPPORTED;
      if (!ComputeMemoryValue(metric->memoryValue, available[0], numbers[0], available[1], numbers[1], available[2], numbers[2], &result) ||
          !metric->transform.applyScale(result, &result))
         return DCE_COLLECTION_ERROR;
   }

   FormatMetricValue(result, metric->dataType, metric->transform.precision, value, size);
   return DCE_SUCCESS;
}

/**
 * Get value of scalar metric. Metric can have several definitions (for different models of the device);
 * definition that worked last time is tried first, then all others in order of appearance in the profile.
 */
static DataCollectionError GetScalarMetric(SNMP_Transport *snmp, ProfileDriverData *data, const ObjectArray<ScalarMetric>& metrics, const wchar_t *name, wchar_t *value, size_t size)
{
   int selected = -1;
   if (data != nullptr)
   {
      LockGuard lockGuard(data->m_mutex);
      selected = data->m_selectedMetrics.getInt32(name, -1);
   }
   if ((selected >= 0) && (selected < metrics.size()) && !wcsicmp(metrics.get(selected)->name, name))
   {
      DataCollectionError rc = ReadScalarMetric(snmp, data, selected, metrics.get(selected), value, size);
      if ((rc == DCE_SUCCESS) || (rc == DCE_COMM_ERROR))
         return rc;
   }

   DataCollectionError result = DCE_NOT_SUPPORTED;
   for(int i = 0; i < metrics.size(); i++)
   {
      if ((i == selected) || wcsicmp(metrics.get(i)->name, name))
         continue;
      DataCollectionError rc = ReadScalarMetric(snmp, data, i, metrics.get(i), value, size);
      if (rc == DCE_COMM_ERROR)
         return rc;
      if (rc == DCE_SUCCESS)
      {
         if (data != nullptr)
         {
            LockGuard lockGuard(data->m_mutex);
            data->m_selectedMetrics.set(name, i);
         }
         return rc;
      }
      if (rc == DCE_COLLECTION_ERROR)
         result = rc;
   }
   return result;
}

/**
 * Parse table row index from text form (numbers separated by dots)
 */
static bool ParseRowIndex(const wchar_t *text, SNMP_ObjectId *index)
{
   uint32_t elements[128];
   size_t count = 0;
   const wchar_t *p = text;
   while(count < 128)
   {
      if (!iswdigit(*p))
         return false;
      wchar_t *eptr;
      elements[count++] = wcstoul(p, &eptr, 10);
      if (*eptr == 0)
      {
         *index = SNMP_ObjectId(elements, count);
         return true;
      }
      if (*eptr != L'.')
         return false;
      p = eptr + 1;
   }
   return false;
}

/**
 * Read value of sensor or its limit with single request
 */
static DataCollectionError ReadSensor(SNMP_Transport *snmp, const SensorTable *table, const SNMP_ObjectId& index, int limitType, wchar_t *value, size_t size)
{
   const SensorLimit *limit = (limitType > 0) ? &table->high : ((limitType < 0) ? &table->low : nullptr);
   if ((limit != nullptr) && !limit->defined)
      return DCE_NOT_SUPPORTED;

   double result;
   if ((limit != nullptr) && limit->constant)
   {
      result = limit->value;
   }
   else
   {
      SNMP_ObjectId oids[4];
      int count = 1, percentPosition = -1, scalePosition = -1, precisionPosition = -1;
      oids[0] = (limit != nullptr) ? limit->oid : table->oid;
      bool sensorScale = (limit == nullptr) || !limit->ownScale;
      if ((limit == nullptr) && table->percentOf.isValid())
      {
         percentPosition = count;
         oids[count++] = table->percentOf;
      }
      if (sensorScale && table->scaleOid.isValid())
      {
         scalePosition = count;
         oids[count++] = table->scaleOid;
      }
      if (sensorScale && table->precisionOid.isValid())
      {
         precisionPosition = count;
         oids[count++] = table->precisionOid;
      }
      for(int i = 0; i < count; i++)
         oids[i].extend(index.value(), index.length());

      StringBuffer raw[4];
      bool present[4];
      if (ReadObjects(snmp, oids, count, raw, present) != SNMP_ERR_SUCCESS)
         return DCE_COMM_ERROR;
      if (!present[0])
         return DCE_NO_SUCH_INSTANCE;

      if (limit != nullptr)
      {
         double n;
         if (!ParseNumber(raw[0], &n))
            return DCE_COLLECTION_ERROR;
         if (limit->ownScale)
            result = ApplyUnitConversion(n * limit->multiply / limit->divide, table->transform.conversion);
         else if (!table->transform.applyScale(n, &result))
            return DCE_COLLECTION_ERROR;
      }
      else if (!table->transform.apply(raw[0], &result))
      {
         return DCE_COLLECTION_ERROR;
      }

      if (percentPosition != -1)
      {
         double n, maxValue;
         if (!present[percentPosition] || !ParseNumber(raw[0], &n) || !ParseNumber(raw[percentPosition], &maxValue) || (maxValue <= 0))
            return DCE_COLLECTION_ERROR;
         result = n * 100.0 / maxValue;
      }

      if (!table->transform.hasMap && ((scalePosition != -1) || (precisionPosition != -1)))
      {
         double scale = 9, precision = 0;
         if (scalePosition != -1)
            ParseNumber(raw[scalePosition], &scale);
         if (precisionPosition != -1)
            ParseNumber(raw[precisionPosition], &precision);
         result *= GetEntitySensorMultiplier(static_cast<int32_t>(scale), static_cast<int32_t>(precision));
      }
   }

   FormatMetricValue(result, table->sensorClass->dataType, table->transform.precision, value, size);
   return DCE_SUCCESS;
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
DataCollectionError ProfileDriver::getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const wchar_t *name, wchar_t *value, size_t size)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return DCE_COMM_ERROR;

   nxlog_debug_tag(DEBUG_TAG, 7, L"ProfileDriver::getMetric(%s [%u], %s): requested metric %s", node->getName(), node->getId(), m_profile->getName(), name);

   wchar_t sensorClassName[64], instance[512];
   int limitType;
   if (!ParseSensorMetricName(name, sensorClassName, 64, instance, 512, &limitType))
      return GetScalarMetric(snmp, static_cast<ProfileDriverData*>(driverData), m_profile->getMetrics(), name, value, size);

   const MetricClass *sensorClass = FindSensorClass(sensorClassName);
   if (sensorClass == nullptr)
      return DCE_NOT_SUPPORTED;

   const ObjectArray<SensorTable>& tables = m_profile->getSensors();
   for(int i = 0; i < tables.size(); i++)
   {
      const SensorTable *table = tables.get(i);
      if (table->sensorClass != sensorClass)
         continue;

      const wchar_t *indexText = instance;
      size_t idLength = table->id.length();
      if (idLength > 0)
      {
         if (wcsncmp(instance, table->id, idLength) || (instance[idLength] != L'.'))
            continue;
         indexText += idLength + 1;
      }

      SNMP_ObjectId index;
      if (ParseRowIndex(indexText, &index))
         return ReadSensor(snmp, table, index, limitType, value, size);
   }
   return DCE_NO_SUCH_INSTANCE;
}

/**
 * Check if table row passes all filters of sensor table
 */
static bool CheckRowFilters(const SensorTable *table, const SNMP_ObjectId& index, const wchar_t *indexText, int position, SnmpReader *reader)
{
   if (table->indexFilter.isDefined() && !table->indexFilter.matches(indexText))
      return false;

   for(int i = 0; i < table->filters.size(); i++)
   {
      const RowFilter *filter = table->filters.get(i);
      const WalkRow *row = FindRow(reader->walk(filter->oid), index, filter->indexLength, position);
      bool match = false;
      if (row != nullptr)
      {
         StringBuffer value(row->value);
         CleanupStringValue(&value);
         match = filter->regex.isDefined() ? filter->regex.matches(value) : filter->values.contains(value);
      }
      if (match == filter->negate)
         return false;
   }
   return true;
}

/**
 * Add metrics for sensors found in given table
 */
static void DiscoverSensors(const SensorTable *table, SnmpReader *reader, ObjectArray<AgentParameterDefinition> *metrics)
{
   const WalkResult *rows = reader->walk(table->oid);
   for(int i = 0; (i < rows->size()) && (metrics->size() < MAX_DEVICE_METRICS); i++)
   {
      const WalkRow *row = rows->get(i);
      String indexText = row->index.toString();
      double value;
      if (!CheckRowFilters(table, row->index, indexText, i, reader) || !table->transform.apply(row->value, &value))
         continue;

      if (table->percentOf.isValid())
      {
         const WalkRow *maxRow = FindRow(reader->walk(table->percentOf), row->index, 0, i);
         double maxValue;
         if ((maxRow == nullptr) || !ParseNumber(maxRow->value, &maxValue) || (maxValue <= 0))
            continue;
      }

      StringBuffer instance(table->id);
      if (!instance.isEmpty())
         instance.append(L'.');
      instance.append(indexText);

      StringBuffer text;
      for(int j = 0; (j < table->descriptions.size()) && text.isEmpty(); j++)
      {
         const SensorDescription *source = table->descriptions.get(j);
         if (source->type == ValueSourceType::OID)
         {
            const WalkRow *descriptionRow = FindRow(reader->walk(source->oid), row->index, source->indexLength, i);
            if ((descriptionRow == nullptr) || !source->process(descriptionRow->value, &text))
               text.clear();
         }
         else
         {
            text = source->literal;
            text.replace(L"{index}", indexText);
         }
      }
      if (text.isEmpty())
         text = instance;

      StringBuffer name(L"Sensor.");
      name.append(table->sensorClass->name);
      name.append(L'(');
      name.append(instance);
      name.append(L')');
      StringBuffer description(table->sensorClass->description);
      description.append(L": ");
      description.append(text);
      metrics->add(new AgentParameterDefinition(name, description, table->sensorClass->dataType));

      const SensorLimit *limits[] = { &table->high, &table->low };
      for(int j = 0; j < 2; j++)
      {
         const SensorLimit *limit = limits[j];
         if (!limit->defined)
            continue;
         if (!limit->constant)
         {
            const WalkRow *limitRow = FindRow(reader->walk(limit->oid), row->index, 0, i);
            double n;
            if ((limitRow == nullptr) || !ParseNumber(limitRow->value, &n))
               continue;
         }
         name = (j == 0) ? L"Sensor.Limit.High(" : L"Sensor.Limit.Low(";
         name.append(table->sensorClass->name);
         name.append(L',');
         name.append(instance);
         name.append(L')');
         description = table->sensorClass->description;
         description.append((j == 0) ? L" high limit: " : L" low limit: ");
         description.append(text);
         metrics->add(new AgentParameterDefinition(name, description, table->sensorClass->dataType));
      }
   }
}

/**
 * Get list of metrics supported by driver. List contains only metrics that this device provides: scalar metrics
 * whose objects answer, and one metric for each sensor found in sensor tables defined by the profile.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of metrics supported by driver or nullptr if device cannot be read
 */
ObjectArray<AgentParameterDefinition> *ProfileDriver::getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;

   auto data = static_cast<ProfileDriverData*>(driverData);
   if (data != nullptr)
   {
      // Device could be changed since previous configuration poll
      LockGuard lockGuard(data->m_mutex);
      data->m_selectedMetrics.clear();
      data->m_selectedRows.clear();
   }

   auto metrics = new ObjectArray<AgentParameterDefinition>(64, 64, Ownership::True);

   const ObjectArray<ScalarMetric>& scalars = m_profile->getMetrics();
   StringSet processed;
   for(int i = 0; i < scalars.size(); i++)
   {
      const ScalarMetric *metric = scalars.get(i);
      if (processed.contains(metric->name))
         continue;
      processed.add(metric->name);

      wchar_t value[MAX_RESULT_LENGTH];
      DataCollectionError rc = GetScalarMetric(snmp, data, scalars, metric->name, value, MAX_RESULT_LENGTH);
      if (rc == DCE_COMM_ERROR)
      {
         delete metrics;
         return nullptr;
      }
      if (rc != DCE_SUCCESS)
         continue;

      // Description and data type are taken from definition that works on this device
      const ScalarMetric *selected = metric;
      if (data != nullptr)
      {
         LockGuard lockGuard(data->m_mutex);
         selected = scalars.get(data->m_selectedMetrics.getInt32(metric->name, i));
      }
      metrics->add(new AgentParameterDefinition(selected->name, selected->description, selected->dataType));
   }

   SnmpReader reader(snmp, false);
   const ObjectArray<SensorTable>& tables = m_profile->getSensors();
   for(int i = 0; i < tables.size(); i++)
      DiscoverSensors(tables.get(i), &reader, metrics);
   if (reader.isFailed())
   {
      delete metrics;
      return nullptr;
   }

   nxlog_debug_tag(DEBUG_TAG, 5, L"ProfileDriver::getAvailableMetrics(%s [%u], %s): %d metrics available", node->getName(), node->getId(), m_profile->getName(), metrics->size());
   return metrics;
}
