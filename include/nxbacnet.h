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
** File: nxbacnet.h
**
**/

#ifndef _nxbacnet_h_
#define _nxbacnet_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nms_threads.h>
#include <map>

#ifdef LIBNXBACNET_EXPORTS
#define LIBNXBACNET_EXPORTABLE __EXPORT
#else
#define LIBNXBACNET_EXPORTABLE __IMPORT
#endif

/**
 * Default BACnet/IP UDP port
 */
#define BACNET_DEFAULT_PORT         47808

/**
 * Device instance accepted by every device in ReadProperty of its Device object
 */
#define BACNET_WILDCARD_INSTANCE    4194303

/**
 * Highest valid object instance number
 */
#define BACNET_MAX_INSTANCE         4194302

/**
 * Array index value meaning "no index" (whole property)
 */
#define BACNET_NO_INDEX             0xFFFFFFFF

/**
 * Network number meaning global broadcast
 */
#define BACNET_GLOBAL_NETWORK       0xFFFF

/**
 * Maximum length of BACnet MAC address
 */
#define BACNET_MAX_MAC_LENGTH       8

/**
 * Standard object types (only those referenced by code; any number 0..1023 is valid)
 */
enum BACnetObjectType : uint16_t
{
   BACNET_OBJECT_ANALOG_INPUT = 0,
   BACNET_OBJECT_ANALOG_OUTPUT = 1,
   BACNET_OBJECT_ANALOG_VALUE = 2,
   BACNET_OBJECT_BINARY_INPUT = 3,
   BACNET_OBJECT_BINARY_OUTPUT = 4,
   BACNET_OBJECT_BINARY_VALUE = 5,
   BACNET_OBJECT_DEVICE = 8,
   BACNET_OBJECT_MULTI_STATE_INPUT = 13,
   BACNET_OBJECT_MULTI_STATE_OUTPUT = 14,
   BACNET_OBJECT_MULTI_STATE_VALUE = 19,
   BACNET_OBJECT_ACCUMULATOR = 23,
   BACNET_OBJECT_INTEGER_VALUE = 45,
   BACNET_OBJECT_LARGE_ANALOG_VALUE = 46,
   BACNET_OBJECT_POSITIVE_INTEGER_VALUE = 48,
   BACNET_OBJECT_MAX = 1023
};

/**
 * Standard property identifiers (only those referenced by code; any number is valid)
 */
enum BACnetPropertyId : uint32_t
{
   BACNET_PROP_APPLICATION_SOFTWARE_VERSION = 12,
   BACNET_PROP_DESCRIPTION = 28,
   BACNET_PROP_FIRMWARE_REVISION = 44,
   BACNET_PROP_LOCATION = 58,
   BACNET_PROP_MAX_APDU_LENGTH_ACCEPTED = 62,
   BACNET_PROP_MODEL_NAME = 70,
   BACNET_PROP_OBJECT_IDENTIFIER = 75,
   BACNET_PROP_OBJECT_LIST = 76,
   BACNET_PROP_OBJECT_NAME = 77,
   BACNET_PROP_OBJECT_TYPE = 79,
   BACNET_PROP_PRESENT_VALUE = 85,
   BACNET_PROP_PROTOCOL_VERSION = 98,
   BACNET_PROP_SEGMENTATION_SUPPORTED = 107,
   BACNET_PROP_STATUS_FLAGS = 111,
   BACNET_PROP_SYSTEM_STATUS = 112,
   BACNET_PROP_UNITS = 117,
   BACNET_PROP_VENDOR_IDENTIFIER = 120,
   BACNET_PROP_VENDOR_NAME = 121,
   BACNET_PROP_PROTOCOL_REVISION = 139,
   BACNET_PROP_SERIAL_NUMBER = 372
};

/**
 * Value types. Values 0..12 are equal to application tag numbers.
 */
