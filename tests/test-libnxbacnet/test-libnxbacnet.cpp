/*
** NetXMS - Network Management System
** Unit tests for BACnet support library
** Copyright (C) 2003-2026 Raden Solutions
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
** File: test-libnxbacnet.cpp
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_threads.h>
#include <nxsocket.h>
#include <nxbacnet.h>
#include <testtools.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(test-libnxbacnet)

/**
 * Decode value from bytes (placed at unaligned address), check type and text form, and check that
 * encoding the decoded value produces the same bytes
 */
static void CheckValue(const uint8_t *data, size_t size, BACnetValueType expectedType, const TCHAR *expectedText)
{
   uint8_t buffer[64];
   memset(buffer, 0xAA, sizeof(buffer));
   memcpy(&buffer[1], data, size);

   BACnetValue *value = BACnetValue::decode(&buffer[1], size);
   AssertNotNull(value);
   AssertEquals(static_cast<int32_t>(value->getType()), static_cast<int32_t>(expectedType));
   AssertEquals(value->toString().cstr(), expectedText);

   ByteStream out;
   value->encode(&out);
   AssertEquals(out.size(), static_cast<int>(size));
   AssertTrue(!memcmp(out.buffer(), data, size));
   delete value;
}

/**
 * Encode value created by factory method, decode it back and compare text form
 */
static void CheckRoundTrip(BACnetValue *value, const TCHAR *expectedText)
{
   ByteStream out;
   value->encode(&out);
   BACnetValue *decoded = BACnetValue::decode(out.buffer(), out.size());
   AssertNotNull(decoded);
   AssertEquals(static_cast<int32_t>(decoded->getType()), static_cast<int32_t>(value->getType()));
   AssertEquals(decoded->toString().cstr(), expectedText);
   AssertEquals(value->toString().cstr(), expectedText);
   delete decoded;
   delete value;
}

/**
 * Test decoding and encoding of application tagged values. Byte sequences are encoding examples
 * from ASHRAE 135 clause 20.2.
 */
static void TestApplicationValues()
{
   StartTest(_T("Application tagged values"));

   static const uint8_t nullValue[] = { 0x00 };
   CheckValue(nullValue, sizeof(nullValue), BACnetValueType::NULL_VALUE, _T("null"));

   static const uint8_t booleanFalse[] = { 0x10 };
   CheckValue(booleanFalse, sizeof(booleanFalse), BACnetValueType::BOOLEAN, _T("0"));

   static const uint8_t booleanTrue[] = { 0x11 };
   CheckValue(booleanTrue, sizeof(booleanTrue), BACnetValueType::BOOLEAN, _T("1"));

   static const uint8_t unsigned72[] = { 0x21, 0x48 };
   CheckValue(unsigned72, sizeof(unsigned72), BACnetValueType::UNSIGNED, _T("72"));

   static const uint8_t unsignedLarge[] = { 0x24, 0x12, 0x34, 0x56, 0x78 };
   CheckValue(unsignedLarge, sizeof(unsignedLarge), BACnetValueType::UNSIGNED, _T("305419896"));

   static const uint8_t signedMinus72[] = { 0x31, 0xB8 };
   CheckValue(signedMinus72, sizeof(signedMinus72), BACnetValueType::SIGNED, _T("-72"));

   static const uint8_t signedLarge[] = { 0x33, 0xFE, 0xD4, 0x31 };   // -76751
   CheckValue(signedLarge, sizeof(signedLarge), BACnetValueType::SIGNED, _T("-76751"));

   static const uint8_t real72[] = { 0x44, 0x42, 0x90, 0x00, 0x00 };
   CheckValue(real72, sizeof(real72), BACnetValueType::REAL, _T("72"));

   static const uint8_t realFraction[] = { 0x44, 0x41, 0xAC, 0x00, 0x00 };  // 21.5
   CheckValue(realFraction, sizeof(realFraction), BACnetValueType::REAL, _T("21.5"));

   static const uint8_t double72[] = { 0x55, 0x08, 0x40, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
   CheckValue(double72, sizeof(double72), BACnetValueType::DOUBLE, _T("72"));

   static const uint8_t octetString[] = { 0x63, 0x12, 0x34, 0xFF };
   CheckValue(octetString, sizeof(octetString), BACnetValueType::OCTET_STRING, _T("1234FF"));

   static const uint8_t characterString[] = { 0x75, 0x19, 0x00, 'T', 'h', 'i', 's', ' ', 'i', 's', ' ', 'a', ' ', 'B', 'A', 'C', 'n', 'e', 't', ' ', 's', 't', 'r', 'i', 'n', 'g', '!' };
   CheckValue(characterString, sizeof(characterString), BACnetValueType::CHARACTER_STRING, _T("This is a BACnet string!"));

   static const uint8_t bitString[] = { 0x82, 0x03, 0xA8 };   // B'10101'
   CheckValue(bitString, sizeof(bitString), BACnetValueType::BIT_STRING, _T("21"));

   static const uint8_t statusFlags[] = { 0x82, 0x04, 0x40 };   // in-alarm=0, fault=1, overridden=0, out-of-service=0
   CheckValue(statusFlags, sizeof(statusFlags), BACnetValueType::BIT_STRING, _T("2"));

   static const uint8_t enumerated0[] = { 0x91, 0x00 };
   CheckValue(enumerated0, sizeof(enumerated0), BACnetValueType::ENUMERATED, _T("0"));

   static const uint8_t date[] = { 0xA4, 0x5B, 0x01, 0x18, 0x04 };   // January 24, 1991, Thursday
   CheckValue(date, sizeof(date), BACnetValueType::DATE, _T("1991-01-24"));

   static const uint8_t dateAnyYear[] = { 0xA4, 0xFF, 0x0C, 0x19, 0xFF };
   CheckValue(dateAnyYear, sizeof(dateAnyYear), BACnetValueType::DATE, _T("*-12-25"));

   static const uint8_t time[] = { 0xB4, 0x11, 0x23, 0x2D, 0x11 };   // 17:35:45.17
   CheckValue(time, sizeof(time), BACnetValueType::TIME, _T("17:35:45.17"));

   static const uint8_t objectId[] = { 0xC4, 0x00, 0xC0, 0x00, 0x0F };   // binary-input 15
   CheckValue(objectId, sizeof(objectId), BACnetValueType::OBJECT_ID, _T("BI:15"));

   static const uint8_t proprietaryObjectId[] = { 0xC4, 0x20, 0x00, 0x00, 0x01 };   // type 128, instance 1
   CheckValue(proprietaryObjectId, sizeof(proprietaryObjectId), BACnetValueType::OBJECT_ID, _T("128:1"));

   EndTest();
}

/**
 * Test values created by factory methods
 */
static void TestValueRoundTrip()
{
   StartTest(_T("Value encoding round trip"));

   CheckRoundTrip(BACnetValue::createUnsigned(0), _T("0"));
   CheckRoundTrip(BACnetValue::createUnsigned(255), _T("255"));
   CheckRoundTrip(BACnetValue::createUnsigned(256), _T("256"));
   CheckRoundTrip(BACnetValue::createUnsigned(_ULL(0xFFFFFFFFFFFFFFFF)), _T("18446744073709551615"));
   CheckRoundTrip(BACnetValue::createSigned(0), _T("0"));
   CheckRoundTrip(BACnetValue::createSigned(127), _T("127"));
   CheckRoundTrip(BACnetValue::createSigned(128), _T("128"));
   CheckRoundTrip(BACnetValue::createSigned(-128), _T("-128"));
   CheckRoundTrip(BACnetValue::createSigned(-129), _T("-129"));
   CheckRoundTrip(BACnetValue::createSigned(_LL(-9223372036854775807) - 1), _T("-9223372036854775808"));
   CheckRoundTrip(BACnetValue::createReal(-0.25f), _T("-0.25"));
   CheckRoundTrip(BACnetValue::createDouble(1234567.890625), _T("1234567.890625"));
   CheckRoundTrip(BACnetValue::createEnumerated(70000), _T("70000"));
   CheckRoundTrip(BACnetValue::createBoolean(true), _T("1"));
   CheckRoundTrip(BACnetValue::createNull(), _T("null"));
   CheckRoundTrip(BACnetValue::createDate(2026, 12, 20, 7), _T("2026-12-20"));
   CheckRoundTrip(BACnetValue::createTime(8, 5, 0, -1), _T("08:05:00"));
   CheckRoundTrip(BACnetValue::createObjectId(BACnetObjectId(BACNET_OBJECT_DEVICE, BACNET_WILDCARD_INSTANCE)), _T("DEV:4194303"));

   static const uint8_t octets[] = { 0x00, 0x01, 0xFE };
   CheckRoundTrip(BACnetValue::createOctetString(octets, sizeof(octets)), _T("0001FE"));

   // Long string needs extended length encoding (one and two octet forms)
   StringBuffer longText;
   for(int i = 0; i < 30; i++)
      longText.append(_T("0123456789"));
   CheckRoundTrip(BACnetValue::createCharacterString(longText), longText);
   CheckRoundTrip(BACnetValue::createCharacterString(_T("Zone \x041F")), _T("Zone \x041F"));

   bool bits[] = { false, true, false, false, true, true, false, false, true };
   BACnetValue *bitString = BACnetValue::createBitString(bits, 9);
   AssertEquals(static_cast<uint32_t>(bitString->getBitCount()), 9u);
   AssertTrue(bitString->getBit(1));
   AssertFalse(bitString->getBit(2));
   AssertTrue(bitString->getBit(8));
   AssertFalse(bitString->getBit(9));
   CheckRoundTrip(bitString, _T("306"));   // bits 1, 4, 5, 8

   BACnetValue *list = BACnetValue::createList();
   list->addElement(BACnetValue::createObjectId(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 1)));
   list->addElement(BACnetValue::createObjectId(BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 2)));
   CheckRoundTrip(list, _T("AI:1,AV:2"));

   EndTest();
}

