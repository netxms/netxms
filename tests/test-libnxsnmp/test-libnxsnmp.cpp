#include <nms_common.h>
#include <nms_util.h>
#include <nxsnmp.h>
#include <testtools.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(test-libnxsnmp)

static uint32_t s_sysDescription[] = { 1, 3, 6, 1, 2, 1, 1, 1, 0 };
static SNMP_ObjectId s_oidSysDescription(s_sysDescription, sizeof(s_sysDescription) / sizeof(uint32_t));
static uint32_t s_unsignedTest[] = { 1, 3, 6, 1, 2, 1, 1, 2164260864, 0 };
static uint32_t s_sysLocation[] = { 1, 3, 6, 1, 2, 1, 1, 6, 0 };
static SNMP_ObjectId s_oidSysLocation(s_sysLocation, sizeof(s_sysLocation) / sizeof(uint32_t));
static uint32_t s_system[] = { 1, 3, 6, 1, 2, 1, 1 };
static SNMP_ObjectId s_oidSystem(s_system, sizeof(s_system) / sizeof(uint32_t));
static uint32_t s_longOid[] = { 1, 3, 6, 1, 4, 1, 7562, 84, 748, 256, 12345, 11, 0 };

/**
 * Test OID conversion
 */
static void TestOidConversion()
{
   wchar_t textW[256], smallTextW[16];
   char textA[256], smallTextA[16];
   uint32_t bin[256];

   StartTest(_T("SNMPConvertOIDToTextW"));
   SnmpConvertOIDToTextW(9, s_sysDescription, textW, 256);
   AssertTrue(!wcscmp(textW, L"1.3.6.1.2.1.1.1.0"));
   EndTest();

   StartTest(_T("SNMPConvertOIDToTextW - handling high bit set"));
   SnmpConvertOIDToTextW(9, s_unsignedTest, textW, 256);
   AssertTrue(!wcscmp(textW, L"1.3.6.1.2.1.1.2164260864.0"));
   EndTest();

   StartTest(_T("SNMPConvertOIDToTextW - truncation"));
   SnmpConvertOIDToTextW(14, s_longOid, smallTextW, 16);
   AssertTrue(!wcscmp(smallTextW, L"1.3.6.1.4.1.756"));
   SecureZeroMemory(smallTextW, sizeof(smallTextW));
   SnmpConvertOIDToTextW(14, s_longOid, smallTextW, 13);
   AssertTrue(!wcscmp(smallTextW, L"1.3.6.1.4.1."));
   EndTest();

   StartTest(_T("SNMPConvertOIDToTextA"));
   SnmpConvertOIDToTextA(9, s_sysDescription, textA, 256);
   AssertTrue(!strcmp(textA, "1.3.6.1.2.1.1.1.0"));
   EndTest();

   StartTest(_T("SNMPConvertOIDToTextA - handling high bit set"));
   SnmpConvertOIDToTextA(9, s_unsignedTest, textA, 256);
   AssertTrue(!strcmp(textA, "1.3.6.1.2.1.1.2164260864.0"));
   EndTest();

   StartTest(_T("SNMPConvertOIDToTextA - truncation"));
   SnmpConvertOIDToTextA(14, s_longOid, smallTextA, 16);
   AssertTrue(!strcmp(smallTextA, "1.3.6.1.4.1.756"));
   SecureZeroMemory(smallTextW, sizeof(smallTextA));
   SnmpConvertOIDToTextA(14, s_longOid, smallTextA, 13);
   AssertTrue(!strcmp(smallTextA, "1.3.6.1.4.1."));
   EndTest();

   StartTest(_T("SNMPParseOID"));
   AssertEquals(SnmpParseOID(_T("1.3.6.1.2.1.1.1.0"), bin, 256), 9);
   AssertTrue(!memcmp(bin, s_sysDescription, 9 * sizeof(uint32_t)));
   EndTest();

   StartTest(_T("SNMPParseOID - handling high bit set"));
   AssertEquals(SnmpParseOID(_T("1.3.6.1.2.1.1.2164260864.0"), bin, 256), 9);
   AssertTrue(!memcmp(bin, s_unsignedTest, 9 * sizeof(uint32_t)));
   EndTest();

   StartTest(_T("SNMPParseOID - leading dot"));
   AssertEquals(SnmpParseOID(_T(".1.3.6.1.2.1.1.1.0"), bin, 256), 9);
   AssertTrue(!memcmp(bin, s_sysDescription, 9 * sizeof(uint32_t)));
   EndTest();
}

/**
 * Test SNMP_ObjectId class
 */