enum class BACnetValueType : uint8_t
{
   NULL_VALUE = 0,
   BOOLEAN = 1,
   UNSIGNED = 2,
   SIGNED = 3,
   REAL = 4,
   DOUBLE = 5,
   OCTET_STRING = 6,
   CHARACTER_STRING = 7,
   BIT_STRING = 8,
   ENUMERATED = 9,
   DATE = 10,
   TIME = 11,
   OBJECT_ID = 12,
   CONTEXT = 13,        // Context tagged primitive value; type is not known without schema, kept as raw bytes
   CONSTRUCTED = 14,    // Context tagged constructed value (opening/closing tag pair)
   LIST = 15            // Sequence of values (property value with zero or more than one element)
};

/**
 * Character sets of CharacterString
 */
enum BACnetCharacterSet : uint8_t
{
   BACNET_CHARSET_UTF8 = 0,
   BACNET_CHARSET_DBCS = 1,
   BACNET_CHARSET_JIS_X0208 = 2,
   BACNET_CHARSET_UCS4 = 3,
   BACNET_CHARSET_UCS2 = 4,
   BACNET_CHARSET_ISO8859_1 = 5
};

/**
 * Segmentation support
 */
enum BACnetSegmentation : uint8_t
{
   BACNET_SEGMENTED_BOTH = 0,
   BACNET_SEGMENTED_TRANSMIT = 1,
   BACNET_SEGMENTED_RECEIVE = 2,
   BACNET_NO_SEGMENTATION = 3
};

/**
 * Error classes
 */
enum BACnetErrorClass : uint32_t
{
   BACNET_ERROR_CLASS_DEVICE = 0,
   BACNET_ERROR_CLASS_OBJECT = 1,
   BACNET_ERROR_CLASS_PROPERTY = 2,
   BACNET_ERROR_CLASS_RESOURCES = 3,
   BACNET_ERROR_CLASS_SECURITY = 4,
   BACNET_ERROR_CLASS_SERVICES = 5,
   BACNET_ERROR_CLASS_VT = 6,
   BACNET_ERROR_CLASS_COMMUNICATION = 7
};

/**
 * Error codes (only those referenced by code)
 */
enum BACnetErrorCode : uint32_t
{
   BACNET_ERROR_CODE_OTHER = 0,
   BACNET_ERROR_CODE_UNKNOWN_OBJECT = 31,
   BACNET_ERROR_CODE_UNKNOWN_PROPERTY = 32,
   BACNET_ERROR_CODE_INVALID_ARRAY_INDEX = 42
};

/**
 * Reject reasons (only those referenced by code)
 */
enum BACnetRejectReason : uint8_t
{
   BACNET_REJECT_OTHER = 0,
   BACNET_REJECT_BUFFER_OVERFLOW = 1,
   BACNET_REJECT_UNRECOGNIZED_SERVICE = 9
};

/**
 * Abort reasons (only those referenced by code)
 */
enum BACnetAbortReason : uint8_t
{
   BACNET_ABORT_OTHER = 0,
   BACNET_ABORT_BUFFER_OVERFLOW = 1,
   BACNET_ABORT_SEGMENTATION_NOT_SUPPORTED = 4,
   BACNET_ABORT_APDU_TOO_LONG = 11
};

/**
 * Result status of client operation
 */
enum class BACnetStatus
{
   SUCCESS = 0,
   TIMEOUT = 1,            // No response after all retries
   DEVICE_ERROR = 2,       // Device returned Error PDU (see error class and code)
   REJECT = 3,             // Device rejected request (see reason)
   ABORT = 4,              // Transaction aborted (see reason)
   COMM_FAILURE = 5,       // Local socket error
   MALFORMED_RESPONSE = 6, // Response cannot be decoded
   INVALID_ARGUMENT = 7    // Request cannot be built
};

/**
 * Operation result
 */
struct LIBNXBACNET_EXPORTABLE BACnetResult
{
   BACnetStatus status;
   uint32_t errorClass;    // Valid for BACnetStatus::DEVICE_ERROR
   uint32_t errorCode;     // Valid for BACnetStatus::DEVICE_ERROR
   uint8_t reason;         // Valid for BACnetStatus::REJECT and BACnetStatus::ABORT

