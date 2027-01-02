#include <nms_common.h>
#include <nms_util.h>
#include <math.h>
#include <nxsrvapi.h>
#include <nxcrypto.h>
#include <nddrv.h>
#include <entity_mib.h>
#include <nxforecast.h>
#include <xml_to_json.h>
#include <testtools.h>
#include <netxms-version.h>
#include "hpe.h"
#include "mikrotik.h"

NETXMS_EXECUTABLE_HEADER(test-libnxsrv)

void TestAgentPolicyInfo();
void TestEd25519();
void TestSignedBundles();
void TestFirmwareVersions(const char *vectorFile);

/**
 * NObject subclass exposing protected members for testing
 */
class TestObject : public NObject
{
protected:
   virtual void onCustomAttributeChange(const wchar_t *name, const wchar_t *value) override { m_attributeChangeCount++; }

public:
   int m_attributeChangeCount = 0;

   TestObject(uint32_t id, const TCHAR *name) : NObject()
   {
      m_id = id;
      _tcslcpy(m_name, name, MAX_OBJECT_NAME);
   }

   void linkChild(const shared_ptr<NObject>& object) { addChildReference(object); }
   void linkParent(const shared_ptr<NObject>& object) { addParentReference(object); }
   void unlinkChild(uint32_t objectId) { deleteChildReference(objectId); }
   void unlinkParent(uint32_t objectId) { deleteParentReference(objectId); }
};

/**
 * Create bi-directional parent-child link between objects
 */
static void LinkObjects(const shared_ptr<TestObject>& parent, const shared_ptr<TestObject>& child)
{
   parent->linkChild(child);
   child->linkParent(parent);
}

/**
 * Remove bi-directional parent-child link between objects
 */
static void UnlinkObjects(const shared_ptr<TestObject>& parent, const shared_ptr<TestObject>& child)
{
   parent->unlinkChild(child->getId());
   child->unlinkParent(parent->getId());
}

/**
 * Get custom attribute flags (returns 0xFFFFFFFF if attribute does not exist)
 */
static uint32_t GetCustomAttributeFlags(const shared_ptr<TestObject>& object, const TCHAR *name)
{
   uint32_t flags = 0xFFFFFFFF;
   object->forEachCustomAttribute(
      [name, &flags] (const TCHAR *n, const CustomAttribute *a) -> EnumerationCallbackResult
      {
         if (!_tcscmp(n, name))
         {
            flags = a->flags;
            return _STOP;
         }
         return _CONTINUE;
      });
   return flags;
}

/**
 * Test NObject parent/child hierarchy
 */
static void TestNObjectHierarchy()
{
   StartTest(_T("NObject - direct parent/child references"));
   auto o1 = make_shared<TestObject>(1, _T("o1"));
   auto o2 = make_shared<TestObject>(2, _T("o2"));
   auto o3 = make_shared<TestObject>(3, _T("o3"));
   LinkObjects(o1, o2);
   LinkObjects(o2, o3);
   AssertEquals(o1->getChildCount(), 1);
   AssertEquals(o2->getChildCount(), 1);
   AssertEquals(o2->getParentCount(), 1);
   AssertEquals(o3->getParentCount(), 1);
   AssertTrue(o1->isDirectChild(2));
   AssertFalse(o1->isDirectChild(3));
   AssertTrue(o3->isDirectParent(2));
   AssertFalse(o3->isDirectParent(1));
   EndTest();

   StartTest(_T("NObject - transitive isChild/isParent"));
   AssertTrue(o1->isChild(2));
   AssertTrue(o1->isChild(3));
   AssertFalse(o1->isChild(4));
   AssertTrue(o3->isParent(2));
   AssertTrue(o3->isParent(1));
   AssertFalse(o3->isParent(4));
   AssertFalse(o1->isParent(3));
   EndTest();

   StartTest(_T("NObject - duplicate reference ignored"));
   o1->linkChild(o2);
   AssertEquals(o1->getChildCount(), 1);
   EndTest();

   StartTest(_T("NObject - self reference ignored"));
   o1->linkChild(o1);
   o1->linkParent(o1);
   AssertEquals(o1->getChildCount(), 1);
   AssertEquals(o1->getParentCount(), 0);
   EndTest();

   StartTest(_T("NObject - reference removal"));
   UnlinkObjects(o2, o3);
   AssertFalse(o2->isDirectChild(3));
   AssertFalse(o1->isChild(3));
   AssertEquals(o3->getParentCount(), 0);
   UnlinkObjects(o1, o2);
   AssertEquals(o1->getChildCount(), 0);
   AssertEquals(o2->getParentCount(), 0);
   EndTest();
}

/**
 * Test NObject custom attributes - basic operations
 */
static void TestNObjectCustomAttributes()
{
   auto object = make_shared<TestObject>(100, _T("test"));

   StartTest(_T("NObject - custom attribute set/get"));
   object->setCustomAttribute(_T("name1"), _T("value1"));
   AssertEquals(object->getCustomAttribute(_T("name1")).cstr(), _T("value1"));
   AssertTrue(object->getCustomAttribute(_T("nonexistent")).isNull());
   AssertEquals(object->getCustomAttributeSize(), 1);

   TCHAR buffer[64];
   AssertNotNull(object->getCustomAttribute(_T("name1"), buffer, 64));
   AssertEquals(buffer, _T("value1"));
   AssertNull(object->getCustomAttribute(_T("nonexistent"), buffer, 64));

   TCHAR *copy = object->getCustomAttributeCopy(_T("name1"));
   AssertNotNull(copy);
   AssertEquals(copy, _T("value1"));
   MemFree(copy);
   AssertNull(object->getCustomAttributeCopy(_T("nonexistent")));

   object->setCustomAttribute(_T("name1"), _T("value2"));
   AssertEquals(object->getCustomAttribute(_T("name1")).cstr(), _T("value2"));
   AssertEquals(object->getCustomAttributeSize(), 1);
   EndTest();

   StartTest(_T("NObject - typed custom attribute getters"));
   object->setCustomAttribute(_T("int32"), static_cast<int32_t>(-42));
   AssertEquals(object->getCustomAttributeAsInt32(_T("int32"), 0), -42);
   AssertEquals(object->getCustomAttributeAsInt32(_T("nonexistent"), 7), 7);

   object->setCustomAttribute(_T("uint32"), static_cast<uint32_t>(4000000000U));
   AssertEquals(object->getCustomAttributeAsUInt32(_T("uint32"), 0), 4000000000U);

   object->setCustomAttribute(_T("int64"), static_cast<int64_t>(-9000000000LL));
   AssertEquals(object->getCustomAttributeAsInt64(_T("int64"), 0), static_cast<int64_t>(-9000000000LL));

   object->setCustomAttribute(_T("uint64"), static_cast<uint64_t>(18000000000000000000ULL));
   AssertEquals(object->getCustomAttributeAsUInt64(_T("uint64"), 0), static_cast<uint64_t>(18000000000000000000ULL));
   AssertEquals(object->getCustomAttributeAsUInt64(_T("nonexistent"), 99), static_cast<uint64_t>(99));

   object->setCustomAttribute(_T("double"), _T("2.5"));
   AssertTrue(object->getCustomAttributeAsDouble(_T("double"), 0) == 2.5);
   AssertTrue(object->getCustomAttributeAsDouble(_T("nonexistent"), 1.5) == 1.5);

   object->setCustomAttribute(_T("boolTrue"), _T("true"));
   object->setCustomAttribute(_T("boolFalse"), _T("FALSE"));
   object->setCustomAttribute(_T("boolNumeric"), _T("1"));
   object->setCustomAttribute(_T("boolZero"), _T("0"));
   AssertTrue(object->getCustomAttributeAsBoolean(_T("boolTrue"), false));
   AssertFalse(object->getCustomAttributeAsBoolean(_T("boolFalse"), true));
   AssertTrue(object->getCustomAttributeAsBoolean(_T("boolNumeric"), false));
   AssertFalse(object->getCustomAttributeAsBoolean(_T("boolZero"), true));
   AssertTrue(object->getCustomAttributeAsBoolean(_T("nonexistent"), true));
   EndTest();

   StartTest(_T("NObject - custom attribute deletion"));
   int sizeBefore = object->getCustomAttributeSize();
   object->deleteCustomAttribute(_T("int32"));
   AssertTrue(object->getCustomAttribute(_T("int32")).isNull());
   AssertEquals(object->getCustomAttributeSize(), sizeBefore - 1);
   EndTest();

   StartTest(_T("NObject - custom attribute regexp filtering"));
   auto filtered = make_shared<TestObject>(101, _T("filtered"));
   filtered->setCustomAttribute(_T("net.ip"), _T("10.0.0.1"));
   filtered->setCustomAttribute(_T("net.mask"), _T("255.255.255.0"));
   filtered->setCustomAttribute(_T("sys.descr"), _T("test system"));

   StringMap *attributes = filtered->getCustomAttributes(_T("^net\\..*"));
   AssertEquals(attributes->size(), 2);
   AssertEquals(attributes->get(_T("net.ip")), _T("10.0.0.1"));
   AssertEquals(attributes->get(_T("net.mask")), _T("255.255.255.0"));
   AssertNull(attributes->get(_T("sys.descr")));
   delete attributes;

   attributes = filtered->getCustomAttributes(static_cast<const TCHAR*>(nullptr));
   AssertEquals(attributes->size(), 3);
   delete attributes;
   EndTest();
}

/**
 * Test NObject custom attribute inheritance
 */
static void TestNObjectCustomAttributeInheritance()
{
   StartTest(_T("NObject - custom attribute propagation to children"));
   auto parent = make_shared<TestObject>(10, _T("parent"));
   auto child = make_shared<TestObject>(11, _T("child"));
   LinkObjects(parent, child);

   parent->setCustomAttribute(_T("site"), SharedString(_T("HQ")), StateChange::SET);
   AssertEquals(child->getCustomAttribute(_T("site")).cstr(), _T("HQ"));
   AssertEquals(child->getInheritableCustomAttributeParent(_T("site")), 10u);

   parent->setCustomAttribute(_T("local"), _T("value"));   // not inheritable
   AssertTrue(child->getCustomAttribute(_T("local")).isNull());
   EndTest();

   StartTest(_T("NObject - custom attribute inheritance on new child"));
   auto lateChild = make_shared<TestObject>(12, _T("lateChild"));
   LinkObjects(parent, lateChild);
   AssertEquals(lateChild->getCustomAttribute(_T("site")).cstr(), _T("HQ"));
   AssertTrue(lateChild->getCustomAttribute(_T("local")).isNull());
   EndTest();

   StartTest(_T("NObject - custom attribute propagation to grandchildren"));
   auto grandchild = make_shared<TestObject>(13, _T("grandchild"));
   LinkObjects(child, grandchild);
   AssertEquals(grandchild->getCustomAttribute(_T("site")).cstr(), _T("HQ"));
   parent->setCustomAttribute(_T("site"), SharedString(_T("DC-1")), StateChange::SET);
   AssertEquals(child->getCustomAttribute(_T("site")).cstr(), _T("DC-1"));
   AssertEquals(grandchild->getCustomAttribute(_T("site")).cstr(), _T("DC-1"));
   EndTest();

   StartTest(_T("NObject - inherited custom attribute redefinition"));
   child->setCustomAttribute(_T("site"), SharedString(_T("Branch")), StateChange::IGNORE);
   AssertEquals(child->getCustomAttribute(_T("site")).cstr(), _T("Branch"));
   AssertEquals(parent->getCustomAttribute(_T("site")).cstr(), _T("DC-1"));
   AssertEquals(grandchild->getCustomAttribute(_T("site")).cstr(), _T("Branch"));
   AssertEquals(GetCustomAttributeFlags(child, _T("site")), static_cast<uint32_t>(CAF_INHERITABLE | CAF_REDEFINED));
   EndTest();

   StartTest(_T("NObject - redefined custom attribute deletion restores inherited value"));
   child->deleteCustomAttribute(_T("site"));
   AssertEquals(child->getCustomAttribute(_T("site")).cstr(), _T("DC-1"));
   AssertEquals(GetCustomAttributeFlags(child, _T("site")), static_cast<uint32_t>(CAF_INHERITABLE));
   AssertEquals(grandchild->getCustomAttribute(_T("site")).cstr(), _T("DC-1"));
   EndTest();

   StartTest(_T("NObject - inherited custom attribute removal on parent detach"));
   UnlinkObjects(parent, lateChild);
   AssertTrue(lateChild->getCustomAttribute(_T("site")).isNull());
   AssertEquals(lateChild->getCustomAttributeSize(), 0);
   EndTest();

   StartTest(_T("NObject - inherited custom attribute removal on parent delete"));
   parent->deleteCustomAttribute(_T("site"));
   AssertTrue(child->getCustomAttribute(_T("site")).isNull());
   AssertTrue(grandchild->getCustomAttribute(_T("site")).isNull());
   EndTest();

   // Break parent/child shared_ptr cycles before objects go out of scope
   UnlinkObjects(child, grandchild);
   UnlinkObjects(parent, child);
}

/**
 * Test NObject custom attribute conflicts between multiple parents
 */
static void TestNObjectCustomAttributeConflicts()
{
   StartTest(_T("NObject - custom attribute conflict detection"));
   auto parent1 = make_shared<TestObject>(20, _T("parent1"));
   auto parent2 = make_shared<TestObject>(21, _T("parent2"));
   auto child = make_shared<TestObject>(22, _T("child"));

   parent1->setCustomAttribute(_T("zone"), SharedString(_T("A")), StateChange::SET);
   parent2->setCustomAttribute(_T("zone"), SharedString(_T("B")), StateChange::SET);

   LinkObjects(parent1, child);
   AssertEquals(GetCustomAttributeFlags(child, _T("zone")), static_cast<uint32_t>(CAF_INHERITABLE));

   LinkObjects(parent2, child);
   AssertTrue((GetCustomAttributeFlags(child, _T("zone")) & CAF_CONFLICT) != 0);
   EndTest();

   StartTest(_T("NObject - custom attribute conflict resolution on parent detach"));
   UnlinkObjects(parent2, child);
   AssertEquals(GetCustomAttributeFlags(child, _T("zone")), static_cast<uint32_t>(CAF_INHERITABLE));
   AssertEquals(child->getCustomAttribute(_T("zone")).cstr(), _T("A"));
   EndTest();

   UnlinkObjects(parent1, child);   // break parent/child shared_ptr cycle before objects go out of scope
}

/**
 * Check value, source object, and flags of custom attribute "site"
 */
static void AssertSiteAttribute(const shared_ptr<TestObject>& object, const wchar_t *value, uint32_t sourceObject, uint32_t flags = CAF_INHERITABLE)
{
   CustomAttribute attr = object->getInheritableCustomAttribute(L"site");
   AssertEquals(attr.value.cstr(), value);
   AssertEquals(attr.sourceObject, sourceObject);
   AssertEquals(attr.flags, flags);
}

/**
 * Check that object does not have any custom attributes
 */
static void AssertNoAttributes(const shared_ptr<TestObject>& object)
{
   AssertEquals(object->getCustomAttributeSize(), 0);
}

/**
 * Set of linked objects with IDs starting from 1. Attribute "site" is defined on object 1 (value "HQ"). All links
 * are removed on destruction to break parent/child shared_ptr cycles.
 */
class ObjectTree
{
private:
   std::vector<shared_ptr<TestObject>> m_objects;
   std::vector<std::pair<int, int>> m_links;

public:
   ObjectTree(int count, std::initializer_list<std::pair<int, int>> links)
   {
      for(int i = 1; i <= count; i++)
         m_objects.push_back(make_shared<TestObject>(i, L"object"));
      for(const std::pair<int, int>& l : links)
         link(l.first, l.second);
      set(1, L"HQ");
   }

   ~ObjectTree()
   {
      for(const std::pair<int, int>& l : m_links)
         unlink(l.first, l.second);
   }

   const shared_ptr<TestObject>& operator[](int id) const { return m_objects[id - 1]; }

   void link(int parent, int child)
   {
      LinkObjects((*this)[parent], (*this)[child]);
      m_links.push_back(std::pair<int, int>(parent, child));
   }

   void unlink(int parent, int child) { UnlinkObjects((*this)[parent], (*this)[child]); }
   void set(int id, const wchar_t *value) { (*this)[id]->setCustomAttribute(L"site", SharedString(value), StateChange::SET); }
   void remove(int id) { (*this)[id]->deleteCustomAttribute(L"site"); }
};

/**
 * Test update of inherited custom attributes defined above direct parent when object relations change
 */
