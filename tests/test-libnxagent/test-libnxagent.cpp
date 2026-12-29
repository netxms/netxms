/*
** NetXMS agent library (libnxagent) unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <testtools.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(test-libnxagent)

void LIBNXAGENT_EXPORTABLE InitSubAgentAPI(
      void (*postEvent)(uint32_t, const TCHAR *, time_t),
      void (*postEvent2)(uint32_t, const TCHAR *, time_t, const StringMap &),
      void (*postEvent3)(uint32_t, const TCHAR *, time_t, const StringMap &, uint64_t),
      bool (*enumerateSessions)(EnumerationCallbackResult (*)(AbstractCommSession *, void *), void *),
      shared_ptr<AbstractCommSession> (*findServerSession)(uint64_t),
      bool (*pushData)(const TCHAR *, const TCHAR *, uint32_t, Timestamp),
      bool (*pushData2)(const TCHAR *, const TCHAR *, uint32_t, Timestamp, uint64_t),
      DB_HANDLE (*getLocalDatabaseHandle)(),
      const TCHAR *dataDirectory,
      void (*executeAction)(const TCHAR *, const StringList &),
      bool (*getScreenInfoForUserSession)(uint32_t, uint32_t *, uint32_t *, uint32_t *),
      void (*queueNotificationMessage)(NXCPMessage *),
      void (*registerProblem)(int, const TCHAR *, const TCHAR *),
      void (*unregisterProblem)(const TCHAR *),
      ThreadPool *timerThreadPool,
      void (*registerScreenshotProvider)(const TCHAR *, ScreenshotProviderCallback),
      void (*unregisterScreenshotProvider)(const TCHAR *)
   );

/**
 * Test metric argument substitution into exec form command
 */
static void TestCommandSubstitutionExecForm()
{
   StartTest(_T("Metric argument substitution - exec form"));

   // Value with enclosing quote character stays within element
   AssertEquals(SubstituteCommandArguments(_T("['/bin/cat', '$1']"), _T("F(\"it's\")")).cstr(), _T("['/bin/cat', 'it''s']"));
   AssertEquals(SubstituteCommandArguments(_T("['/bin/cat', '$1']"), _T("F(\"a', 'b\")")).cstr(), _T("['/bin/cat', 'a'', ''b']"));
   AssertEquals(SubstituteCommandArguments(_T("[\"/bin/cat\", \"$1\"]"), _T("F('say \"hi\"')")).cstr(), _T("[\"/bin/cat\", \"say \"\"hi\"\"\"]"));

   // Other quote character, comma and bracket are literal inside quoted element
   AssertEquals(SubstituteCommandArguments(_T("['/bin/cat', '$1']"), _T("F('a \"b\", c]')")).cstr(), _T("['/bin/cat', 'a \"b\", c]']"));
   AssertEquals(SubstituteCommandArguments(_T("[\"/bin/cat\", \"$1\"]"), _T("F(\"it's\")")).cstr(), _T("[\"/bin/cat\", \"it's\"]"));

   // Placeholder in the middle of element and doubled quote in template before it
   AssertEquals(SubstituteCommandArguments(_T("['/bin/x', 'don''t $1 me', '$2']"), _T("F(\"it's\", \"b'c\")")).cstr(),
         _T("['/bin/x', 'don''t it''s me', 'b''c']"));

   // Leading whitespace before opening bracket
   AssertEquals(SubstituteCommandArguments(_T("  ['/bin/cat', '$1']"), _T("F(\"it's\")")).cstr(), _T("  ['/bin/cat', 'it''s']"));

   // Unquoted placeholder is raw splice, and its quotes are taken into account for the rest of template
   AssertEquals(SubstituteCommandArguments(_T("['/bin/x', $1, '$2']"), _T("F(\"'a', 'b'\", \"it's\")")).cstr(),
         _T("['/bin/x', 'a', 'b', 'it''s']"));
   AssertEquals(SubstituteCommandArguments(_T("['/bin/x', $1 '$2']"), _T("F(\"'a\", \"it's\")")).cstr(),
         _T("['/bin/x', 'a 'it's']"));

   // $$ escape and missing argument
   AssertEquals(SubstituteCommandArguments(_T("['/bin/echo', '$$1', '$2']"), _T("F(\"x\")")).cstr(), _T("['/bin/echo', '$1', '']"));

   EndTest();
}

