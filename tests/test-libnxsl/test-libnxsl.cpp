#include <nms_common.h>
#include <nms_util.h>
#include <nxsl.h>
#include <nxcldefs.h>
#include <testtools.h>
#include <netxms-version.h>
#include <string>
#include <atomic>

static TCHAR *s_testScriptDirectory = nullptr;

static const char *s_prog1 = "a = 1;\nb = 2;\nreturn a + b;";
static const char *s_prog2 = "a = 1;\nb = {;\nreturn a + b;";
static const char *s_prog3 = "a = substr('abc', 1, 1);";
static const char *s_prog4 = "a = %{ \"k\": 1 };\nb = %{};\nreturn a[\"k\"] + b.size;";

/**
 * Test NXSL compiler
 */
static void TestCompiler()
{
   StartTest(_T("NXSLCompile"));

   NXSL_Environment compileTimeEnvironment;
   NXSL_CompilationDiagnostic compileDiag;

   NXSL_Program *p = NXSLCompile(s_prog1, &compileTimeEnvironment, &compileDiag);
   AssertNotNull(p);
   AssertEquals(compileDiag.errorLineNumber, -1);
   delete p;
   compileDiag.reset();

   p = NXSLCompile(s_prog2, &compileTimeEnvironment, &compileDiag);
   AssertNull(p);
   AssertEquals(compileDiag.errorLineNumber, 2);
   // Some BISON versions may not report ", unexpected '{'" after "syntax error"
   AssertTrue(!_tcsncmp(compileDiag.errorText, _T("Error in line 2: syntax error"), 29));
   compileDiag.reset();

   p = NXSLCompile(s_prog3, &compileTimeEnvironment, &compileDiag);
   AssertNotNull(p);
   AssertEquals(compileDiag.errorLineNumber, -1);
   AssertFalse(compileDiag.warnings.isEmpty());
   AssertEquals(compileDiag.warnings.get(0)->lineNumber, 1);
   AssertTrue(!_tcscmp(compileDiag.warnings.get(0)->message, _T("Function \"substr\" is deprecated")));
   delete p;
   compileDiag.reset();

   p = NXSLCompile(s_prog4, &compileTimeEnvironment, &compileDiag);
   AssertNotNull(p);
   AssertEquals(compileDiag.errorLineNumber, -1);
   AssertEquals(compileDiag.warnings.size(), 2);
   AssertEquals(compileDiag.warnings.get(0)->lineNumber, 1);
   AssertTrue(!_tcscmp(compileDiag.warnings.get(0)->message, _T("Hash map initialization with \"%{}\" is deprecated, use \"{}\" instead")));
   AssertEquals(compileDiag.warnings.get(1)->lineNumber, 2);
   delete p;
   compileDiag.reset();

   EndTest();

   StartTest(_T("NXSLCompileAndCreateVM"));

   NXSL_VM *vm = NXSLCompileAndCreateVM(s_prog1, new NXSL_Environment(), &compileDiag);
   AssertNotNull(vm);
   delete vm;
   compileDiag.reset();

   vm = NXSLCompileAndCreateVM(s_prog2, new NXSL_Environment(), &compileDiag);
   AssertNull(vm);
   AssertTrue(!_tcsncmp(compileDiag.errorText, _T("Error in line 2: syntax error"), 29));

   EndTest();
}

/**
 * Request VM stop after delay
 */
static void StopThread(NXSL_VM *vm)
{
   ThreadSleepMs(1000);
   vm->stop();
}

/**
 * Run endless script and stop it from another thread
 */
static void RunAndStop(const TCHAR *source)
{
   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, new NXSL_Environment(), &compileDiag);
   AssertNotNull(vm);

   THREAD thread = ThreadCreateEx(StopThread, vm);
   AssertFalse(vm->run());
   AssertEquals(vm->getErrorCode(), NXSL_ERR_EXECUTION_ABORTED);
   ThreadJoin(thread);
   delete vm;
}

/**
 * Test NXSL VM stop function
 */
static void TestStop()
{
   StartTest(_T("NXSL_VM::stop"));
   RunAndStop(_T("c = 0; for(i = 0; true; i++) c++;"));
   EndTest();

   StartTest(_T("NXSL_VM::stop (empty loop)"));
   RunAndStop(_T("while(true) { }"));
   EndTest();

   // Stop request cannot be intercepted by script
   StartTest(_T("NXSL_VM::stop (loop inside try block)"));
   RunAndStop(_T("try { while(true) { } } catch { } return 1;"));
   EndTest();
}

/**
 * Test stop of all VMs (each VM is registered on creation and removed from registry on destruction)
 */
static void TestStopAll()
{
   StartTest(_T("NXSL_VM::stopAll"));

   NXSL_VM::stopAll();  // No VMs exist at this point

   NXSL_VM *vms[8];
   for(int i = 0; i < 8; i++)
   {
      vms[i] = new NXSL_VM(new NXSL_Environment());
      AssertFalse(vms[i]->isStopRequested());
   }

   // Destroy most recently created, first created, and some of those between them
   delete vms[7];
   delete vms[0];
   delete vms[3];
   delete vms[4];

   NXSL_VM::stopAll();
   static const int remaining[] = { 1, 2, 5, 6 };
   for(int i = 0; i < 4; i++)
      AssertTrue(vms[remaining[i]]->isStopRequested());

   // VM created after call is not affected by it
   NXSL_VM *vm = new NXSL_VM(new NXSL_Environment());
   AssertFalse(vm->isStopRequested());

   delete vms[2];
   delete vms[6];
   NXSL_VM::stopAll();
   AssertTrue(vm->isStopRequested());
   AssertTrue(vms[1]->isStopRequested());
   AssertTrue(vms[5]->isStopRequested());

   delete vm;
   delete vms[5];
   delete vms[1];
   NXSL_VM::stopAll();  // All VMs are destroyed

   // VM created when registry is empty again
   vm = new NXSL_VM(new NXSL_Environment());
   AssertFalse(vm->isStopRequested());
   NXSL_VM::stopAll();
   AssertTrue(vm->isStopRequested());
   delete vm;

   EndTest();
}

/**
 * Run test NXSL script
 */
static void RunTestScript(const TCHAR *name)
{
   StartTest(name);

   TCHAR path[MAX_PATH];
   if (s_testScriptDirectory != nullptr)
   {
      _tcslcpy(path, s_testScriptDirectory, MAX_PATH);
      if (path[_tcslen(path) - 1] != FS_PATH_SEPARATOR_CHAR)
         _tcslcat(path, FS_PATH_SEPARATOR, MAX_PATH);
   }
   else
   {
      GetNetXMSDirectory(nxDirShare, path);
      _tcslcat(path, FS_PATH_SEPARATOR _T("nxsltest") FS_PATH_SEPARATOR, MAX_PATH);
   }
   _tcslcat(path, name, MAX_PATH);

   char *source = LoadFileAsUTF8String(path);
   AssertNotNull(source);

   NXSL_Environment *env = new NXSL_Environment();
   env->registerIOFunctions();

   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, env, &compileDiag);
   MemFree(source);
   AssertNotNull(vm);

   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
   AssertTrue(success);
   AssertNotNull(vm->getResult());
   AssertTrue(vm->getResult()->isInteger());
   AssertEquals(vm->getResult()->getValueAsInt32(), 0);

   delete vm;
   EndTest();
}

/**
 * main()
 */
/**
 * Security context that denies every access check
 */
class DenyAllSecurityContext : public NXSL_SecurityContext
{
public:
   virtual bool validateAccess(int subsystem, uint64_t requiredAccess, const void *object) override
   {
      return false;
   }
};

/**
 * Security context that grants only exact match of given system access rights
 */
class SystemAccessSecurityContext : public NXSL_SecurityContext
{
private:
   uint64_t m_grantedAccess;

public:
   SystemAccessSecurityContext(uint64_t grantedAccess) : NXSL_SecurityContext()
   {
      m_grantedAccess = grantedAccess;
   }

   virtual bool validateAccess(int subsystem, uint64_t requiredAccess, const void *object) override
   {
      return (subsystem == NXSL_AC_SYSTEM) && (requiredAccess == m_grantedAccess);
   }
};

/**
 * Run inline script with file I/O functions enabled and return its integer result
 */
static int32_t RunFileIOScript(const char *source, const TCHAR *fileName, NXSL_SecurityContext *securityContext)
{
   NXSL_Environment *env = new NXSL_Environment();
   env->registerIOFunctions();

   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, env, &compileDiag);
   AssertNotNull(vm);
   if (securityContext != nullptr)
      vm->setSecurityContext(securityContext);

   ObjectRefArray<NXSL_Value> args(1, 1);
   args.add(vm->createValue(fileName));
   bool success = vm->run(args);
   if (!success)
      WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
   AssertTrue(success);
   AssertNotNull(vm->getResult());
   AssertTrue(vm->getResult()->isInteger());
   int32_t result = vm->getResult()->getValueAsInt32();
   delete vm;
   return result;
}

/**
 * Script that succeeds only if file I/O functions are permitted
 */