static void TestOidClass()
{
   StartTest(_T("SNMP_ObjectId::toString"));
   AssertTrue(!_tcscmp(s_oidSysDescription.toString(), _T("1.3.6.1.2.1.1.1.0")));
   EndTest();

   StartTest(_T("SNMP_ObjectId::length"));
   AssertEquals(s_oidSysDescription.length(), 9);
   EndTest();

   StartTest(_T("SNMP_ObjectId::value"));
   AssertTrue(!memcmp(s_oidSysDescription.value(), s_sysDescription, 9 * sizeof(UINT32)));
   EndTest();

   StartTest(_T("SNMP_ObjectId::compare"));
   AssertEquals(s_oidSysDescription.compare(s_sysDescription, 9), OID_EQUAL);
   AssertEquals(s_oidSysDescription.compare(s_unsignedTest, 9), OID_PRECEDING);
   AssertEquals(s_oidSysLocation.compare(s_oidSysDescription), OID_FOLLOWING);
   AssertEquals(s_oidSysLocation.compare(s_system, 7), OID_LONGER);
   AssertEquals(s_oidSystem.compare(s_oidSysLocation), OID_SHORTER);
   EndTest();

   StartTest(_T("SNMP_ObjectId::equals"));
   AssertTrue(s_oidSysDescription.equals(s_sysDescription, 9));
   AssertTrue(s_oidSysDescription.equals(_T("1.3.6.1.2.1.1.1.0")));
   AssertTrue(s_oidSysDescription.equals({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));
   EndTest();

   StartTest(_T("SNMP_ObjectId::startsWith"));
   AssertTrue(s_oidSysDescription.startsWith(s_system, 7));
   AssertTrue(s_oidSysDescription.startsWith(s_sysDescription, 9));
   AssertTrue(s_oidSysDescription.startsWith(_T("1.3.6.1.2")));
   AssertTrue(s_oidSysDescription.startsWith(_T("1.3.6.1.2.1.1.1.0")));
   AssertTrue(s_oidSysDescription.startsWith({ 1, 3, 6, 1 }));
   AssertTrue(s_oidSysDescription.startsWith({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));
   EndTest();

   StartTest(_T("SNMP_ObjectId initializer list constructor"));
   SNMP_ObjectId initListOid({ 1, 3, 6, 1, 2, 1, 1, 6, 0 });
   AssertEquals(initListOid.compare(s_oidSysLocation), OID_EQUAL);
   AssertTrue(!memcmp(initListOid.value(), s_sysLocation, sizeof(s_sysLocation)));
   EndTest();

   StartTest(_T("SNMP_ObjectId copy constructor"));
   SNMP_ObjectId copy(s_oidSysLocation);
   AssertEquals(copy.compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_ObjectId move constructor"));
   SNMP_ObjectId temp(s_oidSysLocation);
   SNMP_ObjectId moved(std::move(temp));
   AssertEquals(moved.compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(temp.length(), 0);
   EndTest();

   StartTest(_T("SNMP_ObjectId::operator ="));
   copy = s_oidSysDescription;
   AssertEquals(copy.compare(s_oidSysDescription), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_ObjectId::operator = (move semantics)"));
   copy = std::move(moved);
   AssertEquals(copy.compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(moved.length(), 0);
   EndTest();

   StartTest(_T("SNMP_ObjectId::extend"));
   copy = s_oidSystem;
   copy.extend(1);
   copy.extend(0);
   AssertEquals(copy.compare(s_oidSysDescription), OID_EQUAL);
   copy = s_oidSystem;
   static uint32_t ext[] = { 6, 0 };
   copy.extend(ext, 2);
   AssertEquals(copy.compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_ObjectId extension constructors"));
   SNMP_ObjectId d1(s_oidSystem, ext, 2);
   AssertEquals(d1.compare(s_oidSysLocation), OID_EQUAL);
   SNMP_ObjectId d2(s_oidSystem, 1);
   AssertEquals(d2.length(), 8);
   AssertTrue(!memcmp(d2.value(), s_sysDescription, 8 * sizeof(uint32_t)));
   EndTest();

   StartTest(_T("SNMP_ObjectId::truncate"));
   copy.truncate(2);
   AssertEquals(copy.compare(s_oidSystem), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_ObjectId::getElement"));
   AssertEquals(copy.getElement(1), 3u);
   AssertEquals(copy.getElement(100), 0u);
   EndTest();

   StartTest(_T("SNMP_ObjectId::changeElement"));
   copy = s_oidSysDescription;
   copy.changeElement(7, 6);
   AssertEquals(copy.compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   // OIDs longer than internal buffer (SNMP_OID_INTERNAL_BUFFER_SIZE sub-identifiers) are kept in heap
   uint32_t longValue[40];
   for(uint32_t i = 0; i < 40; i++)
      longValue[i] = i + 100;
   SNMP_ObjectId longOid(longValue, 40);

   StartTest(_T("SNMP_ObjectId initializer list constructor (long OID)"));
   SNMP_ObjectId initListLongOid({ 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119,
                                   120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139 });
   AssertEquals(initListLongOid.length(), 40);
   AssertTrue(!memcmp(initListLongOid.value(), longValue, sizeof(longValue)));
   EndTest();

   StartTest(_T("SNMP_ObjectId::operator = (long OID)"));
   SNMP_ObjectId target(s_oidSysLocation);
   target = longOid;
   AssertEquals(target.length(), 40);
   AssertTrue(!memcmp(target.value(), longValue, sizeof(longValue)));
   target = initListLongOid;   // heap to heap
   AssertTrue(target.equals(longOid));
   target = s_oidSysLocation;  // heap to internal buffer
   AssertTrue(target.equals(s_oidSysLocation));
   EndTest();

   StartTest(_T("SNMP_ObjectId::extend (long OID)"));
   target = longOid;
   target.extend(ext, 2);
   AssertEquals(target.length(), 42);
   AssertTrue(target.startsWith(longOid));
   AssertEquals(target.getElement(40), 6u);
   AssertEquals(target.getLastElement(), 0u);
   EndTest();

   StartTest(_T("SNMP_Variable::operator = (long name)"));
   SNMP_Variable longVar(longOid, ASN_INTEGER);
   SNMP_Variable assignedVar(s_oidSysLocation);
   assignedVar = longVar;
   AssertTrue(assignedVar.getName().equals(longOid));
   EndTest();
}

/**
 * BER-encode varbind and decode it back into new variable
 */
static SNMP_Variable *EncodeDecodeVarbind(const SNMP_Variable& v)
{
   BYTE encoded[256];
   size_t bytes = v.encode(encoded, sizeof(encoded));
   // encode() produces SEQUENCE { OID, value }, decode() expects content of that sequence
   AssertTrue(bytes > 2);
   AssertEquals(static_cast<uint32_t>(encoded[0]), static_cast<uint32_t>(ASN_SEQUENCE));
   AssertEquals(static_cast<size_t>(encoded[1]), static_cast<int>(bytes - 2));
   auto decoded = new SNMP_Variable();
   AssertTrue(decoded->decode(encoded + 2, bytes - 2));
   AssertEquals(decoded->getName().compare(v.getName()), OID_EQUAL);
   return decoded;
}

/**
 * Decode varbind with name and value being OIDs with given number of sub-identifiers
 */
static bool DecodeVarbindWithLongOid(size_t nameLength, size_t valueLength)
{
   // First content byte encodes two sub-identifiers, each of the following bytes encodes one
   BYTE data[512];
   size_t pos = 0;
   for(size_t length : { nameLength, valueLength })
   {
      data[pos++] = ASN_OBJECT_ID;
      data[pos++] = 0x82;
      data[pos++] = static_cast<BYTE>((length - 1) >> 8);
      data[pos++] = static_cast<BYTE>((length - 1) & 0xFF);
      memset(&data[pos], 0x2B, length - 1);
      pos += length - 1;
   }

   SNMP_Variable v;
   return v.decode(data, pos) && (v.getName().length() == nameLength) && (v.getValueLength() == valueLength * sizeof(uint32_t));
}

/**
 * Test handling of long OIDs
 */
static void TestLongOids()
{
   StartTest(_T("SNMP_Variable::decode - limit on OID length"));
   AssertTrue(DecodeVarbindWithLongOid(MAX_OID_LEN, MAX_OID_LEN));
   AssertFalse(DecodeVarbindWithLongOid(MAX_OID_LEN + 1, 10));
   AssertFalse(DecodeVarbindWithLongOid(10, MAX_OID_LEN + 1));
   AssertFalse(DecodeVarbindWithLongOid(200, 200));
   EndTest();

   StartTest(_T("SNMP_Variable::encode - OID with large sub-identifiers"));
   uint32_t oid[MAX_OID_LEN];
   oid[0] = 1;
   oid[1] = 3;
   for(size_t i = 2; i < MAX_OID_LEN; i++)
      oid[i] = 0xFFFFFFFF;   // Each sub-identifier takes 5 bytes when encoded
   SNMP_Variable v(oid, MAX_OID_LEN);
   v.setValueFromObjectId(ASN_OBJECT_ID, SNMP_ObjectId(oid, MAX_OID_LEN));
   BYTE encoded[2048];
   size_t bytes = v.encode(encoded, sizeof(encoded));
   // Name and value are 635 bytes each (type, 3 bytes of length, 631 bytes of content), sequence header is 4 bytes
   AssertEquals(bytes, static_cast<size_t>(1274));
   SNMP_Variable decoded;
   AssertTrue(decoded.decode(encoded + 4, bytes - 4));
   AssertEquals(decoded.getName().compare(oid, MAX_OID_LEN), OID_EQUAL);
   AssertEquals(decoded.getValueAsObjectId().compare(oid, MAX_OID_LEN), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_PDU::encode - limit on OID length"));
   SNMP_SecurityContext securityContext("public");
   SNMP_PDUBuffer encodedPDU;

   SNMP_PDU request1(SNMP_GET_REQUEST, 1, SNMP_VERSION_2C);
   request1.bindVariable(new SNMP_Variable(oid, MAX_OID_LEN));
   AssertTrue(request1.encode(&encodedPDU, &securityContext) > 0);

   SNMP_ObjectId longOid(oid, MAX_OID_LEN);
   longOid.extend(1);
   SNMP_PDU request2(SNMP_GET_REQUEST, 2, SNMP_VERSION_2C);
   request2.bindVariable(new SNMP_Variable(longOid));
   AssertEquals(request2.encode(&encodedPDU, &securityContext), static_cast<size_t>(0));

   SNMP_PDU request3(SNMP_SET_REQUEST, 3, SNMP_VERSION_2C);
   auto v3 = new SNMP_Variable(s_oidSysLocation);
   v3->setValueFromObjectId(ASN_OBJECT_ID, longOid);
   request3.bindVariable(v3);
   AssertEquals(request3.encode(&encodedPDU, &securityContext), static_cast<size_t>(0));
   EndTest();
}

/**
 * Test SNMP_Variable class
 */
static void TestVariableClass()
{
   StartTest(_T("SNMP_Variable default constructor"));
   SNMP_Variable v1;
   AssertFalse(v1.getName().isValid());
   EndTest();

   StartTest(_T("SNMP_Variable constructor from binary OID"));
   SNMP_Variable v2(s_sysDescription, 9);
   AssertEquals(v2.getName().compare(s_oidSysDescription), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_Variable constructor from OID object"));
   SNMP_Variable v3(s_oidSysLocation);
   AssertEquals(v3.getName().compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_Variable constructor from text OID"));
   SNMP_Variable v4(_T("1.3.6.1.2.1.1.6.0"));
   AssertEquals(v4.getName().compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_Variable constructor from text OID (leading dot)"));
   SNMP_Variable v6(_T(".1.3.6.1.2.1.1.6.0"));
   AssertEquals(v6.getName().compare(s_oidSysLocation), OID_EQUAL);
   EndTest();

   StartTest(_T("SNMP_Variable::setValueFromString"));
   v4.setValueFromString(ASN_COUNTER32, _T("42"));
   AssertEquals(v4.getValueAsInt(), 42);
   EndTest();

   StartTest(_T("SNMP_Variable copy constructor"));
   SNMP_Variable v5(v4);
   AssertEquals(v5.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v5.getValueAsInt(), 42);
   AssertEquals(v4.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v4.getValueAsInt(), 42);

   SNMP_Variable v7(s_oidSysDescription);
   v7.setValueFromString(ASN_OCTET_STRING, _T("Some long string that exceeds internal value buffer in variable class"));
   SNMP_Variable v8(v7);
   AssertEquals(v8.getName().compare(s_oidSysDescription), OID_EQUAL);
   TCHAR buffer[256];
   v8.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));
   AssertEquals(v7.getName().compare(s_oidSysDescription), OID_EQUAL);
   v7.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));
   EndTest();

   StartTest(_T("SNMP_Variable move constructor"));
   SNMP_Variable v9(std::move(v4));
   AssertEquals(v9.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v9.getValueAsInt(), 42);

   SNMP_Variable v10(std::move(v7));
   AssertEquals(v10.getName().compare(s_oidSysDescription), OID_EQUAL);
   v10.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));

   v7.getValueAsString(buffer, 256);
   AssertEquals(static_cast<int32_t>(buffer[0]), 0);  // v7 should be in "empty" state after move
   EndTest();

   StartTest(_T("SNMP_Variable assignment operator"));
   v10 = v9;
   AssertEquals(v10.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v10.getValueAsInt(), 42);

   SNMP_Variable v11(s_oidSysDescription);
   v11.setValueFromString(ASN_OCTET_STRING, _T("Some long string that exceeds internal value buffer in variable class"));
   v10 = v11;
   AssertEquals(v10.getName().compare(s_oidSysDescription), OID_EQUAL);
   v10.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));
   AssertEquals(v11.getName().compare(s_oidSysDescription), OID_EQUAL);
   v11.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));
   EndTest();

   StartTest(_T("SNMP_Variable assignment operator (move semantics)"));
   v11 = SNMP_Variable(s_oidSysLocation);
   v11.setValueFromString(ASN_COUNTER32, _T("84"));
   AssertEquals(v11.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v11.getValueAsInt(), 84);

   v10 = std::move(v9);
   AssertEquals(v10.getName().compare(s_oidSysLocation), OID_EQUAL);
   AssertEquals(v10.getValueAsInt(), 42);

   SNMP_Variable v12(s_oidSysDescription);
   v12.setValueFromString(ASN_OCTET_STRING, _T("Some long string that exceeds internal value buffer in variable class"));
   v10 = std::move(v12);
   AssertEquals(v10.getName().compare(s_oidSysDescription), OID_EQUAL);
   v10.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("Some long string that exceeds internal value buffer in variable class"));
   v12.getValueAsString(buffer, 256);
   AssertEquals(static_cast<int32_t>(buffer[0]), 0);  // v12 should be in "empty" state after move
   EndTest();

   StartTest(_T("SNMP_Variable opaque-wrapped float"));
   // Opaque { 9F 78 04 <IEEE 754 single, network byte order> } = 2.5
   static const BYTE opaqueFloat[] = { 0x9F, 0x78, 0x04, 0x40, 0x20, 0x00, 0x00 };
   SNMP_Variable v13(s_oidSysLocation);
   v13.setValueFromByteArray(ASN_OPAQUE, opaqueFloat, sizeof(opaqueFloat));
   SNMP_Variable *inner = v13.decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_FLOAT));
   AssertTrue(inner->getValueAsDouble() == 2.5);
   delete inner;
   v13.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("2.500000"));
   EndTest();

   StartTest(_T("SNMP_Variable opaque-wrapped double"));
   // Opaque { 9F 79 08 <IEEE 754 double, network byte order> } = -1234.5
   static const BYTE opaqueDouble[] = { 0x9F, 0x79, 0x08, 0xC0, 0x93, 0x4A, 0x00, 0x00, 0x00, 0x00, 0x00 };
   SNMP_Variable v14(s_oidSysLocation);
   v14.setValueFromByteArray(ASN_OPAQUE, opaqueDouble, sizeof(opaqueDouble));
   inner = v14.decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_DOUBLE));
   AssertTrue(inner->getValueAsDouble() == -1234.5);
   delete inner;
   v14.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("-1234.500000"));
   EndTest();

   StartTest(_T("SNMP_Variable value buffer reuse"));
   SNMP_Variable v15(s_oidSysLocation);
   v15.setValueFromString(ASN_OCTET_STRING, _T("1.3.6.1"));   // 7 bytes in internal buffer
   v15.setValueFromString(ASN_OBJECT_ID, _T("1.3.6.1"));      // 16 bytes, still in internal buffer
   AssertEquals(v15.getValueLength(), 16);
   v15.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("1.3.6.1"));
   v15.setValueFromString(ASN_COUNTER32, _T("7"));
   AssertEquals(v15.getValueLength(), 4);
   EndTest();

   StartTest(_T("SNMP_Variable::setValueFromString for unconvertible type"));
   v15.setValueFromString(ASN_BIT_STRING, _T("1"));
   AssertEquals(v15.getType(), static_cast<uint32_t>(ASN_NULL));
   AssertEquals(v15.getValueLength(), 0);
   EndTest();

   StartTest(_T("SNMP_Variable::setValueFromString for OPAQUE"));
   v15.setValueFromString(ASN_OPAQUE, _T("9F780440200000"));
   AssertEquals(v15.getType(), static_cast<uint32_t>(ASN_OPAQUE));
   AssertEquals(v15.getValueLength(), static_cast<int>(sizeof(opaqueFloat)));
   AssertTrue(!memcmp(v15.getValue(), opaqueFloat, sizeof(opaqueFloat)));
   v15.getValueAsString(buffer, 256);
   AssertEquals(buffer, _T("2.500000"));
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of Opaque-wrapped float"));
   SNMP_Variable v16(s_oidSysLocation);
   v16.setValueFromString(ASN_FLOAT, _T("2.5"));
   AssertEquals(v16.getType(), static_cast<uint32_t>(ASN_FLOAT));
   AssertTrue(v16.getValueAsDouble() == 2.5);
   SNMP_Variable *decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_OPAQUE));
   AssertEquals(decoded->getValueLength(), static_cast<int>(sizeof(opaqueFloat)));
   AssertTrue(!memcmp(decoded->getValue(), opaqueFloat, sizeof(opaqueFloat)));
   inner = decoded->decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_FLOAT));
   AssertTrue(inner->getValueAsDouble() == 2.5);
   delete inner;
   delete decoded;
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of Opaque-wrapped double"));
   v16.setValueFromString(ASN_DOUBLE, _T("-1234.5"));
   AssertEquals(v16.getType(), static_cast<uint32_t>(ASN_DOUBLE));
   decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_OPAQUE));
   AssertEquals(decoded->getValueLength(), static_cast<int>(sizeof(opaqueDouble)));
   AssertTrue(!memcmp(decoded->getValue(), opaqueDouble, sizeof(opaqueDouble)));
   inner = decoded->decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_DOUBLE));
   AssertTrue(inner->getValueAsDouble() == -1234.5);
   delete inner;
   delete decoded;
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of Opaque-wrapped integer64"));
   // Opaque { 9F 7A 06 FE E0 8E 04 FB 35 } = -1234567890123
   static const BYTE opaqueInt64[] = { 0x9F, 0x7A, 0x06, 0xFE, 0xE0, 0x8E, 0x04, 0xFB, 0x35 };
   v16.setValueFromString(ASN_INTEGER64, _T("-1234567890123"));
   AssertEquals(v16.getType(), static_cast<uint32_t>(ASN_INTEGER64));
   AssertEquals(v16.getValueAsInt64(), static_cast<int64_t>(-1234567890123LL));
   decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_OPAQUE));
   AssertEquals(decoded->getValueLength(), static_cast<int>(sizeof(opaqueInt64)));
   AssertTrue(!memcmp(decoded->getValue(), opaqueInt64, sizeof(opaqueInt64)));
   inner = decoded->decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_INTEGER64));
   AssertEquals(inner->getValueAsInt64(), static_cast<int64_t>(-1234567890123LL));
   delete inner;
   delete decoded;
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of Opaque-wrapped unsigned integer64"));
   // Opaque { 9F 7B 09 00 FF FF FF FF FF FF FF FF } = 18446744073709551615
   static const BYTE opaqueUInt64[] = { 0x9F, 0x7B, 0x09, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
   v16.setValueFromString(ASN_UINTEGER64, _T("18446744073709551615"));
   AssertEquals(v16.getType(), static_cast<uint32_t>(ASN_UINTEGER64));
   AssertEquals(v16.getValueAsUInt64(), _ULL(0xFFFFFFFFFFFFFFFF));
   decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_OPAQUE));
   AssertEquals(decoded->getValueLength(), static_cast<int>(sizeof(opaqueUInt64)));
   AssertTrue(!memcmp(decoded->getValue(), opaqueUInt64, sizeof(opaqueUInt64)));
   inner = decoded->decodeOpaque();
   AssertNotNull(inner);
   AssertEquals(inner->getType(), static_cast<uint32_t>(ASN_UINTEGER64));
   AssertEquals(inner->getValueAsUInt64(), _ULL(0xFFFFFFFFFFFFFFFF));
   delete inner;
   delete decoded;
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of standard types"));
   v16.setValueFromString(ASN_COUNTER64, _T("18446744073709551615"));
   decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_COUNTER64));
   AssertEquals(decoded->getValueAsUInt64(), _ULL(0xFFFFFFFFFFFFFFFF));
   delete decoded;
   v16.setValueFromString(ASN_INTEGER, _T("-5"));
   decoded = EncodeDecodeVarbind(v16);
   AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_INTEGER));
   AssertEquals(decoded->getValueAsInt(), -5);
   delete decoded;
   EndTest();

   StartTest(_T("SNMP_Variable encode/decode of OID values"));
   uint32_t oidValue[40];
   for(uint32_t i = 0; i < 40; i++)
      oidValue[i] = i + 100;
   oidValue[0] = 1;
   oidValue[1] = 3;
   static const size_t oidValueLengths[] = { 2, 8, 9, 40 };   // Values up to 8 sub-identifiers fit into varbind's internal buffer
   for(size_t length : oidValueLengths)
   {
      SNMP_ObjectId value(oidValue, length);
      v16.setValueFromObjectId(ASN_OBJECT_ID, value);
      decoded = EncodeDecodeVarbind(v16);
      AssertEquals(decoded->getType(), static_cast<uint32_t>(ASN_OBJECT_ID));
      AssertTrue(decoded->getValueAsObjectId().equals(value));
      const BYTE *valuePtr = decoded->getValue();
      bool inlineValue = (valuePtr >= reinterpret_cast<const BYTE*>(decoded)) && (valuePtr < reinterpret_cast<const BYTE*>(decoded + 1));
      AssertTrue(inlineValue == (length * sizeof(uint32_t) <= SNMP_VARBIND_INTERNAL_BUFFER_SIZE));

      SNMP_Variable copy(*decoded);
      AssertTrue(copy.getValueAsObjectId().equals(value));
      SNMP_Variable moved(std::move(*decoded));
      AssertTrue(moved.getValueAsObjectId().equals(value));
      delete decoded;
   }
   EndTest();
}