/**
 * Test metric argument substitution into shell form command
 */
static void TestCommandSubstitutionShellForm()
{
   StartTest(_T("Metric argument substitution - shell form"));

   AssertEquals(SubstituteCommandArguments(_T("/bin/cat '$1'"), _T("F(\"it's\")")).cstr(), _T("/bin/cat 'it's'"));
   AssertEquals(SubstituteCommandArguments(_T("echo $1 $2 $$"), _T("F(a, \"b c\")")).cstr(), _T("echo a b c $"));
   AssertEquals(SubstituteCommandArguments(_T("$1"), _T("F(\"['/bin/x', 'a']\")")).cstr(), _T("['/bin/x', 'a']"));

   EndTest();
}

/**
 * Test metric argument substitution into query
 */
static void TestQuerySubstitution()
{
   StartTest(_T("Metric argument substitution - query"));

   AssertEquals(SubstituteQueryArguments(_T("[.items[] | select(.name == \"$1\")]"), _T("F('a\"b')")).cstr(),
         _T("[.items[] | select(.name == \"a\"b\")]"));
   AssertEquals(SubstituteQueryArguments(_T("/root/item[@name='$1']/$$"), _T("F(\"it's\")")).cstr(), _T("/root/item[@name='it's']/$"));

   EndTest();
}

/**
 * Test action argument substitution
 */
static void TestActionSubstitution()
{
   StartTest(_T("Action argument substitution"));

   StringList args;
   args.add(_T("nginx', '--no-block"));
   args.add(_T("$1"));
   AssertEquals(SubstituteActionArguments(_T("['/usr/bin/systemctl', 'restart', '$1']"), args).cstr(),
         _T("['/usr/bin/systemctl', 'restart', 'nginx'', ''--no-block']"));

   // Value is not expanded again
   AssertEquals(SubstituteActionArguments(_T("['/bin/echo', '$2', '$1']"), args).cstr(),
         _T("['/bin/echo', '$1', 'nginx'', ''--no-block']"));

   // Placeholder without argument, shell variables and $$ are kept as is
   AssertEquals(SubstituteActionArguments(_T("echo $3 $HOME $$ $$1 $"), args).cstr(), _T("echo $3 $HOME $$ $nginx', '--no-block $"));

   // Arguments after 9th are not available
   StringList many;
   for(int i = 1; i <= 10; i++)
   {
      TCHAR buffer[16];
      _sntprintf(buffer, 16, _T("a%d"), i);
      many.add(buffer);
   }
   AssertEquals(SubstituteActionArguments(_T("$1 $9 $:"), many).cstr(), _T("a1 a9 $:"));

   EndTest();
}

#ifndef _WIN32

/**
 * Test that substituted values reach started process as exactly one argument each
 */
static void TestExecFormArgumentBoundaries()
{
   StartTest(_T("Exec form argument boundaries"));

   StringList args;
   args.add(_T("it's"));
   args.add(_T("a', 'b"));
   args.add(_T("x\"y"));
   String cmdLine = SubstituteActionArguments(_T("['/bin/sh', '-c', 'for a; do echo \"<$a>\"; done', 'sh', '$1', '$2', \"$3\"]"), args);

   LineOutputProcessExecutor executor(cmdLine);
   AssertTrue(executor.execute());
   AssertTrue(executor.waitForCompletion(10000));
   const StringList& output = executor.getData();
   AssertEquals(output.size(), 3);
   AssertEquals(output.get(0), _T("<it's>"));
   AssertEquals(output.get(1), _T("<a', 'b>"));
   AssertEquals(output.get(2), _T("<x\"y>"));

   EndTest();
}

#endif

/**
 * Last value passed to push callback
 */
static TCHAR s_pushedValue[256] = _T("");

/**
 * Push callback that saves value
 */
static bool SavePushedValue(const TCHAR *parameter, const TCHAR *value, uint32_t objectId, Timestamp timestamp)
{
   _tcslcpy(s_pushedValue, value, 256);
   return true;
}

/**
 * Push double value and check its text form
 */
static void CheckPushedDouble(double value, const TCHAR *expected)
{
   AssertTrue(AgentPushParameterDataDouble(_T("Test.Metric"), value));
   AssertEquals(s_pushedValue, expected);
   AssertTrue(_tcstod(s_pushedValue, nullptr) == value);
}

