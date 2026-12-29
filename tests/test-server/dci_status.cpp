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
** File: dci_status.cpp
**
** Tests for "disabled by user" state of data collection objects: initial state after configuration import and
** its effect on status changes coming from template.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>
#include <new>

/**
 * Provides access to state flags of data collection object (never instantiated)
 */
class StateFlagsAccessor : public DCItem
{
public:
   static uint32_t get(const DCObject& object) { return object.*(&StateFlagsAccessor::m_stateFlags); }
   static void set(DCObject *object, uint32_t flags) { object->*(&StateFlagsAccessor::m_stateFlags) = flags; }
};

/**
 * Create object with given constructor arguments in memory filled with non-zero bytes and check its state flags. Members not
 * initialized by constructor keep value 0xFF in every byte, so result does not depend on previous content of the heap.
 */
template<typename T, typename... Args> static void CheckImportedObject(Args&&... args)
{
   void *memory = MemAlloc(sizeof(T));
   memset(memory, 0xFF, sizeof(T));
   T *object = new(memory) T(std::forward<Args>(args)...);
   AssertEquals(object->getStatus(), ITEM_STATUS_ACTIVE);
   AssertEquals(StateFlagsAccessor::get(*object), 0u);
   AssertFalse(object->isDisabledByUser());
   DCObject *copy = object->clone();
   AssertEquals(StateFlagsAccessor::get(*copy), 0u);
   delete copy;
   object->~T();
   MemFree(memory);
}

/**
 * Test propagation of status from template DCI to DCI on node
 */
static void TestTemplateStatusPropagation(const shared_ptr<Template>& tmpl, const shared_ptr<Node>& node, DCObject *newObject)
{
   uint32_t id = newObject->getId();
   AssertTrue(tmpl->addDCObject(newObject));
   AssertTrue(tmpl->applyToTarget(node));

   shared_ptr<DCObject> source = tmpl->getDCObjectById(id, 0);
   shared_ptr<DCObject> copy = node->getDCObjectByTemplateId(id, 0);
   AssertNotNull(copy.get());
   AssertEquals(copy->getStatus(), ITEM_STATUS_ACTIVE);

   // Status change on template is applied to node in both directions
   source->setStatus(ITEM_STATUS_DISABLED, false, true);
   AssertTrue(tmpl->applyToTarget(node));
   AssertEquals(copy->getStatus(), ITEM_STATUS_DISABLED);
   AssertFalse(copy->isDisabledByUser());
   source->setStatus(ITEM_STATUS_ACTIVE, false, true);
   AssertTrue(tmpl->applyToTarget(node));
   AssertEquals(copy->getStatus(), ITEM_STATUS_ACTIVE);

   // Invalid "disabled by user" flag on active DCI does not block changes from template
   StateFlagsAccessor::set(copy.get(), 31379);
   AssertTrue(copy->isDisabledByUser());
   source->setStatus(ITEM_STATUS_DISABLED, false, true);
   AssertTrue(tmpl->applyToTarget(node));
   AssertEquals(copy->getStatus(), ITEM_STATUS_DISABLED);
   AssertFalse(copy->isDisabledByUser());
   source->setStatus(ITEM_STATUS_ACTIVE, false, true);
   AssertTrue(tmpl->applyToTarget(node));
   AssertEquals(copy->getStatus(), ITEM_STATUS_ACTIVE);

   // DCI disabled by user on node stays disabled until enabled by user
   copy->setStatus(ITEM_STATUS_DISABLED, false, true);
   AssertTrue(copy->isDisabledByUser());
   AssertTrue(tmpl->applyToTarget(node));
   AssertEquals(copy->getStatus(), ITEM_STATUS_DISABLED);
   AssertTrue(copy->isDisabledByUser());
   copy->setStatus(ITEM_STATUS_ACTIVE, false, true);
   AssertEquals(copy->getStatus(), ITEM_STATUS_ACTIVE);
   AssertFalse(copy->isDisabledByUser());
}

/**
 * Test "disabled by user" state of data collection objects
 */
void TestDCIStatus()
{
   shared_ptr<DataCollectionOwner> noOwner;

   StartTest(L"DCI status: state flags after XML import");
   static const char *xml =
      "<configuration><dci id=\"1\"><name>Test.Import</name><description>Import test</description><origin>0</origin>"
      "<isDisabled>false</isDisabled></dci></configuration>";
   Config config;
   AssertTrue(config.loadXmlConfigFromMemory(xml, strlen(xml), nullptr, "configuration"));
   ConfigEntry *entry = config.getEntry(L"/dci#1");
   AssertNotNull(entry);
   CheckImportedObject<DCItem>(entry, noOwner, true);
   CheckImportedObject<DCTable>(entry, noOwner, true);
   EndTest();

   StartTest(L"DCI status: state flags after JSON import");
   json_t *json = json_pack("{s:s, s:s, s:i, s:i}", "name", "Test.Import", "description", "Import test", "origin", 0, "isDisabled", 0);
   AssertNotNull(json);
   CheckImportedObject<DCItem>(json, noOwner);
   CheckImportedObject<DCTable>(json, noOwner);
   json_decref(json);
   EndTest();

   AssertTrue((g_flags & AF_APPLY_TO_DISABLED_DCI_FROM_TEMPLATE) != 0);

   shared_ptr<Template> tmpl = make_shared<Template>(L"dci-status-template");
   NetObjInsert(tmpl, true, false);
   NewNodeData data((InetAddress()));
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->setName(L"dci-status-node");
   node->unpublish();   // Keep poll manager away from this node
   NetObjInsert(node, true, false);

   StartTest(L"DCI status: propagation from template (single value)");
   TestTemplateStatusPropagation(tmpl, node, new DCItem(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL, DCI_DT_INT,
      DC_POLLING_SCHEDULE_DEFAULT, nullptr, DC_RETENTION_POLICY, nullptr, tmpl));
   EndTest();

   StartTest(L"DCI status: propagation from template (table)");
   TestTemplateStatusPropagation(tmpl, node, new DCTable(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL,
      DC_POLLING_SCHEDULE_DEFAULT, nullptr, DC_RETENTION_POLICY, nullptr, tmpl));
   EndTest();

   node->deleteObject();
   tmpl->deleteObject();
}