/**
 * Format octet string value with given display hint
 */
static const TCHAR *FormatWithHint(const char *hint, const BYTE *value, size_t size, TCHAR *buffer, size_t bufferSize)
{
   SNMP_Variable v(s_oidSysDescription);
   v.setValueFromByteArray(ASN_OCTET_STRING, value, size);
   return v.getValueWithDisplayHint(hint, buffer, bufferSize);
}

/**
 * Test SNMP_Variable::getValueWithDisplayHint (RFC 2579 display hints)
 */
static void TestDisplayHint()
{
   TCHAR buffer[1024];

   StartTest(_T("Display hint - DateAndTime (8 octets)"));
   static const BYTE dateAndTime8[] = { 0x07, 0xEA, 0x09, 0x17, 0x0F, 0x37, 0x34, 0x00 };
   AssertEquals(FormatWithHint("2d-1d-1d,1d:1d:1d.1d,1a1d:1d", dateAndTime8, sizeof(dateAndTime8), buffer, 1024), _T("2026-9-23,15:55:52.0"));
   EndTest();

   StartTest(_T("Display hint - DateAndTime (11 octets)"));
   static const BYTE dateAndTime11[] = { 0x07, 0xEA, 0x09, 0x17, 0x0F, 0x37, 0x34, 0x00, 0x2B, 0x02, 0x00 };
   AssertEquals(FormatWithHint("2d-1d-1d,1d:1d:1d.1d,1a1d:1d", dateAndTime11, sizeof(dateAndTime11), buffer, 1024), _T("2026-9-23,15:55:52.0,+2:0"));
   EndTest();

   StartTest(_T("Display hint - MAC address (1x:)"));
   static const BYTE macAddr[] = { 0x00, 0x1B, 0x21, 0x3C, 0x4D, 0x5E };
   AssertEquals(FormatWithHint("1x:", macAddr, sizeof(macAddr), buffer, 1024), _T("00:1B:21:3C:4D:5E"));
   EndTest();

   StartTest(_T("Display hint - IPv6 address (2x:)"));
   static const BYTE ipv6Addr[] = { 0x20, 0x01, 0x0D, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01 };
   AssertEquals(FormatWithHint("2x:", ipv6Addr, sizeof(ipv6Addr), buffer, 1024), _T("2001:0DB8:0000:0000:0000:0000:0000:0001"));
   EndTest();

   StartTest(_T("Display hint - IPv4 address with port (1d.1d.1d.1d:2d)"));
   static const BYTE ipv4Port[] = { 192, 168, 1, 10, 0x00, 0xA1 };
   AssertEquals(FormatWithHint("1d.1d.1d.1d:2d", ipv4Port, sizeof(ipv4Port), buffer, 1024), _T("192.168.1.10:161"));
   EndTest();

   StartTest(_T("Display hint - excess specifications ignored"));
   AssertEquals(FormatWithHint("1d.1d.1d.1d:2d", ipv4Port, 4, buffer, 1024), _T("192.168.1.10"));
   EndTest();

   StartTest(_T("Display hint - multi-octet decimal (4d)"));
   static const BYTE uint32Value[] = { 0x00, 0x01, 0x00, 0x00 };
   AssertEquals(FormatWithHint("4d", uint32Value, sizeof(uint32Value), buffer, 1024), _T("65536"));
   EndTest();

   StartTest(_T("Display hint - octal (2o)"));
   static const BYTE octalValue[] = { 0x01, 0x00 };
   AssertEquals(FormatWithHint("2o", octalValue, sizeof(octalValue), buffer, 1024), _T("400"));
   EndTest();

   StartTest(_T("Display hint - trailing separator suppressed"));
   static const BYTE threeOctets[] = { 1, 2, 3 };
   AssertEquals(FormatWithHint("1d.", threeOctets, sizeof(threeOctets), buffer, 1024), _T("1.2.3"));
   EndTest();

   StartTest(_T("Display hint - repeat indicator with terminator"));
   static const BYTE repeat2[] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD };
   AssertEquals(FormatWithHint("*1x:/1x:", repeat2, sizeof(repeat2), buffer, 1024), _T("AA:BB/CC:DD"));
   static const BYTE repeat0[] = { 0x00, 0xCC, 0xDD };
   AssertEquals(FormatWithHint("*1x:/1x:", repeat0, sizeof(repeat0), buffer, 1024), _T("/CC:DD"));
   static const BYTE repeatShort[] = { 0x02, 0xAA };
   AssertEquals(FormatWithHint("*1x:/1x:", repeatShort, sizeof(repeatShort), buffer, 1024), _T("AA"));
   EndTest();

   StartTest(_T("Display hint - ASCII (255a) longer than specification"));
   BYTE longText[300];
   memset(longText, 'A', sizeof(longText));
   longText[299] = 'Z';
   FormatWithHint("255a", longText, sizeof(longText), buffer, 1024);
   AssertEquals(_tcslen(buffer), 300);
   AssertEquals(buffer[0], _T('A'));
   AssertEquals(buffer[299], _T('Z'));
   EndTest();

   StartTest(_T("Display hint - ASCII control characters"));
   static const BYTE controlText[] = { 'a', 0x01, 'b' };
   AssertEquals(FormatWithHint("255a", controlText, sizeof(controlText), buffer, 1024), _T("a.b"));
   EndTest();

   StartTest(_T("Display hint - UTF-8 (255t)"));
   static const BYTE utf8Text[] = { 'Z', 0xC3, 0xBC, 'r', 'i', 'c', 'h' };
   AssertEquals(FormatWithHint("255t", utf8Text, sizeof(utf8Text), buffer, 1024), _T("Z\u00FCrich"));
   EndTest();

   StartTest(_T("Display hint - malformed hint falls back to printable string"));
   static const BYTE plainText[] = { 'a', 'b', 'c' };
   AssertEquals(FormatWithHint("1q", plainText, sizeof(plainText), buffer, 1024), _T("abc"));
   EndTest();

   StartTest(_T("Display hint - missing octet length falls back to printable string"));
   static const BYTE fcPortId[] = { 0x01, 0x0A, 0xFF };
   AssertEquals(FormatWithHint("x", fcPortId, sizeof(fcPortId), buffer, 1024), _T("01 0A FF "));
   AssertEquals(FormatWithHint("*x", fcPortId, sizeof(fcPortId), buffer, 1024), _T("01 0A FF "));
   AssertEquals(FormatWithHint("1x:x", fcPortId, sizeof(fcPortId), buffer, 1024), _T("01 0A FF "));
   EndTest();

   StartTest(_T("Display hint - not applied to non-octet-string value"));
   SNMP_Variable intVar(s_oidSysDescription);
   intVar.setValueFromUInt32(ASN_INTEGER, 42);
   AssertEquals(intVar.getValueWithDisplayHint("2x:", buffer, 1024), _T("42"));
   EndTest();

   StartTest(_T("Display hint - non-ASCII separator falls back to printable string"));
   AssertEquals(FormatWithHint("1d\xC2\xB7", threeOctets, sizeof(threeOctets), buffer, 1024), _T("01 02 03 "));
   EndTest();
}

/**
 * Test MIB tree save, load and sorting of loaded tree
 */