static const char *s_allowedScript =
   "import IO;\n"
   "if (!FileAccess($1, 0)) return 1;\n"
   "f = OpenFile($1);\n"
   "if (f == null) return 2;\n"
   "f.close();\n"
   "return 0;";

/**
 * Script that succeeds only if every file I/O function is denied
 */
static const char *s_deniedScript =
   "import IO;\n"
   "if (FileAccess($1, 0)) return 1;\n"
   "if (OpenFile($1) != null) return 2;\n"
   "if (OpenFile($1, \"w\") != null) return 3;\n"
   "if (CopyFile($1, $1 .. \".copy\")) return 4;\n"
   "if (RenameFile($1, $1 .. \".renamed\")) return 5;\n"
   "if (CreateDirectory($1 .. \".dir\")) return 6;\n"
   "if (RemoveDirectory($1 .. \".dir\")) return 7;\n"
   "if (DeleteFile($1)) return 8;\n"
   "return 0;";

/**
 * Test access control for file I/O functions
 */
static void TestFileIOAccessControl()
{
   StartTest(_T("File I/O access control"));

   TCHAR fileName[MAX_PATH];
   GetNetXMSDirectory(nxDirData, fileName);
   _tcslcat(fileName, FS_PATH_SEPARATOR _T("nxsl-test-file-io.tmp"), MAX_PATH);
   FILE *f = _tfopen(fileName, _T("w"));
   if (f == nullptr)
   {
      // Fall back to current directory if data directory is not writable
      _tcscpy(fileName, _T("nxsl-test-file-io.tmp"));
      f = _tfopen(fileName, _T("w"));
   }
   AssertNotNull(f);
   fputs("test", f);
   fclose(f);

   // Without security context every function works
   AssertEquals(RunFileIOScript(s_allowedScript, fileName, nullptr), 0);

   // Denying security context: functions fail without touching the file system
   AssertEquals(RunFileIOScript(s_deniedScript, fileName, new DenyAllSecurityContext()), 0);
   AssertTrue(_taccess(fileName, 0) == 0);

   // Security context granting file I/O system access right: every function works
   AssertEquals(RunFileIOScript(s_allowedScript, fileName, new SystemAccessSecurityContext(SYSTEM_ACCESS_NXSL_FILE_IO)), 0);

   // Security context granting different system access right: functions fail
   AssertEquals(RunFileIOScript(s_deniedScript, fileName, new SystemAccessSecurityContext(SYSTEM_ACCESS_HTTP_REQUESTS)), 0);
   AssertTrue(_taccess(fileName, 0) == 0);

   // Without security context again - file is intact and can be deleted
   AssertEquals(RunFileIOScript("import IO;\nreturn DeleteFile($1) ? 0 : 1;", fileName, nullptr), 0);
   AssertTrue(_taccess(fileName, 0) != 0);

   EndTest();
}

/**
 * Number of loop iterations in scripts for switch statement memory usage test
 */
#define SWITCH_TEST_ITERATIONS   100000

/**
 * Limit for growth of VM memory usage in switch statement memory usage test. Value that is not
 * released on each case comparison makes VM grow by tens of megabytes.
 */
#define SWITCH_TEST_MEMORY_LIMIT 1048576

/**
 * Script with switch statements where case values are literals
 */
static const char *s_switchScript =
   "x = 2;\n"
   "r = 2.5;\n"
   "s = \"b\";\n"
   "count = 0;\n"
   "for(i = 0; i < 100000; i++)\n"
   "{\n"
   "   switch(x)\n"
   "   {\n"
   "      case 1: count += 1000; break;\n"
   "      case 2: count++; break;\n"
   "   }\n"
   "   switch(x + 3)\n"
   "   {\n"
   "      case 1 ... 3: count += 1000; break;\n"
   "      case 4 ... 6: count++; break;\n"
   "   }\n"
   "   switch(r)\n"
   "   {\n"
   "      case 2: count += 1000; break;\n"
   "      case 2.5: count++; break;\n"
   "   }\n"
   "   switch(s)\n"
   "   {\n"
   "      case \"a\": count += 1000; break;\n"
   "      case \"b\": count++; break;\n"
   "   }\n"
   "}\n"
   "return count;\n";

/**
 * Script with switch statements where case values are constants resolved at run time
 * (provided by environment and added to VM)
 */
static const char *s_switchConstScript =
   "x = 1;\n"
   "s = NXSL::Version;\n"
   "count = 0;\n"
   "for(i = 0; i < 100000; i++)\n"
   "{\n"
   "   switch(x)\n"
   "   {\n"
   "      case SeekOrigin::Begin: count += 1000; break;\n"
   "      case SeekOrigin::Current: count++; break;\n"
   "   }\n"
   "   switch(x)\n"
   "   {\n"
   "      case SeekOrigin::End ... TEST_HIGH: count += 1000; break;\n"
   "      case SeekOrigin::Begin ... SeekOrigin::Current: count++; break;\n"
   "   }\n"
   "   switch(x + 6)\n"
   "   {\n"
   "      case TEST_HIGH: count += 1000; break;\n"
   "      case TEST_LOW ... TEST_HIGH: count++; break;\n"
   "   }\n"
   "   switch(s)\n"
   "   {\n"
   "      case TEST_LOW: count += 1000; break;\n"
   "      case NXSL::Version: count++; break;\n"
   "   }\n"
   "}\n"
   "return count;\n";

/**
 * Run script for switch statement memory usage test. Program is compiled without environment,
 * so constants provided by environment are resolved at run time.
 */
static void RunSwitchScript(const char *source)
{
   NXSL_CompilationDiagnostic compileDiag;
   NXSL_Program *program = NXSLCompile(source, nullptr, &compileDiag);
   AssertNotNull(program);

   NXSL_VM *vm = new NXSL_VM(new NXSL_Environment());
   AssertTrue(vm->load(program));
   delete program;
   AssertTrue(vm->addConstant("TEST_LOW", vm->createValue(static_cast<int32_t>(5))));
   AssertTrue(vm->addConstant("TEST_HIGH", vm->createValue(static_cast<int32_t>(10))));

   uint64_t memoryUsage = vm->getMemoryUsage();
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
   AssertTrue(success);
   AssertNotNull(vm->getResult());
   AssertEquals(vm->getResult()->getValueAsInt32(), SWITCH_TEST_ITERATIONS * 4);
   AssertTrue(vm->getMemoryUsage() - memoryUsage < SWITCH_TEST_MEMORY_LIMIT);

   delete vm;
}

/**
 * Test that values used for case comparison in switch statement are released
 */
static void TestSwitchMemoryUsage()
{
   StartTest(_T("Memory usage of switch statement"));
   RunSwitchScript(s_switchScript);
   EndTest();

   StartTest(_T("Memory usage of switch statement with run time constants"));
   RunSwitchScript(s_switchConstScript);
   EndTest();
}

/**
 * Run inline script in environment that uses given script library and return its integer result (-1 on any failure)
 */
static int32_t RunScriptWithLibrary(NXSL_Library *library, const char *source)
{
   NXSL_Environment *env = new NXSL_Environment();
   env->setLibrary(library);

   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, env, &compileDiag);
   if (vm == nullptr)
      return -1;

   int32_t result = -1;
   if (vm->run() && (vm->getResult() != nullptr) && vm->getResult()->isInteger())
      result = vm->getResult()->getValueAsInt32();
   delete vm;
   return result;
}

/**
 * Add script to library
 */
static void AddLibraryScript(NXSL_Library *library, uint32_t id, const TCHAR *name, const TCHAR *source)
{
   NXSL_Environment env;
   auto script = make_shared<NXSL_LibraryScript>(id, uuid::generate(), name, MemCopyString(source), &env);
   AssertTrue(script->isValid());
   library->addScript(script);
}

/**
 * Test loading of library script "stdlib" into every VM
 */
static void TestStdlib()
{
   static const char *script = "return StdlibTestFunction(21);";

   StartTest(_T("Library script \"stdlib\" is loaded into every VM"));
   NXSL_Library library;
   AddLibraryScript(&library, 1, _T("other"), _T("function StdlibTestFunction(x) { return x * 100; }"));
   AssertEquals(RunScriptWithLibrary(&library, script), -1);

   AddLibraryScript(&library, 2, _T("stdlib"), _T("function StdlibTestFunction(x) { return x * 2; }"));
   AssertEquals(RunScriptWithLibrary(&library, script), 42);
   AssertEquals(RunScriptWithLibrary(&library, "return stdlib::StdlibTestFunction(4);"), 8);
   AssertEquals(RunScriptWithLibrary(&library, "import stdlib;\nreturn StdlibTestFunction(5);"), 10);
   EndTest();

   StartTest(_T("Library script \"stdlib\" - replace"));
   library.deleteScript(2);
   library.addScript(make_shared<NXSL_LibraryScript>());   // Invalid entry with empty name should not be picked up
   AddLibraryScript(&library, 3, _T("stdlib"), _T("function StdlibTestFunction(x) { return x * 3; }"));
   AssertEquals(RunScriptWithLibrary(&library, script), 63);
   EndTest();

   StartTest(_T("Library script \"stdlib\" - duplicate name"));
   AddLibraryScript(&library, 4, _T("StdLib"), _T("function StdlibTestFunction(x) { return x * 4; }"));
   AssertEquals(RunScriptWithLibrary(&library, script), 63);   // First script with that name is used
   library.deleteScript(3);
   AssertEquals(RunScriptWithLibrary(&library, script), 84);
   EndTest();

   StartTest(_T("Library script \"stdlib\" - delete"));
   library.deleteScript(_T("STDLIB"));
   AssertEquals(RunScriptWithLibrary(&library, script), -1);
   AssertEquals(RunScriptWithLibrary(&library, "return 7;"), 7);
   EndTest();
}