   BACnetResult()
   {
      status = BACnetStatus::SUCCESS;
      errorClass = 0;
      errorCode = 0;
      reason = 0;
   }
   BACnetResult(BACnetStatus s)
   {
      status = s;
      errorClass = 0;
      errorCode = 0;
      reason = 0;
   }

   bool isSuccess() const { return status == BACnetStatus::SUCCESS; }

   /**
    * Check if device has responded to request (successfully, with Error, Reject or Abort, or with response that cannot be decoded)
    */
   bool deviceResponded() const
   {
      return (status == BACnetStatus::SUCCESS) || (status == BACnetStatus::DEVICE_ERROR) || (status == BACnetStatus::REJECT) ||
             (status == BACnetStatus::ABORT) || (status == BACnetStatus::MALFORMED_RESPONSE);
   }

   /**
    * Check if device reported that requested object or property does not exist
    */
   bool isUnknownObjectOrProperty() const
   {
      return (status == BACnetStatus::DEVICE_ERROR) && ((errorCode == BACNET_ERROR_CODE_UNKNOWN_OBJECT) || (errorCode == BACNET_ERROR_CODE_UNKNOWN_PROPERTY));
   }

   String toString() const;
};

/**
 * Object identifier
 */
struct LIBNXBACNET_EXPORTABLE BACnetObjectId
{
   uint16_t type;
   uint32_t instance;

   BACnetObjectId()
   {
      type = 0;
      instance = 0;
   }
   BACnetObjectId(uint16_t _type, uint32_t _instance)
   {
      type = _type;
      instance = _instance;
   }

   uint32_t encode() const { return (static_cast<uint32_t>(type & 0x3FF) << 22) | (instance & 0x3FFFFF); }
   static BACnetObjectId decode(uint32_t value) { return BACnetObjectId(static_cast<uint16_t>(value >> 22), value & 0x3FFFFF); }

   bool equals(const BACnetObjectId& other) const { return (type == other.type) && (instance == other.instance); }

   String toString() const;
};

/**
 * BACnet address of a device: BACnet/IP address of the device or of the router it is behind,
 * plus remote network number and MAC address on that network for routed devices.
 */
class LIBNXBACNET_EXPORTABLE BACnetAddress
{
public:
   InetAddress ip;
   uint16_t port;
   bool ipBroadcast;       // Send as BVLC Original-Broadcast-NPDU
   uint16_t network;       // 0 for local network, BACNET_GLOBAL_NETWORK for global broadcast
   uint8_t macLength;      // 0 with non-zero network means broadcast on remote network
   uint8_t mac[BACNET_MAX_MAC_LENGTH];

   BACnetAddress()
   {
      port = BACNET_DEFAULT_PORT;
      ipBroadcast = false;
      network = 0;
      macLength = 0;
      memset(mac, 0, sizeof(mac));
   }
   BACnetAddress(const InetAddress& _ip, uint16_t _port = BACNET_DEFAULT_PORT) : ip(_ip)
   {
      port = _port;
      ipBroadcast = false;
      network = 0;
      macLength = 0;
      memset(mac, 0, sizeof(mac));
   }

   bool isRouted() const { return network != 0; }
   void setRemote(uint16_t _network, const uint8_t *_mac, size_t _macLength);

   bool sameRemoteAddress(uint16_t _network, const uint8_t *_mac, uint8_t _macLength) const
   {
      return (network == _network) && (macLength == _macLength) && !memcmp(mac, _mac, _macLength);
   }

   bool equals(const BACnetAddress& other) const
   {
      return ip.equals(other.ip) && (port == other.port) && sameRemoteAddress(other.network, other.mac, other.macLength);
   }

   String toString() const;
};

class BACnetReader;

/**
 * Decoded BACnet value
 */