/**
 * Test character sets other than UTF-8
 */
static void TestCharacterSets()
{
   StartTest(_T("Character sets"));

   static const uint8_t iso8859[] = { 0x75, 0x05, 0x05, 'C', 'a', 'f', 0xE9 };
   BACnetValue *value = BACnetValue::decode(iso8859, sizeof(iso8859));
   AssertNotNull(value);
   AssertEquals(value->toString().cstr(), _T("Caf\x00E9"));
   AssertEquals(static_cast<uint32_t>(value->getCharacterSet()), static_cast<uint32_t>(BACNET_CHARSET_ISO8859_1));
   AssertEquals(value->getUtf8String(), "Caf\xC3\xA9");
   delete value;

   static const uint8_t ucs2[] = { 0x75, 0x05, 0x04, 0x04, 0x1F, 0x00, 'A' };
   value = BACnetValue::decode(ucs2, sizeof(ucs2));
   AssertNotNull(value);
   AssertEquals(value->toString().cstr(), _T("\x041F" "A"));
   delete value;

   static const uint8_t ucs4[] = { 0x75, 0x05, 0x03, 0x00, 0x00, 0x00, 'Z' };
   value = BACnetValue::decode(ucs4, sizeof(ucs4));
   AssertNotNull(value);
   AssertEquals(value->toString().cstr(), _T("Z"));
   delete value;

   // JIS X 0208 is not supported and is returned as raw octets
   static const uint8_t jis[] = { 0x73, 0x02, 0x30, 0x21 };
   value = BACnetValue::decode(jis, sizeof(jis));
   AssertNotNull(value);
   AssertEquals(static_cast<int32_t>(value->getType()), static_cast<int32_t>(BACnetValueType::OCTET_STRING));
   AssertEquals(value->toString().cstr(), _T("3021"));
   delete value;

   EndTest();
}

/**
 * Test constructed and context tagged values
 */
static void TestConstructedValues()
{
   StartTest(_T("Constructed values"));

   // Priority array fragment: Null, Real 20.0, Null
   static const uint8_t priorityArray[] = { 0x00, 0x44, 0x41, 0xA0, 0x00, 0x00, 0x00 };
   BACnetValue *value = BACnetValue::decode(priorityArray, sizeof(priorityArray));
   AssertNotNull(value);
   AssertTrue(value->isList());
   AssertEquals(value->getElementCount(), 3);
   AssertTrue(value->getElement(0)->isNull());
   AssertEquals(value->getElement(1)->getAsDouble() == 20.0 ? 1 : 0, 1);
   AssertEquals(value->toString().cstr(), _T("null,20,null"));
   delete value;

   // Constructed value with nested context tags: [0]{ [1]5, [2]{ Unsigned 7 } }
   static const uint8_t constructed[] = { 0x0E, 0x19, 0x05, 0x2E, 0x21, 0x07, 0x2F, 0x0F };
   value = BACnetValue::decode(constructed, sizeof(constructed));
   AssertNotNull(value);
   AssertEquals(static_cast<int32_t>(value->getType()), static_cast<int32_t>(BACnetValueType::CONSTRUCTED));
   AssertEquals(value->toString().cstr(), _T("[0]{[1]05,[2]{7}}"));
   ByteStream out;
   value->encode(&out);
   AssertEquals(out.size(), static_cast<int>(sizeof(constructed)));
   AssertTrue(!memcmp(out.buffer(), constructed, sizeof(constructed)));
   delete value;

   // Empty value
   value = BACnetValue::decode(constructed, 0);
   AssertNotNull(value);
   AssertTrue(value->isList());
   AssertEquals(value->getElementCount(), 0);
   AssertEquals(value->toString().cstr(), _T(""));
   delete value;

   // Extended tag number (tag 20)
   static const uint8_t extendedTag[] = { 0xF9, 0x14, 0x2A };
   value = BACnetValue::decode(extendedTag, sizeof(extendedTag));
   AssertNotNull(value);
   AssertEquals(static_cast<int32_t>(value->getType()), static_cast<int32_t>(BACnetValueType::CONTEXT));
   AssertEquals(static_cast<uint32_t>(value->getContextTag()), 20u);
   delete value;

   EndTest();
}

/**
 * Test that malformed data is rejected
 */