/**
 * Test instructions that keep code address in script imported from library (code of imported script
 * is placed after code of the script that imports it)
 */
static void TestImportedScript()
{
   NXSL_Library library;
   AddLibraryScript(&library, 1, _T("ImportTest"),
      _T("function safeRemainder(a, b) { try { return a % b; } catch { return -100; } }\n")
      _T("function calculate(v) { with x = { 10 }, y = { v * 2 } r = x + y; return r; }\n")
      _T("function countBelow(limit) { n = 0; for(i = 0; i < 10; i++) { if (i < limit) n++; } return n; }\n")
      _T("function remainder(a, b) { return a % b; }\n"));

   StartTest(_T("Imported script - try/catch"));
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 1; b = 2; c = a + b; d = c * 2;\nreturn ImportTest::safeRemainder(10, 3);"), 1);
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 1; b = 2; c = a + b; d = c * 2;\nreturn ImportTest::safeRemainder(10, 0);"), -100);
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 1; b = 2; c = a + b; d = c * 2;\nreturn ImportTest::safeRemainder(10, 0) + ImportTest::safeRemainder(d, 4);"), -98);
   EndTest();

   StartTest(_T("Imported script - expression variables"));
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 1; b = 2; c = a + b; d = c * 2;\nreturn ImportTest::calculate(d);"), 22);
   EndTest();

   StartTest(_T("Imported script - name of script in error information"));
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\ntry { return ImportTest::remainder(10, 0); } catch { return ($errormodule == \"ImportTest\") ? $errorline : -2; }"), 4);
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 0;\ntry { return 10 % a; } catch { return ($errormodule == \"\") ? $errorline : -2; }"), 3);

   NXSL_Environment *env = new NXSL_Environment();
   env->setLibrary(&library);
   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM("import ImportTest;\nreturn ImportTest::remainder(10, 0);", env, &compileDiag);
   AssertNotNull(vm);
   AssertFalse(vm->run());
   AssertEquals(vm->getErrorCode(), NXSL_ERR_DIVIDE_BY_ZERO);
   AssertTrue(_tcsstr(vm->getErrorText(), _T("module ImportTest line 4")) != nullptr);
   delete vm;
   EndTest();

   StartTest(_T("Imported script - loop and conditional statement"));
   AssertEquals(RunScriptWithLibrary(&library, "import ImportTest;\na = 1; b = 2; c = a + b; d = c * 2;\nreturn ImportTest::countBelow(d);"), 6);
   EndTest();
}

/**
 * Create VM for library script and run it; returns integer result of the script (-1 on any failure)
 */
static int32_t RunLibraryScript(const NXSL_Library *library, const TCHAR *name)
{
   NXSL_Environment *env = new NXSL_Environment();
   env->setLibrary(const_cast<NXSL_Library*>(library));

   NXSL_VM *vm = library->createVM(name, env);
   if (vm == nullptr)
      return -1;

   int32_t result = -1;
   if (vm->run() && (vm->getResult() != nullptr) && vm->getResult()->isInteger())
      result = vm->getResult()->getValueAsInt32();
   delete vm;
   return result;
}

/**
 * Get number of scripts in library
 */
static int GetLibrarySize(const NXSL_Library *library)
{
   int count = 0;
   library->forEach(
      [&count] (const shared_ptr<NXSL_LibraryScript>& script) -> void
      {
         count++;
      });
   return count;
}

/**
 * Test script library
 */
static void TestLibrary()
{
   NXSL_Library library;
   NXSL_Environment compilationEnv;

   StartTest(_T("Script library - find script"));
   AddLibraryScript(&library, 1, _T("Lib::First"), _T("function first() { return 10; }\nreturn 1;"));
   AddLibraryScript(&library, 2, _T("Lib::Second"), _T("import Lib::First;\nfunction second() { return first() + 5; }\nreturn second() + 2;"));
   AddLibraryScript(&library, 3, _T("Other"), _T("import Lib::*;\nreturn first() + second();"));
   AddLibraryScript(&library, 4, _T("Dependent"), _T("import Missing;\nreturn 4;"));
   library.addScript(make_shared<NXSL_LibraryScript>(5, uuid::generate(), _T("Broken"), MemCopyString(_T("return 1 +;")), &compilationEnv));
   AssertEquals(GetLibrarySize(&library), 5);

   shared_ptr<NXSL_LibraryScript> second = library.findScript(_T("lib::second"));
   AssertTrue(second != nullptr);
   AssertEquals(second->getId(), 2u);
   AssertTrue(library.findScript(2) == second);
   AssertTrue(library.findScript(_T("Lib::Third")) == nullptr);
   AssertTrue(library.findScript(6) == nullptr);

   shared_ptr<NXSL_Program> first = library.findNxslProgram(_T("LIB::FIRST"));
   AssertTrue(first != nullptr);
   AssertTrue(first.get() == library.findScript(1)->getProgram());
   AssertTrue(library.findNxslProgram(_T("Lib::Third")) == nullptr);
   AssertTrue(library.findScript(_T("Broken")) != nullptr);
   AssertTrue(library.findNxslProgram(_T("Broken")) == nullptr);
   EndTest();

   StartTest(_T("Script library - create VM"));
   AssertEquals(RunLibraryScript(&library, _T("Lib::First")), 1);
   AssertEquals(RunLibraryScript(&library, _T("Lib::Second")), 17);
   AssertEquals(RunLibraryScript(&library, _T("Other")), 25);
   AssertEquals(RunLibraryScript(&library, _T("Lib::Third")), -1);
   AssertEquals(RunLibraryScript(&library, _T("Dependent")), -1);
   AssertEquals(RunLibraryScript(&library, _T("Broken")), -1);
   EndTest();

   StartTest(_T("Script library - create VM with script validator"));
   int environmentCount = 0;
   auto environmentCreator =
      [&library, &environmentCount] () -> NXSL_Environment*
      {
         environmentCount++;
         NXSL_Environment *env = new NXSL_Environment();
         env->setLibrary(&library);
         return env;
      };
   uint32_t validatedScript = 0;
   ScriptVMFailureReason validationResult = ScriptVMFailureReason::SUCCESS;
   auto validator =
      [&validatedScript, &validationResult] (NXSL_LibraryScript *script) -> ScriptVMFailureReason
      {
         validatedScript = script->getId();
         return validationResult;
      };

   ScriptVMHandle vm = library.createVM(_T("Lib::Second"), environmentCreator, validator);
   AssertTrue(vm.isValid());
   AssertTrue(vm.failureReason() == ScriptVMFailureReason::SUCCESS);
   AssertEquals(validatedScript, 2u);
   AssertEquals(environmentCount, 1);
   AssertTrue(vm->run());
   AssertEquals(vm->getResult()->getValueAsInt32(), 17);
   vm.destroy();

   vm = library.createVM(_T("Lib::First"), environmentCreator, nullptr);
   AssertTrue(vm.isValid());
   AssertEquals(environmentCount, 2);
   vm.destroy();

   validationResult = ScriptVMFailureReason::SCRIPT_IS_EMPTY;
   vm = library.createVM(_T("Lib::First"), environmentCreator, validator);
   AssertFalse(vm.isValid());
   AssertTrue(vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY);
   AssertEquals(validatedScript, 1u);
   AssertEquals(environmentCount, 2);

   validationResult = ScriptVMFailureReason::SUCCESS;
   validatedScript = 0;
   vm = library.createVM(_T("Lib::Third"), environmentCreator, validator);
   AssertFalse(vm.isValid());
   AssertTrue(vm.failureReason() == ScriptVMFailureReason::SCRIPT_NOT_FOUND);
   vm = library.createVM(_T("Broken"), environmentCreator, validator);
   AssertFalse(vm.isValid());
   AssertTrue(vm.failureReason() == ScriptVMFailureReason::SCRIPT_VALIDATION_ERROR);
   AssertEquals(validatedScript, 0u);
   AssertEquals(environmentCount, 2);

   vm = library.createVM(_T("Dependent"), environmentCreator, validator);
   AssertFalse(vm.isValid());
   AssertTrue(vm.failureReason() == ScriptVMFailureReason::SCRIPT_LOAD_ERROR);
   AssertEquals(validatedScript, 4u);
   EndTest();

   StartTest(_T("Script library - script dependencies"));
   StringList *dependencies = library.getScriptDependencies(_T("Lib::Second"));
   AssertNotNull(dependencies);
   AssertEquals(dependencies->size(), 1);
   AssertTrue(!_tcscmp(dependencies->get(0), _T("Lib::First")));
   delete dependencies;
   dependencies = library.getScriptDependencies(_T("Lib::First"));
   AssertNotNull(dependencies);
   AssertEquals(dependencies->size(), 0);
   delete dependencies;
   AssertNull(library.getScriptDependencies(_T("Broken")));
   AssertNull(library.getScriptDependencies(_T("Lib::Third")));
   EndTest();

   StartTest(_T("Script library - replace script"));
   AddLibraryScript(&library, 1, _T("Lib::First"), _T("function first() { return 100; }\nreturn 3;"));
   AssertEquals(GetLibrarySize(&library), 5);
   AssertTrue(library.findNxslProgram(_T("Lib::First")) != first);
   AssertEquals(RunLibraryScript(&library, _T("Lib::First")), 3);
   AssertEquals(RunLibraryScript(&library, _T("Lib::Second")), 107);

   // Script that was replaced is still valid for those who use it
   NXSL_VM *oldVersion = new NXSL_VM(new NXSL_Environment());
   AssertTrue(oldVersion->load(first.get()));
   AssertTrue(oldVersion->run());
   AssertEquals(oldVersion->getResult()->getValueAsInt32(), 1);
   delete oldVersion;

   // Script with same ID and different name
   AddLibraryScript(&library, 2, _T("Renamed"), _T("return 22;"));
   AssertEquals(GetLibrarySize(&library), 5);
   AssertTrue(library.findScript(_T("Lib::Second")) == nullptr);
   AssertTrue(library.findScript(2) != second);
   AssertEquals(RunLibraryScript(&library, _T("Renamed")), 22);
   AssertTrue(!_tcscmp(second->getName(), _T("Lib::Second")));
   EndTest();

   StartTest(_T("Script library - delete script"));
   shared_ptr<NXSL_LibraryScript> other = library.findScript(3);
   library.deleteScript(3);
   library.deleteScript(_T("lib::FIRST"));
   library.deleteScript(_T("Lib::Third"));
   library.deleteScript(6);
   AssertEquals(GetLibrarySize(&library), 3);
   AssertTrue(library.findScript(3) == nullptr);
   AssertTrue(library.findScript(_T("Lib::First")) == nullptr);
   AssertEquals(RunLibraryScript(&library, _T("Other")), -1);
   AssertEquals(RunLibraryScript(&library, _T("Renamed")), 22);
   AssertTrue(!_tcscmp(other->getName(), _T("Other")));
   AssertTrue(other->isValid());
   EndTest();

   StartTest(_T("Script library - replace all scripts"));
   SharedObjectArray<NXSL_LibraryScript> scripts;
   scripts.add(make_shared<NXSL_LibraryScript>(10, uuid::generate(), _T("New"), MemCopyString(_T("return StdlibTestFunction(4);")), &compilationEnv));
   scripts.add(make_shared<NXSL_LibraryScript>(11, uuid::generate(), _T("stdlib"), MemCopyString(_T("function StdlibTestFunction(x) { return x * 5; }")), &compilationEnv));
   library.setScripts(scripts);
   AssertEquals(GetLibrarySize(&library), 2);
   AssertTrue(library.findScript(_T("Renamed")) == nullptr);
   AssertTrue(library.findScript(4) == nullptr);
   AssertEquals(RunLibraryScript(&library, _T("New")), 20);
   AssertEquals(RunScriptWithLibrary(&library, "return StdlibTestFunction(21);"), 105);

   scripts.clear();
   scripts.add(make_shared<NXSL_LibraryScript>(12, uuid::generate(), _T("Single"), MemCopyString(_T("return 12;")), &compilationEnv));
   library.setScripts(scripts);
   AssertEquals(GetLibrarySize(&library), 1);
   AssertEquals(RunLibraryScript(&library, _T("Single")), 12);
   AssertEquals(RunScriptWithLibrary(&library, "return StdlibTestFunction(21);"), -1);
   EndTest();
}

