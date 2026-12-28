/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: file_delivery_policy.cpp
**
** Tests for FileDeliveryPolicy::deploy(): deployment with failed or skipped files
** must not be reported as successful.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <nms_agent.h>
#include <testtools.h>

/**
 * Simulated agent: listening socket and result codes for file operations. Uploaded data is discarded.
 */
struct FakeAgent
{
   SOCKET listener;
   uint32_t statResult;    // Status of file with name containing "second", other files are always reported as missing
   uint32_t uploadResult;
   uint32_t chownResult;
   uint32_t chmodResult;
   int uploadCount;
   int chmodCount;
};

/**
 * Send message to server
 */
static void SendResponse(SOCKET s, const NXCPMessage& msg)
{
   NXCP_MESSAGE *data = msg.serialize();
   SendEx(s, data, ntohl(data->size), 0, nullptr);
   MemFree(data);
}

/**
 * Serve single connection from server
 */
static void FakeAgentThread(FakeAgent *agent)
{
   SocketPoller poller;
   poller.add(agent->listener);
   if (poller.poll(10000) <= 0)
      return;

   SOCKET s = accept(agent->listener, nullptr, nullptr);
   if (s == INVALID_SOCKET)
      return;

   SocketMessageReceiver receiver(s, 4096, 1048576);
   while(true)
   {
      MessageReceiverResult result;
      NXCPMessage *msg = receiver.readMessage(30000, &result);
      if (msg == nullptr)
         break;

      if (msg->isControl())
      {
         if (msg->getCode() == CMD_GET_NXCP_CAPS)
         {
            NXCP_MESSAGE response;
            response.id = htonl(msg->getId());
            response.code = htons(CMD_NXCP_CAPS);
            response.flags = htons(MF_CONTROL | MF_NXCP_VERSION(NXCP_VERSION));
            response.numFields = htonl(NXCP_VERSION << 24);
            response.size = htonl(NXCP_HEADER_SIZE);
            SendEx(s, &response, NXCP_HEADER_SIZE, 0, nullptr);
         }
      }
      else if (msg->getCode() == CMD_REQUEST_SESSION_KEY)
      {
         NXCPEncryptionContext *context = nullptr;
         NXCPMessage *response = nullptr;
         SetupEncryptionContext(msg, &context, &response, nullptr, NXCP_VERSION);
         SendResponse(s, *response);
         delete response;
         receiver.setEncryptionContext(shared_ptr<NXCPEncryptionContext>(context));
      }
      else if (!msg->isBinary() || msg->isEndOfFile())
      {
         NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId(), NXCP_VERSION);
         uint32_t rcc = ERR_SUCCESS;
         if (msg->getCode() == CMD_GET_FILE_SET_DETAILS)
         {
            StringList files(*msg, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
            uint32_t fieldId = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < files.size(); i++, fieldId += 10)
               response.setField(fieldId, (wcsstr(files.get(i), L"second") != nullptr) ? agent->statResult : ERR_FILE_STAT_FAILED);
            response.setField(VID_NUM_ELEMENTS, files.size());
         }
         else if (msg->getCode() == CMD_FILEMGR_UPLOAD)
         {
            agent->uploadCount++;
            rcc = agent->uploadResult;
         }
         else if (msg->getCode() == CMD_FILEMGR_CHOWN)
         {
            rcc = agent->chownResult;
         }
         else if (msg->getCode() == CMD_FILEMGR_CHMOD)
         {
            agent->chmodCount++;
            rcc = agent->chmodResult;
         }
         response.setField(VID_RCC, rcc);
         SendResponse(s, response);
      }
      delete msg;
   }
   closesocket(s);
}

/**
 * Log messages of agent policy subsystem, collected by debug writer (calls to it are serialized by logger)
 */
static StringBuffer s_log;

/**
 * Debug writer that collects messages
 */
static void LogCollector(const TCHAR *tag, const TCHAR *format, va_list args)
{
   if ((tag != nullptr) && !_tcscmp(tag, _T("agent.policy")))
   {
      s_log.appendFormattedStringV(format, args);
      s_log.append(_T("\n"));
   }
}

/**
 * Run policy deployment against simulated agent. Returns log messages written during deployment.
 */
static String Deploy(FileDeliveryPolicy *policy, const shared_ptr<Node>& node, FakeAgent *agent)
{
   agent->uploadCount = 0;
   agent->chmodCount = 0;
   THREAD thread = ThreadCreateEx(FakeAgentThread, agent);

   auto data = make_shared<AgentPolicyDeploymentData>(node, true);
   wcscpy(data->debugId, L"test");

   s_log.clear();
   nxlog_set_debug_level_tag(L"agent.policy", 5);
   nxlog_set_debug_writer(LogCollector);
   policy->deploy(data);
   nxlog_set_debug_writer(nullptr);
   nxlog_set_debug_level_tag(L"agent.policy", -1);

   ThreadJoin(thread);
   return String(s_log);
}

/**
 * Check that log reports successful deployment
 */
static bool IsSuccess(const String& log)
{
   return log.contains(L"policy successfully deployed") && !log.contains(L"completed with errors");
}