static void TestMalformedValues()
{
   StartTest(_T("Malformed values"));

   static const uint8_t truncatedUnsigned[] = { 0x22, 0x01 };
   AssertNull(BACnetValue::decode(truncatedUnsigned, sizeof(truncatedUnsigned)));

   static const uint8_t truncatedLength[] = { 0x75 };
   AssertNull(BACnetValue::decode(truncatedLength, sizeof(truncatedLength)));

   static const uint8_t lengthBeyondBuffer[] = { 0x75, 0xFE, 0xFF, 0xFF, 0x00 };
   AssertNull(BACnetValue::decode(lengthBeyondBuffer, sizeof(lengthBeyondBuffer)));

   static const uint8_t badReal[] = { 0x43, 0x00, 0x00, 0x00 };
   AssertNull(BACnetValue::decode(badReal, sizeof(badReal)));

   static const uint8_t badBitString[] = { 0x82, 0x09, 0x00 };
   AssertNull(BACnetValue::decode(badBitString, sizeof(badBitString)));

   static const uint8_t unclosed[] = { 0x0E, 0x21, 0x01 };
   AssertNull(BACnetValue::decode(unclosed, sizeof(unclosed)));

   static const uint8_t strayClosing[] = { 0x0F };
   AssertNull(BACnetValue::decode(strayClosing, sizeof(strayClosing)));

   static const uint8_t mismatchedClosing[] = { 0x0E, 0x21, 0x01, 0x1F };
   AssertNull(BACnetValue::decode(mismatchedClosing, sizeof(mismatchedClosing)));

   static const uint8_t reservedTag[] = { 0xD1, 0x00 };
   AssertNull(BACnetValue::decode(reservedTag, sizeof(reservedTag)));

   // Nesting deeper than decoder limit
   uint8_t deep[64];
   for(int i = 0; i < 32; i++)
   {
      deep[i] = 0x0E;
      deep[63 - i] = 0x0F;
   }
   AssertNull(BACnetValue::decode(deep, sizeof(deep)));

   EndTest();
}

/**
 * Test property reference parsing
 */