/**
 * Number of threads that use script library in concurrent access test
 */
#define LIBRARY_TEST_THREAD_COUNT 4

/**
 * Number of library changes in concurrent access test
 */
#define LIBRARY_TEST_CHANGE_COUNT 200

/**
 * Data for concurrent access test of script library
 */
struct LibraryTestData
{
   NXSL_Library library;
   std::atomic<int32_t> stop;
   std::atomic<int32_t> runs;
   std::atomic<int32_t> failures;
};

/**
 * Add next version of scripts used by concurrent access test of script library. Function "calculate" of every version
 * of script "Test::Module" multiplies its argument by number between 1 and 9, as well as function "standard" of script "stdlib".
 * Scripts have unused functions, so that it takes time to load them into VM.
 */
static void AddLibraryTestScripts(NXSL_Library *library, int version)
{
   NXSL_Environment env;
   StringBuffer source;
   for(int i = 0; i < 50; i++)
      source.appendFormattedString(_T("function unused%d_%d(a, b) { c = a + b * %d; return (c > 100) ? \"large value %d\" : \"small value\"; }\n"), version, i, i, i);

   StringBuffer module(source);
   module.appendFormattedString(_T("function calculate(x) { return x * %d; }\n"), version % 9 + 1);
   library->addScript(make_shared<NXSL_LibraryScript>(1, uuid::generate(), _T("Test::Module"), MemCopyString(module), &env));

   StringBuffer main(source);
   main.append(_T("import Test::Module;\nreturn calculate(2);\n"));
   library->addScript(make_shared<NXSL_LibraryScript>(2, uuid::generate(), _T("Main"), MemCopyString(main), &env));

   StringBuffer stdlib(source);
   stdlib.appendFormattedString(_T("function standard(x) { return x * %d; }\n"), version % 9 + 1);
   library->addScript(make_shared<NXSL_LibraryScript>(3, uuid::generate(), _T("stdlib"), MemCopyString(stdlib), &env));
}

/**
 * Check result of script run by concurrent access test of script library: -1 if script that it needs was not in the library,
 * otherwise given base value multiplied by number between 1 and 9
 */
static bool IsValidLibraryTestResult(int32_t result, int32_t base)
{
   return (result == -1) || ((result % base == 0) && (result / base >= 1) && (result / base <= 9));
}

/**
 * Thread that uses script library while it is being changed
 */
static void LibraryUserThread(LibraryTestData *data)
{
   while(data->stop == 0)
   {
      bool success = IsValidLibraryTestResult(RunLibraryScript(&data->library, _T("Main")), 2);
      success = IsValidLibraryTestResult(RunScriptWithLibrary(&data->library, "import Test::Module;\nreturn calculate(3);"), 3) && success;
      success = IsValidLibraryTestResult(RunScriptWithLibrary(&data->library, "import Test::*;\nreturn calculate(5);"), 5) && success;
      success = IsValidLibraryTestResult(RunScriptWithLibrary(&data->library, "return standard(7);"), 7) && success;

      shared_ptr<NXSL_LibraryScript> script = data->library.findScript(2);
      if ((script != nullptr) && (!script->isValid() || _tcscmp(script->getName(), _T("Main")) || (_tcsstr(script->getSourceCode(), _T("import Test::Module;")) == nullptr)))
         success = false;

      StringList *dependencies = data->library.getScriptDependencies(_T("Main"));
      if (dependencies != nullptr)
      {
         if ((dependencies->size() != 1) || _tcscmp(dependencies->get(0), _T("Test::Module")))
            success = false;
         delete dependencies;
      }

      if (GetLibrarySize(&data->library) > 3)
         success = false;

      data->runs++;
      if (!success)
         data->failures++;
   }
}

/**
 * Test use of script library by multiple threads while scripts are replaced and deleted
 */
static void TestLibraryConcurrentAccess()
{
   StartTest(_T("Script library - concurrent access"));

   LibraryTestData data;
   data.stop = 0;
   data.runs = 0;
   data.failures = 0;
   AddLibraryTestScripts(&data.library, 0);

   THREAD threads[LIBRARY_TEST_THREAD_COUNT];
   for(int i = 0; i < LIBRARY_TEST_THREAD_COUNT; i++)
      threads[i] = ThreadCreateEx(LibraryUserThread, &data);

   for(int i = 1; i <= LIBRARY_TEST_CHANGE_COUNT; i++)
   {
      AddLibraryTestScripts(&data.library, i);
      if (i % 4 == 0)
         data.library.deleteScript(i % 3 + 1);
      if (i % 50 == 0)
      {
         SharedObjectArray<NXSL_LibraryScript> scripts;
         data.library.setScripts(scripts);
      }
   }

   // Let every thread use final version of the library
   AddLibraryTestScripts(&data.library, 0);
   int32_t runs = data.runs;
   while(data.runs < runs + LIBRARY_TEST_THREAD_COUNT * 2)
      ThreadSleepMs(10);

   data.stop = 1;
   for(int i = 0; i < LIBRARY_TEST_THREAD_COUNT; i++)
      ThreadJoin(threads[i]);

   AssertEquals(data.failures.load(), 0);
   AssertEquals(RunLibraryScript(&data.library, _T("Main")), 2);
   AssertEquals(RunScriptWithLibrary(&data.library, "return standard(7);"), 7);
   EndTest();
}