class LIBNXBACNET_EXPORTABLE BACnetValue
{
private:
   BACnetValueType m_type;
   uint8_t m_tag;             // Context tag number for CONTEXT and CONSTRUCTED; character set for CHARACTER_STRING; unused bits for BIT_STRING
   union
   {
      bool b;
      uint64_t u;
      int64_t i;
      double d;
      struct
      {
         uint16_t type;
         uint32_t instance;
      } oid;
      uint8_t dt[4];
   } m_value;
   BYTE *m_data;              // Octet string, bit string bytes, raw context data, UTF-8 form of character string
   size_t m_dataSize;
   ObjectArray<BACnetValue> *m_elements;

   BACnetValue(BACnetValueType type);

   static BACnetValue *decodeElement(BACnetReader *reader, int depth);
   static void appendDate(StringBuffer *sb, const uint8_t *dt);
   static void appendTime(StringBuffer *sb, const uint8_t *dt);
   void appendText(StringBuffer *sb) const;

public:
   BACnetValue(const BACnetValue& src) = delete;
   BACnetValue& operator=(const BACnetValue& src) = delete;
   ~BACnetValue();

   static BACnetValue *createNull() { return new BACnetValue(BACnetValueType::NULL_VALUE); }
   static BACnetValue *createBoolean(bool value);
   static BACnetValue *createUnsigned(uint64_t value);
   static BACnetValue *createSigned(int64_t value);
   static BACnetValue *createReal(float value);
   static BACnetValue *createDouble(double value);
   static BACnetValue *createOctetString(const void *data, size_t size);
   static BACnetValue *createCharacterString(const TCHAR *value);
   static BACnetValue *createBitString(const bool *bits, size_t count);
   static BACnetValue *createEnumerated(uint32_t value);
   static BACnetValue *createDate(int year, int month, int day, int weekday);
   static BACnetValue *createTime(int hour, int minute, int second, int hundredths);
   static BACnetValue *createObjectId(const BACnetObjectId& oid);
   static BACnetValue *createList();
   static BACnetValue *createConstructed(uint8_t tag);

   static BACnetValue *decode(const BYTE *data, size_t size);

   void addElement(BACnetValue *element);
   void encode(ByteStream *out) const;

   BACnetValueType getType() const { return m_type; }
   bool isNull() const { return m_type == BACnetValueType::NULL_VALUE; }
   bool isList() const { return m_type == BACnetValueType::LIST; }
   uint8_t getContextTag() const { return m_tag; }
   uint8_t getCharacterSet() const { return m_tag; }

   bool getAsBoolean() const;
   uint64_t getAsUInt64() const;
   int64_t getAsInt64() const;
   double getAsDouble() const;
   BACnetObjectId getAsObjectId() const;
   const char *getUtf8String() const { return (m_type == BACnetValueType::CHARACTER_STRING) ? reinterpret_cast<const char*>(m_data) : nullptr; }
   size_t getBitCount() const;
   bool getBit(size_t index) const;
   const BYTE *getRawData(size_t *size) const { *size = m_dataSize; return m_data; }

   int getElementCount() const { return (m_elements != nullptr) ? m_elements->size() : 0; }
   const BACnetValue *getElement(int index) const { return (m_elements != nullptr) ? m_elements->get(index) : nullptr; }

   String toString() const;
};

/**
 * Reference to object property, used for request and result of ReadPropertyMultiple
 */
struct LIBNXBACNET_EXPORTABLE BACnetPropertyAccess
{
   BACnetObjectId object;
   uint32_t property;
   uint32_t index;
   BACnetResult result;
   BACnetValue *value;

   BACnetPropertyAccess(const BACnetObjectId& _object, uint32_t _property, uint32_t _index = BACNET_NO_INDEX) : object(_object)
   {
      property = _property;
      index = _index;
      result.status = BACnetStatus::TIMEOUT;
      value = nullptr;
   }
   BACnetPropertyAccess(const BACnetPropertyAccess& src) = delete;
   ~BACnetPropertyAccess()
   {
      delete value;
   }