static void TestNObjectCustomAttributeIndirectInheritance()
{
   StartTest(_T("NObject - indirectly inherited custom attribute removal on parent detach"));
   {
      ObjectTree t(4, { { 1, 2 }, { 2, 3 }, { 3, 4 } });
      AssertSiteAttribute(t[4], L"HQ", 1);
      t.unlink(2, 3);
      AssertSiteAttribute(t[2], L"HQ", 1);
      AssertNoAttributes(t[3]);
      AssertNoAttributes(t[4]);
   }
   {
      // Other parent does not have this attribute
      ObjectTree t(4, { { 1, 2 }, { 2, 3 }, { 4, 3 } });
      t.unlink(2, 3);
      AssertNoAttributes(t[3]);
   }
   EndTest();

   StartTest(_T("NObject - custom attribute inherited by multiple paths"));
   {
      ObjectTree t(5, { { 1, 2 }, { 1, 3 }, { 2, 4 }, { 3, 4 }, { 4, 5 } });
      AssertSiteAttribute(t[4], L"HQ", 1);
      t.unlink(2, 4);
      AssertSiteAttribute(t[4], L"HQ", 1);
      AssertSiteAttribute(t[5], L"HQ", 1);
      t.unlink(3, 4);
      AssertNoAttributes(t[4]);
      AssertNoAttributes(t[5]);
   }
   {
      // Path is broken above direct parent
      ObjectTree t(5, { { 1, 2 }, { 1, 3 }, { 2, 4 }, { 3, 4 }, { 4, 5 } });
      t.unlink(1, 2);
      AssertNoAttributes(t[2]);
      AssertSiteAttribute(t[3], L"HQ", 1);
      AssertSiteAttribute(t[4], L"HQ", 1);
      AssertSiteAttribute(t[5], L"HQ", 1);
      t.unlink(1, 3);
      AssertNoAttributes(t[3]);
      AssertNoAttributes(t[4]);
      AssertNoAttributes(t[5]);
   }
   {
      // Object where attribute is defined is also a direct parent
      ObjectTree t(3, { { 1, 2 }, { 2, 3 }, { 1, 3 } });
      t.unlink(1, 3);
      AssertSiteAttribute(t[3], L"HQ", 1);
      t.unlink(2, 3);
      AssertNoAttributes(t[3]);
   }
   {
      ObjectTree t(5, { { 1, 2 }, { 1, 3 }, { 2, 4 }, { 3, 4 }, { 4, 5 }, { 1, 4 } });
      t.set(1, L"DC-1");
      AssertSiteAttribute(t[5], L"DC-1", 1);
      t.remove(1);
      for(int i = 1; i <= 5; i++)
         AssertNoAttributes(t[i]);
   }
   {
      // Attribute is no longer inheritable
      ObjectTree t(4, { { 1, 2 }, { 1, 3 }, { 2, 4 }, { 3, 4 } });
      t[1]->setCustomAttribute(L"site", SharedString(L"HQ"), StateChange::CLEAR);
      AssertEquals(t[1]->getCustomAttribute(L"site").cstr(), L"HQ");
      for(int i = 2; i <= 4; i++)
         AssertNoAttributes(t[i]);
   }
   EndTest();

   StartTest(_T("NObject - redefined custom attribute on indirect parent detach"));
   {
      ObjectTree t(4, { { 1, 2 }, { 2, 3 }, { 3, 4 } });
      t.set(3, L"Branch");
      AssertSiteAttribute(t[3], L"Branch", 1, CAF_INHERITABLE | CAF_REDEFINED);
      t.unlink(2, 3);
      AssertSiteAttribute(t[3], L"Branch", 0);
      AssertSiteAttribute(t[4], L"Branch", 3);
      t.remove(3);
      AssertNoAttributes(t[3]);
      AssertNoAttributes(t[4]);
   }
   {
      // Remaining parent provides attribute from another source
      ObjectTree t(5, { { 1, 2 }, { 2, 3 }, { 4, 5 }, { 5, 3 } });
      t.set(4, L"DC-1");
      t.set(3, L"Branch");
      t.unlink(2, 3);
      AssertSiteAttribute(t[3], L"Branch", 4, CAF_INHERITABLE | CAF_REDEFINED);
      t.unlink(5, 3);
      AssertSiteAttribute(t[3], L"Branch", 0);
   }
   EndTest();

   StartTest(_T("NObject - deletion of redefined custom attribute"));
   {
      // Same value as inherited one, only source should change
      ObjectTree t(4, { { 1, 2 }, { 2, 3 }, { 3, 4 } });
      t.set(2, L"Branch");
      t.set(2, L"HQ");
      AssertSiteAttribute(t[2], L"HQ", 1, CAF_INHERITABLE | CAF_REDEFINED);
      AssertSiteAttribute(t[4], L"HQ", 2);
      t.remove(2);
      for(int i = 2; i <= 4; i++)
         AssertSiteAttribute(t[i], L"HQ", 1);
   }
   {
      // Same as above, but deleted by update from console
      ObjectTree t(4, { { 1, 2 }, { 2, 3 }, { 3, 4 } });
      t.set(2, L"Branch");
      AssertSiteAttribute(t[4], L"Branch", 2);
      NXCPMessage msg(CMD_MODIFY_OBJECT, 0);
      msg.setField(VID_NUM_CUSTOM_ATTRIBUTES, static_cast<uint32_t>(0));
      AssertEquals(t[2]->setCustomAttributesFromMessage(msg), static_cast<uint32_t>(RCC_SUCCESS));
      for(int i = 2; i <= 4; i++)
         AssertSiteAttribute(t[i], L"HQ", 1);
   }
   {
      // Conflict between parents is hidden by redefinition and should be visible again after its deletion
      ObjectTree t(3, { { 1, 3 }, { 2, 3 } });
      t.set(2, L"DC-1");
      t.set(3, L"Branch");
      AssertSiteAttribute(t[3], L"Branch", 2, CAF_INHERITABLE | CAF_REDEFINED);
      t.remove(3);
      AssertTrue((GetCustomAttributeFlags(t[3], L"site") & CAF_CONFLICT) != 0);
   }
   EndTest();

   StartTest(_T("NObject - custom attribute conflict between indirect parents"));
   {
      ObjectTree t(6, { { 1, 3 }, { 2, 4 }, { 3, 5 }, { 4, 5 }, { 5, 6 } });
      t.set(2, L"DC-1");
      AssertSiteAttribute(t[5], L"DC-1", 2, CAF_INHERITABLE | CAF_CONFLICT);
      t.unlink(4, 5);
      AssertSiteAttribute(t[5], L"HQ", 1);
      AssertSiteAttribute(t[6], L"HQ", 1);
      t.unlink(3, 5);
      AssertNoAttributes(t[5]);
      AssertNoAttributes(t[6]);
   }
   {
      // Current value is still provided after conflict resolution
      ObjectTree t(6, { { 1, 3 }, { 2, 4 }, { 3, 5 }, { 4, 5 }, { 5, 6 } });
      t.set(2, L"DC-1");
      t.unlink(3, 5);
      AssertSiteAttribute(t[5], L"DC-1", 2);
      AssertSiteAttribute(t[6], L"DC-1", 2);
   }
   {
      // Conflict stays while there are at least two sources, and is resolved by attribute deletion
      ObjectTree t(4, { { 1, 4 }, { 2, 4 }, { 3, 4 } });
      t.set(2, L"DC-1");
      t.set(3, L"DC-2");
      t.unlink(1, 4);
      AssertSiteAttribute(t[4], L"DC-2", 3, CAF_INHERITABLE | CAF_CONFLICT);
      t.remove(3);
      AssertSiteAttribute(t[4], L"DC-1", 2);
   }
   {
      // Change of conflict state is reported even if value and source stay the same
      ObjectTree t(3, { { 1, 2 }, { 1, 3 }, { 2, 3 } });
      t.set(2, L"Branch");
      t.set(1, L"DC-1");
      AssertSiteAttribute(t[3], L"DC-1", 1, CAF_INHERITABLE | CAF_CONFLICT);
      t[3]->m_attributeChangeCount = 0;
      t.remove(2);
      AssertSiteAttribute(t[3], L"DC-1", 1);
      AssertEquals(t[3]->m_attributeChangeCount, 1);
   }
   EndTest();

   StartTest(_T("NObject - move between parents with same custom attribute value"));
   {
      ObjectTree t(6, { { 1, 3 }, { 2, 4 }, { 3, 5 }, { 5, 6 } });
      t.set(2, L"HQ");
      t.unlink(3, 5);
      t.link(4, 5);
      AssertSiteAttribute(t[5], L"HQ", 2);
      AssertSiteAttribute(t[6], L"HQ", 2);
      t.unlink(4, 5);
      AssertNoAttributes(t[5]);
      AssertNoAttributes(t[6]);
   }
   {
      // Source is changed above direct parent
      ObjectTree t(3, { { 1, 2 }, { 2, 3 } });
      t.set(2, L"HQ");
      AssertSiteAttribute(t[3], L"HQ", 2);
      t.remove(2);
      AssertSiteAttribute(t[3], L"HQ", 1);
      t.remove(1);
      AssertNoAttributes(t[3]);
   }
   EndTest();
}

/**
 * Test NObject custom attribute update from NXCP message
 */
static void TestNObjectCustomAttributesFromMessage()
{
   StartTest(_T("NObject - custom attributes from NXCP message"));
   auto object = make_shared<TestObject>(30, _T("object"));
   auto child = make_shared<TestObject>(31, _T("child"));
   LinkObjects(object, child);

   NXCPMessage msg(CMD_MODIFY_OBJECT, 0);
   msg.setField(VID_NUM_CUSTOM_ATTRIBUTES, static_cast<uint32_t>(3));
   uint32_t fieldId = VID_CUSTOM_ATTRIBUTES_BASE;
   msg.setField(fieldId++, _T("plain"));
   msg.setField(fieldId++, _T("value1"));
   msg.setField(fieldId++, static_cast<uint32_t>(0));
   msg.setField(fieldId++, _T("inheritable"));
   msg.setField(fieldId++, _T("value2"));
   msg.setField(fieldId++, static_cast<uint32_t>(CAF_INHERITABLE));
   msg.setField(fieldId++, _T("$hidden"));
   msg.setField(fieldId++, _T("value3"));
   msg.setField(fieldId++, static_cast<uint32_t>(0));
   object->setCustomAttributesFromMessage(msg);

   AssertEquals(object->getCustomAttributeSize(), 2);
   AssertEquals(object->getCustomAttribute(_T("plain")).cstr(), _T("value1"));
   AssertEquals(GetCustomAttributeFlags(object, _T("plain")), 0u);
   AssertEquals(object->getCustomAttribute(_T("inheritable")).cstr(), _T("value2"));
   AssertEquals(GetCustomAttributeFlags(object, _T("inheritable")), static_cast<uint32_t>(CAF_INHERITABLE));
   AssertTrue(object->getCustomAttribute(_T("$hidden")).isNull());
   AssertEquals(child->getCustomAttribute(_T("inheritable")).cstr(), _T("value2"));
   EndTest();

   StartTest(_T("NObject - custom attribute removal via NXCP message"));
   NXCPMessage update(CMD_MODIFY_OBJECT, 0);
   update.setField(VID_NUM_CUSTOM_ATTRIBUTES, static_cast<uint32_t>(1));
   fieldId = VID_CUSTOM_ATTRIBUTES_BASE;
   update.setField(fieldId++, _T("plain"));
   update.setField(fieldId++, _T("updated"));
   update.setField(fieldId++, static_cast<uint32_t>(0));
   object->setCustomAttributesFromMessage(update);

   AssertEquals(object->getCustomAttributeSize(), 1);
   AssertEquals(object->getCustomAttribute(_T("plain")).cstr(), _T("updated"));
   AssertTrue(object->getCustomAttribute(_T("inheritable")).isNull());
   AssertTrue(child->getCustomAttribute(_T("inheritable")).isNull());
   EndTest();

   UnlinkObjects(object, child);   // break parent/child shared_ptr cycle before objects go out of scope
}

/**
 * Test VlanList and VlanInfo
 */
static void TestVlanList()
{
   StartTest(_T("VlanList - add and find"));
   VlanList list;
   list.add(new VlanInfo(1, VLAN_PRM_IFINDEX, _T("default")));
   list.add(new VlanInfo(100, VLAN_PRM_IFINDEX, _T("management")));
   list.add(new VlanInfo(200, VLAN_PRM_PHYLOC, _T("users")));
   AssertEquals(list.size(), 3);

   VlanInfo *vlan = list.findById(100);
   AssertNotNull(vlan);
   AssertEquals(vlan->getName(), _T("management"));
   AssertEquals(vlan->getVlanId(), 100);
   AssertEquals(vlan->getPortReferenceMode(), VLAN_PRM_IFINDEX);
   AssertNull(list.findById(999));

   vlan = list.findByName(_T("USERS"));   // case-insensitive
   AssertNotNull(vlan);
   AssertEquals(vlan->getVlanId(), 200);
   AssertNull(list.findByName(_T("nonexistent")));

   AssertNotNull(list.get(0));
   AssertEquals(list.get(0)->getVlanId(), 1);
   AssertNull(list.get(3));
   AssertNull(list.get(-1));
   EndTest();

   StartTest(_T("VlanList - member ports by port ID"));
   list.addMemberPort(100, 5);
   list.addMemberPort(100, 6, true);
   list.addMemberPort(999, 7);   // nonexistent VLAN, should be ignored

   vlan = list.findById(100);
   AssertEquals(vlan->getNumPorts(), 2);
   AssertEquals(vlan->getPort(0)->portId, 5u);
   AssertFalse(vlan->getPort(0)->tagged);
   AssertEquals(vlan->getPort(1)->portId, 6u);
   AssertTrue(vlan->getPort(1)->tagged);

   list.addMemberPort(100, 5, true);   // duplicate port, updates tagged flag only
   AssertEquals(vlan->getNumPorts(), 2);
   AssertTrue(vlan->getPort(0)->tagged);
   EndTest();

   StartTest(_T("VlanList - member ports by physical location"));
   list.addMemberPort(200, InterfacePhysicalLocation(1, 2, 0, 3));
   list.addMemberPort(200, InterfacePhysicalLocation(1, 2, 0, 4), true);

   vlan = list.findById(200);
   AssertEquals(vlan->getNumPorts(), 2);
   AssertTrue(vlan->getPort(0)->location.equals(InterfacePhysicalLocation(1, 2, 0, 3)));
   AssertFalse(vlan->getPort(0)->tagged);
   AssertTrue(vlan->getPort(1)->tagged);

   list.addMemberPort(200, InterfacePhysicalLocation(1, 2, 0, 3), true);   // duplicate location
   AssertEquals(vlan->getNumPorts(), 2);
   AssertTrue(vlan->getPort(0)->tagged);
   EndTest();

   StartTest(_T("VlanInfo - port resolution"));
   vlan = list.findById(100);
   vlan->resolvePort(0, InterfacePhysicalLocation(1, 0, 0, 5), 105, 1005);
   const VlanPortInfo *port = vlan->getPort(0);
   AssertEquals(port->ifIndex, 105u);
   AssertEquals(port->objectId, 1005u);
   AssertTrue(port->location.equals(InterfacePhysicalLocation(1, 0, 0, 5)));
   AssertNull(vlan->getPort(100));
   EndTest();

   StartTest(_T("VlanInfo - setName"));
   vlan = list.findById(1);
   vlan->setName(_T("renamed"));
   AssertEquals(vlan->getName(), _T("renamed"));
   AssertNotNull(list.findByName(_T("renamed")));
   EndTest();

   StartTest(_T("VlanList - fillMessage"));
   NXCPMessage msg(CMD_REQUEST_COMPLETED, 0);
   list.fillMessage(&msg);
   AssertEquals(msg.getFieldAsUInt32(VID_NUM_VLANS), 3u);

   uint32_t fieldId = VID_VLAN_LIST_BASE;
   AssertEquals(msg.getFieldAsUInt16(fieldId++), 1);
   TCHAR name[64];
   msg.getFieldAsString(fieldId++, name, 64);
   AssertEquals(name, _T("renamed"));
   AssertEquals(msg.getFieldAsUInt32(fieldId++), 0u);   // no ports in VLAN 1

   AssertEquals(msg.getFieldAsUInt16(fieldId++), 100);
   msg.getFieldAsString(fieldId++, name, 64);
   AssertEquals(name, _T("management"));
   AssertEquals(msg.getFieldAsUInt32(fieldId++), 2u);
   AssertEquals(msg.getFieldAsUInt32(fieldId), 105u);        // port 0 ifIndex
   AssertEquals(msg.getFieldAsUInt32(fieldId + 1), 1005u);   // port 0 object ID
   AssertEquals(msg.getFieldAsUInt32(fieldId + 2), 1u);      // port 0 chassis
   AssertEquals(msg.getFieldAsUInt32(fieldId + 5), 5u);      // port 0 port number
   AssertEquals(msg.getFieldAsInt16(fieldId + 6), -1);       // port 0 lane (not split)
   AssertTrue(msg.getFieldAsBoolean(fieldId + 7));           // port 0 location is valid
   AssertFalse(msg.getFieldAsBoolean(fieldId + 15));         // port 1 is not resolved, location is not valid
   EndTest();

   StartTest(_T("VlanInfo - toJson"));
   json_t *json = list.findById(100)->toJson();
   AssertNotNull(json);
   AssertEquals(json_integer_value(json_object_get(json, "id")), static_cast<int64_t>(100));
   AssertEquals(json_string_value(json_object_get(json, "name")), "management");
   json_t *ports = json_object_get(json, "ports");
   AssertNotNull(ports);
   AssertEquals(json_array_size(ports), 2);
   json_t *jsonPort = json_array_get(ports, 0);
   AssertEquals(json_integer_value(json_object_get(jsonPort, "ifIndex")), static_cast<int64_t>(105));
   AssertEquals(json_integer_value(json_object_get(jsonPort, "objectId")), static_cast<int64_t>(1005));
   json_t *location = json_object_get(jsonPort, "physicalLocation");
   AssertNotNull(location);
   AssertEquals(json_integer_value(json_object_get(location, "chassis")), static_cast<int64_t>(1));
   AssertEquals(json_integer_value(json_object_get(location, "port")), static_cast<int64_t>(5));
   json_decref(json);
   EndTest();
}

/**
 * Create component array for tree tests. Order is intentionally shuffled to test sorting by position.
 * Layout: chassis (index 1) -> module (index 2, position 1) -> ports (indexes 3, 4);
 *         chassis -> module (index 5, position 2) -> submodule (index 6) -> port (index 7)
 */