/**
 * Number of threads in test of regular expressions used by multiple threads
 */
#define REGEXP_TEST_THREAD_COUNT 4

/**
 * Data for thread in test of regular expressions used by multiple threads
 */
struct RegexpTestData
{
   const NXSL_Program *program;
   int32_t threadNumber;
   std::atomic<int32_t> failures;
};

/**
 * Thread that runs script with regular expressions, each time in new VM
 */
static void RegexpUserThread(RegexpTestData *data)
{
   for(int i = 0; i < 50; i++)
   {
      NXSL_VM *vm = new NXSL_VM(new NXSL_Environment());
      NXSL_Value *argument = vm->createValue(data->threadNumber);
      if (!vm->load(data->program) || !vm->run(1, &argument) || (vm->getResult() == nullptr) || (vm->getResult()->getValueAsInt32() != data->threadNumber * 10000 + 2340))
         data->failures++;
      delete vm;
   }
}

/**
 * Test regular expressions used by multiple threads (each thread keeps regular expressions it used in compiled form)
 */
static void TestRegexpInMultipleThreads()
{
   StartTest(_T("Regular expressions in multiple threads"));

   // Number of different expressions used by each thread is above number of compiled expressions kept for reuse,
   // and expressions of different threads differ in one character
   static const char *source =
      "t = $1;\n"
      "n = t * 10000;\n"
      "for(i = 0; i < 40; i++)\n"
      "{\n"
      "   s = \"thread\" .. t .. \" item\" .. i .. \" value \" .. (i * 3);\n"
      "   if (s ~= (\"^thread\" .. t .. \" item\" .. i .. \" value ([0-9]+)$\"))\n"
      "      n += $1;\n"
      "   if (s ~= (\"^thread\" .. (t + 1) .. \" item\" .. i .. \" value ([0-9]+)$\"))\n"
      "      n += 100000;\n"
      "   if (s.toUpperCase() imatch \"^thread[0-9] item[0-9]+ value [0-9]+$\")\n"
      "      n++;\n"
      "   if (s.toUpperCase() match \"^thread[0-9] item[0-9]+ value [0-9]+$\")\n"
      "      n += 100000;\n"
      "}\n"
      "return n - 40;\n";

   NXSL_Environment env;
   NXSL_CompilationDiagnostic diag;
   NXSL_Program *program = NXSLCompile(source, &env, &diag);
   AssertNotNull(program);

   RegexpTestData data[REGEXP_TEST_THREAD_COUNT];
   THREAD threads[REGEXP_TEST_THREAD_COUNT];
   for(int i = 0; i < REGEXP_TEST_THREAD_COUNT; i++)
   {
      data[i].program = program;
      data[i].threadNumber = i + 1;
      data[i].failures = 0;
      threads[i] = ThreadCreateEx(RegexpUserThread, &data[i]);
   }
   for(int i = 0; i < REGEXP_TEST_THREAD_COUNT; i++)
   {
      ThreadJoin(threads[i]);
      AssertEquals(data[i].failures.load(), 0);
   }

   delete program;
   EndTest();
}

/**
 * Text constant used in test of program code shared by multiple VMs (should not fit into internal buffer of value object)
 */
#define SHARED_CODE_TEST_TEXT "text constant that is long enough to be kept in memory block allocated separately from value object"

/**
 * Script for test of program code shared by multiple VMs. Changes values that were set from constants
 * and converts numeric constants to strings. Returns value calculated by function GetSharedCodeTestResult.
 */
static const char *s_sharedCodeScript =
   "import SharedCodeTest;\n"
   "total = 0;\n"
   "for(i = 0; i < 3; i++)\n"
   "{\n"
   "   text = \"" SHARED_CODE_TEST_TEXT "\";\n"
   "   text .= $1;\n"
   "   number = 0.5;\n"
   "   number += $1;\n"
   "   switch(number)\n"
   "   {\n"
   "      case 1.5: total += 1000; break;\n"
   "      case 2.5: total += 2000; break;\n"
   "      case 3.5 ... 4.5: total += $1 * 1000; break;\n"
   "   }\n"
   "   switch(\"key\" .. $1)\n"
   "   {\n"
   "      case \"key1\": total += 100; break;\n"
   "      case \"key2\": total += 200; break;\n"
   "      default: total += $1 * 100; break;\n"
   "   }\n"
   "   if ((2.25 .. \"\") like \"2.25*\")\n"
   "      total += text.length + SharedCodeTest::calculate($1);\n"
   "}\n"
   "return total;\n";

/**
 * Get expected result of script for test of program code shared by multiple VMs
 */
static int32_t GetSharedCodeTestResult(int32_t argument)
{
   return (argument * 1100 + static_cast<int32_t>(strlen(SHARED_CODE_TEST_TEXT)) + 1 + 16) * 3;
}

/**
 * Add script imported by script for test of program code shared by multiple VMs
 */
static void AddSharedCodeTestModule(NXSL_Library *library)
{
   AddLibraryScript(library, 1, _T("SharedCodeTest"),
      _T("function calculate(x) { s = \"module constant\"; s .= x; return ((0.25 .. \"\") like \"0.25*\") ? s.length : -1000; }\n"));
}

/**
 * Create VM for test of program code shared by multiple VMs
 */
static NXSL_VM *CreateSharedCodeTestVM(NXSL_Library *library)
{
   NXSL_Environment *env = new NXSL_Environment();
   env->setLibrary(library);
   return new NXSL_VM(env);
}

/**
 * Run script for test of program code shared by multiple VMs and check result
 */
static bool RunSharedCodeTestVM(NXSL_VM *vm, int32_t argument)
{
   NXSL_Value *v = vm->createValue(argument);
   return vm->run(1, &v) && (vm->getResult() != nullptr) && (vm->getResult()->getValueAsInt32() == GetSharedCodeTestResult(argument));
}

/**
 * Data for thread in test of program code shared by multiple VMs
 */
struct SharedCodeTestData
{
   NXSL_Library *library;
   const NXSL_Program *program;
   int32_t threadNumber;
   std::atomic<int32_t> failures;
};

/**
 * Thread that runs same program as other threads, each time in new VM
 */
static void SharedCodeUserThread(SharedCodeTestData *data)
{
   for(int i = 0; i < 200; i++)
   {
      NXSL_VM *vm = CreateSharedCodeTestVM(data->library);
      if (!vm->load(data->program) || !RunSharedCodeTestVM(vm, data->threadNumber))
         data->failures++;
      delete vm;
   }
}

/**
 * Test program code shared by multiple VMs
 */
static void TestSharedCode()
{
   NXSL_Library library;
   AddSharedCodeTestModule(&library);

   NXSL_Environment env;
   NXSL_CompilationDiagnostic diag;
   NXSL_Program *program = NXSLCompile(s_sharedCodeScript, &env, &diag);
   AssertNotNull(program);

   StartTest(_T("Shared program code - multiple threads"));
   SharedCodeTestData data[4];
   THREAD threads[4];
   for(int i = 0; i < 4; i++)
   {
      data[i].library = &library;
      data[i].program = program;
      data[i].threadNumber = i + 1;
      data[i].failures = 0;
      threads[i] = ThreadCreateEx(SharedCodeUserThread, &data[i]);
   }
   for(int i = 0; i < 4; i++)
   {
      ThreadJoin(threads[i]);
      AssertEquals(data[i].failures.load(), 0);
   }
   EndTest();

   StartTest(_T("Shared program code - program is deleted before VM"));
   NXSL_VM *vms[4];
   for(int i = 0; i < 4; i++)
   {
      vms[i] = CreateSharedCodeTestVM(&library);
      AssertTrue(vms[i]->load(program));
   }
   AssertTrue(RunSharedCodeTestVM(vms[0], 1));
   AssertTrue(RunSharedCodeTestVM(vms[1], 2));
   delete program;
   library.deleteScript(1);
   AssertTrue(RunSharedCodeTestVM(vms[0], 3));
   delete vms[0];
   AssertTrue(RunSharedCodeTestVM(vms[1], 4));
   AssertTrue(RunSharedCodeTestVM(vms[2], 1));
   delete vms[2];
   AssertTrue(RunSharedCodeTestVM(vms[3], 2));
   delete vms[3];
   EndTest();

   // Result of previous run and global variable refer to constants of replaced program
   StartTest(_T("Shared program code - load another program into VM"));
   program = NXSLCompile("value = \"text\"; list = [value, \"" SHARED_CODE_TEST_TEXT "\"]; return list;", &env, &diag);
   AssertNotNull(program);
   AssertTrue(vms[1]->load(program));
   delete program;
   AssertTrue(vms[1]->run());
   AssertTrue(vms[1]->getResult()->isArray());
   vms[1]->setGlobalVariable("previous", vms[1]->createValue(vms[1]->getResult()));

   StringBuffer expectedResult(_T("text:"));
   expectedResult.appendUtf8String(SHARED_CODE_TEST_TEXT);
   program = NXSLCompile("return previous[0] .. \":\" .. previous[1];", &env, &diag);
   AssertNotNull(program);
   AssertTrue(vms[1]->load(program));
   delete program;
   AssertTrue(vms[1]->run());
   AssertEquals(vms[1]->getResult()->getValueAsCString(), expectedResult);
   AssertTrue(vms[1]->run());
   AssertEquals(vms[1]->getResult()->getValueAsCString(), expectedResult);
   delete vms[1];
   EndTest();
}

