/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: objtools.cpp
**
** Unit tests for masking of object tool input fields in audit log text.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Text without masked fields
 */
static void TestAuditTextWithoutMask()
{
   StartTest(_T("Object tool audit text - no masked fields"));

   StringMap fields;
   StringList names;
   AssertTrue(BuildAuditInputFieldsString(fields, nullptr).isEmpty());
   AssertTrue(BuildAuditInputFieldsString(fields, &names).isEmpty());

   fields.set(L"zone", L"1");
   fields.set(L"Address", L"a \"b\" c\\d");
   fields.set(L"empty", L"");
   const wchar_t *expected = L"; input fields: zone=\"1\", Address=\"a \\\"b\\\" c\\\\d\", empty=\"\"";
   AssertEquals(BuildAuditInputFieldsString(fields, nullptr).cstr(), expected);
   AssertEquals(BuildAuditInputFieldsString(fields, &names).cstr(), expected);

   EndTest();
}

/**
 * Masked fields are found by the same rule as in macro expansion (ignoring case)
 */
static void TestAuditTextWithMask()
{
   StartTest(_T("Object tool audit text - masked fields"));

   StringMap fields;
   fields.set(L"user", L"u1");
   fields.set(L"PASSWORD", L"secret");
   fields.set(L"\x041F\x0410\x0420\x041E\x041B\x042C", L"secret2");

   StringList names;
   names.add(L"password");
   names.add(L"\x043F\x0430\x0440\x043E\x043B\x044C");
   AssertEquals(BuildAuditInputFieldsString(fields, &names).cstr(),
         L"; input fields: user=\"u1\", password=\"******\", \x043F\x0430\x0440\x043E\x043B\x044C=\"******\"");

   // Source map must keep real values
   AssertEquals(fields.get(L"password"), L"secret");

   EndTest();
}

/**
 * Masked fields not present in request
 */
static void TestAuditTextMissingField()
{
   StartTest(_T("Object tool audit text - masked field not in request"));

   StringMap fields;
   fields.set(L"user", L"u1");

   StringList names;
   names.add(L"password");
   AssertEquals(BuildAuditInputFieldsString(fields, &names).cstr(), L"; input fields: user=\"u1\"");

   EndTest();
}

/**
 * Object tool masking tests
 */
void TestObjectToolMasking()
{
   TestAuditTextWithoutMask();
   TestAuditTextWithMask();
   TestAuditTextMissingField();
}