/**
 * Test formatting of pushed floating point values
 */
static void TestPushDouble()
{
   StartTest(_T("Push of floating point values"));

   InitSubAgentAPI(nullptr, nullptr, nullptr, nullptr, nullptr, SavePushedValue, nullptr, nullptr, nullptr,
         nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

   CheckPushedDouble(0, _T("0"));
   CheckPushedDouble(42, _T("42"));
   CheckPushedDouble(0.1, _T("0.1"));
   CheckPushedDouble(-2.5, _T("-2.5"));
   CheckPushedDouble(0.000123456789, _T("0.000123456789"));

   // Small values have no exponent, so conversion to integer gives 0
   CheckPushedDouble(5e-05, _T("0.00005"));
   CheckPushedDouble(1e-8, _T("0.00000001"));
   CheckPushedDouble(-1.5e-10, _T("-0.00000000015"));
   CheckPushedDouble(1e-5 / 3.0, _T("0.0000033333333333333337"));
   AssertTrue(AgentPushParameterDataDouble(_T("Test.Metric"), -1.0e-199 / 3.0));
   AssertTrue(_tcschr(s_pushedValue, _T('e')) == nullptr);
   AssertTrue(_tcstod(s_pushedValue, nullptr) == -1.0e-199 / 3.0);
   AssertTrue(_tcstoll(s_pushedValue, nullptr, 0) == 0);
   CheckPushedDouble(1.5e-300, _T("1.5e-300"));

   CheckPushedDouble(1.0 / 3.0, _T("0.33333333333333331"));

   // Whole numbers have no exponent
   CheckPushedDouble(1e15, _T("1000000000000000"));
   CheckPushedDouble(1700000000000000000.0, _T("1700000000000000000"));
   CheckPushedDouble(-9223372036854775808.0, _T("-9223372036854775808"));
   CheckPushedDouble(1e22, _T("10000000000000000000000"));
   CheckPushedDouble(1.5e300, _T("1.5e+300"));

   EndTest();
}

#ifdef _WIN32

/**
 * Test user name matching
 */
static void TestUserListMatching()
{
   StartTest(_T("User list matching"));

   StringList users;
   AssertFalse(IsUserInList(_T("ATM\\operator"), users));

   users.add(_T("Administrator"));
   users.add(_T("BANK\\service"));
   AssertTrue(IsUserInList(_T("ATM\\Administrator"), users));
   AssertTrue(IsUserInList(_T("BANK\\ADMINISTRATOR"), users));
   AssertTrue(IsUserInList(_T("Administrator"), users));
   AssertTrue(IsUserInList(_T("bank\\Service"), users));
   AssertFalse(IsUserInList(_T("ATM\\service"), users));
   AssertFalse(IsUserInList(_T("service"), users));
   AssertFalse(IsUserInList(_T("ATM\\operator"), users));
   AssertFalse(IsUserInList(_T("Administrator\\operator"), users));

   EndTest();
}

/**
 * Test user session discovery
 */
static void TestUserSessions()
{
   StartTest(_T("User session discovery"));

   StructArray<WtsSession> sessions = EnumerateUserSessions();
   int consoleCount = 0;
   for(int i = 0; i < sessions.size(); i++)
   {
      if (sessions.get(i)->console)
         consoleCount++;
   }

   WtsSession console;
   if (GetConsoleSession(&console))
   {
      AssertTrue(console.console);
      AssertEquals(consoleCount, 1);

      MutableString user;
      if (GetSessionUserName(console, &user))
      {
         const TCHAR *separator = _tcschr(user, _T('\\'));
         AssertNotNull(separator);
         AssertTrue(separator[1] != 0);
      }
   }

   EndTest();
}

#endif

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   if ((argc > 1) && !strcmp(argv[1], "-debug"))
      nxlog_set_debug_level(9);

   TestCommandSubstitutionExecForm();
   TestCommandSubstitutionShellForm();
   TestQuerySubstitution();
   TestActionSubstitution();
   TestPushDouble();
#ifdef _WIN32
   TestUserListMatching();
   TestUserSessions();
#else
   TestExecFormArgumentBoundaries();
#endif

   return 0;
}