/**
 * Number of variables in variable system test (should be well above number of variables
 * that variable system keeps within the object and searches sequentially)
 */
#define VARIABLE_TEST_COUNT 200

/**
 * Check that variable system finds exactly the variables with numbers in given range (with given step)
 */
static void CheckVariables(NXSL_VariableSystem *vs, NXSL_Variable **variables, int count, int step)
{
   for(int i = 0; i < count; i++)
   {
      char name[32];
      snprintf(name, 32, "var%d", i);
      NXSL_Variable *v = vs->find(name);
      if (i % step == 0)
      {
         AssertTrue(v == variables[i]);
         AssertEquals(v->getValue()->getValueAsInt32(), i);
      }
      else
      {
         AssertNull(v);
      }
   }
}

/**
 * Check handling of variables with same name: most recently created one is found
 */
static void CheckDuplicateVariables(NXSL_VM *vm, NXSL_VariableSystem *vs)
{
   vs->create("duplicate", vm->createValue(static_cast<int32_t>(1)));
   vs->create("duplicate", vm->createValue(static_cast<int32_t>(2)));
   AssertEquals(vs->find("duplicate")->getValue()->getValueAsInt32(), 2);
   vs->remove("duplicate");
   AssertEquals(vs->find("duplicate")->getValue()->getValueAsInt32(), 1);
   vs->remove("duplicate");
   AssertNull(vs->find("duplicate"));
}

/**
 * Test variable system
 */
static void TestVariableSystem()
{
   NXSL_VM vm(new NXSL_Environment());
   NXSL_VariableSystem *vs = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   NXSL_Variable *variables[VARIABLE_TEST_COUNT];
   char name[32];

   StartTest(_T("Variable system - create and find"));
   CheckDuplicateVariables(&vm, vs);
   for(int i = 0; i < VARIABLE_TEST_COUNT; i++)
   {
      snprintf(name, 32, "var%d", i);
      AssertNull(vs->find(name));
      variables[i] = vs->create(name, vm.createValue(static_cast<int32_t>(i)));
      CheckVariables(vs, variables, i + 1, 1);   // Variables created earlier should stay at same address
   }
   CheckDuplicateVariables(&vm, vs);
   CheckVariables(vs, variables, VARIABLE_TEST_COUNT, 1);
   EndTest();

   StartTest(_T("Variable system - clone"));
   NXSL_VariableSystem *clone = new NXSL_VariableSystem(&vm, vs);
   int position = 0;
   clone->forEach(
      [&position] (const NXSL_Identifier& n, NXSL_Value *value) -> void
      {
         // Variables are enumerated in order of creation
         char expectedName[32];
         snprintf(expectedName, 32, "var%d", position);
         AssertTrue(!strcmp(n.value, expectedName));
         AssertEquals(value->getValueAsInt32(), position);
         position++;
      });
   AssertEquals(position, VARIABLE_TEST_COUNT);
   AssertTrue(clone->find("var0") != variables[0]);
   EndTest();

   StartTest(_T("Variable system - remove"));
   for(int i = 0; i < VARIABLE_TEST_COUNT; i++)
   {
      if (i % 3 != 0)
      {
         snprintf(name, 32, "var%d", i);
         vs->remove(name);
      }
   }
   vs->remove("no-such-variable");
   CheckVariables(vs, variables, VARIABLE_TEST_COUNT, 3);
   position = 0;
   vs->forEach(
      [&position] (const NXSL_Identifier& n, NXSL_Value *value) -> void
      {
         AssertEquals(value->getValueAsInt32(), position);
         position += 3;
      });
   AssertTrue(position >= VARIABLE_TEST_COUNT);
   EndTest();

   StartTest(_T("Variable system - merge"));
   NXSL_VariableSystem *target = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   target->create("var3", vm.createValue(static_cast<int32_t>(-1)));
   target->merge(vs);
   AssertEquals(target->find("var3")->getValue()->getValueAsInt32(), -1);
   AssertEquals(target->find("var99")->getValue()->getValueAsInt32(), 99);
   AssertNull(target->find("var100"));
   target->merge(clone, true);
   AssertEquals(target->find("var3")->getValue()->getValueAsInt32(), 3);
   AssertEquals(target->find("var100")->getValue()->getValueAsInt32(), 100);
   delete target;
   delete clone;
   EndTest();

   StartTest(_T("Variable system - base variable system"));
   NXSL_VariableSystem *derived = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   derived->setBase(vs);
   AssertNull(derived->find("var1"));
   NXSL_Variable *copy = derived->find("var3");
   AssertNotNull(copy);
   AssertTrue(copy != variables[3]);
   AssertTrue(derived->find("var3") == copy);
   copy->setValue(vm.createValue(static_cast<int32_t>(-3)));
   derived->create("own", vm.createValue(static_cast<int32_t>(1)));
   AssertNull(vs->find("own"));
   for(int i = 0; i < VARIABLE_TEST_COUNT; i++)
   {
      snprintf(name, 32, "var%d", i);
      NXSL_Variable *v = derived->find(name);
      if (i % 3 == 0)
      {
         AssertNotNull(v);
         AssertTrue(v != variables[i]);
         AssertEquals(v->getValue()->getValueAsInt32(), (i == 3) ? -3 : i);
      }
      else
      {
         AssertNull(v);
      }
   }
   AssertTrue(derived->find("var3") == copy);
   CheckVariables(vs, variables, VARIABLE_TEST_COUNT, 3);   // Base variable system should not be changed
   delete derived;

   // After detach all variables of the base are still found, but are independent from it
   derived = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   derived->setBase(vs);
   derived->find("var6")->setValue(vm.createValue(static_cast<int32_t>(-6)));
   derived->detachFromBase();
   position = 0;
   derived->forEach(
      [&position] (const NXSL_Identifier& n, NXSL_Value *value) -> void
      {
         position++;
      });
   AssertEquals(position, (VARIABLE_TEST_COUNT + 2) / 3);
   AssertEquals(derived->find("var6")->getValue()->getValueAsInt32(), -6);
   vs->create("created-after-detach", vm.createValue(static_cast<int32_t>(1)));
   AssertNull(derived->find("created-after-detach"));
   vs->remove("created-after-detach");
   AssertEquals(derived->find("var9")->getValue()->getValueAsInt32(), 9);
   delete derived;

   // Removed variable should not be found again in the base
   derived = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   derived->setBase(vs);
   derived->remove("var12");
   AssertNull(derived->find("var12"));
   AssertEquals(derived->find("var15")->getValue()->getValueAsInt32(), 15);
   AssertNotNull(vs->find("var12"));

   // Clear removes link to the base
   derived->setBase(vs);
   AssertNotNull(derived->find("var12"));
   derived->clear();
   AssertNull(derived->find("var12"));
   AssertNull(derived->find("var15"));
   delete derived;

   // Only most recently created of base variables with same name is visible
   vs->create("duplicate", vm.createValue(static_cast<int32_t>(1)));
   vs->create("duplicate", vm.createValue(static_cast<int32_t>(2)));
   derived = new NXSL_VariableSystem(&vm, NXSL_VariableSystemType::GLOBAL);
   derived->setBase(vs);
   AssertEquals(derived->find("duplicate")->getValue()->getValueAsInt32(), 2);
   derived->clear();
   derived->setBase(vs);
   derived->detachFromBase();
   AssertEquals(derived->find("duplicate")->getValue()->getValueAsInt32(), 2);
   derived->remove("duplicate");
   AssertNull(derived->find("duplicate"));
   delete derived;
   vs->remove("duplicate");
   vs->remove("duplicate");
   CheckVariables(vs, variables, VARIABLE_TEST_COUNT, 3);
   EndTest();

   StartTest(_T("Variable system - clear"));
   vs->clear();
   AssertNull(vs->find("var0"));
   AssertNull(vs->find("var99"));
   for(int i = 0; i < VARIABLE_TEST_COUNT; i++)
   {
      snprintf(name, 32, "var%d", i);
      variables[i] = vs->create(name, vm.createValue(static_cast<int32_t>(i)));
   }
   CheckVariables(vs, variables, VARIABLE_TEST_COUNT, 1);
   vs->clear();
   CheckDuplicateVariables(&vm, vs);
   delete vs;
   EndTest();
}

/**
 * Script that checks local variables of functions: recursion, large number of variables in one function,
 * return from function called within try block by run time error, large number of variable references
 * in one function
 */
