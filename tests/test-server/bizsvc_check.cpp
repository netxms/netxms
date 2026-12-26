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
** File: bizsvc_check.cpp
**
** Tests for failure reason of business service checks
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Container with status that can be set directly
 */
class StatusTestContainer : public Container
{
public:
   StatusTestContainer() : Container(L"test-bizsvc-check-target") {}

   void forceStatus(int status)
   {
      lockProperties();
      m_status = status;
      unlockProperties();
   }
};

/**
 * Set status of target object and execute check
 */
static int ExecuteCheck(BusinessServiceCheck *check, const shared_ptr<StatusTestContainer>& target, int targetStatus)
{
   target->forceStatus(targetStatus);
   return check->execute(make_shared<BusinessServiceTicketData>());
}

/**
 * Test failure reason of business service check on state changes
 */
void TestBusinessServiceCheckFailureReason()
{
   StartTest(L"Business service check - failure reason");

   shared_ptr<StatusTestContainer> target = make_shared<StatusTestContainer>();
   NetObjInsert(target, true, false);

   // Object check with status threshold "major": warning and minor status of the object
   // degrade the check (state MINOR), major and critical status fail it (state CRITICAL)
   BusinessServiceCheck check(0, BusinessServiceCheckType::OBJECT, target->getId(), 0, L"test check", STATUS_MAJOR);

   AssertEquals(ExecuteCheck(&check, target, STATUS_NORMAL), STATUS_NORMAL);
   AssertEquals(check.getFailureReason(), L"");

   // NORMAL -> MINOR -> NORMAL
   AssertEquals(ExecuteCheck(&check, target, STATUS_WARNING), STATUS_MINOR);
   AssertEquals(check.getFailureReason(), L"Object status threshold violation");
   AssertEquals(ExecuteCheck(&check, target, STATUS_NORMAL), STATUS_NORMAL);
   AssertEquals(check.getFailureReason(), L"");

   // NORMAL -> CRITICAL -> MINOR -> NORMAL
   AssertEquals(ExecuteCheck(&check, target, STATUS_CRITICAL), STATUS_CRITICAL);
   AssertEquals(check.getFailureReason(), L"Object status threshold violation");
   AssertTrue(check.getCurrentTicket() != 0);
   AssertEquals(ExecuteCheck(&check, target, STATUS_MINOR), STATUS_MINOR);
   AssertEquals(check.getFailureReason(), L"Object status threshold violation");
   AssertEquals(check.getCurrentTicket(), static_cast<uint32_t>(0));
   AssertEquals(ExecuteCheck(&check, target, STATUS_NORMAL), STATUS_NORMAL);
   AssertEquals(check.getFailureReason(), L"");

   // MINOR -> CRITICAL -> NORMAL
   AssertEquals(ExecuteCheck(&check, target, STATUS_MINOR), STATUS_MINOR);
   AssertEquals(ExecuteCheck(&check, target, STATUS_MAJOR), STATUS_CRITICAL);
   AssertEquals(check.getFailureReason(), L"Object status threshold violation");
   AssertEquals(ExecuteCheck(&check, target, STATUS_NORMAL), STATUS_NORMAL);
   AssertEquals(check.getFailureReason(), L"");
   AssertEquals(check.getCurrentTicket(), static_cast<uint32_t>(0));

   target->deleteObject();
   EndTest();
}