/**
 * Check that log reports deployment with given number of failed files (out of two) and does not report success
 */
static bool IsFailure(const String& log, int count)
{
   wchar_t text[64];
   nx_swprintf(text, 64, L"completed with errors (%d of 2 files failed)", count);
   return log.contains(text) && !log.contains(L"successfully deployed");
}

/**
 * Get name of policy file in server's data directory
 */
static String PolicyFileName(const uuid& guid)
{
   StringBuffer name(g_netxmsdDataDir);
   name.append(DDIR_FILES FS_PATH_SEPARATOR L"FileDelivery-");
   name.append(guid.toString());
   return name;
}

/**
 * Set policy content: two files with given permissions
 */
static void SetPolicyContent(FileDeliveryPolicy *policy, const uuid& guid1, const uuid& guid2, int permissions)
{
   char g1[64], g2[64], xml[2048];
   guid1.toStringA(g1);
   guid2.toStringA(g2);
   snprintf(xml, 2048,
      "<FileDeliveryPolicy><elements><file id=\"1\" name=\"/test\"><children>"
      "<file id=\"2\" name=\"first\"><guid>%s</guid><permissions>%d</permissions><owner>user</owner></file>"
      "<file id=\"3\" name=\"second\"><guid>%s</guid><permissions>%d</permissions><owner>user</owner></file>"
      "</children></file></elements></FileDeliveryPolicy>", g1, permissions, g2, permissions);
   json_t *json = json_object();
   json_object_set_new(json, "content", json_string(xml));
   policy->modifyFromJSON(json);
   json_decref(json);
}

/**
 * Test reporting of file delivery policy deployment result
 */
void TestFileDeliveryPolicy()
{
   StartTest(_T("File delivery policy deployment result"));

   FakeAgent agent;
   agent.statResult = ERR_FILE_STAT_FAILED;
   agent.uploadResult = ERR_SUCCESS;
   agent.chownResult = ERR_SUCCESS;
   agent.chmodResult = ERR_SUCCESS;

   agent.listener = CreateSocket(AF_INET, SOCK_STREAM, 0);
   AssertTrue(agent.listener != INVALID_SOCKET);
   struct sockaddr_in sa;
   memset(&sa, 0, sizeof(sa));
   sa.sin_family = AF_INET;
   sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   AssertTrue(bind(agent.listener, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) == 0);
   AssertTrue(listen(agent.listener, 5) == 0);
   socklen_t len = sizeof(sa);
   AssertTrue(getsockname(agent.listener, reinterpret_cast<struct sockaddr*>(&sa), &len) == 0);

   NewNodeData nodeData(InetAddress::parse(L"127.0.0.1"));
   nodeData.agentPort = ntohs(sa.sin_port);
   shared_ptr<Node> node = make_shared<Node>(&nodeData, 0);
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);
   node->setLocalMgmtFlag();   // Connections to loopback address are allowed only for management node
   node->setCapability(NC_IS_NATIVE_AGENT);

   uuid guid1 = uuid::generate();
   uuid guid2 = uuid::generate();
   String file1 = PolicyFileName(guid1);
   String file2 = PolicyFileName(guid2);
   AssertTrue(SaveFile(file1, "first", 5, false) == SaveFileStatus::SUCCESS);
   AssertTrue(SaveFile(file2, "second", 6, false) == SaveFileStatus::SUCCESS);

   FileDeliveryPolicy policy(L"test", 0);
   SetPolicyContent(&policy, guid1, guid2, 0644);

   // All operations are successful
   AssertTrue(IsSuccess(Deploy(&policy, node, &agent)));
   AssertEquals(agent.uploadCount, 2);
   AssertEquals(agent.chmodCount, 2);

   // Upload rejected by agent
   agent.uploadResult = ERR_ACCESS_DENIED;
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 2));

   // File with more than one failed operation is counted once
   agent.chmodResult = ERR_IO_FAILURE;
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 2));
   agent.uploadResult = ERR_SUCCESS;

   // Only permission change failed
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 2));
   agent.chmodResult = ERR_SUCCESS;

   // Only ownership change failed
   agent.chownResult = ERR_ACCESS_DENIED;
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 2));
   agent.chownResult = ERR_SUCCESS;

   // One file skipped because agent does not allow access to it
   agent.statResult = ERR_ACCESS_DENIED;
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 1));
   AssertEquals(agent.uploadCount, 1);
   agent.statResult = ERR_FILE_STAT_FAILED;

   // Permissions not set in policy
   SetPolicyContent(&policy, guid1, guid2, 0);
   agent.chmodResult = ERR_BAD_ARGUMENTS;
   AssertTrue(IsSuccess(Deploy(&policy, node, &agent)));
   AssertEquals(agent.chmodCount, 0);
   agent.chmodResult = ERR_SUCCESS;

   // One file is missing on server
   _wremove(file2);
   AssertTrue(IsFailure(Deploy(&policy, node, &agent), 1));
   AssertEquals(agent.uploadCount, 1);

   _wremove(file1);
   node->deleteObject();
   closesocket(agent.listener);

   EndTest();
}