static const char *s_localVariablesScript =
   "function sum(n)\n"
   "{\n"
   "   if (n == 0) return 0;\n"
   "   current = n;\n"
   "   below = sum(n - 1);\n"
   "   return (current == n) ? current + below : -1000000;\n"
   "}\n"
   "function many(p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12)\n"
   "{\n"
   "   a1 = p1; a2 = p2; a3 = p3; a4 = p4; a5 = p5; a6 = p6; a7 = p7; a8 = p8; a9 = p9; a10 = p10; a11 = p11; a12 = p12;\n"
   "   b1 = a1 * 2; b2 = a2 * 2; b3 = a3 * 2; b4 = a4 * 2; b5 = a5 * 2; b6 = a6 * 2;\n"
   "   if ($1 != 1 or $12 != 12) return -1;\n"
   "   return a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9 + a10 + a11 + a12 + b1 + b2 + b3 + b4 + b5 + b6 + sum(3);\n"
   "}\n"
   "function fail(n)\n"
   "{\n"
   "   saved = n;\n"
   "   if (n == 0) return saved * undefinedVariable;\n"
   "   return fail(n - 1) + saved;\n"
   "}\n"
   "function references(v)\n"
   "{\n"
   "   r = 0;\n"
   "   for(j = 0; j < 3; j++)\n"
   "   {\n"
   "      r = r%s;\n"
   "      r = r + sum(1);\n"
   "   }\n"
   "   return r;\n"
   "}\n"
   "result = 0;\n"
   "for(i = 0; i < 3; i++)\n"
   "{\n"
   "   if (sum(100) != 5050) return 1;\n"
   "   if (many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12) != 126) return 2;\n"
   "   caught = false;\n"
   "   marker = i * 10;\n"
   "   try { fail(50); } catch { caught = true; }\n"
   "   if (!caught or marker != i * 10) return 3;\n"
   "   if (references(2) != 1803) return 4;\n"
   "   result++;\n"
   "}\n"
   "return result + $1;\n";

/**
 * Test local variables of functions
 */
static void TestLocalVariables()
{
   StartTest(_T("Local variables of functions"));

   // Expression with 300 references to variable
   std::string references;
   for(int i = 0; i < 300; i++)
      references.append(" + v");
   char *source = MemAllocArray<char>(strlen(s_localVariablesScript) + references.length() + 1);
   sprintf(source, s_localVariablesScript, references.c_str());

   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(source, new NXSL_Environment(), &compileDiag);
   MemFree(source);
   if (vm == nullptr)
      WriteToTerminalEx(_T("\n   Compilation error: %s\n"), compileDiag.errorText.cstr());
   AssertNotNull(vm);

   // Each run of same VM should give same result
   for(int i = 0; i < 3; i++)
   {
      NXSL_Value *arg = vm->createValue(static_cast<int32_t>(i * 100));
      bool success = vm->run(1, &arg);
      if (!success)
         WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
      AssertTrue(success);
      AssertNotNull(vm->getResult());
      AssertEquals(vm->getResult()->getValueAsInt32(), i * 100 + 3);
   }
   delete vm;
   EndTest();
}

/**
 * Script for test of variable slots. Function "series" calls itself and another function from a loop, both use
 * global variables, and script level code uses variables with same names as local variables of the function.
 * Returns value calculated by function GetVariableSlotsTestResult.
 */
static const char *s_variableSlotsScript =
   "global scale = 2, offset = 0;\n"
   "function sum(a, b)\n"
   "{\n"
   "   offset++;\n"
   "   return a + b + scale - scale;\n"
   "}\n"
   "function series(n)\n"
   "{\n"
   "   local total = 0;\n"
   "   for(i = 1; i <= n; i++)\n"
   "      total = sum(total, i);\n"
   "   if (n > 1)\n"
   "      total += series(n - 1);\n"
   "   return total;\n"
   "}\n"
   "total = series($1);\n"
   "i = total + offset;\n"
   "return i;\n";

/**
 * Script for test of variable slots that calls function from imported script
 */
static const char *s_variableSlotsImportScript =
   "import VariableSlotsTest;\n"
   "v = $1;\n"
   "return VariableSlotsTest::calculate(v) + v;\n";

/**
 * Get expected result of script for test of variable slots
 */
static int32_t GetVariableSlotsTestResult(int32_t n)
{
   return n * (n + 1) * (n + 2) / 6 + n * (n + 1) / 2;
}

/**
 * Run script for test of variable slots three times with different arguments and check results
 */
static void RunVariableSlotsTestVM(NXSL_VM *vm)
{
   for(int32_t n = 3; n <= 5; n++)
   {
      NXSL_Value *arg = vm->createValue(n);
      bool success = vm->run(1, &arg);
      if (!success)
         WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
      AssertTrue(success);
      AssertNotNull(vm->getResult());
      AssertEquals(vm->getResult()->getValueAsInt32(), GetVariableSlotsTestResult(n));
   }
}

/**
 * Test variable slots: script loaded from compiled form (where location of function bodies is not known),
 * imported script that needs more variable slots than script that imports it, and function with parameters
 * used as entry point
 */
static void TestVariableSlots()
{
   StartTest(_T("Variable slots - script loaded from compiled form"));
   NXSL_Environment env;
   NXSL_CompilationDiagnostic diag;
   NXSL_Program *program = NXSLCompile(s_variableSlotsScript, &env, &diag);
   AssertNotNull(program);

   ByteStream stream(8192);
   program->serialize(stream);
   stream.seek(0);
   TCHAR errorMessage[256];
   NXSL_Program *loadedProgram = NXSL_Program::load(stream, errorMessage, 256);
   AssertNotNull(loadedProgram);

   NXSL_VM *vm = new NXSL_VM(new NXSL_Environment());
   AssertTrue(vm->load(program));
   RunVariableSlotsTestVM(vm);
   AssertTrue(vm->load(loadedProgram));
   RunVariableSlotsTestVM(vm);
   delete vm;
   delete loadedProgram;
   EndTest();

   StartTest(_T("Variable slots - imported script with more variables"));
   NXSL_Library library;

   // Function with 100 local variables that calls itself
   StringBuffer moduleSource(_T("function calculate(n)\n{\n   v0 = n;\n"));
   for(int i = 1; i < 100; i++)
      moduleSource.appendFormattedString(_T("   v%d = v%d + 1;\n"), i, i - 1);
   moduleSource.append(_T("   if (n > 0)\n      v99 += calculate(n - 1);\n   return v99 - v98 - 1 + v50 - v0 - 50 + v0;\n}\n"));
   AddLibraryScript(&library, 1, _T("VariableSlotsTest"), moduleSource);

   NXSL_Program *importProgram = NXSLCompile(s_variableSlotsImportScript, &env, &diag);
   AssertNotNull(importProgram);

   // Variable systems kept by VM after run of first script have less variable slots than second script needs
   NXSL_Environment *vmEnv = new NXSL_Environment();
   vmEnv->setLibrary(&library);
   vm = new NXSL_VM(vmEnv);
   AssertTrue(vm->load(program));
   RunVariableSlotsTestVM(vm);
   AssertTrue(vm->load(importProgram));
   for(int32_t n = 0; n < 6; n++)
   {
      NXSL_Value *arg = vm->createValue(n);
      AssertTrue(vm->run(1, &arg));
      AssertEquals(vm->getResult()->getValueAsInt32(), n * (n + 1) / 2 + n);
   }
   AssertTrue(vm->load(program));
   RunVariableSlotsTestVM(vm);
   delete vm;
   delete importProgram;
   delete program;
   EndTest();

   // Parameters of function called by script are bound by the call, parameters of entry point are bound by BIND instructions
   StartTest(_T("Variable slots - parameters of entry point"));
   program = NXSLCompile("function main(a, b) { a++; return combine(a, b); }\nfunction combine(first, second) { first *= 10; return first + second; }\n", &env, &diag);
   AssertNotNull(program);
   vm = new NXSL_VM(new NXSL_Environment());
   AssertTrue(vm->load(program));
   delete program;
   for(int32_t n = 1; n <= 3; n++)
   {
      NXSL_Value *args[2] = { vm->createValue(n), vm->createValue(n + 5) };
      AssertTrue(vm->run(2, args));
      AssertEquals(vm->getResult()->getValueAsInt32(), (n + 1) * 10 + n + 5);

      args[0] = vm->createValue(n);
      args[1] = vm->createValue(n + 7);
      AssertTrue(vm->run(2, args, nullptr, nullptr, nullptr, "combine"));
      AssertEquals(vm->getResult()->getValueAsInt32(), n * 10 + n + 7);

      // Second parameter is not set
      NXSL_Value *arg = vm->createValue(n);
      AssertFalse(vm->run(1, &arg, nullptr, nullptr, nullptr, "combine"));
   }
   delete vm;
   EndTest();
}

/**
 * Script that changes global variables and values of constants set before run and creates new global variable.
 * Returns number below 100 if global variable or constant does not have original value at start.
 */
