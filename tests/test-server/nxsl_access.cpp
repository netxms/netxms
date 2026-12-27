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
** File: nxsl_access.cpp
**
** Tests for access checks in NXSL functions and methods for web services, alarms and templates.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <nms_alarm.h>
#include <nxcore_websvc.h>
#include <testtools.h>

/**
 * ID of test user (user does not exist in user database, object ACLs and alarm category ACL refer to it directly)
 */
#define TEST_USER_ID 998

/**
 * Run script for given node with given security context (null for server script) and return its result as string.
 * Template object is available to script as $template. Script errors fail the test.
 */
static String RunScript(const wchar_t *source, const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl, NXSL_SecurityContext *context)
{
   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
      WriteToTerminalEx(L"\n   Compilation error: %s\n", diag.errorText.cstr());
   AssertNotNull(vm);
   SetupServerScriptVM(vm, node, shared_ptr<DCObjectInfo>());
   vm->setGlobalVariable("$template", tmpl->createNXSLObject(vm));
   if (context != nullptr)
      vm->setSecurityContext(context);
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(L"\n   Script error: %s\n", vm->getErrorText());
   AssertTrue(success);
   String result(vm->getResult()->getValueAsCString());
   delete vm;
   return result;
}

/**
 * Run script as test user
 */
static String RunAsUser(const wchar_t *source, const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl)
{
   return RunScript(source, node, tmpl, new NXSL_UserSecurityContext(TEST_USER_ID));
}

/**
 * Create alarm on given node with given key and alarm categories
 */
static uint32_t CreateTestAlarm(const shared_ptr<Node>& node, const wchar_t *key, const IntegerArray<uint32_t>& categories)
{
   ObjectQueue<Event> queue(16, Ownership::False);
   AssertTrue(EventBuilder(EVENT_NODE_DOWN, *node).post(&queue));
   Event *event = queue.get();
   AssertNotNull(event);
   event->setMessage(L"test event");
   uint32_t alarmId = CreateNewAlarm(uuid::generate(), L"test", L"test alarm", key, L"", SEVERITY_MAJOR, 0, 0, 0, L"", event, 0, categories, false, false, 0, 0);
   delete event;
   AssertTrue(alarmId != 0);
   return alarmId;
}

/**
 * Get state of alarm with given ID (-1 if alarm does not exist)
 */
static int GetAlarmState(uint32_t alarmId)
{
   Alarm *alarm = FindAlarmById(alarmId);
   if (alarm == nullptr)
      return -1;
   int state = alarm->getState() & ALARM_STATE_MASK;
   delete alarm;
   return state;
}

/**
 * Web service requests
 */
static void TestWebService(const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl)
{
   // Each request yields "D" when access was denied and "A" when request was attempted
   // (node has no IP address, so attempted request fails with communication error)
   static const wchar_t *script =
      L"function r(response) { return (response.errorMessage == \"Access denied\") ? \"D\" : \"A\"; }\n"
      L"ws = $node.getWebService(\"nxsl-access-websvc\");\n"
      L"return r($node.callWebService(\"nxsl-access-websvc\", \"GET\")) .. r($node.callWebService(\"nxsl-access-websvc\", \"POST\", \"data\")) .. "
      L"r(ws.get()) .. r(ws.post(\"data\")) .. r(ws.put(\"data\")) .. r(ws.delete()) .. r(ws.patch(\"data\"));\n";

   StartTest(L"NXSL access: web service requests");

   json_t *config = json_object();
   json_object_set_new(config, "name", json_string("nxsl-access-websvc"));
   json_object_set_new(config, "url", json_string("http://127.0.0.1:1/"));
   json_object_set_new(config, "httpRequestMethod", json_integer(0));
   shared_ptr<WebServiceDefinition> definition = make_shared<WebServiceDefinition>(config, 0);
   json_decref(config);
   AssertEquals(ModifyWebServiceDefinition(definition), static_cast<uint32_t>(RCC_SUCCESS));

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   AssertEquals(RunAsUser(script, node, tmpl).cstr(), L"DDDDDDD");

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_CONTROL);
   AssertEquals(RunAsUser(script, node, tmpl).cstr(), L"DDDDDDD");

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_QUERY_WEBSVC);
   AssertEquals(RunAsUser(script, node, tmpl).cstr(), L"ADADDDD");

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_QUERY_WEBSVC | OBJECT_ACCESS_CONTROL);
   AssertEquals(RunAsUser(script, node, tmpl).cstr(), L"AAAAAAA");

   AssertEquals(RunScript(script, node, tmpl, new NXSL_ReadOnlySecurityContext()).cstr(), L"ADADDDD");
   AssertEquals(RunScript(script, node, tmpl, nullptr).cstr(), L"AAAAAAA");

   DeleteWebServiceDefinition(definition->getId());
   EndTest();
}

