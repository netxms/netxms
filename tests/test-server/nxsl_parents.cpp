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
** File: nxsl_parents.cpp
**
** Tests for NXSL "parents" and "templates" attributes (order and access filtering)
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * User without any rights except those granted explicitly in tests
 */
#define TEST_USER_ID 999

/**
 * Create container with given name, readable by test user if requested
 */
static shared_ptr<Container> CreateContainer(const wchar_t *name, bool readable)
{
   shared_ptr<Container> container = make_shared<Container>();
   container->setName(name);
   NetObjInsert(container, true, false);
   if (readable)
      container->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   return container;
}

/**
 * Create template readable by test user
 */
static shared_ptr<Template> CreateTemplate(const wchar_t *name)
{
   shared_ptr<Template> t = make_shared<Template>(name);
   NetObjInsert(t, true, false);
   t->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);
   return t;
}

/**
 * Run script as test user and return its result as string
 */
static String RunScript(const wchar_t *source, const shared_ptr<NetObj>& object)
{
   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
      WriteToTerminalEx(L"\n   Compilation error: %s\n", diag.errorText.cstr());
   AssertNotNull(vm);
   SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
   vm->setSecurityContext(new NXSL_UserSecurityContext(TEST_USER_ID));
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(L"\n   Script error: %s\n", vm->getErrorText());
   AssertTrue(success);
   String result(vm->getResult()->getValueAsCString());
   delete vm;
   return result;
}

/**
 * Build expected script result from object list
 */
static String IdList(std::initializer_list<shared_ptr<NetObj>> objects)
{
   StringBuffer sb;
   for(const shared_ptr<NetObj>& o : objects)
      sb.appendFormattedString(L"%u,", o->getId());
   return sb;
}

/**
 * Test NXSL parents and templates attributes
 */
void TestNXSLParents()
{
   static const wchar_t *parentsScript =
      L"s = \"\";\n"
      L"foreach(p : $object.parents) s = s .. p.id .. \",\";\n"
      L"return s;\n";
   static const wchar_t *templatesScript =
      L"s = \"\";\n"
      L"foreach(t : $object.templates) s = s .. t.id .. \",\";\n"
      L"return s;\n";

   shared_ptr<Container> c1 = CreateContainer(L"nxsl-parents-c1", true);
   shared_ptr<Container> c2 = CreateContainer(L"nxsl-parents-c2", true);
   shared_ptr<Container> denied = CreateContainer(L"nxsl-parents-denied", false);
   shared_ptr<Template> t1 = CreateTemplate(L"nxsl-parents-t1");
   shared_ptr<Template> t2 = CreateTemplate(L"nxsl-parents-t2");

   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"nxsl-parents-node");
   node->unpublish();
   NetObjInsert(node, true, false);
   node->setUserAccess(TEST_USER_ID, OBJECT_ACCESS_READ);

   NetObj::linkObjects(c2, node);
   NetObj::linkObjects(t2, node);
   NetObj::linkObjects(denied, node);
   NetObj::linkObjects(c1, node);
   NetObj::linkObjects(t1, node);

   shared_ptr<Container> container = CreateContainer(L"nxsl-parents-child", true);
   NetObj::linkObjects(c2, container);
   NetObj::linkObjects(denied, container);
   NetObj::linkObjects(c1, container);

   StartTest(L"NXSL node parents: order, templates excluded, access checked");
   AssertEquals(RunScript(parentsScript, node).cstr(), IdList({ c2, c1 }).cstr());
   EndTest();

   StartTest(L"NXSL node templates: order, access checked");
   AssertEquals(RunScript(templatesScript, node).cstr(), IdList({ t2, t1 }).cstr());
   t2->setUserAccess(TEST_USER_ID, 0);
   AssertEquals(RunScript(templatesScript, node).cstr(), IdList({ t1 }).cstr());
   EndTest();

   StartTest(L"NXSL container parents: order, access checked");
   AssertEquals(RunScript(parentsScript, container).cstr(), IdList({ c2, c1 }).cstr());
   EndTest();

   node->deleteObject();
   container->deleteObject();
   t1->deleteObject();
   t2->deleteObject();
   c1->deleteObject();
   c2->deleteObject();
   denied->deleteObject();
}