static void CreateComponents(ObjectArray<Component> *elements)
{
   elements->add(new Component(4, COMPONENT_CLASS_PORT, 2, 2, 1002, _T("port2"), _T("Port 2"), _T(""), _T(""), _T(""), _T("")));
   elements->add(new Component(1, COMPONENT_CLASS_CHASSIS, 0, 1, 0, _T("chassis"), _T("Test Chassis"), _T("CH-1000"), _T("SN12345"), _T("TestVendor"), _T("1.0.0")));
   elements->add(new Component(3, COMPONENT_CLASS_PORT, 2, 1, 1001, _T("port1"), _T("Port 1"), _T(""), _T(""), _T(""), _T("")));
   elements->add(new Component(2, COMPONENT_CLASS_MODULE, 1, 1, 0, _T("module1"), _T("Module 1"), _T("M-100"), _T("SN0001"), _T("TestVendor"), _T("2.0")));
   elements->add(new Component(5, COMPONENT_CLASS_MODULE, 1, 2, 0, _T("module2"), _T("Module 2"), _T("M-200"), _T("SN0002"), _T("TestVendor"), _T("2.1")));
   elements->add(new Component(6, COMPONENT_CLASS_MODULE, 5, 3, 0, _T("submodule"), _T("Sub-module"), _T("SM-10"), _T("SN0003"), _T("TestVendor"), _T("2.2")));
   elements->add(new Component(7, COMPONENT_CLASS_PORT, 6, 5, 1003, _T("port3"), _T("Port 3"), _T(""), _T(""), _T(""), _T("")));
}

/**
 * Build component tree from array created by CreateComponents
 */
static shared_ptr<ComponentTree> BuildTestTree(ObjectArray<Component> *elements)
{
   Component *root = nullptr;
   for(int i = 0; i < elements->size(); i++)
      if (elements->get(i)->getParentIndex() == 0)
      {
         root = elements->get(i);
         break;
      }
   AssertNotNull(root);
   root->buildTree(elements);
   return make_shared<ComponentTree>(root);
}

/**
 * Test Component and ComponentTree
 */
static void TestComponentTree()
{
   StartTest(_T("Component - buildTree"));
   ObjectArray<Component> elements(16, 16);
   CreateComponents(&elements);
   shared_ptr<ComponentTree> tree = BuildTestTree(&elements);
   AssertFalse(tree->isEmpty());

   const Component *root = tree->getRoot();
   AssertNotNull(root);
   AssertEquals(root->getIndex(), 1u);
   AssertEquals(root->getClass(), static_cast<uint32_t>(COMPONENT_CLASS_CHASSIS));
   AssertEquals(root->getName(), _T("chassis"));
   AssertEquals(root->getChildren().size(), 2);
   AssertNull(root->getParent());

   const Component *module1 = root->getChildren().get(0);
   AssertEquals(module1->getIndex(), 2u);   // sorted by position
   AssertEquals(module1->getChildren().size(), 2);
   AssertEquals(module1->getChildren().get(0)->getIndex(), 3u);
   AssertEquals(module1->getChildren().get(1)->getIndex(), 4u);
   AssertTrue(module1->getParent() == root);

   const Component *module2 = root->getChildren().get(1);
   AssertEquals(module2->getIndex(), 5u);
   AssertEquals(module2->getChildren().size(), 1);

   const Component *port3 = module2->getChildren().get(0)->getChildren().get(0);
   AssertEquals(port3->getIndex(), 7u);
   AssertEquals(port3->getIfIndex(), 1003u);
   EndTest();

   StartTest(_T("Component - orphaned element handling"));
   ObjectArray<Component> orphanElements(16, 16);
   CreateComponents(&orphanElements);
   Component *orphan = new Component(99, COMPONENT_CLASS_FAN, 98, 1, 0, _T("orphan"), _T("Orphaned fan"), _T(""), _T(""), _T(""), _T(""));
   orphanElements.add(orphan);
   shared_ptr<ComponentTree> orphanTree = BuildTestTree(&orphanElements);
   AssertNull(orphan->getParent());
   AssertEquals(orphanTree->getRoot()->getChildren().size(), 2);
   delete orphan;   // not owned by the tree
   EndTest();

   StartTest(_T("Component - element with index 0 is its own parent"));
   ObjectArray<Component> selfParentElements(16, 16);
   selfParentElements.add(new Component(0, COMPONENT_CLASS_CHASSIS, 0, -1, 0, _T("device"), _T("Device"), _T(""), _T(""), _T(""), _T("")));
   shared_ptr<ComponentTree> selfParentTree = BuildTestTree(&selfParentElements);
   AssertEquals(selfParentTree->getRoot()->getIndex(), 0u);
   AssertEquals(selfParentTree->getRoot()->getChildren().size(), 0);
   AssertNull(selfParentTree->getRoot()->getParent());
   EndTest();

   StartTest(_T("Component - element with index 0 inside tree"));
   ObjectArray<Component> zeroIndexElements(16, 16);
   CreateComponents(&zeroIndexElements);
   Component *zeroIndex = new Component(0, COMPONENT_CLASS_FAN, 2, 3, 0, _T("fan"), _T("Fan"), _T(""), _T(""), _T(""), _T(""));
   zeroIndexElements.add(zeroIndex);
   shared_ptr<ComponentTree> zeroIndexTree = BuildTestTree(&zeroIndexElements);
   AssertNull(zeroIndexTree->getRoot()->getParent());   // root is not pulled in under element with index 0
   AssertTrue(zeroIndex->getParent() == zeroIndexTree->getRoot()->getChildren().get(0));
   AssertEquals(zeroIndex->getChildren().size(), 0);
   AssertEquals(zeroIndexTree->getRoot()->getChildren().get(0)->getChildren().size(), 3);
   EndTest();

   StartTest(_T("Component - duplicate indexes forming a loop"));
   ObjectArray<Component> loopElements(16, 16);
   loopElements.add(new Component(1, COMPONENT_CLASS_CHASSIS, 0, 1, 0, _T("chassis"), _T(""), _T(""), _T(""), _T(""), _T("")));
   loopElements.add(new Component(2, COMPONENT_CLASS_MODULE, 1, 1, 0, _T("module"), _T(""), _T(""), _T(""), _T(""), _T("")));
   loopElements.add(new Component(1, COMPONENT_CLASS_MODULE, 2, 1, 0, _T("duplicate"), _T(""), _T(""), _T(""), _T(""), _T("")));
   loopElements.add(new Component(3, COMPONENT_CLASS_PORT, 1, 2, 0, _T("port"), _T(""), _T(""), _T(""), _T(""), _T("")));
   shared_ptr<ComponentTree> loopTree = BuildTestTree(&loopElements);
   int attached = 0;
   for(int i = 0; i < loopElements.size(); i++)
      if (loopElements.get(i)->getParent() != nullptr)
         attached++;
   AssertEquals(attached, 3);   // every element except root is attached exactly once
   // Tree is built depth first, so port is claimed by duplicate of its parent before root gets to it
   AssertEquals(loopTree->getRoot()->getChildren().size(), 1);   // module
   const Component *duplicate = loopTree->getRoot()->getChildren().get(0)->getChildren().get(0);
   AssertEquals(duplicate->getName(), _T("duplicate"));
   AssertEquals(duplicate->getChildren().size(), 1);   // port
   AssertEquals(duplicate->getChildren().get(0)->getChildren().size(), 0);
   EndTest();

   StartTest(_T("ComponentTree - equals"));
   ObjectArray<Component> elements2(16, 16);
   CreateComponents(&elements2);
   shared_ptr<ComponentTree> tree2 = BuildTestTree(&elements2);
   AssertTrue(tree->equals(tree2.get()));
   AssertTrue(tree2->equals(tree.get()));

   ObjectArray<Component> elements3(16, 16);
   CreateComponents(&elements3);
   elements3.add(new Component(8, COMPONENT_CLASS_FAN, 1, 3, 0, _T("fan"), _T("Fan tray"), _T(""), _T(""), _T(""), _T("")));
   shared_ptr<ComponentTree> tree3 = BuildTestTree(&elements3);
   AssertFalse(tree->equals(tree3.get()));
   AssertFalse(tree3->equals(tree.get()));
   EndTest();

   StartTest(_T("ComponentTree - NXCP serialization"));
   NXCPMessage msg(CMD_REQUEST_COMPLETED, 0);
   tree->fillMessage(&msg, VID_COMPONENT_LIST_BASE);
   AssertEquals(msg.getFieldAsUInt32(VID_COMPONENT_LIST_BASE), 1u);          // root index
   AssertEquals(msg.getFieldAsUInt32(VID_COMPONENT_LIST_BASE + 1), 0u);      // root parent index
   AssertEquals(msg.getFieldAsInt32(VID_COMPONENT_LIST_BASE + 2), 1);        // root position
   AssertEquals(msg.getFieldAsUInt32(VID_COMPONENT_LIST_BASE + 3), static_cast<uint32_t>(COMPONENT_CLASS_CHASSIS));
   TCHAR buffer[256];
   msg.getFieldAsString(VID_COMPONENT_LIST_BASE + 5, buffer, 256);
   AssertEquals(buffer, _T("chassis"));
   msg.getFieldAsString(VID_COMPONENT_LIST_BASE + 8, buffer, 256);
   AssertEquals(buffer, _T("SN12345"));
   AssertEquals(msg.getFieldAsUInt32(VID_COMPONENT_LIST_BASE + 19), 2u);     // number of children
   AssertEquals(msg.getFieldAsUInt32(VID_COMPONENT_LIST_BASE + 20), 2u);     // first child index
   EndTest();

   StartTest(_T("Component - physical location from ENTITY MIB"));
   const Component *port1 = tree->getRoot()->getChildren().get(0)->getChildren().get(0);
   InterfacePhysicalLocation location = InterfacePhysicalLocationFromEntityMib(port1);
   AssertEquals(location.chassis, 1u);
   AssertEquals(location.module, 1u);
   AssertEquals(location.pic, 0u);
   AssertEquals(location.port, 1u);

   // port3 is nested under two module levels (module2/submodule), second level maps to pic
   const Component *nestedPort = tree->getRoot()->getChildren().get(1)->getChildren().get(0)->getChildren().get(0);
   location = InterfacePhysicalLocationFromEntityMib(nestedPort);
   AssertEquals(location.chassis, 1u);
   AssertEquals(location.module, 2u);
   AssertEquals(location.pic, 3u);
   AssertEquals(location.port, 5u);
   AssertTrue(location.valid);
   AssertFalse(location.isSplit());
   EndTest();

   StartTest(_T("InterfacePhysicalLocation - validity and lane"));
   InterfacePhysicalLocation unknown1, unknown2;
   AssertFalse(unknown1.valid);
   AssertFalse(unknown1.isSplit());
   unknown2.port = 7;   // coordinates of invalid location are ignored
   AssertTrue(unknown1.equals(unknown2));

   InterfacePhysicalLocation zero(0, 0, 0, 0);
   AssertTrue(zero.valid);
   AssertFalse(zero.equals(unknown1));
   AssertFalse(unknown1.equals(zero));

   InterfacePhysicalLocation cage(1, 1, 0, 49);
   InterfacePhysicalLocation lane0(1, 1, 0, 49, 0);
   InterfacePhysicalLocation lane1(1, 1, 0, 49, 1);
   AssertFalse(cage.isSplit());
   AssertTrue(lane0.isSplit());
   AssertFalse(cage.equals(lane0));
   AssertFalse(lane0.equals(lane1));
   AssertTrue(lane1.equals(InterfacePhysicalLocation(1, 1, 0, 49, 1)));

   wchar_t text[64];
   AssertEquals(cage.toString(text, 64), L"1/1/0/49");
   AssertEquals(lane0.toString(text, 64), L"1/1/0/49:0");
   AssertEquals(lane1.toString(text, 64), L"1/1/0/49:1");
   AssertEquals(unknown1.toString(text, 64), L"");

   json_t *json = cage.toJson();
   AssertTrue(json_object_get(json, "lane") == nullptr);
   json_decref(json);
   json = lane0.toJson();
   AssertEquals(json_object_get_int32(json, "lane", -1), 0);
   json_decref(json);
   EndTest();

   StartTest(_T("InterfaceList - find by physical location"));
   InterfaceList ifList;
   InterfaceInfo *iface = new InterfaceInfo(1);
   iface->setPhysicalLocation(0, 0, 0, 0);
   ifList.add(iface);
   iface = new InterfaceInfo(2);
   iface->isPhysicalPort = true;    // physical port with unknown location
   ifList.add(iface);
   iface = new InterfaceInfo(3);
   iface->setPhysicalLocation(1, 1, 0, 49, 2);
   ifList.add(iface);
   AssertNotNull(ifList.findByPhysicalLocation(0, 0, 0, 0));
   AssertEquals(ifList.findByPhysicalLocation(0, 0, 0, 0)->index, 1u);
   AssertNull(ifList.findByPhysicalLocation(InterfacePhysicalLocation()));
   AssertNull(ifList.findByPhysicalLocation(1, 1, 0, 49));
   AssertNotNull(ifList.findByPhysicalLocation(1, 1, 0, 49, 2));
   EndTest();
}

/**
 * Test HostMibStorageEntry metric calculations
 */
static void TestHostMibStorageEntry()
{
   StartTest(_T("HostMibStorageEntry - metric calculations"));
   HostMibStorageEntry e;
   memset(&e, 0, sizeof(e));
   _tcscpy(e.name, _T("/data"));
   e.type = hrStorageFixedDisk;
   e.unitSize = 4096;
   e.size = 1000000;
   e.used = 250000;

   TCHAR buffer[64];
   e.getTotal(buffer, 64);
   AssertEquals(buffer, _T("4096000000"));
   e.getUsed(buffer, 64);
   AssertEquals(buffer, _T("1024000000"));
   e.getFree(buffer, 64);
   AssertEquals(buffer, _T("3072000000"));
   e.getUsedPerc(buffer, 64);
   AssertTrue(fabs(_tcstod(buffer, nullptr) - 25.0) < 0.0001);
   e.getFreePerc(buffer, 64);
   AssertTrue(fabs(_tcstod(buffer, nullptr) - 75.0) < 0.0001);
   EndTest();

   StartTest(_T("HostMibStorageEntry - 64 bit overflow handling"));
   e.unitSize = 65536;
   e.size = 0xFFFFFFFF;
   e.used = 0x80000000;

   e.getTotal(buffer, 64);
   AssertEquals(buffer, _T("281474976645120"));
   e.getUsed(buffer, 64);
   AssertEquals(buffer, _T("140737488355328"));
   e.getFree(buffer, 64);
   AssertEquals(buffer, _T("140737488289792"));
   EndTest();

   StartTest(_T("HostMibStorageEntry - getMetric"));
   e.unitSize = 1024;
   e.size = 1000;
   e.used = 400;

   AssertTrue(e.getMetric(_T("Total"), buffer, 64));
   AssertEquals(buffer, _T("1024000"));
   AssertTrue(e.getMetric(_T("used"), buffer, 64));   // case-insensitive
   AssertEquals(buffer, _T("409600"));
   AssertTrue(e.getMetric(_T("FREE"), buffer, 64));
   AssertEquals(buffer, _T("614400"));
   AssertTrue(e.getMetric(_T("UsedPerc"), buffer, 64));
   AssertTrue(fabs(_tcstod(buffer, nullptr) - 40.0) < 0.0001);
   AssertTrue(e.getMetric(_T("FreePerc"), buffer, 64));
   AssertTrue(fabs(_tcstod(buffer, nullptr) - 60.0) < 0.0001);
   AssertFalse(e.getMetric(_T("Bogus"), buffer, 64));
   EndTest();
}

/**
 * Test XML to JSON conversion
 */
static void TestXmlNodeToJson()
{
   StartTest(_T("XmlNodeToJson - elements and attributes"));
   static const char *xml =
      "<root version=\"2\" label=\"test\">"
      "<intValue>42</intValue>"
      "<negative>-7</negative>"
      "<strValue>hello</strValue>"
      "<nested attr=\"9\"><inner>5</inner><other>text</other></nested>"
      "<empty/>"
      "</root>";

   pugi::xml_document doc;
   AssertTrue(doc.load_string(xml));

   json_t *json = XmlNodeToJson(doc.child("root"));
   AssertNotNull(json);
   AssertEquals(json_integer_value(json_object_get(json, "intValue")), static_cast<int64_t>(42));
   AssertEquals(json_integer_value(json_object_get(json, "negative")), static_cast<int64_t>(-7));
   AssertEquals(json_string_value(json_object_get(json, "strValue")), "hello");
   AssertEquals(json_integer_value(json_object_get(json, "version")), static_cast<int64_t>(2));
   AssertEquals(json_string_value(json_object_get(json, "label")), "test");
   AssertNull(json_object_get(json, "empty"));   // empty elements are skipped

   json_t *nested = json_object_get(json, "nested");
   AssertNotNull(nested);
   AssertTrue(json_is_object(nested));
   AssertEquals(json_integer_value(json_object_get(nested, "inner")), static_cast<int64_t>(5));
   AssertEquals(json_string_value(json_object_get(nested, "other")), "text");
   AssertEquals(json_integer_value(json_object_get(nested, "attr")), static_cast<int64_t>(9));
   json_decref(json);
   EndTest();

   StartTest(_T("XmlNodeToJson - arrays"));
   static const char *arrayXml =
      "<root>"
      "<list class=\"java.util.List\"><int>1</int><int>2</int><string>three</string></list>"
      "<numbers length=\"3\">10,20,30</numbers>"
      "<complex class=\"custom\"><item><id>1</id><name>first</name></item></complex>"
      "</root>";

   pugi::xml_document doc2;
   AssertTrue(doc2.load_string(arrayXml));

   json_t *json2 = XmlNodeToJson(doc2.child("root"));
   AssertNotNull(json2);

   json_t *list = json_object_get(json2, "list");
   AssertNotNull(list);
   AssertTrue(json_is_array(list));
   AssertEquals(json_array_size(list), 3);
   AssertEquals(json_integer_value(json_array_get(list, 0)), static_cast<int64_t>(1));
   AssertEquals(json_integer_value(json_array_get(list, 1)), static_cast<int64_t>(2));
   AssertEquals(json_string_value(json_array_get(list, 2)), "three");

   json_t *numbers = json_object_get(json2, "numbers");
   AssertNotNull(numbers);
   AssertTrue(json_is_array(numbers));
   AssertEquals(json_array_size(numbers), 3);
   AssertEquals(json_integer_value(json_array_get(numbers, 0)), static_cast<int64_t>(10));
   AssertEquals(json_integer_value(json_array_get(numbers, 2)), static_cast<int64_t>(30));

   json_t *complex = json_object_get(json2, "complex");
   AssertNotNull(complex);
   AssertTrue(json_is_array(complex));
   AssertEquals(json_array_size(complex), 1);
   json_t *item = json_array_get(complex, 0);
   AssertTrue(json_is_object(item));
   AssertEquals(json_integer_value(json_object_get(item, "id")), static_cast<int64_t>(1));
   AssertEquals(json_string_value(json_object_get(item, "name")), "first");
   json_decref(json2);
   EndTest();
}

