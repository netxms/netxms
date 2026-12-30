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
** File: test-libnxjava.cpp
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxjava.h>
#include <testtools.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(test-libnxjava)

/**
 * Arguments of last call to NewString()
 */
static jchar s_chars[64];
static jsize s_length = -1;

/**
 * Replacement for JNI function NewString() - records its arguments, so conversion can be tested without running JVM
 */
static jstring JNICALL RecordNewString(JNIEnv *env, const jchar *chars, jsize length)
{
   s_length = length;
   memcpy(s_chars, chars, std::min(static_cast<size_t>(length), sizeof(s_chars) / sizeof(jchar)) * sizeof(jchar));
   return reinterpret_cast<jstring>(s_chars);
}

/**
 * Check that last created Java string consists of given UTF-16 code units
 */
template<size_t N> static void CheckJavaString(jstring js, const jchar (&expected)[N])
{
   AssertNotNull(js);
   AssertEquals(static_cast<int32_t>(s_length), static_cast<int32_t>(N));
   AssertTrue(memcmp(s_chars, expected, sizeof(expected)) == 0);
}

/**
 * Test creation of Java strings from C strings
 */
static void TestJavaStringFromCString()
{
   JNINativeInterface_ functions;
   memset(&functions, 0, sizeof(functions));
   functions.NewString = RecordNewString;
   JNIEnv env;
   env.functions = &functions;

   static const jchar ascii[] = { 'a', 'b', 'c' };
   static const jchar cyrillic[] = { 0x041F, 0x0440, 'x' };
   static const jchar nonBMP[] = { 'a', 0xD83D, 0xDE00, 'b', 0xD83D, 0xDE01, 'c' };

   StartTest(_T("JavaStringFromCStringW"));
   AssertNull(JavaStringFromCStringW(&env, nullptr));
   CheckJavaString(JavaStringFromCStringW(&env, L"abc"), ascii);
   CheckJavaString(JavaStringFromCStringW(&env, L"\x041F\x0440x"), cyrillic);
   CheckJavaString(JavaStringFromCStringW(&env, L"a\U0001F600" L"b\U0001F601" L"c"), nonBMP);
   JavaStringFromCStringW(&env, L"");
   AssertEquals(static_cast<int32_t>(s_length), 0);
   EndTest();

   StartTest(_T("JavaStringFromCStringA"));
   AssertNull(JavaStringFromCStringA(&env, nullptr));
   CheckJavaString(JavaStringFromCStringA(&env, "abc"), ascii);
#ifndef _WIN32   // Conversion on Windows uses system ANSI code page and ignores SetDefaultCodepage()
   AssertTrue(SetDefaultCodepage("UTF-8"));
   CheckJavaString(JavaStringFromCStringA(&env, "\xD0\x9F\xD1\x80x"), cyrillic);
   CheckJavaString(JavaStringFromCStringA(&env, "a\xF0\x9F\x98\x80" "b\xF0\x9F\x98\x81" "c"), nonBMP);
#endif
   JavaStringFromCStringA(&env, "");
   AssertEquals(static_cast<int32_t>(s_length), 0);
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   TestJavaStringFromCString();
   return 0;
}
