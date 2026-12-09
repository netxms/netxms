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
#ifndef _WIN32
   TestExecFormArgumentBoundaries();
#endif

   return 0;
}
