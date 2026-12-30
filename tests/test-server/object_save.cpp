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
** File: object_save.cpp
**
** Tests for saving of modified objects by object syncer
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <server_console.h>
#include <testtools.h>

/**
 * Module data with user-defined save handler. Module data is saved after all other common object data.
 */
class SaveHook : public ModuleData
{
private:
   std::function<bool (int)> m_handler;
   VolatileCounter m_callCount;

public:
   SaveHook(std::function<bool (int)> handler) : m_handler(handler)
   {
      m_callCount = 0;
   }

   virtual bool saveToDatabase(DB_HANDLE hdb, uint32_t objectId) override
   {
      return m_handler(InterlockedIncrement(&m_callCount));
   }

   int getCallCount() const { return m_callCount; }
};

/**
 * Read value of custom attribute from database (empty string if there is no such attribute)
 */
static String ReadStoredAttribute(uint32_t objectId, const wchar_t *name)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT attr_value FROM object_custom_attributes WHERE object_id=%u AND attr_name='%s'", objectId, name);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   wchar_t buffer[256] = L"";
   if (DBGetNumRows(hResult) > 0)
      DBGetField(hResult, 0, 0, buffer, 256);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return String(buffer);
}

/**
 * Run object syncer until custom attribute with given value is stored in database
 */
static bool SyncAndWaitForAttribute(uint32_t objectId, const wchar_t *name, const wchar_t *value)
{
   StringBufferConsole console;
   for(int i = 0; i < 100; i++)
   {
      ProcessConsoleCommand(L"sync", &console);
      ThreadSleepMs(100);
      if (!wcscmp(ReadStoredAttribute(objectId, name), value))
         return true;
   }
   return false;
}

/**
 * Create container and insert it into object indexes
 */
static shared_ptr<Container> CreateTestObject(const wchar_t *name)
{
   shared_ptr<Container> object = make_shared<Container>();
   object->setName(name);
   NetObjInsert(object, true, false);
   return object;
}

/**
 * Test saving of modified objects
 */
void TestObjectSave()
{
   StartTest(L"Object save: change made while object is being saved");
   shared_ptr<Container> object = CreateTestObject(L"object-save-test-1");
   Container *p = object.get();
   SaveHook *hook = new SaveHook(
      [p] (int call) -> bool
      {
         // Custom attributes are already processed by current save operation at this point
         if (call == 1)
            p->setCustomAttribute(L"test", SharedString(L"new"), StateChange::IGNORE);
         return true;
      });
   object->setModuleData(L"TEST", hook);
   object->setCustomAttribute(L"test", SharedString(L"old"), StateChange::IGNORE);
   object->markAsModified(MODIFY_ALL);
   AssertTrue(SyncAndWaitForAttribute(object->getId(), L"test", L"new"));
   AssertTrue(hook->getCallCount() >= 1);
   object->deleteObject();
   EndTest();

   StartTest(L"Object save: changes are kept after failed save");
   object = CreateTestObject(L"object-save-test-2");
   hook = new SaveHook([] (int call) -> bool { return call > 1; });
   object->setModuleData(L"TEST", hook);
   object->setCustomAttribute(L"test", SharedString(L"value"), StateChange::IGNORE);
   object->markAsModified(MODIFY_ALL);
   AssertTrue(SyncAndWaitForAttribute(object->getId(), L"test", L"value"));
   AssertTrue(hook->getCallCount() >= 2);
   object->deleteObject();
   EndTest();
}