/**
 * Alarm lookup and alarm methods
 */
static void TestAlarms(const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl)
{
   StartTest(L"NXSL access: alarms");

   json_t *categoryConfig = json_object();
   json_object_set_new(categoryConfig, "name", json_string("nxsl-access-category"));
   json_t *acl = json_array();
   json_array_append_new(acl, json_integer(TEST_USER_ID));
   json_object_set_new(categoryConfig, "accessControl", acl);
   uint32_t categoryId = 0;
   AssertEquals(ModifyAlarmCategoryFromJson(0, categoryConfig, &categoryId), static_cast<uint32_t>(RCC_SUCCESS));
   json_decref(categoryConfig);

   // Alarm in category accessible by test user and alarm without category (visible only with "view all alarms" system right)
   IntegerArray<uint32_t> categories;
   categories.add(categoryId);
   uint32_t visibleAlarmId = CreateTestAlarm(node, L"nxsl-access-1", categories);
   uint32_t hiddenAlarmId = CreateTestAlarm(node, L"nxsl-access-2", IntegerArray<uint32_t>());

   wchar_t lookupScript[1024];
   _sntprintf(lookupScript, 1024,
      L"function f(a) { return (a != null) ? a.id : \"-\"; }\n"
      L"return f(FindAlarmById(%u)) .. \"/\" .. f(FindAlarmById(%u)) .. \"/\" .. f(FindAlarmByKey(\"nxsl-access-1\")) .. \"/\" .. "
      L"f(FindAlarmByKey(\"nxsl-access-2\")) .. \"/\" .. f(FindAlarmByKeyRegex(\"nxsl-access-.*\")) .. \"/\" .. $node.alarms.size;\n",
      visibleAlarmId, hiddenAlarmId);

   wchar_t expectedVisible[256], expectedAll[256];
   _sntprintf(expectedVisible, 256, L"%u/-/%u/-/%u/1", visibleAlarmId, visibleAlarmId, visibleAlarmId);
   _sntprintf(expectedAll, 256, L"%u/%u/%u/%u/", visibleAlarmId, hiddenAlarmId, visibleAlarmId, hiddenAlarmId);

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   AssertEquals(RunAsUser(lookupScript, node, tmpl).cstr(), L"-/-/-/-/-/0");

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_ALARMS);
   AssertEquals(RunAsUser(lookupScript, node, tmpl).cstr(), expectedVisible);

   // Read-only context and server script are not limited by alarm categories (regex match can return either alarm)
   String readOnlyResult = RunScript(lookupScript, node, tmpl, new NXSL_ReadOnlySecurityContext());
   AssertTrue(readOnlyResult.startsWith(expectedAll) && readOnlyResult.endsWith(L"/2"));
   String serverResult = RunScript(lookupScript, node, tmpl, nullptr);
   AssertTrue(serverResult.startsWith(expectedAll) && serverResult.endsWith(L"/2"));

   wchar_t ackScript[256], commentScript[256], terminateScript[256];
   _sntprintf(ackScript, 256, L"return FindAlarmById(%u).acknowledge();", visibleAlarmId);
   _sntprintf(commentScript, 256, L"return FindAlarmById(%u).addComment(\"test\") != null;", visibleAlarmId);
   _sntprintf(terminateScript, 256, L"return FindAlarmById(%u).terminate();", visibleAlarmId);

   // View access only
   AssertEquals(RunAsUser(ackScript, node, tmpl).cstr(), L"false");
   AssertEquals(RunAsUser(commentScript, node, tmpl).cstr(), L"false");
   AssertEquals(RunAsUser(terminateScript, node, tmpl).cstr(), L"false");
   AssertEquals(GetAlarmState(visibleAlarmId), ALARM_STATE_OUTSTANDING);

   // Read-only context allows lookup but not changes
   AssertEquals(RunScript(ackScript, node, tmpl, new NXSL_ReadOnlySecurityContext()).cstr(), L"false");
   AssertEquals(RunScript(terminateScript, node, tmpl, new NXSL_ReadOnlySecurityContext()).cstr(), L"false");
   AssertEquals(GetAlarmState(visibleAlarmId), ALARM_STATE_OUTSTANDING);

   // Update access
   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_ALARMS | OBJECT_ACCESS_UPDATE_ALARMS);
   AssertEquals(RunAsUser(ackScript, node, tmpl).cstr(), L"true");
   AssertEquals(GetAlarmState(visibleAlarmId), ALARM_STATE_ACKNOWLEDGED);
   AssertEquals(RunAsUser(commentScript, node, tmpl).cstr(), L"true");
   AssertEquals(RunAsUser(terminateScript, node, tmpl).cstr(), L"false");
   AssertEquals(GetAlarmState(visibleAlarmId), ALARM_STATE_ACKNOWLEDGED);

   // Terminate access
   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_ALARMS | OBJECT_ACCESS_TERM_ALARMS);
   AssertEquals(RunAsUser(terminateScript, node, tmpl).cstr(), L"true");
   AssertEquals(GetAlarmState(visibleAlarmId), -1);

   // Test user cannot find alarm without category, server script can find and terminate it
   wchar_t terminateHiddenScript[256];
   _sntprintf(terminateHiddenScript, 256, L"a = FindAlarmById(%u); return (a != null) ? a.terminate() : \"null\";", hiddenAlarmId);
   AssertEquals(RunAsUser(terminateHiddenScript, node, tmpl).cstr(), L"null");
   AssertEquals(RunScript(terminateHiddenScript, node, tmpl, nullptr).cstr(), L"true");
   AssertEquals(GetAlarmState(hiddenAlarmId), -1);

   DeleteAlarmCategory(categoryId);
   EndTest();
}

