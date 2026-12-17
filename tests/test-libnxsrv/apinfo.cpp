#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <testtools.h>

/**
 * Add policy inventory element in agent response format
 */
static void AddPolicyElement(NXCPMessage *msg, uint32_t index, const uuid& guid, uint32_t legacyType, const TCHAR *type, BYTE hashFill)
{
   uint32_t fieldId = VID_ELEMENT_LIST_BASE + index * 10;
   msg->setField(fieldId++, guid);
   if (type != nullptr)
      msg->setField(fieldId++, type);
   else
      msg->setField(fieldId++, legacyType);
   msg->setField(fieldId++, _T("server"));
   msg->setField(fieldId++, static_cast<uint64_t>(index + 100));
   msg->setField(fieldId++, index + 1);
   BYTE hash[MD5_DIGEST_SIZE];
   memset(hash, hashFill, sizeof(hash));
   msg->setField(fieldId++, hash, sizeof(hash));
}

/**
 * Test parsing of agent policy inventory
 */
void TestAgentPolicyInfo()
{
   StartTest(_T("AgentPolicyInfo - new type format"));
   {
      NXCPMessage msg(CMD_REQUEST_COMPLETED, 1);
      msg.setField(VID_NEW_POLICY_TYPE, true);
      msg.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(2));
      uuid g1 = uuid::generate(), g2 = uuid::generate();
      AddPolicyElement(&msg, 0, g1, 0, _T("AgentConfig"), 0x11);
      AddPolicyElement(&msg, 1, g2, 0, _T("LogParserConfig"), 0x22);
      AgentPolicyInfo ap(&msg);
      AssertTrue(ap.isNewTypeFormat());
      AssertEquals(ap.size(), 2);
      AssertTrue(ap.getGuid(0).equals(g1));
      AssertTrue(ap.getGuid(1).equals(g2));
      AssertTrue(!_tcscmp(ap.getType(0), _T("AgentConfig")));
      AssertTrue(!_tcscmp(ap.getType(1), _T("LogParserConfig")));
      AssertTrue(!_tcscmp(ap.getServerInfo(1), _T("server")));
      AssertEquals(ap.getServerId(1), static_cast<uint64_t>(101));
      AssertEquals(ap.getVersion(1), 2);
      AssertTrue(ap.getHash(1)[0] == 0x22);
      AssertTrue(ap.getHash(1)[MD5_DIGEST_SIZE - 1] == 0x22);
      AssertNull(ap.getType(2));
   }
   EndTest();

   StartTest(_T("AgentPolicyInfo - legacy type out of range"));
   {
      static const uint32_t types[] = { 0, 1, 2, 3, 0x7FFFFFFF, 0xFFFFFFFF };
      static const TCHAR *expected[] = { _T("None"), _T("AgentConfig"), _T("LogParserConfig"), _T("None"), _T("None"), _T("None") };
      NXCPMessage msg(CMD_REQUEST_COMPLETED, 1);
      msg.setField(VID_NEW_POLICY_TYPE, false);
      msg.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(sizeof(types) / sizeof(types[0])));
      for(uint32_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
         AddPolicyElement(&msg, i, uuid::generate(), types[i], nullptr, 0);
      AgentPolicyInfo ap(&msg);
      AssertFalse(ap.isNewTypeFormat());
      AssertEquals(ap.size(), static_cast<int>(sizeof(types) / sizeof(types[0])));
      for(int i = 0; i < ap.size(); i++)
         AssertTrue(!_tcscmp(ap.getType(i), expected[i]));
   }
   EndTest();

   StartTest(_T("AgentPolicyInfo - declared count above elements present"));
   {
      // 16 * 0x10000001 does not fit into 32 bits
      NXCPMessage msg(CMD_REQUEST_COMPLETED, 1);
      msg.setField(VID_NEW_POLICY_TYPE, true);
      msg.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(0x10000001));
      uuid g1 = uuid::generate(), g2 = uuid::generate();
      AddPolicyElement(&msg, 0, g1, 0, _T("AgentConfig"), 0x11);
      AddPolicyElement(&msg, 1, g2, 0, _T("AgentConfig"), 0x22);
      AgentPolicyInfo ap(&msg);
      AssertEquals(ap.size(), 2);
      AssertTrue(ap.getGuid(0).equals(g1));
      AssertTrue(ap.getGuid(1).equals(g2));
      AssertTrue(ap.getHash(0)[0] == 0x11);
      AssertTrue(ap.getHash(1)[0] == 0x22);

      NXCPMessage empty(CMD_REQUEST_COMPLETED, 2);
      empty.setField(VID_NEW_POLICY_TYPE, true);
      empty.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(0xFFFFFFFF));
      AgentPolicyInfo ap2(&empty);
      AssertEquals(ap2.size(), 0);
      AssertTrue(ap2.getGuid(0).isNull());
   }
   EndTest();
}
