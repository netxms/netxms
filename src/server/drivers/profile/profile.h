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
** File: profile.h
**
**/

#ifndef _profile_h_
#define _profile_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxsnmp.h>
#include <nddrv.h>
#include <netxms-regex.h>
#include <functional>

#define DEBUG_TAG L"ndd.profile"

/**
 * Priority of profile that claims devices by shared or missing SNMP object ID (above NET-SNMP driver)
 */
#define SHARED_OID_PRIORITY   252

/**
 * Maximum number of metrics reported for one device
 */
#define MAX_DEVICE_METRICS    4096

/**
 * Compiled regular expression
 */
class Regex
{
private:
   PCREW *m_handle;

public:
   Regex() { m_handle = nullptr; }
   Regex(const Regex& src) = delete;
   ~Regex()
   {
      if (m_handle != nullptr)
         _pcre_free_w(m_handle);
   }
   Regex& operator =(const Regex& src) = delete;

   bool compile(const wchar_t *expression, bool caseInsensitive, StringBuffer *error);
   bool isDefined() const { return m_handle != nullptr; }
   int match(const wchar_t *text, int *offsets, int offsetCount) const;
   bool matches(const wchar_t *text) const
   {
      int offsets[30];
      return match(text, offsets, 30) >= 0;
   }
};

/**
 * Type of string value source
 */
enum class ValueSourceType
{
   OID,           // Value of single SNMP object
   WALK,          // Value of one row of table column
   LITERAL,       // Fixed text
   SYS_OID_MAP    // Text selected by SNMP object ID of the device
};

/**
 * Entry of SNMP object ID map
 */
struct SysOidMapEntry
{
   SNMP_ObjectId oid;
   MutableString text;
};

/**
 * Source of string value (model name, serial number, etc.)
 */
struct ValueSource
{
   ValueSourceType type;
   SNMP_ObjectId oid;
   int walkRow;         // Row number for WALK source (1 based), 0 for first non-empty value
   MutableString literal;
   Regex regex;
   MutableString format;
   StringMap map;
   bool hasMap;
   ObjectArray<SysOidMapEntry> oidMap;

   ValueSource() : oidMap(0, 16, Ownership::True)
   {
      type = ValueSourceType::LITERAL;
      walkRow = 0;
      hasMap = false;
   }

   bool process(const wchar_t *raw, StringBuffer *result) const;
   const wchar_t *lookupSysOid(const SNMP_ObjectId& sysOid) const;
};

/**
 * Unit conversion applied to numeric value after scaling
 */
enum class UnitConversion
{
   NONE,
   F_TO_C,
   K_TO_C,
   MW_TO_DBM,
   DBM_TO_MW
};

/**
 * Transformation of raw numeric value into metric value
 */
struct NumericTransform
{
   double multiply;
   double divide;
   double offset;       // Added after multiplication and division
   int precision;       // Number of decimal places, -1 to select automatically
   UnitConversion conversion;
   IntegerArray<int64_t> skip;   // Raw values that mean "not present"
   bool hasRange;
   double rangeMin;     // Raw values outside of range mean "not present"
   double rangeMax;
   bool hasMap;
   StringMap map;       // Raw value (as text) to number
   bool hasMapDefault;
   double mapDefault;

   NumericTransform()
   {
      multiply = 1;
      divide = 1;
      offset = 0;
      precision = -1;
      conversion = UnitConversion::NONE;
      hasRange = false;
      rangeMin = 0;
      rangeMax = 0;
      hasMap = false;
      hasMapDefault = false;
      mapDefault = 0;
   }

   bool apply(const wchar_t *raw, double *result) const;
   bool applyScale(double raw, double *result) const;
};

/**
 * Metric class from normalized vocabulary (scalar metric or class of sensors)
 */
struct MetricClass
{
   const wchar_t *name;          // Scalar metric name or sensor class name without "Sensor." prefix
   const wchar_t *description;   // Description of scalar metric or label of sensor
   const wchar_t *unit;
   int dataType;
};

/**
 * How value of scalar metric is obtained
 */
enum class ScalarMode
{
   GET,        // Single object
   AGGREGATE,  // Aggregated table column
   MEMORY      // Computed from two of used/free/total objects
};

/**
 * Aggregation function
 */
enum class ColumnAggregation
{
   AVG,
   MAX,
   MIN,
   SUM
};

/**
 * Part of memory metric reported to the user
 */
enum class MemoryValue
{
   USAGE,   // Used memory in percents
   USED,
   FREE,
   TOTAL
};