static void TestMIBTree()
{
   TCHAR fileName[MAX_PATH];
#ifdef _WIN32
   TCHAR tempDir[MAX_PATH];
   GetTempPath(MAX_PATH, tempDir);
   _sntprintf(fileName, MAX_PATH, _T("%snxtest-%u.mib"), tempDir, static_cast<unsigned int>(GetCurrentProcessId()));
#else
   _sntprintf(fileName, MAX_PATH, _T("/tmp/nxtest-%u.mib"), static_cast<unsigned int>(getpid()));
#endif

   static const uint32_t flags[] = { 0, SMT_COMPRESS_DATA };
   for(int f = 0; f < 2; f++)
   {
      StartTest((flags[f] & SMT_COMPRESS_DATA) ? _T("MIB tree - save and load (compressed)") : _T("MIB tree - save and load"));

      SNMP_MIBObject *root = new SNMP_MIBObject();
      SNMP_MIBObject *zeta = new SNMP_MIBObject(5, "zeta", MIB_TYPE_OBJID, MIB_STATUS_CURRENT, MIB_ACCESS_NOACCESS,
            "Z\xC3\xBCrich", nullptr, nullptr, nullptr);
      root->addChild(zeta);
      root->addChild(new SNMP_MIBObject(3, "alpha"));
      root->addChild(new SNMP_MIBObject(9, "beta", MIB_TYPE_OCTETSTR, MIB_STATUS_CURRENT, MIB_ACCESS_READONLY,
            "Text", "DisplayString", "255a", "ifIndex", "up(1),down(2)"));
      root->addChild(new SNMP_MIBObject(7, nullptr));
      root->addChild(new SNMP_MIBObject(2, "Alpha"));
      zeta->addChild(new SNMP_MIBObject(2, "b"));
      zeta->addChild(new SNMP_MIBObject(1, "a"));

      AssertEquals(SnmpSaveMIBTree(fileName, root, flags[f]), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
      delete root;

      root = nullptr;
      AssertEquals(SnmpLoadMIBTree(fileName, &root), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
      AssertNotNull(root);
      AssertNull(root->getName());

      // Children sorted by name ignoring case, then by object ID; unnamed object first
      static const uint32_t expectedOrder[] = { 7, 2, 3, 9, 5 };
      int count = 0;
      for(SNMP_MIBObject *o = root->getFirstChild(); o != nullptr; o = o->getNext(), count++)
      {
         if (count < 5)
            AssertEquals(o->getObjectId(), expectedOrder[count]);
         AssertTrue(o->getParent() == root);
         AssertTrue((o->getPrev() == nullptr) == (count == 0));
      }
      AssertEquals(count, 5);
      AssertEquals(root->getLastChild()->getObjectId(), 5u);
      AssertEquals(root->getLastChild()->getPrev()->getObjectId(), 9u);

      SNMP_MIBObject *o = root->findChildByID(5);
      AssertNotNull(o);
      AssertEquals(o->getDescription(), "Z\xC3\xBCrich");
      AssertEquals(o->getFirstChild()->getName(), "a");
      AssertEquals(o->getLastChild()->getName(), "b");

      o = root->findChildByID(9);
      AssertNotNull(o);
      AssertEquals(o->getName(), "beta");
      AssertEquals(o->getDescription(), "Text");
      AssertEquals(o->getTextualConvention(), "DisplayString");
      AssertEquals(o->getDisplayHint(), "255a");
      AssertEquals(o->getIndex(), "ifIndex");
      AssertEquals(o->getEnumValues(), "up(1),down(2)");
      AssertEquals(o->getType(), MIB_TYPE_OCTETSTR);
      AssertEquals(o->getAccess(), MIB_ACCESS_READONLY);

      AssertNull(root->findChildByID(7)->getName());

      delete root;
      _tremove(fileName);
      EndTest();
   }
}

/**
 * Test PDU encoding
 */
static void TestPDUEncoding()
{
   StartTest(_T("SNMP_PDU encoding/decoding"));

   SNMP_PDU pdu(SNMP_GET_REQUEST, SnmpNewRequestId(), SNMP_VERSION_2C);
   pdu.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 17713, 22, 1, 1, 1, 8, 0 }));
   pdu.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 17713, 22, 1, 1, 1, 4, 0 }));
   pdu.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 17713, 22, 1, 1, 1, 5, 0 }));

   SNMP_ObjectId oid { 1, 3, 6, 1, 4, 1, 17713, 22, 1, 2, 1, 4, 1, 1, 1 };
   oid.changeElement(11, 6);
   pdu.bindVariable(new SNMP_Variable(oid));

   oid.changeElement(11, 8);
   pdu.bindVariable(new SNMP_Variable(oid));

   oid.changeElement(11, 2);
   pdu.bindVariable(new SNMP_Variable(oid));

   oid.changeElement(9, 4);
   oid.changeElement(10, 1);
   oid.changeElement(11, 2);
   pdu.bindVariable(new SNMP_Variable(oid));

   SNMP_SecurityContext securityContext("public");
   SNMP_PDUBuffer encodedPDU;
   size_t size = pdu.encode(&encodedPDU, &securityContext);
   AssertTrue(size > 0);

   SNMP_PDU pdu2;
   AssertTrue(pdu2.parse(encodedPDU, size, &securityContext, false));

   AssertEquals(pdu.getCommand(), pdu2.getCommand());
   AssertEquals(pdu2.getCommunity(), "public");
   AssertEquals(pdu.getRequestId(), pdu2.getRequestId());
   AssertEquals(pdu.getNumVariables(), pdu2.getNumVariables());

   for(int i = 0; i < pdu.getNumVariables(); i++)
   {
      SNMP_Variable *v1 = pdu.getVariable(i);
      SNMP_Variable *v2 = pdu2.getVariable(i);
      AssertNotNull(v1);
      AssertNotNull(v2);
      AssertTrue(v1->getName().equals(v2->getName()));
   }

   EndTest();
}

/**
 * Find byte sequence in buffer
 */
static bool ContainsBytes(const BYTE *buffer, size_t size, const BYTE *pattern, size_t patternSize)
{
   for(size_t i = 0; i + patternSize <= size; i++)
      if (!memcmp(&buffer[i], pattern, patternSize))
         return true;
   return false;
}

/**
 * Test SNMPv1 trap encoding (enterprise field and time-stamp type as defined in RFC 1157 / RFC 2576)
 */
static void TestV1TrapEncoding()
{
   StartTest(_T("SNMPv1 trap encoding/decoding"));

   SNMP_SecurityContext securityContext("public");

   // Enterprise specific trap E.0.N: enterprise = E, specific trap = N, time-stamp as TimeTicks
   SNMP_ObjectId trapId({ 1, 3, 6, 1, 4, 1, 57163, 1, 0, 2 });
   SNMP_PDU pdu(SNMP_TRAP, SNMP_VERSION_1, trapId, 12345, 1);
   pdu.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 57163, 1, 1, 3, 0 }));

   SNMP_PDUBuffer encodedPDU;
   size_t size = pdu.encode(&encodedPDU, &securityContext);
   AssertTrue(size > 0);

   static const BYTE enterprise[] = { 0x06, 0x09, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x83, 0xBE, 0x4B, 0x01, 0x40 };  // OID .1.3.6.1.4.1.57163.1 followed by IpAddress tag
   AssertTrue(ContainsBytes(encodedPDU, size, enterprise, sizeof(enterprise)));
   static const BYTE trapTypes[] = { 0x02, 0x01, 0x06, 0x02, 0x01, 0x02, 0x43, 0x02, 0x30, 0x39 };  // generic 6, specific 2, TimeTicks 12345
   AssertTrue(ContainsBytes(encodedPDU, size, trapTypes, sizeof(trapTypes)));

   SNMP_PDU pdu2;
   AssertTrue(pdu2.parse(encodedPDU, size, &securityContext, false));
   AssertEquals(pdu2.getCommand(), SNMP_TRAP);
   AssertEquals(pdu2.getVersion(), SNMP_VERSION_1);
   AssertEquals(pdu2.getTrapType(), 6);
   AssertEquals(pdu2.getSpecificTrapType(), 2);
   AssertTrue(pdu2.getTrapId().equals(trapId));
   AssertEquals(pdu2.getNumVariables(), 1);

   // Enterprise specific trap without zero before last sub-identifier: enterprise = OID without last sub-identifier
   SNMP_ObjectId trapId2({ 1, 3, 6, 1, 4, 1, 57163, 7 });
   SNMP_PDU pdu3(SNMP_TRAP, SNMP_VERSION_1, trapId2, 1, 2);
   size = pdu3.encode(&encodedPDU, &securityContext);
   AssertTrue(size > 0);
   static const BYTE enterprise2[] = { 0x06, 0x08, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x83, 0xBE, 0x4B, 0x40 };  // OID .1.3.6.1.4.1.57163 followed by IpAddress tag
   AssertTrue(ContainsBytes(encodedPDU, size, enterprise2, sizeof(enterprise2)));
   static const BYTE trapTypes2[] = { 0x02, 0x01, 0x06, 0x02, 0x01, 0x07, 0x43 };  // generic 6, specific 7, TimeTicks tag
   AssertTrue(ContainsBytes(encodedPDU, size, trapTypes2, sizeof(trapTypes2)));

   // Standard trap (linkDown, snmpTraps.3): enterprise = snmpTraps, generic trap = 2, specific trap = 0
   SNMP_ObjectId linkDown({ 1, 3, 6, 1, 6, 3, 1, 1, 5, 3 });
   SNMP_PDU pdu4(SNMP_TRAP, SNMP_VERSION_1, linkDown, 1, 3);
   size = pdu4.encode(&encodedPDU, &securityContext);
   AssertTrue(size > 0);
   static const BYTE snmpTraps[] = { 0x06, 0x08, 0x2B, 0x06, 0x01, 0x06, 0x03, 0x01, 0x01, 0x05, 0x40 };  // .1.3.6.1.6.3.1.1.5 followed by IpAddress tag
   AssertTrue(ContainsBytes(encodedPDU, size, snmpTraps, sizeof(snmpTraps)));
   static const BYTE trapTypes3[] = { 0x02, 0x01, 0x02, 0x02, 0x01, 0x00, 0x43 };  // generic 2, specific 0, TimeTicks tag
   AssertTrue(ContainsBytes(encodedPDU, size, trapTypes3, sizeof(trapTypes3)));

   SNMP_PDU pdu5;
   AssertTrue(pdu5.parse(encodedPDU, size, &securityContext, false));
   AssertEquals(pdu5.getTrapType(), 2);
   AssertEquals(pdu5.getSpecificTrapType(), 0);
   AssertTrue(pdu5.getTrapId().equals(linkDown));

   // Copy of trap PDU must preserve V1 header fields
   SNMP_PDU copy(pdu);
   size = copy.encode(&encodedPDU, &securityContext);
   AssertTrue(size > 0);
   AssertTrue(ContainsBytes(encodedPDU, size, trapTypes, sizeof(trapTypes)));

   EndTest();
}

/**
 * Test SNMPv3 privacy. Number of bound variables is varied so that encoded PDU
 * size hits both exact block multiples and sizes requiring padding.
 */
static void TestPDUPrivacy(SNMP_EncryptionMethod method, const TCHAR *name)
{
   StartTest(name);

   static const BYTE engineId[] = { 0x80, 0x00, 0x1F, 0x88, 0x80, 0x12, 0x34, 0x56, 0x78 };
   SNMP_Engine engine(engineId, sizeof(engineId), 1, 42);

   for(int count = 1; count <= 16; count++)
   {
      SNMP_SecurityContext securityContext("testuser", "authPassword123", "privPassword456", SNMP_AUTH_SHA1, method);
      securityContext.setAuthoritativeEngine(engine);
      securityContext.recalculateKeys();

      SNMP_PDU pdu(SNMP_GET_REQUEST, SnmpNewRequestId(), SNMP_VERSION_3);
      pdu.setContextEngineId(engineId, sizeof(engineId));
      for(int i = 0; i < count; i++)
         pdu.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, static_cast<uint32_t>(i + 1), 0 }));

      SNMP_PDUBuffer encodedPDU;
      size_t size = pdu.encode(&encodedPDU, &securityContext);
      AssertTrue(size > 0);

      SNMP_PDU pdu2;
      AssertTrue(pdu2.parse(encodedPDU, size, &securityContext, true));
      AssertEquals(pdu.getNumVariables(), pdu2.getNumVariables());
      for(int i = 0; i < pdu.getNumVariables(); i++)
         AssertTrue(pdu.getVariable(i)->getName().equals(pdu2.getVariable(i)->getName()));
   }

   // Scoped PDU sizes around the limit of stack allocation of encryption buffer (4096 bytes)
   BYTE value[4200];
   for(size_t i = 0; i < sizeof(value); i++)
      value[i] = static_cast<BYTE>(i * 7 + 3);
   for(size_t valueSize = 3960; valueSize <= 4120; valueSize++)
   {
      SNMP_SecurityContext securityContext("testuser", "authPassword123", "privPassword456", SNMP_AUTH_SHA1, method);
      securityContext.setAuthoritativeEngine(engine);
      securityContext.recalculateKeys();

      SNMP_PDU pdu(SNMP_SET_REQUEST, SnmpNewRequestId(), SNMP_VERSION_3);
      pdu.setContextEngineId(engineId, sizeof(engineId));
      auto v = new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 6, 0 });
      v->setValueFromByteArray(ASN_OCTET_STRING, value, valueSize);
      pdu.bindVariable(v);

      SNMP_PDUBuffer encodedPDU;
      size_t size = pdu.encode(&encodedPDU, &securityContext);
      AssertTrue(size > 0);

      SNMP_PDU pdu2;
      AssertTrue(pdu2.parse(encodedPDU, size, &securityContext, true));
      AssertEquals(pdu2.getNumVariables(), 1);
      AssertEquals(pdu2.getVariable(0)->getValueLength(), valueSize);
      AssertTrue(!memcmp(pdu2.getVariable(0)->getValue(), value, valueSize));
   }

   EndTest();
}