   void setValue(BACnetValue *v)
   {
      delete value;
      value = v;
   }
};

/**
 * Device address binding (from I-Am or device identification)
 */
struct LIBNXBACNET_EXPORTABLE BACnetDeviceBinding
{
   uint32_t instance;
   BACnetAddress address;
   uint32_t maxApdu;
   uint8_t segmentation;
   uint16_t vendorId;
};

/**
 * Device information
 */
struct LIBNXBACNET_EXPORTABLE BACnetDeviceInfo
{
   uint32_t instance;
   MutableString objectName;
   MutableString vendorName;
   uint32_t vendorId;
   MutableString modelName;
   MutableString firmwareRevision;
   MutableString applicationSoftwareVersion;
   MutableString serialNumber;
   MutableString location;
   MutableString description;
   int32_t systemStatus;      // -1 if not available
   int32_t protocolVersion;   // -1 if not available
   int32_t protocolRevision;  // -1 if not available
   uint32_t maxApdu;          // 0 if not available
   int32_t segmentation;      // -1 if not available

   BACnetDeviceInfo()
   {
      instance = 0;
      vendorId = 0;
      systemStatus = -1;
      protocolVersion = -1;
      protocolRevision = -1;
      maxApdu = 0;
      segmentation = -1;
   }
};

/**
 * Object of a device with its descriptive properties (as listed by object browser)
 */
struct LIBNXBACNET_EXPORTABLE BACnetObjectInfo
{
   BACnetObjectId id;
   MutableString name;
   MutableString description;
   int32_t units;             // engineering units, -1 if object has no units
   MutableString presentValue;   // empty if object has no present value or it cannot be read

   BACnetObjectInfo() : id()
   {
      units = -1;
   }
   BACnetObjectInfo(const BACnetObjectId& _id) : id(_id)
   {
      units = -1;
   }
};

struct BACnetTransaction;
struct BACnetIAmCollector;

/**
 * BACnet/IP client. One instance owns one UDP socket and one receiver thread and can be used
 * by many threads concurrently.
 */
class LIBNXBACNET_EXPORTABLE BACnetClient
{
private:
   SOCKET m_socket;
   uint16_t m_localPort;
   THREAD m_receiverThread;
   bool m_stop;
   Mutex m_mutex;
   ObjectArray<BACnetTransaction> m_transactions;
   ObjectArray<BACnetIAmCollector> m_collectors;
   std::map<std::pair<uint64_t, uint32_t>, BACnetDeviceBinding> m_bindings;   // key is address the device was resolved through and device instance
   uint8_t m_nextInvokeId;
   uint32_t m_timeout;
   int m_retries;

   void receiverThread();
   void processPDU(const BYTE *pdu, size_t size, const InetAddress& sourceIp, uint16_t sourcePort);
   void processUnconfirmedRequest(const BYTE *apdu, size_t size, const BACnetAddress& source);
   void processConfirmedResponse(const BYTE *apdu, size_t size, const BACnetAddress& source);
   void processSegment(BACnetTransaction *t, const BYTE *apdu, size_t size, const BACnetAddress& source);
   bool sendPDU(const BACnetAddress& destination, const ByteStream& npdu);
   void sendSegmentAck(const BACnetAddress& destination, uint8_t invokeId, uint8_t sequenceNumber, uint8_t windowSize, bool negative);
   void sendAbort(const BACnetAddress& destination, uint8_t invokeId, uint8_t reason);

   BACnetResult executeConfirmedRequest(const BACnetAddress& destination, uint8_t service, const ByteStream& request, ByteStream *response, uint32_t timeout, int retries);
   BACnetResult readProperty(const BACnetAddress& device, const BACnetObjectId& object, uint32_t property, uint32_t index, BACnetValue **value, uint32_t timeout, int retries);
   void readPropertyMultipleBatch(const BACnetAddress& device, ObjectArray<BACnetPropertyAccess> *requests, int start, int count);
   bool locateDevice(const BACnetAddress& address, uint32_t addressInstance, uint32_t device, BACnetAddress *deviceAddress);

public:
   BACnetClient();
   BACnetClient(const BACnetClient& src) = delete;
   ~BACnetClient();