/**
 * Table row selector (first row where column value is equal to given value or matches regular expression)
 */
struct RowSelector
{
   bool defined;
   SNMP_ObjectId oid;
   MutableString value;
   Regex regex;

   RowSelector() { defined = false; }

   bool matches(const wchar_t *text) const
   {
      return regex.isDefined() ? regex.matches(text) : !wcsicmp(value, text);
   }
};

/**
 * Operand of memory metric
 */
struct MemoryOperand
{
   bool defined;
   SNMP_ObjectId oid;
   double multiply;
   double divide;

   MemoryOperand()
   {
      defined = false;
      multiply = 1;
      divide = 1;
   }
};

/**
 * Scalar metric definition
 */
struct ScalarMetric
{
   MutableString name;
   MutableString description;
   int dataType;
   ScalarMode mode;
   SNMP_ObjectId oid;
   ColumnAggregation aggregation;
   NumericTransform transform;
   MemoryValue memoryValue;
   MemoryOperand used;
   MemoryOperand free;
   MemoryOperand total;
   SNMP_ObjectId unitsOid;    // Optional object with size of memory allocation unit
   RowSelector row;           // Optional selector of table row for OID and memory operands

   ScalarMetric()
   {
      dataType = DCI_DT_FLOAT;
      mode = ScalarMode::GET;
      aggregation = ColumnAggregation::AVG;
      memoryValue = MemoryValue::USAGE;
   }
};

/**
 * Sensor limit definition
 */
struct SensorLimit
{
   bool defined;
   bool constant;
   double value;        // Constant limit
   SNMP_ObjectId oid;   // Table column with limit
   bool ownScale;       // Limit has own scale instead of sensor's one
   double multiply;
   double divide;

   SensorLimit()
   {
      defined = false;
      constant = false;
      value = 0;
      ownScale = false;
      multiply = 1;
      divide = 1;
   }
};

/**
 * Filter on value of another column of same table row
 */
struct RowFilter
{
   SNMP_ObjectId oid;
   int indexLength;     // Number of leading index elements that identify row in filter column, 0 for complete index
   StringSet values;
   Regex regex;
   bool negate;

   RowFilter()
   {
      indexLength = 0;
      negate = false;
   }
};

/**
 * Source of sensor description: table column (source of type OID) or template with {index} (source of type LITERAL)
 */
struct SensorDescription : public ValueSource
{
   int indexLength;     // Number of leading index elements that identify row in description column, 0 for complete index

   SensorDescription() : ValueSource()
   {
      indexLength = 0;
   }
};

/**
 * Sensor table definition
 */
struct SensorTable
{
   const MetricClass *sensorClass;
   MutableString id;             // Instance prefix, can be empty
   SNMP_ObjectId oid;            // Value column
   NumericTransform transform;
   SNMP_ObjectId percentOf;      // Optional column with maximum value (sensor value is percentage of it)
   SNMP_ObjectId scaleOid;       // Optional column with entPhySensorScale style scale
   SNMP_ObjectId precisionOid;   // Optional column with entPhySensorPrecision style precision
   ObjectArray<SensorDescription> descriptions;   // First one that gives non-empty text is used
   Regex indexFilter;
   ObjectArray<RowFilter> filters;
   SensorLimit high;
   SensorLimit low;

   SensorTable() : descriptions(0, 4, Ownership::True), filters(0, 4, Ownership::True)
   {
      sensorClass = nullptr;
   }
};

/**
 * Probe (SNMP object that device must have)
 */
struct MatchProbe
{
   SNMP_ObjectId oid;
   bool subtree;     // Any object under given OID is accepted
   Regex regex;      // Optional regular expression for value
};

/**
 * Match block. All conditions within block must be true.
 */
struct MatchBlock
{
   ObjectArray<SNMP_ObjectId> sysObjectIds;   // Empty for devices without SNMP object ID
   bool exact;
   bool shared;      // Block is for shared or missing SNMP object IDs
   Regex sysDescr;
   ObjectArray<MatchProbe> probes;

   MatchBlock() : sysObjectIds(0, 8, Ownership::True), probes(0, 4, Ownership::True)
   {
      exact = false;
      shared = false;
   }

   int getPriority(const SNMP_ObjectId& oid) const;
};

/**
 * Interface rule
 */
struct InterfaceRule
{
   IntegerArray<uint32_t> ifTypes;
   Regex name;
   int chassisGroup;    // Capture group numbers, 0 if not used
   int moduleGroup;
   int picGroup;
   int portGroup;