static const char *s_globalVariablesScript =
   "function readCounter() { return counter; }\n"
   "if ($1 == -1) return (RUN_CONSTANT == null) ? -1 : RUN_CONSTANT + LIMIT;\n"
   "if (counter != 10) return 1;\n"
   "if (list.size != 2) return 2;\n"
   "if (map[\"key\"] != \"value\" or map.size != 1) return 3;\n"
   "if (LIMIT != 5) return 4;\n"
   "if (LIMITS.size != 2) return 5;\n"
   "counter++;\n"
   "counter = counter + $1;\n"
   "if (readCounter() != 11 + $1) return 6;\n"
   "list.append(3);\n"
   "list[10] = 4;\n"
   "map[\"key\"] = \"changed\";\n"
   "map[\"new\"] = 1;\n"
   "LIMITS.append(100);\n"
   "if (LIMITS.size != 3) return 7;\n"
   "global scriptGlobal = 42;\n"
   "return 100 + counter;\n";

/**
 * Check that global variables set before run have their original values
 */
static void CheckOriginalGlobalVariables(NXSL_VM *vm)
{
   AssertEquals(vm->findGlobalVariable("counter")->getValue()->getValueAsInt32(), 10);
   AssertEquals(vm->findGlobalVariable("list")->getValue()->getValueAsArray()->size(), 2);
   NXSL_HashMap *map = vm->findGlobalVariable("map")->getValue()->getValueAsHashMap();
   AssertEquals(map->size(), 1);
   AssertEquals(map->get(_T("key"))->getValueAsCString(), _T("value"));
   AssertEquals(vm->findGlobalVariable("untouched")->getValue()->getValueAsInt32(), 7);
   AssertNull(vm->findGlobalVariable("scriptGlobal"));
   AssertNull(vm->findGlobalVariable("$ARGS"));
}

/**
 * Run script for test of global variables and constants, returns script result
 */
static int32_t RunGlobalVariablesScript(NXSL_VM *vm, int32_t argument, NXSL_VariableSystem **globals, NXSL_VariableSystem *constants)
{
   NXSL_Value *arg = vm->createValue(argument);
   bool success = vm->run(1, &arg, globals, nullptr, constants);
   if (!success)
      WriteToTerminalEx(_T("\n   Script error: %s\n"), vm->getErrorText());
   AssertTrue(success);
   AssertNotNull(vm->getResult());
   return vm->getResult()->getValueAsInt32();
}

/**
 * Test global variables and constants set before run: script can change them, but each run should start with original values
 */
static void TestGlobalVariablesAndConstants()
{
   StartTest(_T("Global variables and constants set before run"));

   NXSL_CompilationDiagnostic compileDiag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(s_globalVariablesScript, new NXSL_Environment(), &compileDiag);
   if (vm == nullptr)
      WriteToTerminalEx(_T("\n   Compilation error: %s\n"), compileDiag.errorText.cstr());
   AssertNotNull(vm);

   vm->setGlobalVariable("counter", vm->createValue(static_cast<int32_t>(10)));
   NXSL_Array *list = new NXSL_Array(vm);
   list->append(vm->createValue(static_cast<int32_t>(1)));
   list->append(vm->createValue(static_cast<int32_t>(2)));
   vm->setGlobalVariable("list", vm->createValue(list));
   NXSL_HashMap *map = new NXSL_HashMap(vm);
   map->set(_T("key"), vm->createValue(_T("value")));
   vm->setGlobalVariable("map", vm->createValue(map));
   vm->setGlobalVariable("untouched", vm->createValue(static_cast<int32_t>(7)));
   AssertTrue(vm->addConstant("LIMIT", vm->createValue(static_cast<int32_t>(5))));
   NXSL_Array *limits = new NXSL_Array(vm);
   limits->append(vm->createValue(static_cast<int32_t>(1)));
   limits->append(vm->createValue(static_cast<int32_t>(2)));
   AssertTrue(vm->addConstant("LIMITS", vm->createValue(limits)));

   for(int i = 0; i < 3; i++)
   {
      AssertEquals(RunGlobalVariablesScript(vm, i, nullptr, nullptr), 111 + i);
      CheckOriginalGlobalVariables(vm);
   }

   // Caller gets global variables as they are at the end of run, including those not accessed by the script
   for(int i = 0; i < 3; i++)
   {
      NXSL_VariableSystem *globals = nullptr;
      AssertEquals(RunGlobalVariablesScript(vm, i, &globals, nullptr), 111 + i);
      AssertNotNull(globals);
      AssertEquals(globals->find("counter")->getValue()->getValueAsInt32(), 11 + i);
      AssertEquals(globals->find("list")->getValue()->getValueAsArray()->size(), 4);
      AssertEquals(globals->find("map")->getValue()->getValueAsHashMap()->size(), 2);
      AssertEquals(globals->find("untouched")->getValue()->getValueAsInt32(), 7);
      AssertEquals(globals->find("scriptGlobal")->getValue()->getValueAsInt32(), 42);
      delete globals;
      CheckOriginalGlobalVariables(vm);
   }

   // Constants passed to run are defined only for that run and do not replace existing constants
   NXSL_VariableSystem *constants = new NXSL_VariableSystem(vm, NXSL_VariableSystemType::CONSTANT);
   constants->create("RUN_CONSTANT", vm->createValue(static_cast<int32_t>(77)));
   constants->create("LIMIT", vm->createValue(static_cast<int32_t>(500)));
   AssertEquals(RunGlobalVariablesScript(vm, -1, nullptr, constants), 82);
   delete constants;
   AssertEquals(RunGlobalVariablesScript(vm, -1, nullptr, nullptr), -1);
   AssertEquals(RunGlobalVariablesScript(vm, 0, nullptr, nullptr), 111);
   CheckOriginalGlobalVariables(vm);

   // Global variable changed or removed between runs
   vm->setGlobalVariable("counter", vm->createValue(static_cast<int32_t>(11)));
   AssertEquals(RunGlobalVariablesScript(vm, 0, nullptr, nullptr), 1);
   vm->removeGlobalVariable("counter");
   AssertNull(vm->findGlobalVariable("counter"));
   AssertEquals(RunGlobalVariablesScript(vm, 0, nullptr, nullptr), 1);
   vm->setGlobalVariable("counter", vm->createValue(static_cast<int32_t>(10)));
   AssertEquals(RunGlobalVariablesScript(vm, 5, nullptr, nullptr), 116);
   CheckOriginalGlobalVariables(vm);

   delete vm;
   EndTest();
}

int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

#ifdef _WIN32
   WSADATA wsaData;
   WSAStartup(2, &wsaData);
#endif

#ifndef UNICODE
   SetDefaultCodepage("CP1251"); // Some tests contain cyrillic symbols
#endif

#ifdef _WIN32
   SetEnvironmentVariable(_T("TZ"), _T("EET-02EES"));
   _tzset();
#else
   SetEnvironmentVariable(_T("TZ"), _T("EET-02EEST-03,M3.5.0,M10.5.0"));
   tzset();
#endif

   if (argc > 1)
   {
#ifdef UNICODE
      s_testScriptDirectory = WideStringFromMBStringSysLocale(argv[1]);
#else
      s_testScriptDirectory = argv[1];
#endif
   }

   TestCompiler();
   TestStop();
   TestStopAll();
   TestFileIOAccessControl();
   TestSwitchMemoryUsage();
   TestStdlib();
   TestImportedScript();
   TestLibrary();
   TestLibraryConcurrentAccess();
   TestRegexpInMultipleThreads();
   TestSharedCode();
   TestVariableSystem();
   TestLocalVariables();
   TestVariableSlots();
   TestGlobalVariablesAndConstants();
   RunTestScript(_T("addr.nxsl"));
   RunTestScript(_T("arithmetic.nxsl"));
   RunTestScript(_T("arrays.nxsl"));
   RunTestScript(_T("base64.nxsl"));
   RunTestScript(_T("bitops.nxsl"));
   RunTestScript(_T("boolean.nxsl"));
   RunTestScript(_T("bytestream.nxsl"));
   RunTestScript(_T("concat.nxsl"));
   RunTestScript(_T("compound-assign.nxsl"));
   RunTestScript(_T("conditions.nxsl"));
   RunTestScript(_T("control.nxsl"));
   RunTestScript(_T("do-first.nxsl"));
   RunTestScript(_T("geolocation.nxsl"));
   RunTestScript(_T("gethost.nxsl"));
   RunTestScript(_T("globals.nxsl"));
   RunTestScript(_T("hashmap.nxsl"));
   RunTestScript(_T("increment.nxsl"));
   RunTestScript(_T("inetaddr.nxsl"));
   RunTestScript(_T("invoke.nxsl"));
   RunTestScript(_T("json.nxsl"));
   RunTestScript(_T("like.nxsl"));
   RunTestScript(_T("macaddr.nxsl"));
   RunTestScript(_T("math.nxsl"));
   RunTestScript(_T("range.nxsl"));
   RunTestScript(_T("regexp.nxsl"));
   RunTestScript(_T("strings.nxsl"));
   RunTestScript(_T("time.nxsl"));
   RunTestScript(_T("try-catch.nxsl"));
   RunTestScript(_T("types.nxsl"));
   RunTestScript(_T("variables.nxsl"));
   RunTestScript(_T("while-first.nxsl"));
   RunTestScript(_T("with.nxsl"));

#ifdef UNICODE
   MemFree(s_testScriptDirectory);
#endif

   return 0;
}