/**
 * Test SNMP_SecurityContext class
 */
static void TestSecurityContext()
{
   // Key localization test vectors from RFC 3414 appendix A.3
   static const BYTE engineId[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02 };
   static const BYTE md5Key[] = { 0x52, 0x6f, 0x5e, 0xed, 0x9f, 0xcc, 0xe2, 0x6f, 0x89, 0x64, 0xc2, 0x93, 0x07, 0x87, 0xd8, 0x2b };
   static const BYTE sha1Key[] = { 0x66, 0x95, 0xfe, 0xbc, 0x92, 0x88, 0xe3, 0x62, 0x82, 0x23, 0x5f, 0xc7, 0x15, 0x1f, 0x12, 0x84, 0x97, 0xb3, 0x8f, 0x3f };
   SNMP_Engine engine(engineId, sizeof(engineId), 3, 100);

   StartTest(_T("SNMP_SecurityContext default constructor"));
   SNMP_SecurityContext defaultContext;
   AssertTrue(defaultContext.getSecurityModel() == SNMP_SECURITY_MODEL_V2C);
   AssertTrue(defaultContext.getAuthMethod() == SNMP_AUTH_NONE);
   AssertTrue(defaultContext.getPrivMethod() == SNMP_ENCRYPT_NONE);
   AssertTrue(!strcmp(defaultContext.getCommunity(), ""));
   AssertTrue(!strcmp(defaultContext.getUserName(), ""));
   AssertTrue(!strcmp(defaultContext.getAuthPassword(), ""));
   AssertTrue(!strcmp(defaultContext.getPrivPassword(), ""));
   AssertTrue(!strcmp(defaultContext.getContextName(), ""));
   AssertEquals(defaultContext.getAuthoritativeEngine().getIdLen(), 0);
   AssertFalse(defaultContext.needAuthentication());
   AssertFalse(defaultContext.needEncryption());
   EndTest();

   StartTest(_T("SNMP_SecurityContext community constructor"));
   SNMP_SecurityContext communityContext("public");
   AssertTrue(communityContext.getSecurityModel() == SNMP_SECURITY_MODEL_V2C);
   AssertTrue(!strcmp(communityContext.getCommunity(), "public"));
   AssertTrue(!strcmp(communityContext.getAuthName(), "public"));
   AssertTrue(!strcmp(communityContext.getUserName(), ""));
   SNMP_SecurityContext nullCommunityContext(nullptr);
   AssertTrue(!strcmp(nullCommunityContext.getCommunity(), ""));
   EndTest();

   StartTest(_T("SNMP_SecurityContext authNoPriv constructor"));
   SNMP_SecurityContext authNoPrivContext("user1", "authpass", SNMP_AUTH_SHA1);
   AssertTrue(authNoPrivContext.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(authNoPrivContext.getAuthMethod() == SNMP_AUTH_SHA1);
   AssertTrue(authNoPrivContext.getPrivMethod() == SNMP_ENCRYPT_NONE);
   AssertTrue(!strcmp(authNoPrivContext.getUserName(), "user1"));
   AssertTrue(!strcmp(authNoPrivContext.getAuthName(), "user1"));
   AssertTrue(!strcmp(authNoPrivContext.getAuthPassword(), "authpass"));
   AssertTrue(!strcmp(authNoPrivContext.getPrivPassword(), ""));
   AssertTrue(!strcmp(authNoPrivContext.getCommunity(), ""));
   AssertFalse(authNoPrivContext.needAuthentication());   // engine ID not set yet
   authNoPrivContext.setAuthoritativeEngine(engine);
   AssertTrue(authNoPrivContext.needAuthentication());
   AssertFalse(authNoPrivContext.needEncryption());
   EndTest();

   StartTest(_T("SNMP_SecurityContext authPriv constructor"));
   SNMP_SecurityContext authPrivContext("user2", "authpass", "privpass", SNMP_AUTH_MD5, SNMP_ENCRYPT_AES_128);
   AssertTrue(authPrivContext.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(authPrivContext.getAuthMethod() == SNMP_AUTH_MD5);
   AssertTrue(authPrivContext.getPrivMethod() == SNMP_ENCRYPT_AES_128);
   AssertTrue(!strcmp(authPrivContext.getUserName(), "user2"));
   AssertTrue(!strcmp(authPrivContext.getAuthPassword(), "authpass"));
   AssertTrue(!strcmp(authPrivContext.getPrivPassword(), "privpass"));
   authPrivContext.setAuthoritativeEngine(engine);
   AssertTrue(authPrivContext.needAuthentication());
   AssertTrue(authPrivContext.needEncryption());
   EndTest();

   StartTest(_T("SNMP_SecurityContext key localization (MD5)"));
   SNMP_SecurityContext md5Context("user", "maplesyrup", "maplesyrup", SNMP_AUTH_MD5, SNMP_ENCRYPT_DES);
   md5Context.setAuthoritativeEngine(engine);
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   AssertTrue(!memcmp(md5Context.getPrivKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext key localization (SHA1)"));
   SNMP_SecurityContext sha1Context("user", "maplesyrup", SNMP_AUTH_SHA1);
   sha1Context.setAuthoritativeEngine(engine);
   AssertTrue(!memcmp(sha1Context.getAuthKey(), sha1Key, sizeof(sha1Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext key invalidation on auth method change"));
   md5Context.setAuthMethod(SNMP_AUTH_SHA1);
   AssertTrue(!memcmp(md5Context.getAuthKey(), sha1Key, sizeof(sha1Key)));
   md5Context.setAuthMethod(SNMP_AUTH_MD5);
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext key invalidation on password change"));
   md5Context.setAuthPassword("maplesyrup");   // same password - key must stay the same
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   md5Context.setAuthPassword("maplesirup");
   AssertTrue(memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)) != 0);
   md5Context.setAuthPassword("maplesyrup");
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   md5Context.setPrivPassword("maplesirup");
   AssertTrue(memcmp(md5Context.getPrivKey(), md5Key, sizeof(md5Key)) != 0);
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   md5Context.setPrivPassword("maplesyrup");
   AssertTrue(!memcmp(md5Context.getPrivKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext::setAuthoritativeEngine"));
   SNMP_Engine sameEngine(engineId, sizeof(engineId), 7, 500);
   md5Context.setAuthoritativeEngine(sameEngine);
   AssertTrue(md5Context.getAuthoritativeEngine().getBoots() == 7);
   AssertTrue(md5Context.getAuthoritativeEngine().getTime() == 500);
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   static const BYTE otherEngineId[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03 };
   md5Context.setAuthoritativeEngine(SNMP_Engine(otherEngineId, sizeof(otherEngineId)));
   AssertTrue(md5Context.getAuthoritativeEngine().equals(SNMP_Engine(otherEngineId, sizeof(otherEngineId))));
   AssertTrue(memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)) != 0);
   md5Context.setAuthoritativeEngine(engine);
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext::setSecurityModel"));
   SNMP_SecurityContext modelContext("private");
   modelContext.setSecurityModel(SNMP_SECURITY_MODEL_USM);
   AssertTrue(modelContext.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(!strcmp(modelContext.getUserName(), "private"));
   AssertTrue(!strcmp(modelContext.getCommunity(), ""));
   AssertTrue(!strcmp(modelContext.getAuthName(), "private"));
   modelContext.setSecurityModel(SNMP_SECURITY_MODEL_V2C);
   AssertTrue(modelContext.getSecurityModel() == SNMP_SECURITY_MODEL_V2C);
   AssertTrue(!strcmp(modelContext.getCommunity(), "private"));
   AssertTrue(!strcmp(modelContext.getUserName(), ""));
   AssertTrue(!strcmp(modelContext.getAuthName(), "private"));
   EndTest();

   StartTest(_T("SNMP_SecurityContext setters"));
   modelContext.setCommunity("public");
   AssertTrue(!strcmp(modelContext.getCommunity(), "public"));
   modelContext.setCommunity(nullptr);
   AssertTrue(!strcmp(modelContext.getCommunity(), ""));
   modelContext.setUserName("user3");
   AssertTrue(!strcmp(modelContext.getUserName(), "user3"));
   modelContext.setUserName(nullptr);
   AssertTrue(!strcmp(modelContext.getUserName(), ""));
   modelContext.setContextName("vlan-1");
   AssertTrue(!strcmp(modelContext.getContextName(), "vlan-1"));
   modelContext.setContextName(nullptr);
   AssertTrue(!strcmp(modelContext.getContextName(), ""));
   modelContext.setPrivMethod(SNMP_ENCRYPT_AES_256);
   AssertTrue(modelContext.getPrivMethod() == SNMP_ENCRYPT_AES_256);
   EndTest();

   StartTest(_T("SNMP_SecurityContext copy constructor"));
   md5Context.setContextName("ctx");
   md5Context.setContextEngine(SNMP_Engine(otherEngineId, sizeof(otherEngineId)));
   SNMP_SecurityContext copy(md5Context);
   AssertTrue(copy.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(copy.getAuthMethod() == SNMP_AUTH_MD5);
   AssertTrue(copy.getPrivMethod() == SNMP_ENCRYPT_DES);
   AssertTrue(!strcmp(copy.getUserName(), "user"));
   AssertTrue(!strcmp(copy.getAuthPassword(), "maplesyrup"));
   AssertTrue(!strcmp(copy.getPrivPassword(), "maplesyrup"));
   AssertTrue(!strcmp(copy.getContextName(), "ctx"));
   AssertTrue(copy.getAuthoritativeEngine().equals(engine));
   AssertTrue(copy.getContextEngine().equals(SNMP_Engine(otherEngineId, sizeof(otherEngineId))));
   AssertTrue(!memcmp(copy.getAuthKey(), md5Key, sizeof(md5Key)));
   // Copies must be independent
   copy.setUserName("other");
   copy.setAuthPassword("otherpass");
   AssertTrue(!strcmp(md5Context.getUserName(), "user"));
   AssertTrue(!strcmp(md5Context.getAuthPassword(), "maplesyrup"));
   AssertTrue(!memcmp(md5Context.getAuthKey(), md5Key, sizeof(md5Key)));
   AssertTrue(memcmp(copy.getAuthKey(), md5Key, sizeof(md5Key)) != 0);
   EndTest();

   StartTest(_T("SNMP_SecurityContext move constructor"));
   SNMP_SecurityContext temp(md5Context);
   SNMP_SecurityContext moved(std::move(temp));
   AssertTrue(moved.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(!strcmp(moved.getUserName(), "user"));
   AssertTrue(!strcmp(moved.getAuthPassword(), "maplesyrup"));
   AssertTrue(!strcmp(moved.getPrivPassword(), "maplesyrup"));
   AssertTrue(!strcmp(moved.getContextName(), "ctx"));
   AssertTrue(moved.getAuthoritativeEngine().equals(engine));
   AssertTrue(!memcmp(moved.getAuthKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext::operator ="));
   copy = communityContext;
   AssertTrue(copy.getSecurityModel() == SNMP_SECURITY_MODEL_V2C);
   AssertTrue(!strcmp(copy.getCommunity(), "public"));
   AssertTrue(!strcmp(copy.getUserName(), ""));
   AssertTrue(!strcmp(copy.getContextName(), ""));
   AssertEquals(copy.getAuthoritativeEngine().getIdLen(), 0);
   copy.setCommunity("changed");
   AssertTrue(!strcmp(communityContext.getCommunity(), "public"));
   EndTest();

   StartTest(_T("SNMP_SecurityContext::operator = (move semantics)"));
   copy = std::move(moved);
   AssertTrue(copy.getSecurityModel() == SNMP_SECURITY_MODEL_USM);
   AssertTrue(!strcmp(copy.getUserName(), "user"));
   AssertTrue(!strcmp(copy.getAuthPassword(), "maplesyrup"));
   AssertTrue(!strcmp(copy.getContextName(), "ctx"));
   AssertTrue(!strcmp(copy.getCommunity(), ""));
   AssertTrue(copy.getAuthoritativeEngine().equals(engine));
   AssertTrue(!memcmp(copy.getAuthKey(), md5Key, sizeof(md5Key)));
   EndTest();

   StartTest(_T("SNMP_SecurityContext::toJson"));
   json_t *json = md5Context.toJson(false);
   AssertNotNull(json);
   AssertTrue(!strcmp(json_string_value(json_object_get(json, "userName")), "user"));
   AssertTrue(!strcmp(json_string_value(json_object_get(json, "contextName")), "ctx"));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json, "securityModel"))), static_cast<int>(SNMP_SECURITY_MODEL_USM));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json, "authMethod"))), static_cast<int>(SNMP_AUTH_MD5));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json, "privMethod"))), static_cast<int>(SNMP_ENCRYPT_DES));
   AssertNull(json_object_get(json, "authPassword"));
   AssertNull(json_object_get(json, "privPassword"));
   AssertNull(json_object_get(json, "community"));
   json_decref(json);
   json = md5Context.toJson(true);
   AssertNotNull(json);
   AssertTrue(!strcmp(json_string_value(json_object_get(json, "authPassword")), "maplesyrup"));
   AssertTrue(!strcmp(json_string_value(json_object_get(json, "privPassword")), "maplesyrup"));
   AssertTrue(!strcmp(json_string_value(json_object_get(json, "community")), ""));
   json_decref(json);
   EndTest();
}

