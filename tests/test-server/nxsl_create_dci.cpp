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
** File: nxsl_create_dci.cpp
**
** Tests for origins accepted by NXSL method DataCollectionTarget::createDCI and function CreateDCI
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Run script that creates DCI on given object and return origin of created DCI (-1 if DCI was not created)
 */
static int RunScript(const wchar_t *source, const shared_ptr<NetObj>& object)
{
   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
      WriteToTerminalEx(L"\n   Compilation error: %s\n", diag.errorText.cstr());
   AssertNotNull(vm);
   SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(L"\n   Script error: %s\n", vm->getErrorText());
   AssertTrue(success);
   int origin = vm->getResult()->getValueAsInt32();
   delete vm;
   return origin;
}

/**
 * Create DCI with method createDCI, origin argument is given as NXSL expression
 */
static int CreateWithMethod(const shared_ptr<NetObj>& object, const wchar_t *origin)
{
   StringBuffer script;
   script.appendFormattedString(L"d = $object.createDCI(%s, \"Test.Method\", \"createDCI test\", \"string\");\n"
      L"return (d != null) ? d.origin : -1;\n", origin);
   return RunScript(script, object);
}

/**
 * Create DCI with function CreateDCI, origin argument is given as NXSL expression
 */
static int CreateWithFunction(const shared_ptr<NetObj>& object, const wchar_t *origin)
{
   StringBuffer script;
   script.appendFormattedString(L"d = CreateDCI($object, %s, \"Test.Function\", \"CreateDCI test\", \"string\", null, null);\n"
      L"return (d != null) ? d.origin : -1;\n", origin);
   return RunScript(script, object);
}

/**
 * Test origins accepted by NXSL DCI creation
 */
void TestNXSLCreateDCI()
{
   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"nxsl-create-dci-node");
   node->unpublish();
   NetObjInsert(node, true, false);

   StartTest(L"NXSL createDCI: all origin names accepted");
   for(int i = 0; g_dciOriginNames[i].text != nullptr; i++)
   {
      StringBuffer origin(L"\"");
      origin.append(g_dciOriginNames[i].text);
      origin.append(L"\"");
      AssertEquals(CreateWithMethod(node, origin), g_dciOriginNames[i].code);
      AssertEquals(CreateWithFunction(node, origin), g_dciOriginNames[i].code);
   }
   AssertEquals(CreateWithMethod(node, L"\"BACnet\""), DS_BACNET);
   EndTest();

   StartTest(L"NXSL createDCI: all origin codes accepted");
   for(int i = 0; g_dciOriginNames[i].text != nullptr; i++)
   {
      wchar_t origin[16];
      IntegerToString(g_dciOriginNames[i].code, origin);
      AssertEquals(CreateWithMethod(node, origin), g_dciOriginNames[i].code);
      AssertEquals(CreateWithFunction(node, origin), g_dciOriginNames[i].code);
   }
   EndTest();

   StartTest(L"NXSL createDCI: unknown origin rejected");
   AssertEquals(CreateWithMethod(node, L"\"nosuchorigin\""), -1);
   AssertEquals(CreateWithMethod(node, L"999"), -1);
   AssertEquals(CreateWithMethod(node, L"-1"), -1);
   AssertEquals(CreateWithFunction(node, L"\"nosuchorigin\""), -1);
   AssertEquals(CreateWithFunction(node, L"999"), -1);
   EndTest();

   node->deleteObject();
}