/**
 * Template application and removal
 */
static void TestTemplates(const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl)
{
   StartTest(L"NXSL access: templates");

   static const wchar_t *applyScript = L"return $template.applyTo($node);";
   static const wchar_t *removeScript = L"return $template.removeFrom($node);";

   tmpl->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY);
   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   AssertEquals(RunAsUser(applyScript, node, tmpl).cstr(), L"false");
   AssertFalse(tmpl->isDirectChild(node->getId()));

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY);
   AssertEquals(RunAsUser(applyScript, node, tmpl).cstr(), L"true");
   AssertTrue(tmpl->isDirectChild(node->getId()));

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   AssertEquals(RunAsUser(removeScript, node, tmpl).cstr(), L"false");
   AssertTrue(tmpl->isDirectChild(node->getId()));

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY);
   AssertEquals(RunAsUser(removeScript, node, tmpl).cstr(), L"true");
   AssertFalse(tmpl->isDirectChild(node->getId()));

   EndTest();
}

/**
 * Object modification methods return false on access denial and true on success
 */
static void TestModificationResults(const shared_ptr<Node>& node, const shared_ptr<Template>& tmpl)
{
   StartTest(L"NXSL access: modification method results");

   static const wchar_t *aliasScript = L"r = $node.setAlias(\"nxsl-access-alias\"); return (r == null) ? \"null\" : r;";
   static const wchar_t *flagScript = L"r = $node.enableSnmp(false); return (r == null) ? \"null\" : r;";
   static const wchar_t *autoApplyScript = L"r = $template.setAutoApplyMode(false, false); return (r == null) ? \"null\" : r;";

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   tmpl->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   AssertEquals(RunAsUser(aliasScript, node, tmpl).cstr(), L"false");
   AssertEquals(RunAsUser(flagScript, node, tmpl).cstr(), L"false");
   AssertEquals(RunAsUser(autoApplyScript, node, tmpl).cstr(), L"false");
   AssertTrue((node->getFlags() & NF_DISABLE_SNMP) == 0);

   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY);
   tmpl->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY);
   AssertEquals(RunAsUser(aliasScript, node, tmpl).cstr(), L"true");
   AssertEquals(node->getAlias().cstr(), L"nxsl-access-alias");
   AssertEquals(RunAsUser(flagScript, node, tmpl).cstr(), L"true");
   AssertTrue((node->getFlags() & NF_DISABLE_SNMP) != 0);
   AssertEquals(RunAsUser(autoApplyScript, node, tmpl).cstr(), L"true");

   EndTest();
}

/**
 * Test access checks in NXSL functions and methods
 */
void TestNXSLAccess()
{
   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"nxsl-access-node");
   node->unpublish();
   NetObjInsert(node, true, false);

   shared_ptr<Template> tmpl = make_shared<Template>(L"nxsl-access-template");
   NetObjInsert(tmpl, true, false);

   TestWebService(node, tmpl);
   TestAlarms(node, tmpl);
   TestTemplates(node, tmpl);
   TestModificationResults(node, tmpl);

   node->deleteObject();
   tmpl->deleteObject();
}