/**
 * Fake SNMP transport that answers every request with SNMPv2c response for sysUpTime.0
 * with given error status and varbind (type and encoded value)
 */
class FakeResponseTransport : public SNMP_Transport
{
private:
   uint32_t m_requestId;
   BYTE m_errorStatus;
   BYTE m_varbindType;
   const BYTE *m_value;
   size_t m_valueLength;

   static void appendTLV(ByteStream *out, BYTE type, const BYTE *data, size_t length)
   {
      out->write(type);
      out->write(static_cast<BYTE>(length));   // Short form length is sufficient for test messages
      if (length > 0)
         out->write(data, length);
   }

public:
   FakeResponseTransport(BYTE errorStatus, BYTE varbindType, const BYTE *value, size_t valueLength)
   {
      m_requestId = 0;
      m_errorStatus = errorStatus;
      m_varbindType = varbindType;
      m_value = value;
      m_valueLength = valueLength;
      m_reliable = true;
   }

   virtual int readMessage(SNMP_PDU **pdu, uint32_t timeout, struct sockaddr *sender, socklen_t *addrSize, SNMP_SecurityContext (*contextFinder)(struct sockaddr *, socklen_t)) override
   {
      static const BYTE oid[] = { 0x2B, 0x06, 0x01, 0x02, 0x01, 0x01, 0x03, 0x00 };   // 1.3.6.1.2.1.1.3.0
      static const BYTE version[] = { 0x01 };   // SNMPv2c
      static const BYTE zero[] = { 0x00 };

      ByteStream varbind;
      appendTLV(&varbind, ASN_OBJECT_ID, oid, sizeof(oid));
      appendTLV(&varbind, m_varbindType, m_value, m_valueLength);

      ByteStream varbindSeq;
      appendTLV(&varbindSeq, ASN_SEQUENCE, varbind.buffer(), varbind.size());

      BYTE requestId[4];
      requestId[0] = static_cast<BYTE>(m_requestId >> 24);
      requestId[1] = static_cast<BYTE>(m_requestId >> 16);
      requestId[2] = static_cast<BYTE>(m_requestId >> 8);
      requestId[3] = static_cast<BYTE>(m_requestId);

      ByteStream response;
      appendTLV(&response, ASN_INTEGER, requestId, 4);
      appendTLV(&response, ASN_INTEGER, &m_errorStatus, 1);
      appendTLV(&response, ASN_INTEGER, zero, 1);
      appendTLV(&response, ASN_SEQUENCE, varbindSeq.buffer(), varbindSeq.size());

      ByteStream content;
      appendTLV(&content, ASN_INTEGER, version, 1);
      appendTLV(&content, ASN_OCTET_STRING, reinterpret_cast<const BYTE*>("public"), 6);
      appendTLV(&content, ASN_RESPONSE_PDU, response.buffer(), response.size());

      ByteStream message;
      appendTLV(&message, ASN_SEQUENCE, content.buffer(), content.size());

      *pdu = new SNMP_PDU();
      if (!(*pdu)->parse(message.buffer(), message.size(), &m_securityContext, false))
      {
         delete_and_null(*pdu);
         return 0;
      }
      return static_cast<int>(message.size());
   }

   virtual int sendMessage(SNMP_PDU *pdu, uint32_t timeout) override
   {
      m_requestId = pdu->getRequestId();
      return 1;
   }

   virtual InetAddress getPeerIpAddress() override { return InetAddress::LOOPBACK; }
   virtual uint16_t getPort() override { return 161; }
   virtual bool isProxyTransport() override { return false; }
};

/**
 * Do SnmpGetVariable() call via fake transport
 */
static uint32_t FakeGetVariable(BYTE errorStatus, BYTE varbindType, const BYTE *value, size_t valueLength, SNMP_Variable *variable)
{
   FakeResponseTransport transport(errorStatus, varbindType, value, valueLength);
   return SnmpGetVariable(&transport, SNMP_ObjectId { 1, 3, 6, 1, 2, 1, 1, 3, 0 }, variable);
}

/**
 * Test handling of GET responses
 */