/**
 * Test InterfaceList
 */
static void TestInterfaceList()
{
   StartTest(_T("InterfaceList - add and find"));
   InterfaceList list;

   InterfaceInfo *eth0 = new InterfaceInfo(1);
   _tcscpy(eth0->name, _T("eth0"));
   eth0->ipAddrList.add(InetAddress::parse(_T("10.0.0.1")));
   list.add(eth0);

   InterfaceInfo *eth1 = new InterfaceInfo(2);
   _tcscpy(eth1->name, _T("eth1"));
   eth1->isPhysicalPort = true;
   eth1->location = InterfacePhysicalLocation(1, 2, 0, 4);
   list.add(eth1);

   AssertEquals(list.size(), 2);
   AssertTrue(list.get(0) == eth0);
   AssertNull(list.get(2));

   AssertTrue(list.findByIfIndex(1) == eth0);
   AssertTrue(list.findByIfIndex(2) == eth1);
   AssertNull(list.findByIfIndex(3));

   AssertTrue(list.findByPhysicalLocation(1, 2, 0, 4) == eth1);
   AssertNull(list.findByPhysicalLocation(1, 2, 0, 5));
   AssertNull(list.findByPhysicalLocation(InterfacePhysicalLocation()));   // eth0 is not a physical port

   AssertTrue(list.findByIpAddress(InetAddress::parse(_T("10.0.0.1"))) == eth0);
   AssertNull(list.findByIpAddress(InetAddress::parse(_T("192.168.1.1"))));
   EndTest();

   StartTest(_T("InterfaceList - remove"));
   list.remove(0);
   AssertEquals(list.size(), 1);
   AssertNull(list.findByIfIndex(1));
   AssertTrue(list.findByIfIndex(2) != nullptr);
   EndTest();
}

/**
 * Test ArpCache
 */
static void TestArpCache()
{
   StartTest(_T("ArpCache - add and find"));
   ArpCache cache;
   AssertEquals(cache.size(), 0);
   AssertTrue(cache.timestamp() != 0);

   cache.addEntry(InetAddress::parse(_T("10.0.0.1")), MacAddress::parse(_T("00:11:22:33:44:55")), 1);
   cache.addEntry(InetAddress::parse(_T("10.0.0.2")), MacAddress::parse(_T("00:11:22:33:44:56")), 2);
   AssertEquals(cache.size(), 2);

   const ArpEntry *entry = cache.findByIP(InetAddress::parse(_T("10.0.0.1")));
   AssertNotNull(entry);
   AssertEquals(entry->ifIndex, 1u);
   AssertTrue(entry->macAddr.equals(MacAddress::parse(_T("00:11:22:33:44:55"))));

   AssertNull(cache.findByIP(InetAddress::parse(_T("10.0.0.3"))));
   EndTest();

   StartTest(_T("ArpCache - lookup ignores mask bits"));
   InetAddress addr = InetAddress::parse(_T("10.0.0.2"));
   addr.setMaskBits(24);
   const ArpEntry *entry2 = cache.findByIP(addr);
   AssertNotNull(entry2);
   AssertEquals(entry2->ifIndex, 2u);
   EndTest();

   StartTest(_T("ArpCache - get by index"));
   AssertNotNull(cache.get(0));
   AssertEquals(cache.get(0)->ifIndex, 1u);
   AssertNull(cache.get(2));
   EndTest();
}

/**
 * Test agent error code mappings
 */
static void TestAgentErrorMappings()
{
   StartTest(_T("AgentErrorCodeToText"));
   AssertEquals(AgentErrorCodeToText(ERR_SUCCESS), _T("Success"));
   AssertEquals(AgentErrorCodeToText(ERR_ACCESS_DENIED), _T("Access denied"));
   AssertEquals(AgentErrorCodeToText(ERR_REQUEST_TIMEOUT), _T("Request timeout"));
   AssertEquals(AgentErrorCodeToText(ERR_PROXY_CONNECT_FAILED), _T("Cannot connect to proxy agent"));
   AssertEquals(AgentErrorCodeToText(ERR_FILE_TRANSFER_FAILED), _T("File transfer failed"));
   AssertEquals(AgentErrorCodeToText(ERR_NO_LOG_FILE), _T("Agent log is not written to a file"));
   AssertEquals(AgentErrorCodeToText(0xFFFFFF), _T("Unknown error code"));
   EndTest();

   StartTest(_T("AgentErrorToRCC"));
   AssertEquals(AgentErrorToRCC(ERR_SUCCESS), RCC_SUCCESS);
   AssertEquals(AgentErrorToRCC(ERR_ACCESS_DENIED), RCC_AGENT_ACCESS_DENIED);
   AssertEquals(AgentErrorToRCC(ERR_BAD_SIGNATURE), RCC_AGENT_ACCESS_DENIED);
   AssertEquals(AgentErrorToRCC(ERR_IO_FAILURE), RCC_IO_ERROR);
   AssertEquals(AgentErrorToRCC(ERR_FILE_TRANSFER_FAILED), RCC_IO_ERROR);
   AssertEquals(AgentErrorToRCC(ERR_FILE_OPEN_ERROR), RCC_IO_ERROR);
   AssertEquals(AgentErrorToRCC(ERR_AUTH_FAILED), RCC_COMM_FAILURE);
   AssertEquals(AgentErrorToRCC(ERR_CONNECTION_BROKEN), RCC_COMM_FAILURE);
   AssertEquals(AgentErrorToRCC(ERR_NO_SUCH_INSTANCE), RCC_NO_SUCH_INSTANCE);
   AssertEquals(AgentErrorToRCC(ERR_UNKNOWN_COMMAND), RCC_NOT_IMPLEMENTED);
   AssertEquals(AgentErrorToRCC(ERR_REQUEST_TIMEOUT), RCC_TIMEOUT);
   AssertEquals(AgentErrorToRCC(ERR_UNKNOWN_METRIC), RCC_UNKNOWN_METRIC);
   AssertEquals(AgentErrorToRCC(ERR_UNSUPPORTED_METRIC), RCC_UNKNOWN_METRIC);
   AssertEquals(AgentErrorToRCC(ERR_PROXY_CONNECT_FAILED), RCC_ZONE_PROXY_NOT_AVAILABLE);
   AssertEquals(AgentErrorToRCC(ERR_NO_LOG_FILE), RCC_NO_AGENT_LOG_FILE);
   AssertEquals(AgentErrorToRCC(ERR_INTERNAL_ERROR), RCC_AGENT_ERROR);   // unmapped codes
   EndTest();
}

/**
 * Mock SNMP transport serving canned responses from an in-memory sorted MIB.
 * Supports GET, GETNEXT and GETBULK requests, which is sufficient for SnmpGet/SnmpWalk
 * based code paths in libnxsrv.
 */
class MockSnmpTransport : public SNMP_Transport
{
private:
   ObjectArray<SNMP_Variable> m_mib;
   SNMP_PDU *m_response;

   SNMP_Variable *find(const SNMP_ObjectId& oid) const
   {
      for(int i = 0; i < m_mib.size(); i++)
         if (m_mib.get(i)->getName().compare(oid) == OID_EQUAL)
            return m_mib.get(i);
      return nullptr;
   }

   SNMP_Variable *findNext(const SNMP_ObjectId& oid) const
   {
      for(int i = 0; i < m_mib.size(); i++)
      {
         int rc = m_mib.get(i)->getName().compare(oid);
         if ((rc == OID_FOLLOWING) || (rc == OID_LONGER))
            return m_mib.get(i);
      }
      return nullptr;
   }

public:
   MockSnmpTransport() : m_mib(64, 64, Ownership::True)
   {
      m_response = nullptr;
   }

   virtual ~MockSnmpTransport()
   {
      delete m_response;
   }

   /**
    * Add variable to simulated MIB (keeps MIB sorted, replaces existing value for the same OID)
    */
   void add(SNMP_Variable *v)
   {
      for(int i = 0; i < m_mib.size(); i++)
      {
         int rc = m_mib.get(i)->getName().compare(v->getName());
         if (rc == OID_EQUAL)
         {
            m_mib.set(i, v);
            return;
         }
         if ((rc == OID_FOLLOWING) || (rc == OID_LONGER))
         {
            m_mib.insert(i, v);
            return;
         }
      }
      m_mib.add(v);
   }

   void setInteger(const TCHAR *oid, int32_t value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromUInt32(ASN_INTEGER, static_cast<uint32_t>(value));
      add(v);
   }

   void setGauge(const TCHAR *oid, uint32_t value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromUInt32(ASN_GAUGE32, value);
      add(v);
   }

   void setString(const TCHAR *oid, const TCHAR *value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromString(ASN_OCTET_STRING, value);
      add(v);
   }

   void setIpAddress(const TCHAR *oid, const TCHAR *value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromString(ASN_IP_ADDR, value);
      add(v);
   }

   void setObjectId(const TCHAR *oid, const TCHAR *value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromString(ASN_OBJECT_ID, value);
      add(v);
   }

   void setBytes(const TCHAR *oid, const BYTE *value, size_t size)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromByteArray(ASN_OCTET_STRING, value, size);
      add(v);
   }

   virtual int readMessage(SNMP_PDU **pdu, uint32_t timeout = INFINITE, struct sockaddr *sender = nullptr,
            socklen_t *addrSize = nullptr, SNMP_SecurityContext (*contextFinder)(struct sockaddr *, socklen_t) = nullptr) override
   {
      if (m_response == nullptr)
         return 0;
      *pdu = m_response;
      m_response = nullptr;
      return 1;
   }

   virtual int sendMessage(SNMP_PDU *pdu, uint32_t timeout) override
   {
      if (pdu->getCommand() == SNMP_GET_BULK_REQUEST)
      {
         delete m_response;
         m_response = new SNMP_PDU(SNMP_RESPONSE, pdu->getRequestId(), pdu->getVersion());
         SNMP_ObjectId position = pdu->getVariable(0)->getName();
         for(uint32_t i = 0; i < getBulkRepetitions(); i++)
         {
            SNMP_Variable *v = findNext(position);
            if (v == nullptr)
            {
               m_response->bindVariable(new SNMP_Variable(position, ASN_END_OF_MIBVIEW));
               break;
            }
            m_response->bindVariable(new SNMP_Variable(*v));
            position = v->getName();
         }
         return 1;
      }

      if ((pdu->getCommand() != SNMP_GET_REQUEST) && (pdu->getCommand() != SNMP_GET_NEXT_REQUEST))
         return 0;

      delete m_response;
      m_response = new SNMP_PDU(SNMP_RESPONSE, pdu->getRequestId(), pdu->getVersion());
      for(int i = 0; i < pdu->getNumVariables(); i++)
      {
         SNMP_Variable *requested = pdu->getVariable(i);
         SNMP_Variable *v = (pdu->getCommand() == SNMP_GET_REQUEST) ? find(requested->getName()) : findNext(requested->getName());
         if (v != nullptr)
            m_response->bindVariable(new SNMP_Variable(*v));
         else if (pdu->getCommand() == SNMP_GET_REQUEST)
            m_response->bindVariable(new SNMP_Variable(requested->getName(), ASN_NO_SUCH_INSTANCE));
         else
            m_response->bindVariable(new SNMP_Variable(requested->getName(), ASN_END_OF_MIBVIEW));
      }
      return 1;
   }

   virtual InetAddress getPeerIpAddress() override
   {
      return InetAddress::LOOPBACK;
   }

   virtual uint16_t getPort() override
   {
      return 161;
   }

   virtual bool isProxyTransport() override
   {
      return false;
   }
};

/**
 * Test mock SNMP transport itself (GET, GETNEXT, walk)
 */