   bool start(const InetAddress& localAddress = InetAddress(), uint16_t localPort = 0);
   void stop();

   uint16_t getLocalPort() const { return m_localPort; }
   uint32_t getTimeout() const { return m_timeout; }
   void setTimeout(uint32_t timeout) { m_timeout = timeout; }
   int getRetries() const { return m_retries; }
   void setRetries(int retries) { m_retries = retries; }

   BACnetResult readProperty(const BACnetAddress& device, const BACnetObjectId& object, uint32_t property, uint32_t index, BACnetValue **value)
   {
      return readProperty(device, object, property, index, value, m_timeout, m_retries);
   }
   void readPropertyMultiple(const BACnetAddress& device, ObjectArray<BACnetPropertyAccess> *requests);
   BACnetResult readObjectList(const BACnetAddress& device, uint32_t instance, StructArray<BACnetObjectId> *objects);
   BACnetResult identifyDevice(const BACnetAddress& device, uint32_t *instance) { return identifyDevice(device, instance, m_timeout, m_retries); }
   BACnetResult identifyDevice(const BACnetAddress& device, uint32_t *instance, uint32_t timeout, int retries);
   BACnetResult readDeviceInfo(const BACnetAddress& device, uint32_t instance, BACnetDeviceInfo *info);
   BACnetResult readDeviceInfo(const BACnetAddress& address, uint32_t addressInstance, uint32_t instance, BACnetDeviceInfo *info);
   BACnetResult readDeviceObjects(const BACnetAddress& address, uint32_t addressInstance, uint32_t instance, ObjectArray<BACnetObjectInfo> *objects);
   BACnetResult readPropertyReference(const BACnetAddress& address, uint32_t deviceInstance, const TCHAR *reference, BACnetValue **value);

   StructArray<BACnetDeviceBinding> *whoIs(const BACnetAddress& target, uint32_t lowLimit, uint32_t highLimit, uint32_t waitTime);
   StructArray<BACnetDeviceBinding> *scanRange(const InetAddress& from, const InetAddress& to, uint16_t port, uint32_t waitTime);
   bool resolveDevice(uint32_t instance, const BACnetAddress& target, uint32_t timeout, BACnetDeviceBinding *binding);
   bool getCachedBinding(const BACnetAddress& target, uint32_t instance, BACnetDeviceBinding *binding);
   void invalidateBinding(const BACnetAddress& target, uint32_t instance);
};

/**
 * Name functions
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeName(uint32_t type);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeAbbreviation(uint32_t type);
int32_t LIBNXBACNET_EXPORTABLE BACnetObjectTypeFromText(const TCHAR *text);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetPropertyName(uint32_t property);
int64_t LIBNXBACNET_EXPORTABLE BACnetPropertyFromText(const TCHAR *text);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorClassName(uint32_t errorClass);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorCodeName(uint32_t errorCode);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetRejectReasonName(uint8_t reason);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetAbortReasonName(uint8_t reason);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSystemStatusName(int32_t status);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSegmentationName(int32_t segmentation);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetStatusName(BACnetStatus status);
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetEngineeringUnitsName(int32_t units);

/**
 * Parse property reference in form [device:]object-type:instance[.property][[index]].
 * If device is nullptr, device prefix is not accepted. If device prefix is not present, *device is not changed.
 * Property defaults to present-value, index to BACNET_NO_INDEX.
 */
bool LIBNXBACNET_EXPORTABLE BACnetParsePropertyReference(const TCHAR *text, uint32_t *device, BACnetObjectId *object, uint32_t *property, uint32_t *index);

/**
 * Convert max APDU length code from I-Am / confirmed request header to length in bytes
 */
uint32_t LIBNXBACNET_EXPORTABLE BACnetDecodeMaxApdu(uint8_t code);

#endif