static void TestGetResponseHandling()
{
   static const BYTE timeTicks[] = { 0x01, 0x02, 0x03 };

   StartTest(_T("SnmpGetVariable - value"));
   SNMP_Variable v;
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_SUCCESS, ASN_TIMETICKS, timeTicks, sizeof(timeTicks), &v), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(v.getType(), static_cast<uint32_t>(ASN_TIMETICKS));
   AssertEquals(v.getValueAsUInt(), 0x010203u);
   AssertTrue(v.getName().equals({ 1, 3, 6, 1, 2, 1, 1, 3, 0 }));
   EndTest();

   StartTest(_T("SnmpGetVariable - exception varbinds"));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_SUCCESS, ASN_NO_SUCH_OBJECT, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_SUCCESS, ASN_NO_SUCH_INSTANCE, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_SUCCESS, ASN_END_OF_MIBVIEW, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   EndTest();

   StartTest(_T("SnmpGetVariable - PDU error status"));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_NO_SUCH_NAME, ASN_NULL, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_GENERIC, ASN_NULL, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_AGENT));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_TOO_BIG, ASN_NULL, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_AGENT));
   EndTest();

   StartTest(_T("SnmpGetVariable - NULL value"));
   AssertEquals(FakeGetVariable(SNMP_PDU_ERR_SUCCESS, ASN_NULL, nullptr, 0, &v), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(v.getType(), static_cast<uint32_t>(ASN_NULL));
   EndTest();

   StartTest(_T("SnmpGetEx - response handling"));
   TCHAR buffer[256];
   FakeResponseTransport noSuchInstance(SNMP_PDU_ERR_SUCCESS, ASN_NO_SUCH_INSTANCE, nullptr, 0);
   AssertEquals(SnmpGetEx(&noSuchInstance, _T(".1.3.6.1.2.1.1.3.0"), nullptr, 0, buffer, sizeof(buffer), SG_PSTRING_RESULT), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   FakeResponseTransport nullValue(SNMP_PDU_ERR_SUCCESS, ASN_NULL, nullptr, 0);
   uint32_t n;
   AssertEquals(SnmpGetEx(&nullValue, _T(".1.3.6.1.2.1.1.3.0"), nullptr, 0, &n, sizeof(n), 0), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   FakeResponseTransport value(SNMP_PDU_ERR_SUCCESS, ASN_TIMETICKS, timeTicks, sizeof(timeTicks));
   AssertEquals(SnmpGetEx(&value, _T(".1.3.6.1.2.1.1.3.0"), nullptr, 0, &n, sizeof(n), 0), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(n, 0x010203u);
   EndTest();
}

/**
 * Behavior of simulated agent on GETBULK request
 */
enum class BulkBehavior
{
   ANSWER,              // Answer normally
   TIMEOUT,             // Never answer
   TIMEOUT_AFTER_FIRST, // Answer first request, then stop answering
   GENERIC_ERROR        // Answer with genErr
};

/**
 * Simulated SNMP agent for walk tests. MIB contains integer objects 1.3.6.1.2.1.2.2.1.1.1 .. 1.3.6.1.2.1.2.2.1.1.<rows>
 * followed by single object 1.3.6.1.2.1.2.2.1.2.1.
 */
class WalkSimulatorTransport : public SNMP_Transport
{
private:
   uint32_t m_rows;
   BulkBehavior m_bulkBehavior;
   uint32_t m_maxBulkSize;    // tooBig is returned to GETBULK with larger number of repetitions
   SNMP_PDU *m_response;

   /**
    * Bind object following given one to response PDU. Returns false if end of MIB reached.
    */
   bool bindNext(SNMP_ObjectId *position)
   {
      SNMP_ObjectId next { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 0 };
      for(uint32_t i = 1; i <= m_rows + 1; i++)
      {
         if (i <= m_rows)
         {
            next.changeElement(10, i);
         }
         else
         {
            next.changeElement(9, 2);
            next.changeElement(10, 1);
         }
         int cr = next.compare(*position);
         if ((cr == OID_FOLLOWING) || (cr == OID_LONGER))
         {
            SNMP_Variable *v = new SNMP_Variable(next);
            if (m_stringValues)
            {
               // Longer than varbind's internal buffer, so value is kept in heap
               char value[64];
               memset(value, 'x', sizeof(value));
               snprintf(value, sizeof(value), "row %u", i);
               value[strlen(value)] = 'x';
               v->setValueFromByteArray(ASN_OCTET_STRING, reinterpret_cast<BYTE*>(value), sizeof(value));
            }
            else
            {
               v->setValueFromUInt32(ASN_INTEGER, i);
            }
            m_response->bindVariable(v);
            *position = next;
            return true;
         }
      }
      m_response->bindVariable(new SNMP_Variable(*position, ASN_END_OF_MIBVIEW));
      return false;
   }

public:
   int m_bulkRequests;
   int m_nextRequests;
   bool m_bulkEncodingValid;
   bool m_stringValues;    // Octet string values of 64 bytes instead of integers

   WalkSimulatorTransport(uint32_t rows, BulkBehavior bulkBehavior, uint32_t maxBulkSize = 100)
   {
      m_stringValues = false;
      m_rows = rows;
      m_bulkBehavior = bulkBehavior;
      m_maxBulkSize = maxBulkSize;
      m_response = nullptr;
      m_bulkRequests = 0;
      m_nextRequests = 0;
      m_bulkEncodingValid = true;
      m_reliable = true;
   }

   virtual ~WalkSimulatorTransport()
   {
      delete m_response;
   }

   virtual int sendMessage(SNMP_PDU *pdu, uint32_t timeout) override
   {
      delete_and_null(m_response);
      if (pdu->getNumVariables() != 1)
         return 1;

      SNMP_ObjectId position(pdu->getVariable(0)->getName());
      if (pdu->getCommand() == SNMP_GET_NEXT_REQUEST)
      {
         m_nextRequests++;
         m_response = new SNMP_PDU(SNMP_RESPONSE, pdu->getRequestId(), pdu->getVersion());
         bindNext(&position);
         return 1;
      }

      if (pdu->getCommand() != SNMP_GET_BULK_REQUEST)
         return 1;

      m_bulkRequests++;

      // Extract non-repeaters and max-repetitions from encoded PDU: A5 <len> 02 <len> <request ID> 02 01 <non-repeaters> 02 01 <max-repetitions>
      SNMP_SecurityContext securityContext("public");
      SNMP_PDUBuffer encodedPDU;
      size_t size = pdu->encode(&encodedPDU, &securityContext);
      const BYTE *p = static_cast<const BYTE*>(memchr(encodedPDU, ASN_GET_BULK_REQUEST_PDU, size));
      if ((p == nullptr) || (p[2] != ASN_INTEGER))
      {
         m_bulkEncodingValid = false;
         return 1;
      }
      p += 4 + p[3];
      if ((p[0] != ASN_INTEGER) || (p[1] != 1) || (p[2] != 0) || (p[3] != ASN_INTEGER) || (p[4] != 1) || (p[5] == 0))
      {
         m_bulkEncodingValid = false;
         return 1;
      }
      uint32_t maxRepetitions = p[5];

      if ((m_bulkBehavior == BulkBehavior::TIMEOUT) || ((m_bulkBehavior == BulkBehavior::TIMEOUT_AFTER_FIRST) && (m_bulkRequests > 1)))
         return 1;

      m_response = new SNMP_PDU(SNMP_RESPONSE, pdu->getRequestId(), pdu->getVersion());
      if (m_bulkBehavior == BulkBehavior::GENERIC_ERROR)
      {
         m_response->setErrorCode(SNMP_PDU_ERR_GENERIC);
      }
      else if (maxRepetitions > m_maxBulkSize)
      {
         m_response->setErrorCode(SNMP_PDU_ERR_TOO_BIG);
      }
      else
      {
         for(uint32_t i = 0; i < maxRepetitions; i++)
            if (!bindNext(&position))
               break;
      }
      return 1;
   }

   virtual int readMessage(SNMP_PDU **pdu, uint32_t timeout, struct sockaddr *sender, socklen_t *addrSize, SNMP_SecurityContext (*contextFinder)(struct sockaddr *, socklen_t)) override
   {
      if (m_response == nullptr)
         return 0;   // Timeout
      *pdu = m_response;
      m_response = nullptr;
      return 1;
   }

   virtual InetAddress getPeerIpAddress() override { return InetAddress::LOOPBACK; }
   virtual uint16_t getPort() override { return 161; }
   virtual bool isProxyTransport() override { return false; }
};

/**
 * Walk simulated agent and check that all rows are delivered exactly once and in order
 */
static uint32_t WalkSimulator(WalkSimulatorTransport *transport, uint32_t maxRepetitions, uint32_t *count)
{
   bool valid = true;
   uint32_t rows = 0;
   auto handler =
      [&valid, &rows] (SNMP_Variable *v) -> uint32_t
      {
         rows++;
         if ((v->getName().length() != 11) || (v->getName().value()[10] != rows) || (v->getValueAsUInt() != rows))
            valid = false;
         return SNMP_ERR_SUCCESS;
      };
   static const uint32_t rootOid[] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1 };
   if (maxRepetitions != 0)
      transport->setBulkRepetitions(maxRepetitions);
   else
      transport->setBulkRequestsEnabled(false);
   uint32_t rc = SnmpWalk(transport, rootOid, 10, handler);
   *count = valid ? rows : 0xFFFFFFFF;
   return rc;
}

/**
 * Test MIB walk using GETNEXT and GETBULK
 */
static void TestWalk()
{
   uint32_t count;

   StartTest(_T("SnmpWalk - GETBULK disabled"));
   WalkSimulatorTransport t1(60, BulkBehavior::ANSWER);
   AssertEquals(WalkSimulator(&t1, 0, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t1.m_bulkRequests, 0);
   AssertEquals(t1.m_nextRequests, 61);
   EndTest();

   StartTest(_T("SnmpWalk - GETBULK"));
   WalkSimulatorTransport t2(60, BulkBehavior::ANSWER);
   AssertEquals(WalkSimulator(&t2, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertTrue(t2.m_bulkEncodingValid);
   AssertEquals(t2.m_bulkRequests, 3);
   AssertEquals(t2.m_nextRequests, 0);

   // Table ends exactly at the end of response and at the end of MIB
   WalkSimulatorTransport t3(50, BulkBehavior::ANSWER);
   AssertEquals(WalkSimulator(&t3, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 50u);
   AssertEquals(t3.m_bulkRequests, 3);
   AssertEquals(t3.m_nextRequests, 0);

   WalkSimulatorTransport t4(0, BulkBehavior::ANSWER);
   AssertEquals(WalkSimulator(&t4, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 0u);
   EndTest();

   StartTest(_T("SnmpWalk - GETBULK, SNMPv1"));
   WalkSimulatorTransport t5(60, BulkBehavior::ANSWER);
   t5.setSnmpVersion(SNMP_VERSION_1);
   AssertEquals(WalkSimulator(&t5, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t5.m_bulkRequests, 0);
   AssertEquals(t5.m_nextRequests, 61);
   EndTest();

   StartTest(_T("SnmpWalk - GETBULK, fallback to GETNEXT"));
   WalkSimulatorTransport t6(60, BulkBehavior::TIMEOUT);
   AssertEquals(WalkSimulator(&t6, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t6.m_bulkRequests, 1);
   AssertEquals(t6.m_nextRequests, 61);

   // GETBULK stays disabled on transport after it was not answered
   AssertFalse(t6.isBulkRequestsEnabled());
   AssertEquals(WalkSimulator(&t6, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t6.m_bulkRequests, 1);
   AssertEquals(t6.m_nextRequests, 122);

   WalkSimulatorTransport t7(60, BulkBehavior::GENERIC_ERROR);
   AssertEquals(WalkSimulator(&t7, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t7.m_bulkRequests, 1);
   AssertEquals(t7.m_nextRequests, 61);
   AssertTrue(t7.isBulkRequestsEnabled());

   // GETBULK stops working in the middle of the walk
   WalkSimulatorTransport t8(60, BulkBehavior::TIMEOUT_AFTER_FIRST);
   AssertEquals(WalkSimulator(&t8, 25, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t8.m_bulkRequests, 2);
   AssertEquals(t8.m_nextRequests, 36);
   EndTest();

   StartTest(_T("SnmpWalk - GETBULK, response too big"));
   WalkSimulatorTransport t9(60, BulkBehavior::ANSWER, 10);
   AssertEquals(WalkSimulator(&t9, 40, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t9.m_bulkRequests, 9);   // 40 and 20 rejected, then 7 requests with 10 repetitions
   AssertEquals(t9.m_nextRequests, 0);

   // Agent cannot fit even two repetitions
   WalkSimulatorTransport t10(60, BulkBehavior::ANSWER, 1);
   AssertEquals(WalkSimulator(&t10, 8, &count), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(count, 60u);
   AssertEquals(t10.m_bulkRequests, 3);  // 8, 4, 2
   AssertEquals(t10.m_nextRequests, 61);
   EndTest();

   StartTest(_T("SNMP_Snapshot"));
   WalkSimulatorTransport t11(60, BulkBehavior::ANSWER);
   SNMP_Snapshot *snapshot = SNMP_Snapshot::create(&t11, { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1 });
   AssertNotNull(snapshot);
   AssertTrue(t11.m_bulkRequests > 0);
   AssertEquals(t11.m_nextRequests, 0);
   AssertEquals(snapshot->getAsUInt32({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 1 }), 1u);
   AssertEquals(snapshot->getAsUInt32({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 60 }), 60u);
   AssertNull(snapshot->get({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 61 }));
   AssertNull(snapshot->get({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 2, 1 }));
   delete snapshot;

   WalkSimulatorTransport t12(60, BulkBehavior::TIMEOUT);
   snapshot = SNMP_Snapshot::create(&t12, _T(".1.3.6.1.2.1.2.2.1.1"));
   AssertNotNull(snapshot);
   AssertEquals(snapshot->getAsUInt32({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 60 }), 60u);
   delete snapshot;

   WalkSimulatorTransport t13(60, BulkBehavior::ANSWER);
   AssertNull(SNMP_Snapshot::create(&t13, { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1 }, 30));

   // Values that do not fit into varbind's internal buffer
   WalkSimulatorTransport t14(200, BulkBehavior::ANSWER);
   t14.m_stringValues = true;
   snapshot = SNMP_Snapshot::create(&t14, { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1 });
   AssertNotNull(snapshot);
   AssertEquals(snapshot->size(), 200);
   const SNMP_Variable *v = snapshot->get({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 150 });
   AssertNotNull(v);
   AssertEquals(v->getValueLength(), static_cast<size_t>(64));
   AssertTrue(!memcmp(v->getValue(), "row 150x", 8));
   AssertTrue(snapshot->last()->getName().equals({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 1, 200 }));
   delete snapshot;

   EndTest();
}

/**
 * Test receiving of UDP datagram larger than transport's initial receive buffer. First datagram is truncated and
 * dropped, but transport should switch to large buffer and receive retransmission in full.
 */
static void TestUDPLargeResponse()
{
   StartTest(_T("SNMP_UDPTransport - large response"));

   SOCKET hSocket = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   AssertTrue(hSocket != INVALID_SOCKET);

   struct sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   AssertEquals(bind(hSocket, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)), 0);
   socklen_t addrLen = sizeof(addr);
   AssertEquals(getsockname(hSocket, reinterpret_cast<struct sockaddr*>(&addr), &addrLen), 0);

   SNMP_UDPTransport receiver(hSocket);   // Takes ownership of socket

   SNMP_UDPTransport sender;
   AssertEquals(sender.createUDPTransport(InetAddress::LOOPBACK, ntohs(addr.sin_port)), static_cast<uint32_t>(SNMP_ERR_SUCCESS));

   BYTE value[3000];
   for(size_t i = 0; i < sizeof(value); i++)
      value[i] = static_cast<BYTE>(i);

   SNMP_PDU response(SNMP_RESPONSE, 42, SNMP_VERSION_2C);
   SNMP_Variable *v = new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 1, 0 });
   v->setValueFromByteArray(ASN_OCTET_STRING, value, sizeof(value));
   response.bindVariable(v);

   // Initial datagram is truncated to local buffer size and discarded
   int bytes = sender.sendMessage(&response, 0);
   AssertTrue(bytes > 2048);
   SNMP_PDU *pdu = nullptr;
   int rc = receiver.readMessage(&pdu, 2000);
#ifdef _WIN32
   AssertTrue(rc < 0);  // recvfrom() fails with WSAEMSGSIZE
#else
   AssertEquals(rc, 0);
#endif
   AssertNull(pdu);

   // Retransmission should be received in full
   AssertEquals(sender.sendMessage(&response, 0), bytes);
   rc = receiver.readMessage(&pdu, 2000);
   AssertEquals(rc, bytes);
   AssertNotNull(pdu);
   AssertEquals(pdu->getCommand(), SNMP_RESPONSE);
   AssertEquals(pdu->getRequestId(), 42u);
   AssertEquals(pdu->getNumVariables(), 1);
   SNMP_Variable *rv = pdu->getVariable(0);
   AssertEquals(rv->getType(), static_cast<uint32_t>(ASN_OCTET_STRING));
   AssertEquals(rv->getValueLength(), static_cast<int>(sizeof(value)));
   AssertTrue(memcmp(rv->getValue(), value, sizeof(value)) == 0);
   delete pdu;

   EndTest();
}

/**
 * Behavior of simulated SNMPv3 agent
 */
enum class V3AgentBehavior
{
   COMPLIANT,     // Answer request outside of time window with notInTimeWindows report
   SILENT_DROP,   // Silently drop request outside of time window
   DOWN           // Never answer
};

static const BYTE s_v3AgentEngineId[] = { 0x80, 0x00, 0x1F, 0x88, 0x80, 0x12, 0x34, 0x56, 0x78 };
static const BYTE s_v3OtherEngineId[] = { 0x80, 0x00, 0x1F, 0x88, 0x80, 0x9A, 0xBC, 0xDE, 0xF0 };
#define V3_TEST_USER       "testuser"
#define V3_TEST_PASSWORD   "authPassword123"

/**
 * Simulated SNMPv3 agent with authNoPriv user. Messages travel in encoded form in both directions. Requests are
 * checked as in RFC 3414 section 3.2: request with unknown engine ID is answered with usmStatsUnknownEngineIDs report
 * carrying current boots and time, authenticated request outside of time window is answered with
 * usmStatsNotInTimeWindows report or silently dropped.
 */
class V3AgentSimulatorTransport : public SNMP_Transport
{
private:
   SNMP_Engine m_engine;
   V3AgentBehavior m_behavior;
   SNMP_PDUBuffer m_reply;
   size_t m_replySize;

   void sendReply(SNMP_PDU *reply, SNMP_SecurityContext *context)
   {
      m_replySize = reply->encode(&m_reply, context);
   }

   void sendReport(SNMP_PDU *request, const SNMP_ObjectId& oid, SNMP_SecurityContext *context)
   {
      SNMP_PDU report(SNMP_REPORT, request->getRequestId(), SNMP_VERSION_3);
      report.setReportable(false);
      report.setMessageId(request->getMessageId());
      report.setContextEngineId(m_engine.getId(), m_engine.getIdLen());
      SNMP_Variable *v = new SNMP_Variable(oid);
      v->setValueFromUInt32(ASN_COUNTER32, 1);
      report.bindVariable(v);
      sendReply(&report, context);
   }

public:
   int m_discoveryRequests;      // Requests with unknown engine ID
   int m_outOfWindowRequests;    // Authenticated requests outside of time window
   int m_validRequests;          // Authenticated requests within time window
   int m_unauthenticatedRequests;
   SNMP_Engine m_lastContextEngine;

   V3AgentSimulatorTransport(V3AgentBehavior behavior, bool reliable) : m_engine(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), 7, 100000)
   {
      m_behavior = behavior;
      m_replySize = 0;
      m_reliable = reliable;
      m_snmpVersion = SNMP_VERSION_3;
      m_discoveryRequests = 0;
      m_outOfWindowRequests = 0;
      m_validRequests = 0;
      m_unauthenticatedRequests = 0;
   }

   /**
    * Set security context as restored from database: engine ID and context engine ID known, boots and time are not
    */
   void setRestoredSecurityContext(const BYTE *engineId, size_t engineIdLen, const BYTE *contextEngineId, size_t contextEngineIdLen)
   {
      SNMP_SecurityContext context(V3_TEST_USER, V3_TEST_PASSWORD, SNMP_AUTH_SHA1);
      context.setAuthoritativeEngine(SNMP_Engine(engineId, engineIdLen));
      context.setContextEngine(SNMP_Engine(contextEngineId, contextEngineIdLen));
      setSecurityContext(context);
   }

   int totalRequests() const { return m_discoveryRequests + m_outOfWindowRequests + m_validRequests + m_unauthenticatedRequests; }

   virtual int sendMessage(SNMP_PDU *pdu, uint32_t timeout) override
   {
      m_replySize = 0;

      SNMP_PDUBuffer buffer;
      size_t size = pdu->encode(&buffer, &m_securityContext);
      if (size == 0)
         return -1;

      SNMP_SecurityContext user(V3_TEST_USER, V3_TEST_PASSWORD, SNMP_AUTH_SHA1);
      user.setAuthoritativeEngine(m_engine);
      SNMP_PDU request;
      bool parsed = request.parse(buffer, size, &user, false);

      if (!request.getAuthoritativeEngine().equals(m_engine))
      {
         m_discoveryRequests++;
         if (m_behavior != V3AgentBehavior::DOWN)
         {
            SNMP_SecurityContext context;
            context.setSecurityModel(SNMP_SECURITY_MODEL_USM);
            context.setAuthoritativeEngine(m_engine);
            sendReport(&request, SNMP_ObjectId { 1, 3, 6, 1, 6, 3, 15, 1, 1, 4, 0 }, &context);   // usmStatsUnknownEngineIDs
         }
         return static_cast<int>(size);
      }

      if (!parsed || !(request.getFlags() & SNMP_AUTH_FLAG))
      {
         m_unauthenticatedRequests++;
         return static_cast<int>(size);
      }

      uint32_t localTime = m_engine.getAdjustedTime();
      uint32_t requestTime = request.getAuthoritativeEngine().getTime();
      uint32_t timeDiff = (requestTime > localTime) ? requestTime - localTime : localTime - requestTime;
      if ((request.getAuthoritativeEngine().getBoots() != m_engine.getBoots()) || (timeDiff > 150))
      {
         m_outOfWindowRequests++;
         if (m_behavior == V3AgentBehavior::COMPLIANT)
            sendReport(&request, SNMP_ObjectId { 1, 3, 6, 1, 6, 3, 15, 1, 1, 2, 0 }, &user);   // usmStatsNotInTimeWindows
         return static_cast<int>(size);
      }

      m_validRequests++;
      m_lastContextEngine = SNMP_Engine(request.getContextEngineId(), request.getContextEngineIdLength());
      if (m_behavior != V3AgentBehavior::DOWN)
      {
         SNMP_PDU response(SNMP_RESPONSE, request.getRequestId(), SNMP_VERSION_3);
         response.setReportable(false);
         response.setMessageId(request.getMessageId());
         response.setContextEngineId(request.getContextEngineId(), request.getContextEngineIdLength());
         SNMP_Variable *v = new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 3, 0 });
         v->setValueFromUInt32(ASN_TIMETICKS, 12345);
         response.bindVariable(v);
         sendReply(&response, &user);
      }
      return static_cast<int>(size);
   }

   virtual int readMessage(SNMP_PDU **pdu, uint32_t timeout, struct sockaddr *sender, socklen_t *addrSize, SNMP_SecurityContext (*contextFinder)(struct sockaddr *, socklen_t)) override
   {
      if (m_replySize == 0)
         return 0;   // Timeout
      size_t size = m_replySize;
      m_replySize = 0;
      *pdu = new SNMP_PDU();
      if (!(*pdu)->parse(m_reply, size, &m_securityContext, false))
         delete_and_null(*pdu);
      return static_cast<int>(size);
   }

   virtual InetAddress getPeerIpAddress() override { return InetAddress::LOOPBACK; }
   virtual uint16_t getPort() override { return 161; }
   virtual bool isProxyTransport() override { return false; }
};

/**
 * Send GET request for sysUpTime.0 via given transport
 */
static uint32_t V3Get(SNMP_Transport *transport, int numRetries)
{
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), SNMP_VERSION_3);
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 3, 0 }));
   SNMP_PDU *response = nullptr;
   uint32_t rc = transport->doRequest(&request, &response, 10, numRetries);
   if (rc == SNMP_ERR_SUCCESS)
   {
      AssertEquals(response->getNumVariables(), 1);
      AssertEquals(response->getVariable(0)->getValueAsUInt(), 12345u);
   }
   delete response;
   return rc;
}

/**
 * Test synchronization of SNMPv3 engine boots and time when engine ID is known but boots and time are not
 */
static void TestEngineTimeSynchronization()
{
   StartTest(_T("SNMPv3 engine time synchronization - silent drop agent"));
   V3AgentSimulatorTransport silentDrop(V3AgentBehavior::SILENT_DROP, false);
   silentDrop.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3AgentEngineId, sizeof(s_v3AgentEngineId));
   AssertEquals(V3Get(&silentDrop, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(silentDrop.m_discoveryRequests, 1);
   AssertEquals(silentDrop.m_outOfWindowRequests, 0);
   AssertEquals(silentDrop.m_validRequests, 1);
   AssertNotNull(silentDrop.getAuthoritativeEngine());
   AssertEquals(silentDrop.getAuthoritativeEngine()->getBoots(), 7u);
   AssertTrue(silentDrop.getAuthoritativeEngine()->getTime() >= 100000);
   AssertEquals(silentDrop.getSecurityContext().getAuthoritativeEngine().getBoots(), 7u);
   AssertTrue(silentDrop.getSecurityContext().getAuthoritativeEngine().getTime() >= 100000);
   // Next request on synchronized transport goes without discovery
   AssertEquals(V3Get(&silentDrop, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(silentDrop.m_discoveryRequests, 1);
   AssertEquals(silentDrop.m_validRequests, 2);
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - compliant agent"));
   V3AgentSimulatorTransport compliant(V3AgentBehavior::COMPLIANT, false);
   compliant.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3AgentEngineId, sizeof(s_v3AgentEngineId));
   AssertEquals(V3Get(&compliant, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(compliant.m_discoveryRequests, 1);
   AssertEquals(compliant.m_outOfWindowRequests, 0);
   AssertEquals(compliant.m_validRequests, 1);
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - reliable (proxy) transport"));
   V3AgentSimulatorTransport proxy(V3AgentBehavior::SILENT_DROP, true);
   proxy.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3AgentEngineId, sizeof(s_v3AgentEngineId));
   AssertEquals(V3Get(&proxy, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(proxy.m_discoveryRequests, 1);
   AssertEquals(proxy.m_validRequests, 1);
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - context engine preserved"));
   V3AgentSimulatorTransport multiContext(V3AgentBehavior::SILENT_DROP, false);
   multiContext.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3OtherEngineId, sizeof(s_v3OtherEngineId));
   AssertEquals(V3Get(&multiContext, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(multiContext.m_discoveryRequests, 1);
   AssertTrue(multiContext.m_lastContextEngine.equals(SNMP_Engine(s_v3OtherEngineId, sizeof(s_v3OtherEngineId))));
   AssertNotNull(multiContext.getContextEngine());
   AssertTrue(multiContext.getContextEngine()->equals(SNMP_Engine(s_v3OtherEngineId, sizeof(s_v3OtherEngineId))));
   AssertTrue(multiContext.getSecurityContext().getContextEngine().equals(SNMP_Engine(s_v3OtherEngineId, sizeof(s_v3OtherEngineId))));
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - engine ID changed"));
   V3AgentSimulatorTransport replaced(V3AgentBehavior::SILENT_DROP, false);
   replaced.setRestoredSecurityContext(s_v3OtherEngineId, sizeof(s_v3OtherEngineId), s_v3OtherEngineId, sizeof(s_v3OtherEngineId));
   AssertEquals(V3Get(&replaced, 3), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(replaced.m_discoveryRequests, 1);
   AssertEquals(replaced.m_validRequests, 1);
   AssertTrue(replaced.getAuthoritativeEngine()->equals(SNMP_Engine(s_v3AgentEngineId, sizeof(s_v3AgentEngineId))));
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - agent down"));
   V3AgentSimulatorTransport down(V3AgentBehavior::DOWN, false);
   down.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3OtherEngineId, sizeof(s_v3OtherEngineId));
   AssertEquals(V3Get(&down, 3), static_cast<uint32_t>(SNMP_ERR_TIMEOUT));
   AssertEquals(down.m_discoveryRequests, 3);   // Discovery retries replace request retries
   AssertEquals(down.totalRequests(), 3);
   AssertNotNull(down.getAuthoritativeEngine());
   AssertTrue(down.getAuthoritativeEngine()->equals(SNMP_Engine(s_v3AgentEngineId, sizeof(s_v3AgentEngineId))));
   AssertEquals(down.getAuthoritativeEngine()->getTime(), 0u);
   AssertTrue(down.getSecurityContext().getAuthoritativeEngine().equals(SNMP_Engine(s_v3AgentEngineId, sizeof(s_v3AgentEngineId))));
   AssertNotNull(down.getContextEngine());
   AssertTrue(down.getContextEngine()->equals(SNMP_Engine(s_v3OtherEngineId, sizeof(s_v3OtherEngineId))));
   EndTest();

   StartTest(_T("SNMPv3 engine time synchronization - agent down, reliable transport"));
   V3AgentSimulatorTransport downProxy(V3AgentBehavior::DOWN, true);
   downProxy.setRestoredSecurityContext(s_v3AgentEngineId, sizeof(s_v3AgentEngineId), s_v3AgentEngineId, sizeof(s_v3AgentEngineId));
   AssertEquals(V3Get(&downProxy, 3), static_cast<uint32_t>(SNMP_ERR_TIMEOUT));
   AssertEquals(downProxy.totalRequests(), 1);
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

#ifdef _WIN32
   WSADATA wsaData;
   WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

   TestOidConversion();
   TestOidClass();
   TestVariableClass();
   TestLongOids();
   TestDisplayHint();
   TestMIBTree();
   TestSecurityContext();
   TestPDUEncoding();
   TestV1TrapEncoding();
   TestGetResponseHandling();
   TestWalk();
   TestUDPLargeResponse();
   TestEngineTimeSynchronization();
   TestPDUPrivacy(SNMP_ENCRYPT_DES, _T("SNMPv3 privacy (DES)"));
   TestPDUPrivacy(SNMP_ENCRYPT_AES_128, _T("SNMPv3 privacy (AES-128)"));
   return 0;
}