   InterfaceRule()
   {
      chassisGroup = 0;
      moduleGroup = 0;
      picGroup = 0;
      portGroup = 0;
   }
};

/**
 * List of value sources (first one that gives non-empty value is used)
 */
typedef ObjectArray<ValueSource> ValueSourceList;

/**
 * Function that provides content of shared fragment by name (borrowed reference, nullptr if fragment does not exist)
 */
typedef std::function<json_t* (const char*)> FragmentProvider;

/**
 * Device profile
 */
class DeviceProfile
{
private:
   MutableString m_name;
   MutableString m_vendor;
   MutableString m_deviceClass;
   MutableString m_description;
   ObjectArray<MatchBlock> m_match;
   ValueSourceList m_productName;
   ValueSourceList m_productCode;
   ValueSourceList m_productVersion;
   ValueSourceList m_serialNumber;
   ValueSourceList m_firmwareVersion;
   MutableString m_firmwareName;
   MutableString m_firmwarePlatform;
   ObjectArray<InterfaceRule> m_physicalPortRules;
   ObjectArray<InterfaceRule> m_ignoredInterfaceRules;
   ObjectArray<ScalarMetric> m_metrics;
   ObjectArray<SensorTable> m_sensors;

   DeviceProfile();

   bool parse(json_t *json, const FragmentProvider& fragmentProvider, StringBuffer *error);
   bool parseMetricDefinitions(json_t *json, const char *location, StringBuffer *error);

public:
   static DeviceProfile *createFromJson(json_t *json, const FragmentProvider& fragmentProvider, StringBuffer *error);

   const wchar_t *getName() const { return m_name; }
   const wchar_t *getVendor() const { return m_vendor; }
   const wchar_t *getDeviceClass() const { return m_deviceClass; }
   const wchar_t *getDescription() const { return m_description; }
   const ObjectArray<MatchBlock>& getMatchBlocks() const { return m_match; }
   const ValueSourceList& getProductName() const { return m_productName; }
   const ValueSourceList& getProductCode() const { return m_productCode; }
   const ValueSourceList& getProductVersion() const { return m_productVersion; }
   const ValueSourceList& getSerialNumber() const { return m_serialNumber; }
   const ValueSourceList& getFirmwareVersion() const { return m_firmwareVersion; }
   const wchar_t *getFirmwareName() const { return m_firmwareName; }
   const wchar_t *getFirmwarePlatform() const { return m_firmwarePlatform; }
   const ObjectArray<InterfaceRule>& getPhysicalPortRules() const { return m_physicalPortRules; }
   const ObjectArray<InterfaceRule>& getIgnoredInterfaceRules() const { return m_ignoredInterfaceRules; }
   const ObjectArray<ScalarMetric>& getMetrics() const { return m_metrics; }
   const ObjectArray<SensorTable>& getSensors() const { return m_sensors; }

   int getPriority(const SNMP_ObjectId& oid) const;
   bool isUnconditional() const;
};

const MetricClass *FindScalarMetricClass(const wchar_t *name);
const MetricClass *FindSensorClass(const wchar_t *name);
bool IsSharedObjectId(const SNMP_ObjectId& oid);
void CleanupStringValue(StringBuffer *value);
void FormatMetricValue(double value, int dataType, int precision, wchar_t *buffer, size_t size);
double ApplyUnitConversion(double value, UnitConversion conversion);
double GetEntitySensorMultiplier(int32_t scale, int32_t precision);
bool ComputeMemoryValue(MemoryValue what, bool hasUsed, double used, bool hasFree, double free, bool hasTotal, double total, double *result);
bool ParseSensorMetricName(const wchar_t *name, wchar_t *sensorClass, size_t classSize, wchar_t *instance, size_t instanceSize, int *limit);
void LoadDeviceProfiles(const wchar_t *directory, ObjectArray<DeviceProfile> *profiles, int *errorCount);

/**
 * Driver based on device profile
 */
class ProfileDriver : public NetworkDeviceDriver
{
private:
   DeviceProfile *m_profile;

public:
   ProfileDriver(DeviceProfile *profile) : NetworkDeviceDriver()
   {
      m_profile = profile;
   }
   virtual ~ProfileDriver()
   {
      delete m_profile;
   }

   virtual const wchar_t *getName() override;
   virtual const wchar_t *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual void analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual bool hasMetrics() override;
   virtual DataCollectionError getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const wchar_t *name, wchar_t *value, size_t size) override;
   virtual ObjectArray<AgentParameterDefinition> *getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData) override;
};

#endif