static void TestMockSnmpTransport()
{
   StartTest(_T("Mock SNMP transport - GET"));
   MockSnmpTransport transport;
   transport.setString(_T(".1.3.6.1.2.1.1.1.0"), _T("Test system"));
   transport.setInteger(_T(".1.3.6.1.2.1.1.7.0"), 72);

   TCHAR buffer[256];
   AssertEquals(SnmpGetEx(&transport, _T(".1.3.6.1.2.1.1.1.0"), nullptr, 0, buffer, sizeof(buffer), SG_STRING_RESULT, nullptr, nullptr), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(buffer, _T("Test system"));

   int32_t services;
   AssertEquals(SnmpGetEx(&transport, _T(".1.3.6.1.2.1.1.7.0"), nullptr, 0, &services, sizeof(services), 0, nullptr, nullptr), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(services, 72);

   AssertEquals(SnmpGetEx(&transport, _T(".1.3.6.1.2.1.1.5.0"), nullptr, 0, buffer, sizeof(buffer), SG_STRING_RESULT, nullptr, nullptr), static_cast<uint32_t>(SNMP_ERR_NO_OBJECT));
   EndTest();

   StartTest(_T("Mock SNMP transport - walk"));
   transport.setString(_T(".1.3.6.1.2.1.2.2.1.2.1"), _T("eth0"));
   transport.setString(_T(".1.3.6.1.2.1.2.2.1.2.2"), _T("eth1"));
   transport.setString(_T(".1.3.6.1.2.1.2.2.1.2.10"), _T("eth10"));

   StringList names;
   AssertEquals(SnmpWalk(&transport, _T(".1.3.6.1.2.1.2.2.1.2"),
      [&names] (SNMP_Variable *var) -> uint32_t
      {
         TCHAR buffer[256];
         names.add(var->getValueAsString(buffer, 256));
         return SNMP_ERR_SUCCESS;
      }), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertEquals(names.size(), 3);
   AssertEquals(names.get(0), _T("eth0"));
   AssertEquals(names.get(1), _T("eth1"));
   AssertEquals(names.get(2), _T("eth10"));

   AssertEquals(SnmpWalkCount(&transport, _T(".1.3.6.1.2.1.2.2.1.2")), 3);
   AssertEquals(SnmpWalkCount(&transport, _T(".1.3.6.1.2.1.99")), 0);   // empty subtree
   EndTest();
}

/**
 * Add ENTITY-MIB component to mock transport
 */
static void AddMockComponent(MockSnmpTransport *transport, uint32_t index, uint32_t componentClass, uint32_t parentIndex,
      int32_t position, const TCHAR *name, const TCHAR *description, const TCHAR *model, const TCHAR *serial)
{
   TCHAR oid[128];
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.7.%u"), index);
   transport->setString(oid, name);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.5.%u"), index);
   transport->setInteger(oid, componentClass);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.4.%u"), index);
   transport->setInteger(oid, parentIndex);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.6.%u"), index);
   transport->setInteger(oid, position);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.2.%u"), index);
   transport->setString(oid, description);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.13.%u"), index);
   transport->setString(oid, model);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.47.1.1.1.1.11.%u"), index);
   transport->setString(oid, serial);
}

/**
 * Test BuildComponentTree with mock SNMP transport
 */
static void TestBuildComponentTree()
{
   StartTest(_T("BuildComponentTree - tree construction from SNMP"));
   MockSnmpTransport transport;
   AddMockComponent(&transport, 1, COMPONENT_CLASS_CHASSIS, 0, -1, _T("chassis"), _T("Test Chassis"), _T("CH-1000"), _T("SN12345"));
   AddMockComponent(&transport, 2, COMPONENT_CLASS_MODULE, 1, 1, _T("module1"), _T("Module 1"), _T("M-100"), _T("SN0001"));
   AddMockComponent(&transport, 3, COMPONENT_CLASS_PORT, 2, 2, _T("port2"), _T("Port 2"), _T(""), _T(""));
   AddMockComponent(&transport, 4, COMPONENT_CLASS_PORT, 2, 1, _T("port1"), _T("Port 1"), _T(""), _T(""));
   // entAliasMappingIdentifier maps ports to interface indexes
   transport.setObjectId(_T(".1.3.6.1.2.1.47.1.3.2.1.2.3.0"), _T(".1.3.6.1.2.1.2.2.1.1.102"));
   transport.setObjectId(_T(".1.3.6.1.2.1.47.1.3.2.1.2.4.0"), _T(".1.3.6.1.2.1.2.2.1.1.101"));

   shared_ptr<ComponentTree> tree = BuildComponentTree(&transport, _T("test"));
   AssertNotNull(tree.get());
   AssertFalse(tree->isEmpty());

   const Component *root = tree->getRoot();
   AssertEquals(root->getIndex(), 1u);
   AssertEquals(root->getClass(), static_cast<uint32_t>(COMPONENT_CLASS_CHASSIS));
   AssertEquals(root->getName(), _T("chassis"));
   AssertEquals(root->getDescription(), _T("Test Chassis"));
   AssertEquals(root->getModel(), _T("CH-1000"));
   AssertEquals(root->getSerial(), _T("SN12345"));
   AssertEquals(root->getChildren().size(), 1);

   const Component *module = root->getChildren().get(0);
   AssertEquals(module->getIndex(), 2u);
   AssertEquals(module->getClass(), static_cast<uint32_t>(COMPONENT_CLASS_MODULE));
   AssertEquals(module->getChildren().size(), 2);

   // Children must be ordered by relative position
   const Component *port1 = module->getChildren().get(0);
   AssertEquals(port1->getIndex(), 4u);
   AssertEquals(port1->getName(), _T("port1"));
   AssertEquals(port1->getIfIndex(), 101u);
   const Component *port2 = module->getChildren().get(1);
   AssertEquals(port2->getIndex(), 3u);
   AssertEquals(port2->getIfIndex(), 102u);
   EndTest();

   StartTest(_T("BuildComponentTree - equality of two builds"));
   shared_ptr<ComponentTree> tree2 = BuildComponentTree(&transport, _T("test"));
   AssertNotNull(tree2.get());
   AssertTrue(tree->equals(tree2.get()));
   EndTest();

   StartTest(_T("BuildComponentTree - device without ENTITY MIB"));
   MockSnmpTransport emptyTransport;
   shared_ptr<ComponentTree> emptyTree = BuildComponentTree(&emptyTransport, _T("test"));
   AssertNull(emptyTree.get());
   EndTest();

   StartTest(_T("BuildComponentTree - single element with index 0"));
   MockSnmpTransport zeroIndexTransport;
   AddMockComponent(&zeroIndexTransport, 0, COMPONENT_CLASS_CHASSIS, 0, -1, _T("WB-3P-PTP5"), _T("Wireless bridge"), _T(""), _T(""));
   shared_ptr<ComponentTree> zeroIndexTree = BuildComponentTree(&zeroIndexTransport, _T("test"));
   AssertNotNull(zeroIndexTree.get());
   AssertEquals(zeroIndexTree->getRoot()->getIndex(), 0u);
   AssertEquals(zeroIndexTree->getRoot()->getName(), _T("WB-3P-PTP5"));
   AssertEquals(zeroIndexTree->getRoot()->getChildren().size(), 0);
   EndTest();

   StartTest(_T("BuildComponentTree - duplicate indexes"));
   MockSnmpTransport duplicateTransport;
   AddMockComponent(&duplicateTransport, 1, COMPONENT_CLASS_CHASSIS, 0, -1, _T("chassis"), _T("Test Chassis"), _T(""), _T(""));
   AddMockComponent(&duplicateTransport, 2, COMPONENT_CLASS_MODULE, 1, 1, _T("module1"), _T("Module 1"), _T(""), _T(""));
   AddMockComponent(&duplicateTransport, 3, COMPONENT_CLASS_PORT, 2, 1, _T("port1"), _T("Port 1"), _T(""), _T(""));
   // Rows with longer instance identifier collapse to index already seen
   duplicateTransport.setString(_T(".1.3.6.1.2.1.47.1.1.1.1.7.2.1"), _T("module1-dup"));
   duplicateTransport.setString(_T(".1.3.6.1.2.1.47.1.1.1.1.7.3.1"), _T("port1-dup"));
   shared_ptr<ComponentTree> duplicateTree = BuildComponentTree(&duplicateTransport, _T("test"));
   AssertNotNull(duplicateTree.get());
   AssertEquals(duplicateTree->getRoot()->getChildren().size(), 1);
   AssertEquals(duplicateTree->getRoot()->getChildren().get(0)->getName(), _T("module1"));
   AssertEquals(duplicateTree->getRoot()->getChildren().get(0)->getChildren().size(), 1);
   AssertEquals(duplicateTree->getRoot()->getChildren().get(0)->getChildren().get(0)->getName(), _T("port1"));
   EndTest();

   StartTest(_T("BuildComponentTree - missing root element"));
   MockSnmpTransport orphanTransport;
   AddMockComponent(&orphanTransport, 2, COMPONENT_CLASS_MODULE, 99, 1, _T("module1"), _T("Module 1"), _T(""), _T(""));
   shared_ptr<ComponentTree> orphanTree = BuildComponentTree(&orphanTransport, _T("test"));
   AssertNull(orphanTree.get());
   EndTest();
}

/**
 * Add HOST-RESOURCES-MIB storage entry to mock transport
 */
static void AddMockStorageEntry(MockSnmpTransport *transport, uint32_t index, const TCHAR *name, const TCHAR *type,
      uint32_t unitSize, uint32_t size, uint32_t used)
{
   TCHAR oid[128];
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.25.2.3.1.3.%u"), index);
   transport->setString(oid, name);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.25.2.3.1.2.%u"), index);
   transport->setObjectId(oid, type);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.25.2.3.1.4.%u"), index);
   transport->setInteger(oid, unitSize);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.25.2.3.1.5.%u"), index);
   transport->setInteger(oid, size);
   _sntprintf(oid, 128, _T(".1.3.6.1.2.1.25.2.3.1.6.%u"), index);
   transport->setInteger(oid, used);
}

/**
 * Test HostMibDriverData with mock SNMP transport
 */
static void TestHostMibDriverData()
{
   StartTest(_T("HostMibDriverData - storage cache update"));
   MockSnmpTransport transport;
   AddMockStorageEntry(&transport, 1, _T("Physical memory"), _T(".1.3.6.1.2.1.25.2.1.2"), 1024, 16384, 8192);
   AddMockStorageEntry(&transport, 2, _T("/var"), _T(".1.3.6.1.2.1.25.2.1.4"), 4096, 1000000, 250000);
   AddMockStorageEntry(&transport, 3, _T("Swap"), _T(".1.3.6.1.2.1.25.2.1.3"), 4096, 524288, 1024);
   AddMockStorageEntry(&transport, 4, _T("Proprietary"), _T(".1.3.6.1.4.1.9999.1.1"), 512, 100, 50);

   HostMibDriverData data;
   const HostMibStorageEntry *entry = data.getStorageEntry(&transport, _T("/var"), hrStorageFixedDisk);
   AssertNotNull(entry);
   AssertEquals(entry->name, _T("/var"));
   AssertEquals(entry->unitSize, 4096u);
   AssertEquals(entry->size, 1000000u);
   AssertEquals(entry->used, 250000u);
   AssertEquals(static_cast<int32_t>(entry->type), static_cast<int32_t>(hrStorageFixedDisk));

   TCHAR buffer[64];
   entry->getTotal(buffer, 64);
   AssertEquals(buffer, _T("4096000000"));
   EndTest();

   StartTest(_T("HostMibDriverData - getPhysicalMemory"));
   entry = data.getPhysicalMemory(&transport);
   AssertNotNull(entry);
   AssertEquals(entry->name, _T("Physical memory"));
   AssertEquals(static_cast<int32_t>(entry->type), static_cast<int32_t>(hrStorageRam));
   AssertEquals(entry->used, 8192u);
   EndTest();

   StartTest(_T("HostMibDriverData - lookup misses"));
   AssertNull(data.getStorageEntry(&transport, _T("/nonexistent"), hrStorageFixedDisk));
   AssertNull(data.getStorageEntry(&transport, _T("/var"), hrStorageRamDisk));   // name matches but type does not
   EndTest();

   StartTest(_T("HostMibDriverData - unknown storage type mapped to hrStorageOther"));
   entry = data.getStorageEntry(&transport, _T("Proprietary"), hrStorageOther);
   AssertNotNull(entry);
   AssertEquals(static_cast<int32_t>(entry->type), static_cast<int32_t>(hrStorageOther));
   EndTest();

   StartTest(_T("HostMibDriverData - stale entry refresh"));
   entry = data.getPhysicalMemory(&transport);
   AssertNotNull(entry);
   transport.setInteger(_T(".1.3.6.1.2.1.25.2.3.1.6.1"), 12288);   // device reports new usage
   const_cast<HostMibStorageEntry*>(entry)->lastUpdate = time(nullptr) - 10;   // force refresh on next request
   entry = data.getPhysicalMemory(&transport);
   AssertNotNull(entry);
   AssertEquals(entry->used, 12288u);
   EndTest();
}

/**
 * Create mock transport with simulated interface tables
 */
static void SetupMockInterfaceMib(MockSnmpTransport *transport)
{
   transport->setInteger(_T(".1.3.6.1.2.1.2.1.0"), 3);   // ifNumber

   // ifTable: interfaces 1 and 2
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.1.1"), 1);
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.1.2"), 2);
   transport->setString(_T(".1.3.6.1.2.1.2.2.1.2.1"), _T("eth0"));
   transport->setString(_T(".1.3.6.1.2.1.2.2.1.2.2"), _T("eth1"));
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.3.1"), 6);    // ethernetCsmacd
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.3.2"), 6);
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.3.3"), 24);   // softwareLoopback
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.4.1"), 1500);
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.4.2"), 1500);
   transport->setGauge(_T(".1.3.6.1.2.1.2.2.1.5.2"), 100000000);   // ifSpeed for interface 2

   static const BYTE mac1[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
   transport->setBytes(_T(".1.3.6.1.2.1.2.2.1.6.1"), mac1, 6);

   // interface states
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.7.1"), 1);   // admin up
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.8.1"), 1);   // oper up
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.7.2"), 2);   // admin down
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.8.2"), 2);
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.7.3"), 3);   // admin testing
   transport->setInteger(_T(".1.3.6.1.2.1.2.2.1.8.3"), 2);   // oper down

   // ifXTable: interface 3 present only here
   transport->setString(_T(".1.3.6.1.2.1.31.1.1.1.1.1"), _T("Gi0/1"));
   transport->setString(_T(".1.3.6.1.2.1.31.1.1.1.1.2"), _T("Gi0/2"));
   transport->setString(_T(".1.3.6.1.2.1.31.1.1.1.1.3"), _T("lo0"));
   transport->setGauge(_T(".1.3.6.1.2.1.31.1.1.1.15.1"), 10000);   // ifHighSpeed 10 Gbps
   transport->setGauge(_T(".1.3.6.1.2.1.31.1.1.1.15.2"), 100);     // below 2000, ifSpeed must be used
   transport->setString(_T(".1.3.6.1.2.1.31.1.1.1.18.1"), _T("  uplink  "));

   // ipAddrTable
   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.1.192.168.1.1"), _T("192.168.1.1"));
   transport->setInteger(_T(".1.3.6.1.2.1.4.20.1.2.192.168.1.1"), 1);
   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.3.192.168.1.1"), _T("255.255.255.0"));
   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.1.10.0.0.1"), _T("10.0.0.1"));
   transport->setInteger(_T(".1.3.6.1.2.1.4.20.1.2.10.0.0.1"), 2);
   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.3.10.0.0.1"), _T("255.0.0.0"));
}

/**
 * Test default NetworkDeviceDriver interface retrieval
 */
static void TestDriverInterfaces()
{
   StartTest(_T("NetworkDeviceDriver - getInterfaces"));
   MockSnmpTransport transport;
   SetupMockInterfaceMib(&transport);

   NetworkDeviceDriver driver;
   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(500, _T("node"));

   InterfaceList *ifList = driver.getInterfaces(&context, node.get(), nullptr, true);
   AssertNotNull(ifList);
   AssertEquals(ifList->size(), 3);

   InterfaceInfo *iface = ifList->findByIfIndex(1);
   AssertNotNull(iface);
   AssertEquals(iface->name, _T("Gi0/1"));   // from ifXTable
   AssertEquals(iface->description, _T("eth0"));
   AssertEquals(iface->alias, _T("uplink"));   // trimmed
   AssertEquals(iface->type, 6u);
   AssertEquals(iface->mtu, 1500u);
   AssertEquals(iface->speed, static_cast<uint64_t>(10000000000LL));   // from ifHighSpeed
   static const BYTE mac1[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
   AssertTrue(memcmp(iface->macAddr, mac1, 6) == 0);

   iface = ifList->findByIfIndex(2);
   AssertNotNull(iface);
   AssertEquals(iface->name, _T("Gi0/2"));
   AssertEquals(iface->speed, static_cast<uint64_t>(100000000));   // ifHighSpeed too low, taken from ifSpeed
   AssertEquals(iface->alias, _T(""));

   iface = ifList->findByIfIndex(3);   // discovered via ifXTable only
   AssertNotNull(iface);
   AssertEquals(iface->name, _T("lo0"));
   AssertEquals(iface->description, _T("lo0"));   // ifDescr fallback to ifName
   AssertEquals(iface->type, 24u);
   AssertEquals(iface->speed, static_cast<uint64_t>(0));
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getInterfaces IP addresses"));
   iface = ifList->findByIfIndex(1);
   AssertEquals(iface->ipAddrList.size(), 1);
   AssertTrue(iface->hasAddress(InetAddress::parse(_T("192.168.1.1"))));
   AssertEquals(iface->ipAddrList.get(0).getMaskBits(), 24);

   iface = ifList->findByIfIndex(2);
   AssertEquals(iface->ipAddrList.size(), 1);
   AssertTrue(iface->hasAddress(InetAddress::parse(_T("10.0.0.1"))));
   AssertEquals(iface->ipAddrList.get(0).getMaskBits(), 8);
   delete ifList;
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getInterfaces without ifXTable names"));
   ifList = driver.getInterfaces(&context, node.get(), nullptr, false);
   AssertNotNull(ifList);
   iface = ifList->findByIfIndex(1);
   AssertNotNull(iface);
   AssertEquals(iface->name, _T("eth0"));   // ifName ignored
   AssertEquals(iface->description, _T("eth0"));
   delete ifList;
   EndTest();
}

/**
 * Add interface to mock ifTable
 */
static void AddMockInterface(MockSnmpTransport *transport, uint32_t ifIndex, const TCHAR *name, uint32_t ifType)
{
   TCHAR oid[64];
   _sntprintf(oid, 64, _T(".1.3.6.1.2.1.2.2.1.1.%u"), ifIndex);
   transport->setInteger(oid, static_cast<int32_t>(ifIndex));
   _sntprintf(oid, 64, _T(".1.3.6.1.2.1.2.2.1.2.%u"), ifIndex);
   transport->setString(oid, name);
   _sntprintf(oid, 64, _T(".1.3.6.1.2.1.2.2.1.3.%u"), ifIndex);
   transport->setInteger(oid, static_cast<int32_t>(ifType));
}

/**
 * Add dot3adAggPortAttachedAggID entry to mock MIB
 */
static void AddMockLagMibEntry(MockSnmpTransport *transport, uint32_t portIndex, uint32_t aggregateIndex)
{
   TCHAR oid[64];
   _sntprintf(oid, 64, _T(".1.2.840.10006.300.43.1.2.1.1.13.%u"), portIndex);
   transport->setInteger(oid, static_cast<int32_t>(aggregateIndex));
}

/**
 * Add ifStackStatus entry to mock MIB
 */
static void AddMockIfStackEntry(MockSnmpTransport *transport, uint32_t higherIndex, uint32_t lowerIndex, int32_t status)
{
   TCHAR oid[64];
   _sntprintf(oid, 64, _T(".1.3.6.1.2.1.31.1.2.1.3.%u.%u"), higherIndex, lowerIndex);
   transport->setInteger(oid, status);
}

/**
 * Create mock transport with simulated link aggregation membership (IEEE8023-LAG-MIB and ifStackTable)
 */
static void SetupMockLinkAggregationMib(MockSnmpTransport *transport)
{
   transport->setInteger(_T(".1.3.6.1.2.1.2.1.0"), 12);   // ifNumber

   AddMockInterface(transport, 1, _T("ge-0/0/1"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 2, _T("ge-0/0/2"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 3, _T("ge-0/0/3"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 4, _T("ge-0/0/4"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 5, _T("ae0"), IFTYPE_IEEE8023ADLAG);
   AddMockInterface(transport, 6, _T("ae1"), IFTYPE_IEEE8023ADLAG);
   AddMockInterface(transport, 7, _T("vlan100"), IFTYPE_L2VLAN);
   AddMockInterface(transport, 8, _T("ge-0/0/8"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 9, _T("ge-0/0/9"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 10, _T("ge-0/0/10"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 11, _T("ge-0/0/11"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(transport, 12, _T("ge-0/0/12"), IFTYPE_ETHERNET_CSMACD);

   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.1.192.168.1.1"), _T("192.168.1.1"));
   transport->setInteger(_T(".1.3.6.1.2.1.4.20.1.2.192.168.1.1"), 5);
   transport->setIpAddress(_T(".1.3.6.1.2.1.4.20.1.3.192.168.1.1"), _T("255.255.255.0"));

   // dot3adAggPortAttachedAggID
   AddMockLagMibEntry(transport, 1, 5);    // member of ae0
   AddMockLagMibEntry(transport, 2, 5);    // member of ae0
   AddMockLagMibEntry(transport, 3, 6);    // member of ae1 (ifStackTable says ae0)
   AddMockLagMibEntry(transport, 9, 9);    // attached to own individual aggregator
   AddMockLagMibEntry(transport, 10, 99);  // unknown aggregator
   AddMockLagMibEntry(transport, 11, 0);   // not attached
   AddMockLagMibEntry(transport, 50, 5);   // unknown port

   // ifStackStatus
   AddMockIfStackEntry(transport, 0, 5, 1);    // top of stack
   AddMockIfStackEntry(transport, 0, 6, 1);
   AddMockIfStackEntry(transport, 0, 7, 1);
   AddMockIfStackEntry(transport, 5, 3, 1);    // conflicts with IEEE8023-LAG-MIB
   AddMockIfStackEntry(transport, 5, 6, 1);    // aggregate stacked on aggregate
   AddMockIfStackEntry(transport, 5, 12, 3);   // notReady
   AddMockIfStackEntry(transport, 6, 4, 1);    // member of ae1 known only from ifStackTable
   AddMockIfStackEntry(transport, 6, 11, 2);   // notInService
   AddMockIfStackEntry(transport, 7, 8, 1);    // VLAN on physical port
   AddMockIfStackEntry(transport, 8, 0, 1);    // bottom of stack
}

/**
 * Test link aggregation membership retrieval by default NetworkDeviceDriver
 */
static void TestDriverLinkAggregation()
{
   StartTest(_T("NetworkDeviceDriver - getInterfaces link aggregation membership"));
   MockSnmpTransport transport;
   SetupMockLinkAggregationMib(&transport);

   NetworkDeviceDriver driver;
   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(502, _T("node"));

   InterfaceList *ifList = driver.getInterfaces(&context, node.get(), nullptr, true);
   AssertNotNull(ifList);
   AssertEquals(ifList->size(), 12);

   static const uint32_t expected[][2] = {
      { 1, 5 },    // IEEE8023-LAG-MIB
      { 2, 5 },    // IEEE8023-LAG-MIB
      { 3, 6 },    // IEEE8023-LAG-MIB takes precedence over ifStackTable
      { 4, 6 },    // ifStackTable
      { 5, 0 },    // aggregate itself
      { 6, 0 },    // aggregate cannot be member of another aggregate
      { 7, 0 },
      { 8, 0 },    // higher layer in ifStackTable is not an aggregate
      { 9, 0 },    // own individual aggregator
      { 10, 0 },   // aggregator not in interface list
      { 11, 6 },   // ifStackTable, notInService
      { 12, 0 }    // ifStackTable, notReady
   };
   for(size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
   {
      InterfaceInfo *iface = ifList->findByIfIndex(expected[i][0]);
      AssertNotNull(iface);
      AssertEquals(iface->aggregateIndex, expected[i][1]);
   }
   AssertNull(ifList->findByIfIndex(50));
   delete ifList;
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getInterfaces link aggregation w/o ieee8023adLag"));
   MockSnmpTransport transport2;
   transport2.setInteger(_T(".1.3.6.1.2.1.2.1.0"), 4);
   AddMockInterface(&transport2, 1, _T("Gi0/1"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&transport2, 2, _T("Gi0/2"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&transport2, 3, _T("Gi0/3"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&transport2, 4, _T("Po1"), IFTYPE_PROP_VIRTUAL);
   transport2.setIpAddress(_T(".1.3.6.1.2.1.4.20.1.1.10.0.0.1"), _T("10.0.0.1"));
   transport2.setInteger(_T(".1.3.6.1.2.1.4.20.1.2.10.0.0.1"), 4);
   transport2.setIpAddress(_T(".1.3.6.1.2.1.4.20.1.3.10.0.0.1"), _T("255.0.0.0"));
   AddMockLagMibEntry(&transport2, 1, 4);     // IEEE8023-LAG-MIB does not depend on aggregator interface type
   AddMockIfStackEntry(&transport2, 4, 2, 1); // ifStackTable accepted only for ieee8023adLag higher layer

   SnmpDeviceContext context2(&transport2);
   ifList = driver.getInterfaces(&context2, node.get(), nullptr, true);
   AssertNotNull(ifList);
   AssertEquals(ifList->size(), 4);
   AssertEquals(ifList->findByIfIndex(1)->aggregateIndex, 4u);
   AssertEquals(ifList->findByIfIndex(2)->aggregateIndex, 0u);
   AssertEquals(ifList->findByIfIndex(3)->aggregateIndex, 0u);
   AssertEquals(ifList->findByIfIndex(4)->aggregateIndex, 0u);
   delete ifList;
   EndTest();
}

/**
 * Test default NetworkDeviceDriver interface state retrieval
 */
static void TestDriverInterfaceState()
{
   StartTest(_T("NetworkDeviceDriver - getInterfaceState"));
   MockSnmpTransport transport;
   SetupMockInterfaceMib(&transport);

   NetworkDeviceDriver driver;
   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(501, _T("node"));

   InterfaceAdminState adminState;
   InterfaceOperState operState;
   uint64_t speed = 0;

   driver.getInterfaceState(&context, node.get(), nullptr, 1, _T("Gi0/1"), 6, 0, nullptr, &adminState, &operState, &speed);
   AssertEquals(adminState, IF_ADMIN_STATE_UP);
   AssertEquals(operState, IF_OPER_STATE_UP);
   AssertEquals(speed, static_cast<uint64_t>(10000000000LL));   // updated for operational interface

   speed = 0;
   driver.getInterfaceState(&context, node.get(), nullptr, 2, _T("Gi0/2"), 6, 0, nullptr, &adminState, &operState, &speed);
   AssertEquals(adminState, IF_ADMIN_STATE_DOWN);
   AssertEquals(operState, IF_OPER_STATE_DOWN);
   AssertEquals(speed, static_cast<uint64_t>(0));   // not updated for non-operational interface

   driver.getInterfaceState(&context, node.get(), nullptr, 3, _T("lo0"), 24, 0, nullptr, &adminState, &operState, &speed);
   AssertEquals(adminState, IF_ADMIN_STATE_TESTING);
   AssertEquals(operState, IF_OPER_STATE_DOWN);

   driver.getInterfaceState(&context, node.get(), nullptr, 99, _T("none"), 6, 0, nullptr, &adminState, &operState, &speed);
   AssertEquals(adminState, IF_ADMIN_STATE_UNKNOWN);
   AssertEquals(operState, IF_OPER_STATE_UNKNOWN);
   EndTest();
}

/**
 * Test default NetworkDeviceDriver VLAN retrieval (Q-BRIDGE-MIB)
 */
static void TestDriverVlans()
{
   StartTest(_T("NetworkDeviceDriver - getVlans"));
   MockSnmpTransport transport;
   // dot1qVlanStaticName
   transport.setString(_T(".1.3.6.1.2.1.17.7.1.4.3.1.1.1"), _T("default"));
   transport.setString(_T(".1.3.6.1.2.1.17.7.1.4.3.1.1.100"), _T("mgmt"));
   // dot1qVlanCurrentUntaggedPorts (indexed by time mark + VLAN ID): port 1 in VLAN 1
   static const BYTE untagged1[1] = { 0x80 };
   transport.setBytes(_T(".1.3.6.1.2.1.17.7.1.4.2.1.5.0.1"), untagged1, 1);
   // dot1qVlanCurrentEgressPorts: ports 1-2 in VLAN 1, port 3 in VLAN 100
   static const BYTE egress1[1] = { 0xC0 };
   transport.setBytes(_T(".1.3.6.1.2.1.17.7.1.4.2.1.4.0.1"), egress1, 1);
   static const BYTE egress100[1] = { 0x20 };
   transport.setBytes(_T(".1.3.6.1.2.1.17.7.1.4.2.1.4.0.100"), egress100, 1);

   NetworkDeviceDriver driver;
   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(502, _T("node"));

   VlanList *vlans = driver.getVlans(&context, node.get(), nullptr);
   AssertNotNull(vlans);
   AssertEquals(vlans->size(), 2);

   VlanInfo *vlan = vlans->findById(1);
   AssertNotNull(vlan);
   AssertEquals(vlan->getName(), _T("default"));
   AssertEquals(vlan->getPortReferenceMode(), VLAN_PRM_BPORT);
   AssertEquals(vlan->getNumPorts(), 2);
   AssertEquals(vlan->getPort(0)->portId, 1u);
   AssertEquals(vlan->getPort(1)->portId, 2u);

   vlan = vlans->findById(100);
   AssertNotNull(vlan);
   AssertEquals(vlan->getName(), _T("mgmt"));
   AssertEquals(vlan->getNumPorts(), 1);
   AssertEquals(vlan->getPort(0)->portId, 3u);
   delete vlans;
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getVlans fallback to static egress ports"));
   MockSnmpTransport fallbackTransport;
   fallbackTransport.setString(_T(".1.3.6.1.2.1.17.7.1.4.3.1.1.5"), _T("fallback"));
   static const BYTE staticEgress[1] = { 0x88 };   // ports 1 and 5
   fallbackTransport.setBytes(_T(".1.3.6.1.2.1.17.7.1.4.3.1.2.5"), staticEgress, 1);

   SnmpDeviceContext fallbackContext(&fallbackTransport);
   vlans = driver.getVlans(&fallbackContext, node.get(), nullptr);
   AssertNotNull(vlans);
   AssertEquals(vlans->size(), 1);
   vlan = vlans->findById(5);
   AssertNotNull(vlan);
   AssertEquals(vlan->getNumPorts(), 2);
   AssertEquals(vlan->getPort(0)->portId, 1u);
   AssertEquals(vlan->getPort(1)->portId, 5u);
   AssertFalse(vlan->getPort(0)->tagged);
   delete vlans;
   EndTest();
}

/**
 * Test VLAN retrieval by Aruba CX driver (IEEE8021-Q-BRIDGE-MIB)
 */
static void TestArubaCXDriverVlans()
{
   StartTest(_T("ArubaCXDriver - getVlans from IEEE8021-Q-BRIDGE-MIB"));
   MockSnmpTransport transport;
   // ieee8021QBridgeVlanStaticName (indexed by component ID + VLAN ID)
   transport.setString(_T(".1.3.111.2.802.1.1.4.1.4.3.1.3.1.1"), _T("DEFAULT_VLAN_1"));
   transport.setString(_T(".1.3.111.2.802.1.1.4.1.4.3.1.3.1.100"), _T("mgmt"));
   transport.setString(_T(".1.3.111.2.802.1.1.4.1.4.3.1.3.1.200"), _T("unused"));
   transport.setString(_T(".1.3.111.2.802.1.1.4.1.4.3.1.3.2.100"), _T("mgmt"));   // same VLAN in another component
   // ieee8021QBridgeVlanStaticEgressPorts
   static const BYTE egress1[18] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0x01 };
   transport.setBytes(_T(".1.3.111.2.802.1.1.4.1.4.3.1.4.1.1"), egress1, sizeof(egress1));
   static const BYTE egress100[1] = { 0x20 };
   transport.setBytes(_T(".1.3.111.2.802.1.1.4.1.4.3.1.4.1.100"), egress100, 1);
   static const BYTE egress200[1] = { 0 };
   transport.setBytes(_T(".1.3.111.2.802.1.1.4.1.4.3.1.4.1.200"), egress200, 1);

   ArubaCXDriver driver;
   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(502, _T("node"));

   VlanList *vlans = driver.getVlans(&context, node.get(), nullptr);
   AssertNotNull(vlans);
   AssertEquals(vlans->size(), 3);

   VlanInfo *vlan = vlans->findById(1);
   AssertNotNull(vlan);
   AssertEquals(vlan->getName(), _T("DEFAULT_VLAN_1"));
   AssertEquals(vlan->getPortReferenceMode(), VLAN_PRM_IFINDEX);
   AssertEquals(vlan->getNumPorts(), 3);
   AssertEquals(vlan->getPort(0)->portId, 129u);
   AssertEquals(vlan->getPort(1)->portId, 130u);
   AssertEquals(vlan->getPort(2)->portId, 144u);

   vlan = vlans->findById(100);
   AssertNotNull(vlan);
   AssertEquals(vlan->getName(), _T("mgmt"));
   AssertEquals(vlan->getNumPorts(), 1);
   AssertEquals(vlan->getPort(0)->portId, 3u);

   vlan = vlans->findById(200);
   AssertNotNull(vlan);
   AssertEquals(vlan->getNumPorts(), 0);
   delete vlans;
   EndTest();

   StartTest(_T("ArubaCXDriver - getVlans prefers Q-BRIDGE-MIB"));
   transport.setString(_T(".1.3.6.1.2.1.17.7.1.4.3.1.1.5"), _T("standard"));
   vlans = driver.getVlans(&context, node.get(), nullptr);
   AssertNotNull(vlans);
   AssertEquals(vlans->size(), 1);
   AssertNotNull(vlans->findById(5));
   delete vlans;
   EndTest();
}

/**
 * Test bridge port numbers set by MikroTik driver
 */
static void TestMikrotikDriverBridgePorts()
{
   MikrotikDriver driver;
   SNMP_ObjectId deviceOid({ 1, 3, 6, 1, 4, 1, 14988, 1 });

   StartTest(_T("MikrotikDriver - bridge port numbers with dot1dBasePortTable"));
   MockSnmpTransport transport;
   AddMockInterface(&transport, 2, _T("ether2"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&transport, 4, _T("ether4"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&transport, 5, _T("ether5"), IFTYPE_ETHERNET_CSMACD);
   transport.setInteger(_T(".1.3.6.1.2.1.17.1.4.1.2.1"), 5);
   transport.setInteger(_T(".1.3.6.1.2.1.17.1.4.1.2.2"), 4);

   SnmpDeviceContext context(&transport);
   auto node = make_shared<TestObject>(503, _T("node"));
   DriverData *driverData = nullptr;
   driver.analyzeDevice(&context, deviceOid, node.get(), &driverData);

   // Server core sets port numbers from dot1dBasePortTable, driver should not set any
   InterfaceList *ifList = driver.getInterfaces(&context, node.get(), driverData, true);
   AssertNotNull(ifList);
   AssertEquals(ifList->size(), 3);
   for(int i = 0; i < ifList->size(); i++)
   {
      AssertEquals(ifList->get(i)->bridgePort, 0u);
      AssertEquals(ifList->get(i)->location.port, ifList->get(i)->index);
   }
   delete ifList;
   delete driverData;
   EndTest();

   StartTest(_T("MikrotikDriver - bridge port numbers without dot1dBasePortTable"));
   MockSnmpTransport noTableTransport;
   AddMockInterface(&noTableTransport, 2, _T("ether2"), IFTYPE_ETHERNET_CSMACD);
   AddMockInterface(&noTableTransport, 7, _T("bridge"), IFTYPE_BRIDGE);

   SnmpDeviceContext noTableContext(&noTableTransport);
   node = make_shared<TestObject>(504, _T("node"));
   driverData = nullptr;
   driver.analyzeDevice(&noTableContext, deviceOid, node.get(), &driverData);

   ifList = driver.getInterfaces(&noTableContext, node.get(), driverData, true);
   AssertNotNull(ifList);
   AssertEquals(ifList->size(), 2);
   AssertEquals(ifList->findByIfIndex(2)->bridgePort, 2u);
   AssertEquals(ifList->findByIfIndex(7)->bridgePort, 0u);
   delete ifList;
   delete driverData;
   EndTest();
}

/**
 * Test default NetworkDeviceDriver ARP cache retrieval
 */
static void TestDriverArpCache()
{
   StartTest(_T("NetworkDeviceDriver - getArpCache from ipNetToPhysicalTable"));
   MockSnmpTransport transport;
   static const BYTE mac1[6] = { 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0x01 };
   transport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.7.1.4.192.168.1.10"), mac1, 6);

   NetworkDeviceDriver driver;
   SnmpDeviceContext context(&transport);

   shared_ptr<ArpCache> arpCache = driver.getArpCache(&context, nullptr);
   AssertNotNull(arpCache.get());
   AssertEquals(arpCache->size(), 1);
   const ArpEntry *entry = arpCache->findByIP(InetAddress::parse(_T("192.168.1.10")));
   AssertNotNull(entry);
   AssertEquals(entry->ifIndex, 7u);
   AssertTrue(entry->macAddr.equals(MacAddress(mac1, 6)));

   MockSnmpTransport ciscoTransport;
   static const BYTE mac3[6] = { 0x00, 0x18, 0xAE, 0x7C, 0x16, 0x53 };
   static const BYTE mac4[6] = { 0x00, 0x18, 0xAE, 0x7E, 0x59, 0xC5 };
   static const BYTE mac5[6] = { 0x00, 0x18, 0xAE, 0x7E, 0x59, 0x62 };
   static const BYTE mac6[6] = { 0x00, 0x18, 0xAE, 0x7E, 0x59, 0xA9 };
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.1.192.168.30.33"), mac3, 6);   // IPv4 as reported by Cisco Firepower
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.2.254.128.0.0.0.0.0.0.2.24.174.255.254.126.89.197"), mac4, 6);   // IPv6 without length octet
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.2.16.32.1.13.184.0.0.0.0.0.0.0.0.0.0.0.1"), mac5, 6);   // IPv6 with length octet
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.3.8.10.1.2.3.0.0.0.17"), mac6, 6);   // ipv4z with zone index
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.1.4.10.9"), mac6, 6);   // truncated IPv4 address, must be ignored
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.1.192.168.30.34.99"), mac6, 6);   // extra index element, must be ignored
   ciscoTransport.setBytes(_T(".1.3.6.1.2.1.4.35.1.4.17.16.10.9.9.9"), mac6, 6);   // unknown address type (dns), must be ignored

   SnmpDeviceContext ciscoContext(&ciscoTransport);
   arpCache = driver.getArpCache(&ciscoContext, nullptr);
   AssertNotNull(arpCache.get());
   AssertEquals(arpCache->size(), 4);
   entry = arpCache->findByIP(InetAddress::parse(_T("192.168.30.33")));
   AssertNotNull(entry);
   AssertEquals(entry->ifIndex, 17u);
   AssertTrue(entry->macAddr.equals(MacAddress(mac3, 6)));
   entry = arpCache->findByIP(InetAddress::parse(_T("fe80::218:aeff:fe7e:59c5")));
   AssertNotNull(entry);
   AssertTrue(entry->macAddr.equals(MacAddress(mac4, 6)));
   entry = arpCache->findByIP(InetAddress::parse(_T("2001:db8::1")));
   AssertNotNull(entry);
   AssertTrue(entry->macAddr.equals(MacAddress(mac5, 6)));
   entry = arpCache->findByIP(InetAddress::parse(_T("10.1.2.3")));
   AssertNotNull(entry);
   AssertTrue(entry->macAddr.equals(MacAddress(mac6, 6)));
   AssertNull(arpCache->findByIP(InetAddress::parse(_T("4.10.9.9"))));
   AssertNull(arpCache->findByIP(InetAddress::parse(_T("10.9.9.9"))));
   AssertNull(arpCache->findByIP(InetAddress::parse(_T("192.168.30.34"))));
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getArpCache fallback to ipNetToMediaTable"));
   MockSnmpTransport legacyTransport;
   static const BYTE mac2[6] = { 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0x02 };
   legacyTransport.setBytes(_T(".1.3.6.1.2.1.4.22.1.2.3.10.0.0.99"), mac2, 6);

   SnmpDeviceContext legacyContext(&legacyTransport);
   arpCache = driver.getArpCache(&legacyContext, nullptr);
   AssertNotNull(arpCache.get());
   AssertEquals(arpCache->size(), 1);
   entry = arpCache->findByIP(InetAddress::parse(_T("10.0.0.99")));
   AssertNotNull(entry);
   AssertEquals(entry->ifIndex, 3u);
   AssertTrue(entry->macAddr.equals(MacAddress(mac2, 6)));
   EndTest();

   StartTest(_T("NetworkDeviceDriver - getArpCache with no ARP data"));
   MockSnmpTransport emptyTransport;
   SnmpDeviceContext emptyContext(&emptyTransport);
   arpCache = driver.getArpCache(&emptyContext, nullptr);
   AssertNull(arpCache.get());
   EndTest();
}

/**
 * Test default NetworkDeviceDriver capabilities and simple SNMP probes
 */
static void TestDriverDefaults()
{
   StartTest(_T("NetworkDeviceDriver - capability defaults"));
   NetworkDeviceDriver driver;
   auto node = make_shared<TestObject>(503, _T("node"));

   AssertEquals(driver.getName(), _T("GENERIC"));
   AssertEquals(driver.getVersion(), NETXMS_VERSION_STRING);
   AssertNull(driver.getCustomTestOID());
   AssertEquals(driver.getSupportedTransports(), static_cast<uint32_t>(NDD_TRANSPORT_SNMP));
   AssertEquals(driver.getRequiredTransports(), static_cast<uint32_t>(NDD_TRANSPORT_SNMP));
   AssertEquals(driver.isPotentialDevice(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 9999 })), 1);
   MockSnmpTransport probeTransport;
   SnmpDeviceContext snmpContext(&probeTransport);
   AssertTrue(driver.isDeviceSupported(&snmpContext, SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 9999 })));
   SnmpDeviceContext noSnmpContext(nullptr);
   AssertFalse(driver.isDeviceSupported(&noSnmpContext, SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 9999 })));
   AssertFalse(driver.hasMetrics());
   AssertEquals(driver.getModulesOrientation(nullptr, node.get(), nullptr), NDD_ORIENTATION_HORIZONTAL);
   AssertEquals(driver.getClusterMode(nullptr, node.get(), nullptr), CLUSTER_MODE_STANDALONE);
   AssertFalse(driver.isLldpRemTableUsingIfIndex(node.get(), nullptr));
   AssertTrue(driver.isValidLldpRemLocalPortNum(node.get(), nullptr));
   AssertFalse(driver.isFdbUsingIfIndex(node.get(), nullptr));
   AssertFalse(driver.isWirelessAccessPoint(nullptr, node.get(), nullptr));
   AssertFalse(driver.isEntityMibEmulationSupported(nullptr, node.get(), nullptr));
   AssertNull(driver.buildComponentTree(nullptr, node.get(), nullptr).get());
   EndTest();

   StartTest(_T("NetworkDeviceDriver - is8021xSupported"));
   MockSnmpTransport transport;
   transport.setInteger(_T(".1.0.8802.1.1.1.1.1.1.0"), 1);
   SnmpDeviceContext context(&transport);
   AssertTrue(driver.is8021xSupported(&context, node.get(), nullptr));

   MockSnmpTransport disabledTransport;
   disabledTransport.setInteger(_T(".1.0.8802.1.1.1.1.1.1.0"), 2);
   SnmpDeviceContext disabledContext(&disabledTransport);
   AssertFalse(driver.is8021xSupported(&disabledContext, node.get(), nullptr));

   MockSnmpTransport emptyTransport;
   SnmpDeviceContext emptyContext(&emptyTransport);
   AssertFalse(driver.is8021xSupported(&emptyContext, node.get(), nullptr));
   EndTest();
}

/**
 * Device context with NETCONF transport returning canned reply
 */
class MockNetconfDeviceContext : public DeviceContext
{
private:
   bool m_available;
   const char *m_reply;

public:
   StringBuffer lastRequest;

   MockNetconfDeviceContext(bool available, const char *reply) : m_available(available), m_reply(reply) {}

   virtual bool isSSHCommandChannelAvailable() override { return false; }
   virtual bool isSSHInteractiveChannelAvailable() override { return false; }
   virtual bool isSNMPAvailable() override { return false; }
   virtual bool isNETCONFAvailable() override { return m_available; }

   virtual SSHInteractiveChannel *getInteractiveSSH() override { return nullptr; }
   virtual bool executeSSHCommand(const char *command, ByteStream *output) override { return false; }
   virtual SNMP_Transport *getSNMPTransport() override { return nullptr; }
   virtual int executeNETCONFRequests(int count, const char * const *requests, char **replies, uint32_t timeout) override
   {
      memset(replies, 0, count * sizeof(char*));
      if (m_reply == nullptr)
         return -1;
      lastRequest.appendUtf8String(requests[0]);
      replies[0] = MemCopyStringA(m_reply);
      return 1;
   }
};

/**
 * Set software and firmware revisions of mock physical entity
 */
static void SetMockComponentRevisions(MockSnmpTransport *transport, uint32_t index, const wchar_t *software, const wchar_t *firmware)
{
   wchar_t oid[128];
   nx_swprintf(oid, 128, L".1.3.6.1.2.1.47.1.1.1.1.10.%u", index);
   transport->setString(oid, software);
   nx_swprintf(oid, 128, L".1.3.6.1.2.1.47.1.1.1.1.9.%u", index);
   transport->setString(oid, firmware);
}

/**
 * Test default implementation of NetworkDeviceDriver::getFirmwareInformation
 */
/**
 * Driver for device that reports version of its firmware in single SNMP object
 */
class SingleObjectFirmwareDriver : public NetworkDeviceDriver
{
public:
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override
   {
      return getFirmwareInformationFromSnmpObject(context, node, driverData, { 1, 3, 6, 1, 4, 1, 99999, 1, 2, 0 }, L"TestOS", firmware);
   }
};

static void TestDriverFirmware()
{
   NetworkDeviceDriver driver;
   auto node = make_shared<TestObject>(504, L"node");

   StartTest(L"NetworkDeviceDriver - firmware from ENTITY MIB chassis");
   MockSnmpTransport chassisTransport;
   AddMockComponent(&chassisTransport, 1, COMPONENT_CLASS_CHASSIS, 0, -1, L"chassis", L"Test Chassis", L"CH-1000", L"SN12345");
   AddMockComponent(&chassisTransport, 2, COMPONENT_CLASS_MODULE, 1, 1, L"module1", L"Module 1", L"M-100", L"SN0001");
   SetMockComponentRevisions(&chassisTransport, 1, L"  10.4.2 (build 77)  ", L"1.0.5");
   SetMockComponentRevisions(&chassisTransport, 2, L"9.9.9", L"8.8.8");
   SnmpDeviceContext chassisContext(&chassisTransport);
   StructArray<FirmwareInfo> firmware;
   AssertTrue(driver.getFirmwareInformation(&chassisContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 2);
   AssertTrue(firmware.get(0)->role == FirmwareRole::MAIN);
   AssertEquals(firmware.get(0)->componentIndex, -1);
   AssertEquals(firmware.get(0)->name, L"");
   AssertEquals(firmware.get(0)->platform, L"");
   AssertEquals(firmware.get(0)->version, L"10.4.2 (build 77)");
   AssertEquals(firmware.get(0)->raw, L"10.4.2 (build 77)");
   AssertTrue(firmware.get(1)->role == FirmwareRole::OTHER);
   AssertEquals(firmware.get(1)->componentIndex, -1);
   AssertEquals(firmware.get(1)->name, L"");
   AssertEquals(firmware.get(1)->platform, L"");
   AssertEquals(firmware.get(1)->version, L"1.0.5");
   AssertEquals(firmware.get(1)->raw, L"1.0.5");
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware from single chassis stack");
   MockSnmpTransport stackTransport;
   AddMockComponent(&stackTransport, 1, COMPONENT_CLASS_STACK, 0, -1, L"stack", L"Stack", L"", L"");
   AddMockComponent(&stackTransport, 2, COMPONENT_CLASS_CHASSIS, 1, 1, L"member1", L"Member 1", L"CH-1000", L"SN0001");
   AddMockComponent(&stackTransport, 3, COMPONENT_CLASS_MODULE, 2, 1, L"module1", L"Module 1", L"M-100", L"SN0002");
   SetMockComponentRevisions(&stackTransport, 1, L"", L"");
   SetMockComponentRevisions(&stackTransport, 2, L"16.11.0021", L"");
   SnmpDeviceContext stackContext(&stackTransport);
   firmware.clear();
   AssertTrue(driver.getFirmwareInformation(&stackContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 1);
   AssertTrue(firmware.get(0)->role == FirmwareRole::MAIN);
   AssertEquals(firmware.get(0)->version, L"16.11.0021");
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware from multi-chassis stack");
   AddMockComponent(&stackTransport, 4, COMPONENT_CLASS_CHASSIS, 1, 2, L"member2", L"Member 2", L"CH-1000", L"SN0003");
   SetMockComponentRevisions(&stackTransport, 1, L"17.1", L"");
   SetMockComponentRevisions(&stackTransport, 4, L"16.10.0001", L"");
   firmware.clear();
   AssertTrue(driver.getFirmwareInformation(&stackContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 1);
   AssertEquals(firmware.get(0)->version, L"17.1");
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware not reported by device");
   MockSnmpTransport emptyRevisionsTransport;
   AddMockComponent(&emptyRevisionsTransport, 65536, COMPONENT_CLASS_CHASSIS, 0, -1, L"chassis", L"Chassis", L"", L"");
   SetMockComponentRevisions(&emptyRevisionsTransport, 65536, L"", L"");
   SnmpDeviceContext emptyRevisionsContext(&emptyRevisionsTransport);
   firmware.clear();
   AssertTrue(driver.getFirmwareInformation(&emptyRevisionsContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);

   // Revision columns not implemented by device
   MockSnmpTransport noRevisionsTransport;
   AddMockComponent(&noRevisionsTransport, 1, COMPONENT_CLASS_CHASSIS, 0, -1, L"chassis", L"Chassis", L"", L"");
   SnmpDeviceContext noRevisionsContext(&noRevisionsTransport);
   AssertTrue(driver.getFirmwareInformation(&noRevisionsContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware with several root entities");
   // Power supplies without parent before the chassis
   MockSnmpTransport severalRootsTransport;
   AddMockComponent(&severalRootsTransport, 10, COMPONENT_CLASS_POWER_SUPPLY, 0, -1, L"psu1", L"PowerSupply", L"", L"");
   AddMockComponent(&severalRootsTransport, 20, COMPONENT_CLASS_POWER_SUPPLY, 0, -1, L"psu2", L"PowerSupply", L"", L"");
   AddMockComponent(&severalRootsTransport, 30, COMPONENT_CLASS_CHASSIS, 0, -1, L"chassis", L"X1008", L"X1008", L"SN0001");
   SetMockComponentRevisions(&severalRootsTransport, 10, L"", L"");
   SetMockComponentRevisions(&severalRootsTransport, 20, L"", L"");
   SetMockComponentRevisions(&severalRootsTransport, 30, L"3.0.1.9", L"1.0.0.25");
   SnmpDeviceContext severalRootsContext(&severalRootsTransport);
   firmware.clear();
   AssertTrue(driver.getFirmwareInformation(&severalRootsContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 2);
   AssertEquals(firmware.get(0)->version, L"3.0.1.9");
   AssertEquals(firmware.get(1)->version, L"1.0.0.25");
   firmware.clear();
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware not available");
   // Root entity is neither chassis nor stack
   MockSnmpTransport moduleRootTransport;
   AddMockComponent(&moduleRootTransport, 1, COMPONENT_CLASS_MODULE, 0, -1, L"module", L"Module", L"", L"");
   SetMockComponentRevisions(&moduleRootTransport, 1, L"1.0", L"1.0");
   SnmpDeviceContext moduleRootContext(&moduleRootTransport);
   AssertTrue(driver.getFirmwareInformation(&moduleRootContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);

   // No entity without parent
   MockSnmpTransport noRootTransport;
   AddMockComponent(&noRootTransport, 1, COMPONENT_CLASS_CHASSIS, 2, -1, L"chassis", L"Chassis", L"", L"");
   SetMockComponentRevisions(&noRootTransport, 1, L"1.0", L"1.0");
   SnmpDeviceContext noRootContext(&noRootTransport);
   AssertTrue(driver.getFirmwareInformation(&noRootContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);

   // ENTITY MIB not supported
   MockSnmpTransport noEntityMibTransport;
   noEntityMibTransport.setString(L".1.3.6.1.2.1.1.1.0", L"Test device");
   SnmpDeviceContext noEntityMibContext(&noEntityMibTransport);
   AssertTrue(driver.getFirmwareInformation(&noEntityMibContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware cannot be read");
   // SNMP not available
   SnmpDeviceContext noSnmpContext(nullptr);
   AssertFalse(driver.getFirmwareInformation(&noSnmpContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);
   EndTest();

   StartTest(L"NetworkDeviceDriver - firmware version in single SNMP object");
   SingleObjectFirmwareDriver singleObjectDriver;
   MockSnmpTransport singleObjectTransport;
   singleObjectTransport.setString(L".1.3.6.1.4.1.99999.1.2.0", L" V5.7 build 20100316 ");
   AddMockComponent(&singleObjectTransport, 1, COMPONENT_CLASS_CHASSIS, 0, -1, L"chassis", L"Test Chassis", L"CH-1000", L"SN12345");
   SetMockComponentRevisions(&singleObjectTransport, 1, L"1.2.3", L"0.9");
   SnmpDeviceContext singleObjectContext(&singleObjectTransport);
   firmware.clear();
   AssertTrue(singleObjectDriver.getFirmwareInformation(&singleObjectContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 1);
   AssertTrue(firmware.get(0)->role == FirmwareRole::MAIN);
   AssertEquals(firmware.get(0)->componentIndex, -1);
   AssertEquals(firmware.get(0)->name, L"TestOS");
   AssertEquals(firmware.get(0)->platform, L"");
   AssertEquals(firmware.get(0)->version, L"V5.7 build 20100316");
   AssertEquals(firmware.get(0)->raw, L"V5.7 build 20100316");

   // Generic implementation is used if device does not have the object or it is empty
   firmware.clear();
   AssertTrue(singleObjectDriver.getFirmwareInformation(&chassisContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 2);
   AssertEquals(firmware.get(0)->name, L"");
   AssertEquals(firmware.get(0)->version, L"10.4.2 (build 77)");

   singleObjectTransport.setString(L".1.3.6.1.4.1.99999.1.2.0", L"  ");
   firmware.clear();
   AssertTrue(singleObjectDriver.getFirmwareInformation(&singleObjectContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 2);
   AssertEquals(firmware.get(0)->version, L"1.2.3");

   firmware.clear();
   AssertFalse(singleObjectDriver.getFirmwareInformation(&noSnmpContext, node.get(), nullptr, &firmware));
   AssertEquals(firmware.size(), 0);
   EndTest();

   StartTest(L"Firmware role names");
   AssertEquals(FirmwareRoleName(FirmwareRole::MAIN), L"main");
   AssertEquals(FirmwareRoleName(FirmwareRole::PATCH), L"patch");
   AssertEquals(FirmwareRoleName(FirmwareRole::BOOTLOADER), L"bootloader");
   AssertEquals(FirmwareRoleName(FirmwareRole::MGMT_CONTROLLER), L"management-controller");
   AssertEquals(FirmwareRoleName(FirmwareRole::OTHER), L"other");
   EndTest();
}

/**
 * Test generic NETCONF configuration backup in base driver
 */
static void TestDriverNetconfBackup()
{
   StartTest(_T("NetworkDeviceDriver - NETCONF configuration backup"));
   NetworkDeviceDriver driver;

   MockNetconfDeviceContext unavailable(false, nullptr);
   AssertFalse(driver.isConfigBackupSupported(&unavailable));
   ByteStream output;
   AssertFalse(driver.getRunningConfig(&unavailable, &output));

   MockNetconfDeviceContext context(true,
      "<rpc-reply xmlns=\"urn:ietf:params:xml:ns:netconf:base:1.0\" xmlns:ex=\"urn:example:ext\" message-id=\"1\">"
      "<data><system xmlns=\"urn:example:system\"><hostname>router1</hostname><ex:location>lab</ex:location></system></data>"
      "</rpc-reply>");
   AssertTrue(driver.isConfigBackupSupported(&context));
   AssertTrue(driver.getRunningConfig(&context, &output));
   AssertTrue(_tcsstr(context.lastRequest, _T("<running/>")) != nullptr);

   output.write('\0');
   pugi::xml_document document;
   AssertTrue(document.load_string(reinterpret_cast<const char*>(output.buffer())));
   pugi::xml_node root = document.document_element();
   AssertTrue(!strcmp(root.name(), "data"));
   AssertTrue(!strcmp(root.attribute("xmlns").as_string(), "urn:ietf:params:xml:ns:netconf:base:1.0"));
   AssertTrue(!strcmp(root.attribute("xmlns:ex").as_string(), "urn:example:ext"));
   AssertFalse(root.attribute("message-id"));
   AssertTrue(!strcmp(root.child("system").child_value("hostname"), "router1"));
   EndTest();

   StartTest(_T("NetworkDeviceDriver - NETCONF configuration backup failures"));
   MockNetconfDeviceContext errorContext(true,
      "<rpc-reply xmlns=\"urn:ietf:params:xml:ns:netconf:base:1.0\" message-id=\"1\">"
      "<rpc-error><error-type>application</error-type><error-tag>access-denied</error-tag><error-severity>error</error-severity></rpc-error>"
      "</rpc-reply>");
   ByteStream errorOutput;
   AssertFalse(driver.getRunningConfig(&errorContext, &errorOutput));

   MockNetconfDeviceContext emptyContext(true, "<rpc-reply xmlns=\"urn:ietf:params:xml:ns:netconf:base:1.0\" message-id=\"1\"><data/></rpc-reply>");
   ByteStream emptyOutput;
   AssertFalse(driver.getRunningConfig(&emptyContext, &emptyOutput));

   MockNetconfDeviceContext failedContext(true, nullptr);
   ByteStream failedOutput;
   AssertFalse(driver.getRunningConfig(&failedContext, &failedOutput));
   EndTest();
}

/**
 * Make time_t for local midnight of given date
 */
static time_t MakeDay(int year, int month, int day)
{
   struct tm t;
   memset(&t, 0, sizeof(t));
   t.tm_year = year - 1900;
   t.tm_mon = month - 1;
   t.tm_mday = day;
   t.tm_isdst = -1;
   return mktime(&t);
}

/**
 * Thread-safe localtime
 */
static void LocalTime(time_t t, struct tm *result)
{
#if HAVE_LOCALTIME_R
   localtime_r(&t, result);
#elif defined(_WIN32)
   localtime_s(result, &t);
#else
   *result = *localtime(&t);
#endif
}

/**
 * Get day of week for day given by its local midnight
 */
static int DayOfWeek(time_t day)
{
   struct tm t;
   LocalTime(day + 43200, &t);
   return t.tm_wday;
}

/**
 * Get day of month for day given by its local midnight
 */
static int DayOfMonth(time_t day)
{
   struct tm t;
   LocalTime(day + 43200, &t);
   return t.tm_mday;
}

/**
 * Build daily activity series of dayCount days ending the day before 2026-07-27
 */
static void BuildActivitySeries(StructArray<DailyActivitySample> *series, int dayCount, double (*value)(time_t day))
{
   series->clear();
   time_t end = MakeDay(2026, 7, 27);   // exclusive
   for(int i = dayCount; i >= 1; i--)
   {
      struct tm t;
      LocalTime(end + 43200, &t);
      t.tm_mday -= i;
      t.tm_hour = 0;
      t.tm_min = 0;
      t.tm_sec = 0;
      t.tm_isdst = -1;
      DailyActivitySample s;
      s.day = mktime(&t);
      s.value = value(s.day);
      series->add(&s);
   }
}

static double ActivityFlatHundred(time_t day) { return 100.0; }
static double ActivitySundayDip(time_t day) { return (DayOfWeek(day) == 0) ? 20.0 : 100.0; }
static double ActivityPayday(time_t day) { return (DayOfMonth(day) == 25) ? 300.0 : 100.0; }
static double ActivityStepTrend(time_t day) { return (day >= MakeDay(2026, 7, 13)) ? 150.0 : 100.0; }
static double ActivityStepDrop(time_t day) { return (day >= MakeDay(2026, 7, 13)) ? 100.0 : 150.0; }

/**
 * Adjustment hook halving every day's forecast
 */
class HalvingAdjustment : public ForecastAdjustment
{
public:
   virtual double getFactor(time_t day) const override { return 0.5; }
};

/**
 * Test holiday calendar
 */
static void TestHolidayCalendar()
{
   StartTest(_T("HolidayCalendar: list parsing"));
   HolidayCalendar holidays;
   AssertTrue(holidays.parse(L"12-25, 01-01, 2026-08-05"));
   AssertFalse(holidays.isEmpty());
   AssertFalse(holidays.parse(L"12-25,13-40"));   // malformed entry reported
   AssertFalse(holidays.parse(L"12-25 01-01"));   // wrong separator must not pass as prefix match
   AssertFalse(holidays.parse(L"12-25;01-01"));
   AssertFalse(holidays.parse(L"02-30"));         // calendar-impossible dates
   AssertFalse(holidays.parse(L"04-31"));
   AssertFalse(holidays.parse(L"2027-02-29"));    // not a leap year
   AssertTrue(holidays.parse(L"02-29,2028-02-29"));
   AssertTrue(holidays.parse(L""));
   AssertTrue(holidays.isEmpty());
   EndTest();

   StartTest(_T("HolidayCalendar: date matching"));
   AssertTrue(holidays.parse(L"12-25,2026-08-05"));
   struct tm d;
   time_t noon = MakeDay(2026, 12, 25) + 43200;
   LocalTime(noon, &d);
   AssertTrue(holidays.contains(d));    // recurring
   noon = MakeDay(2027, 12, 25) + 43200;
   LocalTime(noon, &d);
   AssertTrue(holidays.contains(d));    // recurring in any year
   noon = MakeDay(2026, 8, 5) + 43200;
   LocalTime(noon, &d);
   AssertTrue(holidays.contains(d));    // one-off
   noon = MakeDay(2027, 8, 5) + 43200;
   LocalTime(noon, &d);
   AssertFalse(holidays.contains(d));   // one-off bound to its year
   noon = MakeDay(2026, 8, 6) + 43200;
   LocalTime(noon, &d);
   AssertFalse(holidays.contains(d));
   EndTest();

   StartTest(_T("HolidayCalendar: day of week parsing"));
   AssertEquals(HolidayCalendar::parseDayOfWeek(L"Sunday"), 0);
   AssertEquals(HolidayCalendar::parseDayOfWeek(L"mon"), 1);
   AssertEquals(HolidayCalendar::parseDayOfWeek(L" Friday "), 5);
   AssertEquals(HolidayCalendar::parseDayOfWeek(L"6"), 6);
   AssertEquals(HolidayCalendar::parseDayOfWeek(L"noday"), -1);
   AssertEquals(HolidayCalendar::parseDayOfWeek(L"7"), -1);
   EndTest();
}

/**
 * Test daily activity forecaster learning and threshold crossing prediction
 */
static void TestDailyActivityForecaster()
{
   time_t now = MakeDay(2026, 7, 27) + 6 * 3600;   // 2026-07-27 06:00 local (a Monday)
   HolidayCalendar noHolidays;
   StructArray<DailyActivitySample> series;

   StartTest(_T("DailyActivityForecaster: flat activity"));
   DailyActivityForecaster flat;
   BuildActivitySeries(&series, 56, ActivityFlatHundred);
   flat.learn(series, now);
   AssertTrue(flat.isValid());
   AssertTrue(flat.hasFactors());
   AssertEquals(flat.getSampleCount(), 56);
   AssertTrue(fabs(flat.getBaseline() - 100.0) < 0.01);
   for(int d = 0; d < 7; d++)
      AssertTrue(fabs(flat.getDowFactor(d) - 1.0) < 0.02);
   EndTest();

   StartTest(_T("DailyActivityForecaster: threshold crossing prediction"));
   // 450 units left at 06:00 with 100/day: crossing in ~4.5 days
   time_t crossing = flat.predictThresholdCrossing(450.0, now, noHolidays);
   AssertTrue(crossing != 0);
   double daysLeft = static_cast<double>(crossing - now) / 86400.0;
   AssertTrue((daysLeft > 4.0) && (daysLeft < 5.0));
   AssertTrue(flat.predictThresholdCrossing(100.0, now, noHolidays) < flat.predictThresholdCrossing(600.0, now, noHolidays));
   AssertEquals(static_cast<int64_t>(flat.predictThresholdCrossing(0.0, now, noHolidays)), static_cast<int64_t>(now));      // already crossed
   EndTest();

   StartTest(_T("DailyActivityForecaster: forecast horizon"));
   // At 100/day from 06:00 the walk can accumulate at most 8975 within the 90-day horizon
   AssertTrue(flat.predictThresholdCrossing(100.0 * 88, now, noHolidays) != 0);
   AssertEquals(static_cast<int64_t>(flat.predictThresholdCrossing(100.0 * 90, now, noHolidays)), static_cast<int64_t>(0));
   AssertEquals(static_cast<int64_t>(flat.predictThresholdCrossing(100.0 * 200, now, noHolidays)), static_cast<int64_t>(0));
   EndTest();

   StartTest(_T("DailyActivityForecaster: negative samples ignored"));
   DailyActivityForecaster glitch;
   BuildActivitySeries(&series, 56, ActivityFlatHundred);
   series.get(30)->value = -5000.0;   // e.g. counter reset seen as negative activity
   glitch.learn(series, now);
   AssertEquals(glitch.getSampleCount(), 55);
   AssertTrue(fabs(glitch.getBaseline() - 100.0) < 0.01);
   crossing = glitch.predictThresholdCrossing(450.0, now, noHolidays);
   AssertTrue(crossing != 0);
   daysLeft = static_cast<double>(crossing - now) / 86400.0;
   AssertTrue((daysLeft > 4.0) && (daysLeft < 5.0));
   EndTest();

   StartTest(_T("DailyActivityForecaster: day of week factors"));
   DailyActivityForecaster dip;
   BuildActivitySeries(&series, 56, ActivitySundayDip);
   dip.learn(series, now);
   AssertTrue(dip.getDowFactor(0) < 0.6);
   AssertTrue(dip.getDowFactor(3) > dip.getDowFactor(0));
   time_t sunday = MakeDay(2026, 8, 2);
   time_t monday = MakeDay(2026, 8, 3);
   AssertTrue(dip.dailyForecast(sunday, noHolidays) < 0.7 * dip.dailyForecast(monday, noHolidays));
   EndTest();

   StartTest(_T("DailyActivityForecaster: day of month factors"));
   DailyActivityForecaster payday;
   BuildActivitySeries(&series, 168, ActivityPayday);
   payday.learn(series, now);
   AssertTrue(payday.getDomFactor(25) > 1.3);
   AssertTrue(payday.getDomFactor(10) < 1.1);
   EndTest();

   StartTest(_T("DailyActivityForecaster: day of month factors unbiased by trend"));
   // A recent level shift must not push all DOM factors in the same direction:
   // their sample-weighted mean stays 1.0
   DailyActivityForecaster trend;
   BuildActivitySeries(&series, 56, ActivityStepTrend);
   trend.learn(series, now);
   double factorSum = 0, weightSum = 0;
   for(int d = 1; d <= 31; d++)
   {
      factorSum += trend.getDomFactor(d) * trend.getDomWeight(d);
      weightSum += trend.getDomWeight(d);
   }
   AssertTrue(weightSum > 0);
   AssertTrue(fabs(factorSum / weightSum - 1.0) < 0.001);
   EndTest();

   StartTest(_T("DailyActivityForecaster: recency weighting"));
   // Same step series: 42 days at 100 followed by 14 days at 150, so an
   // unweighted mean would be 112.5 - the baseline must sit well above it
   AssertTrue(trend.getBaseline() > 120.0);
   AssertTrue(trend.getBaseline() < 150.0);

   // Mirrored series (level drops instead of rising, unweighted mean 137.5)
   DailyActivityForecaster decline;
   BuildActivitySeries(&series, 56, ActivityStepDrop);
   decline.learn(series, now);
   AssertTrue(decline.getBaseline() < 130.0);
   AssertTrue(decline.getBaseline() > 100.0);

   // Half-life controls how fast older days are discounted: a very long one
   // degenerates to the unweighted mean, a short one tracks the recent level
   DailyActivityForecasterConfig fastConfig;
   fastConfig.recencyHalfLifeDays = 3.0;
   DailyActivityForecaster fast(fastConfig);
   DailyActivityForecasterConfig slowConfig;
   slowConfig.recencyHalfLifeDays = 1000.0;
   DailyActivityForecaster slow(slowConfig);
   BuildActivitySeries(&series, 56, ActivityStepTrend);
   fast.learn(series, now);
   slow.learn(series, now);
   AssertTrue(fast.getBaseline() > trend.getBaseline());
   AssertTrue(trend.getBaseline() > slow.getBaseline());
   AssertTrue(fabs(slow.getBaseline() - 112.5) < 1.0);
   EndTest();

   StartTest(_T("DailyActivityForecaster: holiday substitution"));
   HolidayCalendar holidays;
   AssertTrue(holidays.parse(L"2026-08-05"));   // a Wednesday
   // DOW factor substituted with reference day's (Sunday), DOM factor of the 5th still applies
   double holidayForecast = dip.dailyForecast(MakeDay(2026, 8, 5), holidays);
   double expected = dip.getBaseline() * dip.getDowFactor(0) * dip.getDomFactor(5);
   AssertTrue(fabs(holidayForecast - expected) < 0.001);
   AssertTrue(holidayForecast < 0.7 * dip.dailyForecast(MakeDay(2026, 8, 5), noHolidays));
   EndTest();

   StartTest(_T("DailyActivityForecaster: adjustment hook"));
   HalvingAdjustment halved;
   AssertTrue(fabs(flat.dailyForecast(monday, noHolidays, &halved) - 50.0) < 0.01);
   crossing = flat.predictThresholdCrossing(450.0, now, noHolidays, &halved);
   AssertTrue(crossing != 0);
   daysLeft = static_cast<double>(crossing - now) / 86400.0;
   AssertTrue((daysLeft > 8.5) && (daysLeft < 9.5));   // half the activity, twice the time
   EndTest();

   StartTest(_T("DailyActivityForecaster: custom configuration"));
   DailyActivityForecasterConfig config;
   config.horizonDays = 10;
   DailyActivityForecaster shortHorizon(config);
   BuildActivitySeries(&series, 56, ActivityFlatHundred);
   shortHorizon.learn(series, now);
   AssertEquals(shortHorizon.getConfig().horizonDays, 10);   // configuration survives learn()
   AssertTrue(shortHorizon.predictThresholdCrossing(450.0, now, noHolidays) != 0);
   AssertEquals(static_cast<int64_t>(shortHorizon.predictThresholdCrossing(100.0 * 15, now, noHolidays)), static_cast<int64_t>(0));
   EndTest();

   StartTest(_T("DailyActivityForecaster: cold start"));
   DailyActivityForecaster cold;
   BuildActivitySeries(&series, 3, ActivityFlatHundred);
   cold.learn(series, now);
   AssertFalse(cold.isValid());
   AssertEquals(static_cast<int64_t>(cold.predictThresholdCrossing(450.0, now, noHolidays)), static_cast<int64_t>(0));
   DailyActivityForecaster shallow;
   BuildActivitySeries(&series, 10, ActivitySundayDip);
   shallow.learn(series, now);
   AssertTrue(shallow.isValid());
   AssertFalse(shallow.hasFactors());
   AssertTrue(shallow.predictThresholdCrossing(450.0, now, noHolidays) != 0);
   DailyActivityForecaster empty;
   AssertFalse(empty.isValid());
   AssertEquals(static_cast<int64_t>(empty.predictThresholdCrossing(100.0, now, noHolidays)), static_cast<int64_t>(0));
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

#ifdef _WIN32
   // InetAddress::parse() uses WSAStringToAddress(), which fails until Winsock
   // is initialized
   WSADATA wsaData;
   WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

   TestNObjectHierarchy();
   TestNObjectCustomAttributes();
   TestNObjectCustomAttributeInheritance();
   TestNObjectCustomAttributeConflicts();
   TestNObjectCustomAttributeIndirectInheritance();
   TestNObjectCustomAttributesFromMessage();
   TestVlanList();
   TestComponentTree();
   TestHostMibStorageEntry();
   TestXmlNodeToJson();
   TestInterfaceList();
   TestArpCache();
   TestAgentErrorMappings();
   TestMockSnmpTransport();
   TestBuildComponentTree();
   TestHostMibDriverData();
   TestDriverInterfaces();
   TestDriverLinkAggregation();
   TestDriverInterfaceState();
   TestDriverVlans();
   TestArubaCXDriverVlans();
   TestMikrotikDriverBridgePorts();
   TestDriverArpCache();
   TestDriverDefaults();
   TestDriverFirmware();
   TestDriverNetconfBackup();
   TestHolidayCalendar();
   TestDailyActivityForecaster();

   // Shared test vectors are installed with the tests; alternative location can be given as argument
   char vectorFile[MAX_PATH];
   if (argc > 1)
   {
      strlcpy(vectorFile, argv[1], MAX_PATH);
   }
   else
   {
      TCHAR path[MAX_PATH];
      GetNetXMSDirectory(nxDirShare, path);
      _tcslcat(path, FS_PATH_SEPARATOR _T("test-data") FS_PATH_SEPARATOR _T("vuln-schemes.json"), MAX_PATH);
      wchar_to_mb(path, -1, vectorFile, MAX_PATH);
   }
   TestFirmwareVersions(vectorFile);
   TestAgentPolicyInfo();
#ifdef WITH_ED25519
   TestEd25519();
   TestSignedBundles();
#endif
   return 0;
}