static void TestPropertyReferenceParsing()
{
   StartTest(_T("Property reference parsing"));

   uint32_t device = 0, property, index;
   BACnetObjectId object;

   AssertTrue(BACnetParsePropertyReference(_T("AI:3"), &device, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 0u);
   AssertEquals(object.instance, 3u);
   AssertEquals(property, 85u);
   AssertEquals(index, BACNET_NO_INDEX);
   AssertEquals(device, 0u);

   AssertTrue(BACnetParsePropertyReference(_T("AV:12.units"), &device, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 2u);
   AssertEquals(property, 117u);

   AssertTrue(BACnetParsePropertyReference(_T("1201:BI:7.status-flags"), &device, &object, &property, &index));
   AssertEquals(device, 1201u);
   AssertEquals(static_cast<uint32_t>(object.type), 3u);
   AssertEquals(object.instance, 7u);
   AssertEquals(property, 111u);

   AssertTrue(BACnetParsePropertyReference(_T("DEV:1201.object-list[0]"), &device, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 8u);
   AssertEquals(property, 76u);
   AssertEquals(index, 0u);

   AssertTrue(BACnetParsePropertyReference(_T(" analog-value:1.85[16] "), nullptr, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 2u);
   AssertEquals(property, 85u);
   AssertEquals(index, 16u);

   AssertTrue(BACnetParsePropertyReference(_T("130:5.512"), nullptr, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 130u);
   AssertEquals(object.instance, 5u);
   AssertEquals(property, 512u);

   AssertTrue(BACnetParsePropertyReference(_T("msv:1.Present-Value"), nullptr, &object, &property, &index));
   AssertEquals(static_cast<uint32_t>(object.type), 19u);

   AssertFalse(BACnetParsePropertyReference(_T("1201:BI:7"), nullptr, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("XX:1"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:x"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:4194304"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("1024:1"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:1.no-such-property"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:1.units[1"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:1.units[1]x"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("AI:1.units[-1]"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T("1:2:AI:1"), &device, &object, &property, &index));
   AssertFalse(BACnetParsePropertyReference(_T(""), &device, &object, &property, &index));

   EndTest();
}

/**
 * Test names and text forms
 */
static void TestNames()
{
   StartTest(_T("Names and text forms"));

   AssertEquals(BACnetObjectTypeName(19), _T("multi-state-value"));
   AssertEquals(BACnetObjectTypeAbbreviation(8), _T("DEV"));
   AssertNull(BACnetObjectTypeName(500));
   AssertEquals(BACnetObjectTypeFromText(_T("ACC")), 23);
   AssertEquals(BACnetObjectTypeFromText(_T("Lighting-Output")), 54);
   AssertEquals(BACnetObjectTypeFromText(_T("1023")), 1023);
   AssertEquals(BACnetObjectTypeFromText(_T("1024")), -1);
   AssertEquals(BACnetPropertyName(85), _T("present-value"));
   AssertNull(BACnetPropertyName(9999));
   AssertEquals(BACnetPropertyFromText(_T("object-list")), static_cast<int64_t>(76));
   AssertEquals(BACnetPropertyFromText(_T("4194303")), static_cast<int64_t>(4194303));
   AssertEquals(BACnetPropertyFromText(_T("4194304")), static_cast<int64_t>(-1));
   AssertEquals(BACnetSystemStatusName(4), _T("non-operational"));
   AssertEquals(BACnetDecodeMaxApdu(5), 1476u);
   AssertEquals(BACnetDecodeMaxApdu(0), 50u);

   AssertTrue(BACnetResult(BACnetStatus::SUCCESS).deviceResponded());
   AssertTrue(BACnetResult(BACnetStatus::DEVICE_ERROR).deviceResponded());
   AssertTrue(BACnetResult(BACnetStatus::REJECT).deviceResponded());
   AssertTrue(BACnetResult(BACnetStatus::ABORT).deviceResponded());
   AssertTrue(BACnetResult(BACnetStatus::MALFORMED_RESPONSE).deviceResponded());
   AssertFalse(BACnetResult(BACnetStatus::TIMEOUT).deviceResponded());
   AssertFalse(BACnetResult(BACnetStatus::COMM_FAILURE).deviceResponded());
   AssertFalse(BACnetResult(BACnetStatus::INVALID_ARGUMENT).deviceResponded());

   BACnetResult result(BACnetStatus::DEVICE_ERROR);
   result.errorClass = 1;
   result.errorCode = 31;
   AssertEquals(result.toString().cstr(), _T("error (object: unknown-object [1:31])"));
   AssertTrue(result.isUnknownObjectOrProperty());

   result.status = BACnetStatus::ABORT;
   result.reason = 4;
   AssertEquals(result.toString().cstr(), _T("abort (segmentation-not-supported)"));

   BACnetAddress address(InetAddress::parse("10.0.0.1"));
   AssertEquals(address.toString().cstr(), _T("10.0.0.1:47808"));
   uint8_t mac = 5;
   address.setRemote(2001, &mac, 1);
   AssertEquals(address.toString().cstr(), _T("10.0.0.1:47808/2001:05"));

   EndTest();
}

/**
 * Fake device used for client tests
 */
#define FAKE_DEVICE_INSTANCE  1234
#define FAKE_OBJECT_COUNT     200

static SOCKET s_deviceSocket = INVALID_SOCKET;
static bool s_deviceStop = false;
static SOCKET s_secondDeviceSocket = INVALID_SOCKET;   // second device with the same instance; responds only to Who-Is
static bool s_rejectWildcard = false;
static bool s_iAmFromBoth = false;           // both devices respond to Who-Is sent to the first one
static bool s_iAmFromSecondOnly = false;     // only second device responds to Who-Is sent to the first one
static bool s_hugeObjectList = false;        // object list can be read only by element and has invalid size
static int s_av9Requests = 0;
static int s_av5Requests = 0;
static int s_av6Requests = 0;
static IntegerArray<int32_t> s_segmentAcks;
static IntegerArray<int32_t> s_rpmRequestSizes;
static Condition s_objectListSent(true);

/**
 * Encode context tagged unsigned value
 */
static void EncodeContext(ByteStream *out, uint8_t tag, uint32_t value)
{
   if (value < 256)
   {
      out->write(static_cast<BYTE>((tag << 4) | 0x09));
      out->write(static_cast<BYTE>(value));
   }
   else
   {
      out->write(static_cast<BYTE>((tag << 4) | 0x0A));
      out->writeB(static_cast<uint16_t>(value));
   }
}

/**
 * Encode context tagged object identifier
 */
static void EncodeContextObjectId(ByteStream *out, uint8_t tag, uint16_t type, uint32_t instance)
{
   out->write(static_cast<BYTE>((tag << 4) | 0x0C));
   out->writeB(BACnetObjectId(type, instance).encode());
}

/**
 * Send APDU from fake device
 */
static void DeviceSend(const struct sockaddr *peer, socklen_t peerLen, const ByteStream& apdu)
{
   ByteStream msg;
   msg.write(static_cast<BYTE>(0x81));
   msg.write(static_cast<BYTE>(0x0A));
   msg.writeB(static_cast<uint16_t>(apdu.size() + 6));
   msg.write(static_cast<BYTE>(0x01));
   msg.write(static_cast<BYTE>(0x00));
   msg.write(apdu.buffer(), apdu.size());
   sendto(s_deviceSocket, reinterpret_cast<const char*>(msg.buffer()), static_cast<int>(msg.size()), 0, peer, peerLen);
}

/**
 * Send Error PDU
 */
static void DeviceSendError(const struct sockaddr *peer, socklen_t peerLen, uint8_t invokeId, uint8_t service, uint8_t errorClass, uint8_t errorCode)
{
   ByteStream apdu;
   apdu.write(static_cast<BYTE>(0x50));
   apdu.write(invokeId);
   apdu.write(service);
   apdu.write(static_cast<BYTE>(0x91));
   apdu.write(errorClass);
   apdu.write(static_cast<BYTE>(0x91));
   apdu.write(errorCode);
   DeviceSend(peer, peerLen, apdu);
}

/**
 * Send I-Am from given socket
 */
static void DeviceSendIAm(SOCKET s, const struct sockaddr *peer, socklen_t peerLen)
{
   static const BYTE header[] = { 0x81, 0x0A, 0x00, 0x14, 0x01, 0x00, 0x10, 0x00 };
   static const BYTE tail[] = { 0x22, 0x05, 0xC4, 0x91, 0x00, 0x21, 0x07 };
   ByteStream msg;
   msg.write(header, sizeof(header));
   BACnetValue *v = BACnetValue::createObjectId(BACnetObjectId(BACNET_OBJECT_DEVICE, FAKE_DEVICE_INSTANCE));
   v->encode(&msg);
   delete v;
   msg.write(tail, sizeof(tail));
   sendto(s, reinterpret_cast<const char*>(msg.buffer()), static_cast<int>(msg.size()), 0, peer, peerLen);
}

/**
 * Send segments of response that never completes until client aborts the request (or for given time if it does not):
 * the same first segment repeatedly, or segments with correct sequence numbers and without data.
 */
static void DeviceSendEndlessSegments(const struct sockaddr *peer, socklen_t peerLen, uint8_t invokeId, bool repeatFirst, uint32_t maxTime)
{
   int64_t startTime = GetMonotonicClockTime();
   for(uint8_t sequence = 0; GetMonotonicClockTime() - startTime < maxTime; sequence++)
   {
      ByteStream apdu;
      apdu.write(static_cast<BYTE>(0x3C));
      apdu.write(invokeId);
      apdu.write(repeatFirst ? static_cast<BYTE>(0) : sequence);
      apdu.write(static_cast<BYTE>(1));   // proposed window size
      apdu.write(static_cast<BYTE>(12));  // ReadProperty
      DeviceSend(peer, peerLen, apdu);

      int64_t next = GetMonotonicClockTime() + 50;
      while(GetMonotonicClockTime() < next)
      {
         if (!SocketCanRead(s_deviceSocket, 10))
            continue;
         BYTE buffer[1500];
         int bytes = recv(s_deviceSocket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0);
         if ((bytes >= 9) && ((buffer[6] & 0xF0) == 0x70))
            return;   // Abort
      }
   }
}

/**
 * Wait for Segment-ACK and record its sequence number
 */
static void DeviceWaitSegmentAck()
{
   BYTE buffer[1500];
   if (!SocketCanRead(s_deviceSocket, 2000))
      return;
   int bytes = recv(s_deviceSocket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0);
   if ((bytes >= 10) && ((buffer[6] & 0xF0) == 0x40))
      s_segmentAcks.add(buffer[8]);
}

/**
 * Send ReadProperty response for object list as segmented message (segments of 300 octets, window size 2)
 */
static void DeviceSendObjectList(const struct sockaddr *peer, socklen_t peerLen, uint8_t invokeId)
{
   ByteStream data;
   EncodeContextObjectId(&data, 0, BACNET_OBJECT_DEVICE, FAKE_DEVICE_INSTANCE);
   EncodeContext(&data, 1, BACNET_PROP_OBJECT_LIST);
   data.write(static_cast<BYTE>(0x3E));
   for(int i = 0; i < FAKE_OBJECT_COUNT; i++)
   {
      BACnetValue *v = BACnetValue::createObjectId(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, i));
      v->encode(&data);
      delete v;
   }
   data.write(static_cast<BYTE>(0x3F));

   uint8_t sequence = 0;
   for(size_t offset = 0; offset < data.size(); offset += 300, sequence++)
   {
      size_t chunk = std::min(static_cast<size_t>(300), data.size() - offset);
      bool last = (offset + chunk >= data.size());
      ByteStream apdu;
      apdu.write(static_cast<BYTE>(last ? 0x38 : 0x3C));
      apdu.write(invokeId);
      apdu.write(sequence);
      apdu.write(static_cast<BYTE>(2));   // proposed window size
      apdu.write(static_cast<BYTE>(12));  // ReadProperty
      apdu.write(data.buffer() + offset, chunk);
      DeviceSend(peer, peerLen, apdu);
      if (last || (sequence % 2 == 1))
         DeviceWaitSegmentAck();
   }
   s_objectListSent.set();
}

/**
 * Handle ReadProperty request
 */
static void DeviceReadProperty(const struct sockaddr *peer, socklen_t peerLen, uint8_t invokeId, const BYTE *data, size_t size)
{
   if ((size < 7) || (data[0] != 0x0C))
      return;
   BACnetObjectId object = BACnetObjectId::decode((static_cast<uint32_t>(data[1]) << 24) | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 8) | data[4]);
   uint32_t property = (data[5] == 0x19) ? data[6] : ((static_cast<uint32_t>(data[6]) << 8) | data[7]);
   if ((object.type == BACNET_OBJECT_DEVICE) && (object.instance == BACNET_WILDCARD_INSTANCE))
   {
      if (s_rejectWildcard)
      {
         DeviceSendError(peer, peerLen, invokeId, 12, 1, 31);   // object: unknown-object
         return;
      }
      object.instance = FAKE_DEVICE_INSTANCE;
   }

   BACnetValue *value = nullptr;
   if ((object.type == BACNET_OBJECT_DEVICE) && (object.instance == FAKE_DEVICE_INSTANCE))
   {
      if (property == BACNET_PROP_OBJECT_IDENTIFIER)
         value = BACnetValue::createObjectId(object);
      else if ((property == BACNET_PROP_OBJECT_LIST) && s_hugeObjectList)
      {
         if ((size < 9) || (data[7] != 0x29) || (data[8] != 0))
         {
            ByteStream apdu;
            apdu.write(static_cast<BYTE>(0x71));
            apdu.write(invokeId);
            apdu.write(static_cast<BYTE>(4));   // segmentation-not-supported
            DeviceSend(peer, peerLen, apdu);
            return;
         }
         value = BACnetValue::createUnsigned(0xFFFFFFF8);
      }
      else if (property == BACNET_PROP_OBJECT_LIST)
      {
         DeviceSendObjectList(peer, peerLen, invokeId);
         return;
      }
      else if (property == BACNET_PROP_OBJECT_NAME)
         value = BACnetValue::createCharacterString(_T("Fake device"));
   }
   else if (object.type == BACNET_OBJECT_ANALOG_INPUT)
   {
      if (object.instance > 10)
      {
         DeviceSendError(peer, peerLen, invokeId, 12, 1, 31);   // object: unknown-object
         return;
      }
      if (property == BACNET_PROP_PRESENT_VALUE)
         value = BACnetValue::createReal(21.5f + object.instance);
      else if (property == BACNET_PROP_UNITS)
         value = BACnetValue::createEnumerated(62);   // degrees-celsius
   }
   else if ((object.type == BACNET_OBJECT_ANALOG_VALUE) && (object.instance == 5))
   {
      if (s_av5Requests++ == 0)
         return;  // drop first request to test retransmission
      value = BACnetValue::createUnsigned(5);
   }
   else if ((object.type == BACNET_OBJECT_ANALOG_VALUE) && (object.instance == 6))
   {
      s_av6Requests++;
      return;  // never answered
   }
   else if ((object.type == BACNET_OBJECT_ANALOG_VALUE) && ((object.instance == 7) || (object.instance == 8)))
   {
      DeviceSendEndlessSegments(peer, peerLen, invokeId, object.instance == 7, 6000);
      return;
   }
   else if ((object.type == BACNET_OBJECT_ANALOG_VALUE) && (object.instance == 9))
   {
      if (s_av9Requests++ == 0)
         object.instance = 1;    // first response is for another object
      value = BACnetValue::createUnsigned(object.instance);
   }
   else if ((object.type == BACNET_OBJECT_ANALOG_VALUE) && (object.instance == 10))
   {
      // Response in Forwarded-NPDU sent by second device with address of the first one inside
      SockAddrBuffer sa;
      socklen_t len = sizeof(sa);
      getsockname(s_deviceSocket, &sa.sa, &len);
      static const BYTE header[] = { 0x81, 0x04, 0x00, 0x1A, 0x7F, 0x00, 0x00, 0x01 };
      ByteStream msg;
      msg.write(header, sizeof(header));
      msg.writeB(static_cast<uint16_t>(ntohs(sa.sa4.sin_port)));
      msg.write(static_cast<BYTE>(0x01));
      msg.write(static_cast<BYTE>(0x00));
      msg.write(static_cast<BYTE>(0x30));
      msg.write(invokeId);
      msg.write(static_cast<BYTE>(12));
      EncodeContextObjectId(&msg, 0, object.type, object.instance);
      EncodeContext(&msg, 1, property);
      msg.write(static_cast<BYTE>(0x3E));
      msg.write(static_cast<BYTE>(0x21));
      msg.write(static_cast<BYTE>(10));
      msg.write(static_cast<BYTE>(0x3F));
      sendto(s_secondDeviceSocket, reinterpret_cast<const char*>(msg.buffer()), static_cast<int>(msg.size()), 0, peer, peerLen);
      return;
   }

   if (value == nullptr)
   {
      DeviceSendError(peer, peerLen, invokeId, 12, 2, 32);   // property: unknown-property
      return;
   }

   ByteStream apdu;
   apdu.write(static_cast<BYTE>(0x30));
   apdu.write(invokeId);
   apdu.write(static_cast<BYTE>(12));
   EncodeContextObjectId(&apdu, 0, object.type, object.instance);
   EncodeContext(&apdu, 1, property);
   apdu.write(static_cast<BYTE>(0x3E));
   value->encode(&apdu);
   apdu.write(static_cast<BYTE>(0x3F));
   delete value;
   DeviceSend(peer, peerLen, apdu);
}

/**
 * Handle ReadPropertyMultiple request. Behavior depends on first object in request:
 *    AI:2 - reject as unrecognized service
 *    AI:3 - abort with segmentation-not-supported
 *    AI:5 - response ends within value of property "units"
 *    otherwise - read device object name, vendor name and model name (model name returns error)
 */
static void DeviceReadPropertyMultiple(const struct sockaddr *peer, socklen_t peerLen, uint8_t invokeId, const BYTE *data, size_t size)
{
   s_rpmRequestSizes.add(static_cast<int32_t>(size));
   if ((size < 5) || (data[0] != 0x0C))
      return;
   BACnetObjectId object = BACnetObjectId::decode((static_cast<uint32_t>(data[1]) << 24) | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 8) | data[4]);

   ByteStream apdu;
   if (object.equals(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 2)))
   {
      apdu.write(static_cast<BYTE>(0x60));
      apdu.write(invokeId);
      apdu.write(static_cast<BYTE>(9));
      DeviceSend(peer, peerLen, apdu);
      return;
   }
   if (object.equals(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 3)))
   {
      apdu.write(static_cast<BYTE>(0x71));
      apdu.write(invokeId);
      apdu.write(static_cast<BYTE>(4));
      DeviceSend(peer, peerLen, apdu);
      return;
   }

   apdu.write(static_cast<BYTE>(0x30));
   apdu.write(invokeId);
   apdu.write(static_cast<BYTE>(14));

   // Walk request: object id, opening tag 1, property references, closing tag 1
   size_t pos = 0;
   while(pos + 6 <= size)
   {
      if (data[pos] != 0x0C)
         return;
      BACnetObjectId oid = BACnetObjectId::decode((static_cast<uint32_t>(data[pos + 1]) << 24) | (static_cast<uint32_t>(data[pos + 2]) << 16) | (static_cast<uint32_t>(data[pos + 3]) << 8) | data[pos + 4]);
      if (data[pos + 5] != 0x1E)
         return;
      pos += 6;
      if ((oid.type == BACNET_OBJECT_DEVICE) && (oid.instance == BACNET_WILDCARD_INSTANCE))
         oid.instance = FAKE_DEVICE_INSTANCE;
      EncodeContextObjectId(&apdu, 0, oid.type, oid.instance);
      apdu.write(static_cast<BYTE>(0x1E));
      while((pos < size) && (data[pos] != 0x1F))
      {
         uint32_t property;
         if (data[pos] == 0x09)
         {
            property = data[pos + 1];
            pos += 2;
         }
         else if (data[pos] == 0x0A)
         {
            property = (static_cast<uint32_t>(data[pos + 1]) << 8) | data[pos + 2];
            pos += 3;
         }
         else
         {
            return;
         }
         uint32_t index = BACNET_NO_INDEX;
         if ((pos < size) && (data[pos] == 0x19))
         {
            index = data[pos + 1];
            pos += 2;
         }

         EncodeContext(&apdu, 2, property);
         if (index != BACNET_NO_INDEX)
            EncodeContext(&apdu, 3, index);

         if ((oid.type == BACNET_OBJECT_ANALOG_INPUT) && (oid.instance > 10))
         {
            // object: unknown-object
            apdu.write(static_cast<BYTE>(0x5E));
            apdu.write(static_cast<BYTE>(0x91));
            apdu.write(static_cast<BYTE>(1));
            apdu.write(static_cast<BYTE>(0x91));
            apdu.write(static_cast<BYTE>(31));
            apdu.write(static_cast<BYTE>(0x5F));
            continue;
         }

         if (oid.equals(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 5)) && (property == BACNET_PROP_UNITS))
         {
            apdu.write(static_cast<BYTE>(0x4E));
            apdu.write(static_cast<BYTE>(0x44));   // Real without content
            DeviceSend(peer, peerLen, apdu);
            return;
         }

         BACnetValue *value = nullptr;
         if (oid.type == BACNET_OBJECT_DEVICE)
         {
            if (property == BACNET_PROP_OBJECT_NAME)
               value = BACnetValue::createCharacterString(_T("Fake device"));
            else if (property == BACNET_PROP_VENDOR_NAME)
               value = BACnetValue::createCharacterString(_T("NetXMS Test"));
            else if (property == BACNET_PROP_VENDOR_IDENTIFIER)
               value = BACnetValue::createUnsigned(999);
            else if (property == BACNET_PROP_SYSTEM_STATUS)
               value = BACnetValue::createEnumerated(0);
            else if (property == BACNET_PROP_SEGMENTATION_SUPPORTED)
               value = BACnetValue::createEnumerated(0);
         }
         else if (oid.type == BACNET_OBJECT_ANALOG_INPUT)
         {
            if (property == BACNET_PROP_PRESENT_VALUE)
               value = BACnetValue::createReal(21.5f + oid.instance);
         }

         if (value != nullptr)
         {
            apdu.write(static_cast<BYTE>(0x4E));
            value->encode(&apdu);
            apdu.write(static_cast<BYTE>(0x4F));
            delete value;
         }
         else
         {
            apdu.write(static_cast<BYTE>(0x5E));
            apdu.write(static_cast<BYTE>(0x91));
            apdu.write(static_cast<BYTE>(2));
            apdu.write(static_cast<BYTE>(0x91));
            apdu.write(static_cast<BYTE>(32));
            apdu.write(static_cast<BYTE>(0x5F));
         }
      }
      pos++;   // closing tag 1
      apdu.write(static_cast<BYTE>(0x1F));
   }
   DeviceSend(peer, peerLen, apdu);
}

/**
 * Fake device thread
 */
static void FakeDeviceThread()
{
   BYTE buffer[1500];
   while(!s_deviceStop)
   {
      if (SocketCanRead(s_secondDeviceSocket, 0))
      {
         SockAddrBuffer peer;
         socklen_t peerLen = sizeof(peer);
         if (recvfrom(s_secondDeviceSocket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, &peer.sa, &peerLen) > 0)
            DeviceSendIAm(s_secondDeviceSocket, &peer.sa, peerLen);
      }

      if (!SocketCanRead(s_deviceSocket, 50))
         continue;

      SockAddrBuffer peer;
      socklen_t peerLen = sizeof(peer);
      int bytes = recvfrom(s_deviceSocket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, &peer.sa, &peerLen);
      if ((bytes < 8) || (buffer[0] != 0x81) || (buffer[4] != 0x01))
         continue;

      // Skip destination specifier (requests sent through device as router, for example global Who-Is)
      size_t apduOffset = 6;
      if (buffer[5] & 0x20)
      {
         if (bytes < 10)
            continue;
         apduOffset = 6 + 3 + buffer[8] + 1;
         if (static_cast<size_t>(bytes) <= apduOffset)
            continue;
      }
      const BYTE *apdu = buffer + apduOffset;
      size_t apduSize = bytes - apduOffset;
      if (((apdu[0] & 0xF0) == 0x10) && (apdu[1] == 8))
      {
         // Who-Is - respond with I-Am
         if (s_iAmFromBoth || s_iAmFromSecondOnly)
            DeviceSendIAm(s_secondDeviceSocket, &peer.sa, peerLen);
         if (!s_iAmFromSecondOnly)
            DeviceSendIAm(s_deviceSocket, &peer.sa, peerLen);
      }
      else if (((apdu[0] & 0xF0) == 0x00) && (apduSize >= 4))
      {
         if (apdu[3] == 12)
            DeviceReadProperty(&peer.sa, peerLen, apdu[2], apdu + 4, apduSize - 4);
         else if (apdu[3] == 14)
            DeviceReadPropertyMultiple(&peer.sa, peerLen, apdu[2], apdu + 4, apduSize - 4);
      }
   }
}

/**
 * Test client against fake device on loopback
 */
static void TestClient()
{
   StartTest(_T("Client - start"));
   s_deviceSocket = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   AssertTrue(s_deviceSocket != INVALID_SOCKET);
   SockAddrBuffer sa;
   memset(&sa, 0, sizeof(sa));
   sa.sa4.sin_family = AF_INET;
   sa.sa4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   AssertTrue(bind(s_deviceSocket, &sa.sa, sizeof(struct sockaddr_in)) == 0);
   socklen_t len = sizeof(sa);
   AssertTrue(getsockname(s_deviceSocket, &sa.sa, &len) == 0);
   uint16_t devicePort = ntohs(sa.sa4.sin_port);
   s_secondDeviceSocket = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   AssertTrue(s_secondDeviceSocket != INVALID_SOCKET);
   sa.sa4.sin_port = 0;
   AssertTrue(bind(s_secondDeviceSocket, &sa.sa, sizeof(struct sockaddr_in)) == 0);
   len = sizeof(sa);
   AssertTrue(getsockname(s_secondDeviceSocket, &sa.sa, &len) == 0);
   uint16_t secondDevicePort = ntohs(sa.sa4.sin_port);
   THREAD deviceThread = ThreadCreateEx(FakeDeviceThread);

   BACnetClient client;
   client.setTimeout(300);
   client.setRetries(1);
   AssertTrue(client.start(InetAddress::LOOPBACK, 0));
   AssertTrue(client.getLocalPort() != 0);
   BACnetAddress device(InetAddress::LOOPBACK, devicePort);
   BACnetAddress secondDevice(InetAddress::LOOPBACK, secondDevicePort);
   EndTest();

   StartTest(_T("Client - identify device"));
   uint32_t instance = 0;
   BACnetResult result = client.identifyDevice(device, &instance);
   AssertTrue(result.isSuccess());
   AssertEquals(instance, static_cast<uint32_t>(FAKE_DEVICE_INSTANCE));

   // Device that does not accept wildcard instance is identified by Who-Is
   s_rejectWildcard = true;
   instance = 0;
   result = client.identifyDevice(device, &instance);
   s_rejectWildcard = false;
   AssertTrue(result.isSuccess());
   AssertEquals(instance, static_cast<uint32_t>(FAKE_DEVICE_INSTANCE));
   EndTest();

   StartTest(_T("Client - ReadProperty"));
   BACnetValue *value;
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 1), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   AssertTrue(result.isSuccess());
   AssertNotNull(value);
   AssertEquals(value->toString().cstr(), _T("22.5"));
   delete value;

   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 99), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::DEVICE_ERROR));
   AssertEquals(result.errorClass, 1u);
   AssertEquals(result.errorCode, 31u);
   AssertTrue(result.isUnknownObjectOrProperty());
   AssertNull(value);
   EndTest();

   StartTest(_T("Client - retransmission"));
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 5), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   AssertTrue(result.isSuccess());
   AssertEquals(value->toString().cstr(), _T("5"));
   AssertEquals(s_av5Requests, 2);
   delete value;
   EndTest();

   StartTest(_T("Client - timeout"));
   int64_t startTime = GetMonotonicClockTime();
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 6), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   int64_t elapsed = GetMonotonicClockTime() - startTime;
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertEquals(s_av6Requests, 2);
   AssertTrue(elapsed >= 550);
   EndTest();

   StartTest(_T("Client - response for another object"));
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 9), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   AssertTrue(result.isSuccess());
   AssertEquals(value->toString().cstr(), _T("9"));
   AssertEquals(s_av9Requests, 2);
   delete value;
   EndTest();

   StartTest(_T("Client - forwarded response to confirmed request"));
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 10), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertNull(value);
   EndTest();

   StartTest(_T("Client - repeated first segment"));
   startTime = GetMonotonicClockTime();
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 7), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   elapsed = GetMonotonicClockTime() - startTime;
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertTrue(elapsed < 2000);
   EndTest();

   StartTest(_T("Client - endless segmented response"));
   startTime = GetMonotonicClockTime();
   result = client.readProperty(device, BACnetObjectId(BACNET_OBJECT_ANALOG_VALUE, 8), BACNET_PROP_PRESENT_VALUE, BACNET_NO_INDEX, &value);
   elapsed = GetMonotonicClockTime() - startTime;
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertTrue((elapsed >= 2900) && (elapsed < 5000));
   EndTest();

   StartTest(_T("Client - segmented response"));
   StructArray<BACnetObjectId> objects;
   result = client.readObjectList(device, FAKE_DEVICE_INSTANCE, &objects);
   AssertTrue(result.isSuccess());
   AssertEquals(objects.size(), FAKE_OBJECT_COUNT);
   AssertEquals(objects.get(0)->toString().cstr(), _T("AI:0"));
   AssertEquals(objects.get(FAKE_OBJECT_COUNT - 1)->instance, static_cast<uint32_t>(FAKE_OBJECT_COUNT - 1));
   AssertTrue(s_objectListSent.wait(5000));   // Final Segment-ACK is recorded by device thread after client returns
   AssertEquals(s_segmentAcks.size(), 2);
   AssertEquals(s_segmentAcks.get(0), 1);
   AssertEquals(s_segmentAcks.get(1), 3);
   EndTest();

   StartTest(_T("Client - invalid size of object list"));
   s_hugeObjectList = true;
   objects.clear();
   result = client.readObjectList(device, FAKE_DEVICE_INSTANCE, &objects);
   s_hugeObjectList = false;
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::MALFORMED_RESPONSE));
   AssertTrue(result.deviceResponded());
   AssertEquals(objects.size(), 0);
   EndTest();

   StartTest(_T("Client - ReadPropertyMultiple"));
   BACnetDeviceInfo info;
   result = client.readDeviceInfo(device, FAKE_DEVICE_INSTANCE, &info);
   AssertTrue(result.isSuccess());
   AssertEquals(info.objectName.cstr(), _T("Fake device"));
   AssertEquals(info.vendorName.cstr(), _T("NetXMS Test"));
   AssertEquals(info.vendorId, 999u);
   AssertEquals(info.modelName.cstr(), _T(""));
   AssertEquals(info.systemStatus, 0);
   AssertEquals(info.segmentation, 0);
   AssertEquals(info.protocolVersion, -1);
   EndTest();

   StartTest(_T("Client - ReadPropertyMultiple fallback to ReadProperty"));
   ObjectArray<BACnetPropertyAccess> requests(4, 4, Ownership::True);
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 2), BACNET_PROP_PRESENT_VALUE));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 2), BACNET_PROP_UNITS));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 2), BACNET_PROP_STATUS_FLAGS));
   client.readPropertyMultiple(device, &requests);
   AssertTrue(requests.get(0)->result.isSuccess());
   AssertEquals(requests.get(0)->value->toString().cstr(), _T("23.5"));
   AssertTrue(requests.get(1)->result.isSuccess());
   AssertEquals(requests.get(1)->value->toString().cstr(), _T("62"));
   AssertTrue(requests.get(2)->result.isUnknownObjectOrProperty());
   AssertNull(requests.get(2)->value);
   EndTest();

   StartTest(_T("Client - ReadPropertyMultiple split on abort"));
   requests.clear();
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 3), BACNET_PROP_PRESENT_VALUE));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 3), BACNET_PROP_UNITS));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 4), BACNET_PROP_PRESENT_VALUE));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 99), BACNET_PROP_PRESENT_VALUE));
   s_rpmRequestSizes.clear();
   client.readPropertyMultiple(device, &requests);
   AssertTrue(requests.get(0)->result.isSuccess());
   AssertEquals(requests.get(0)->value->toString().cstr(), _T("24.5"));
   AssertTrue(requests.get(1)->result.isSuccess());
   AssertTrue(requests.get(2)->result.isSuccess());
   AssertEquals(requests.get(2)->value->toString().cstr(), _T("25.5"));
   AssertEquals(static_cast<int32_t>(requests.get(3)->result.status), static_cast<int32_t>(BACnetStatus::DEVICE_ERROR));
   AssertEquals(s_rpmRequestSizes.size(), 3);   // whole batch, first half (aborted), second half
   EndTest();

   StartTest(_T("Client - ReadPropertyMultiple with malformed value"));
   requests.clear();
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 5), BACNET_PROP_PRESENT_VALUE));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 5), BACNET_PROP_UNITS));
   requests.add(new BACnetPropertyAccess(BACnetObjectId(BACNET_OBJECT_ANALOG_INPUT, 5), BACNET_PROP_STATUS_FLAGS));
   client.readPropertyMultiple(device, &requests);
   AssertTrue(requests.get(0)->result.isSuccess());
   AssertEquals(requests.get(0)->value->toString().cstr(), _T("26.5"));
   AssertEquals(static_cast<int32_t>(requests.get(1)->result.status), static_cast<int32_t>(BACnetStatus::MALFORMED_RESPONSE));
   AssertTrue(requests.get(1)->result.deviceResponded());
   AssertNull(requests.get(1)->value);
   AssertEquals(static_cast<int32_t>(requests.get(2)->result.status), static_cast<int32_t>(BACnetStatus::MALFORMED_RESPONSE));
   EndTest();

   StartTest(_T("Client - Who-Is"));
   StructArray<BACnetDeviceBinding> *devices = client.whoIs(device, 0, BACNET_WILDCARD_INSTANCE, 300);
   AssertEquals(devices->size(), 1);
   AssertEquals(devices->get(0)->instance, static_cast<uint32_t>(FAKE_DEVICE_INSTANCE));
   AssertEquals(devices->get(0)->maxApdu, 1476u);
   AssertEquals(static_cast<uint32_t>(devices->get(0)->vendorId), 7u);
   AssertEquals(static_cast<uint32_t>(devices->get(0)->address.port), static_cast<uint32_t>(devicePort));
   delete devices;

   devices = client.whoIs(device, 1, 1000, 300);
   AssertEquals(devices->size(), 0);
   delete devices;

   // Devices with the same instance and different addresses
   s_iAmFromBoth = true;
   devices = client.whoIs(device, 0, BACNET_WILDCARD_INSTANCE, 300);
   s_iAmFromBoth = false;
   AssertEquals(devices->size(), 2);
   AssertFalse(devices->get(0)->address.equals(devices->get(1)->address));
   delete devices;
   EndTest();

   StartTest(_T("Client - device address resolution"));
   BACnetDeviceBinding binding;
   AssertFalse(client.getCachedBinding(device, FAKE_DEVICE_INSTANCE, &binding));   // I-Am received by Who-Is above is not cached
   AssertFalse(client.resolveDevice(4321, device, 300, &binding));

   // I-Am from address other than the one the device is resolved through
   s_iAmFromSecondOnly = true;
   AssertFalse(client.resolveDevice(FAKE_DEVICE_INSTANCE, device, 300, &binding));
   s_iAmFromSecondOnly = false;
   AssertFalse(client.getCachedBinding(device, FAKE_DEVICE_INSTANCE, &binding));

   // The same instance resolved through different addresses
   AssertTrue(client.resolveDevice(FAKE_DEVICE_INSTANCE, device, 1000, &binding));
   AssertEquals(binding.instance, static_cast<uint32_t>(FAKE_DEVICE_INSTANCE));
   AssertTrue(binding.address.equals(device));
   AssertTrue(client.resolveDevice(FAKE_DEVICE_INSTANCE, secondDevice, 1000, &binding));
   AssertTrue(binding.address.equals(secondDevice));
   AssertTrue(client.getCachedBinding(device, FAKE_DEVICE_INSTANCE, &binding));
   AssertTrue(binding.address.equals(device));

   client.invalidateBinding(device, FAKE_DEVICE_INSTANCE);
   AssertFalse(client.getCachedBinding(device, FAKE_DEVICE_INSTANCE, &binding));
   AssertTrue(client.getCachedBinding(secondDevice, FAKE_DEVICE_INSTANCE, &binding));
   EndTest();

   StartTest(_T("Client - range scan"));
   devices = client.scanRange(InetAddress::LOOPBACK, InetAddress::LOOPBACK, devicePort, 300);
   AssertEquals(devices->size(), 1);
   AssertEquals(devices->get(0)->instance, static_cast<uint32_t>(FAKE_DEVICE_INSTANCE));
   delete devices;
   devices = client.scanRange(InetAddress::parse("127.0.0.2"), InetAddress::parse("127.0.0.3"), devicePort, 200);
   AssertEquals(devices->size(), 0);
   delete devices;
   EndTest();

   StartTest(_T("Client - read property by reference"));
   result = client.readPropertyReference(device, FAKE_DEVICE_INSTANCE, _T("AI:4"), &value);
   AssertTrue(result.isSuccess());
   AssertEquals(value->toString().cstr(), _T("25.5"));
   delete value;
   result = client.readPropertyReference(device, FAKE_DEVICE_INSTANCE, _T("1234:AI:1.units"), &value);
   AssertTrue(result.isSuccess());
   AssertEquals(value->toString().cstr(), _T("62"));
   delete value;
   result = client.readPropertyReference(device, FAKE_DEVICE_INSTANCE, _T("no such object"), &value);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::INVALID_ARGUMENT));
   AssertNull(value);
   result = client.readPropertyReference(device, FAKE_DEVICE_INSTANCE, _T("AI:99"), &value);
   AssertTrue(result.deviceResponded());
   AssertTrue(result.isUnknownObjectOrProperty());
   EndTest();

   StartTest(_T("Client - device located behind address"));
   // Device instance at address is unknown, so device is located by global Who-Is sent to that address
   client.invalidateBinding(device, FAKE_DEVICE_INSTANCE);
   result = client.readPropertyReference(device, BACNET_WILDCARD_INSTANCE, _T("1234:AI:2"), &value);
   AssertTrue(result.isSuccess());
   AssertEquals(value->toString().cstr(), _T("23.5"));
   delete value;
   AssertTrue(client.getCachedBinding(device, FAKE_DEVICE_INSTANCE, &binding));
   client.invalidateBinding(device, FAKE_DEVICE_INSTANCE);
   BACnetDeviceInfo routedInfo;
   result = client.readDeviceInfo(device, BACNET_WILDCARD_INSTANCE, FAKE_DEVICE_INSTANCE, &routedInfo);
   AssertTrue(result.isSuccess());
   AssertEquals(routedInfo.objectName.cstr(), _T("Fake device"));
   result = client.readDeviceInfo(device, FAKE_DEVICE_INSTANCE, 4321, &routedInfo);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   result = client.readPropertyReference(device, FAKE_DEVICE_INSTANCE, _T("4321:AI:1"), &value);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertNull(value);
   EndTest();

   StartTest(_T("Client - device objects"));
   ObjectArray<BACnetObjectInfo> deviceObjects(64, 64, Ownership::True);
   result = client.readDeviceObjects(device, FAKE_DEVICE_INSTANCE, FAKE_DEVICE_INSTANCE, &deviceObjects);
   AssertTrue(result.isSuccess());
   AssertEquals(deviceObjects.size(), FAKE_OBJECT_COUNT);
   AssertEquals(deviceObjects.get(4)->id.toString().cstr(), _T("AI:4"));
   AssertEquals(deviceObjects.get(4)->presentValue.cstr(), _T("25.5"));
   AssertTrue(deviceObjects.get(4)->name.isEmpty());   // fake device has no object names
   AssertEquals(deviceObjects.get(4)->units, -1);
   AssertTrue(deviceObjects.get(50)->presentValue.isEmpty());   // unknown object
   deviceObjects.clear();
   result = client.readDeviceObjects(device, FAKE_DEVICE_INSTANCE, 4321, &deviceObjects);
   AssertEquals(static_cast<int32_t>(result.status), static_cast<int32_t>(BACnetStatus::TIMEOUT));
   AssertEquals(deviceObjects.size(), 0);
   AssertEquals(BACnetEngineeringUnitsName(62), _T("degrees-celsius"));
   AssertNull(BACnetEngineeringUnitsName(20000));
   EndTest();

   client.stop();
   s_deviceStop = true;
   ThreadJoin(deviceThread);
   closesocket(s_deviceSocket);
   closesocket(s_secondDeviceSocket);
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

#ifdef _WIN32
   WSADATA wsaData;
   if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
   {
      _tprintf(_T("WSAStartup failed\n"));
      return 1;
   }
#endif

   TestApplicationValues();
   TestValueRoundTrip();
   TestCharacterSets();
   TestConstructedValues();
   TestMalformedValues();
   TestPropertyReferenceParsing();
   TestNames();
   TestClient();
   return 0;
}
