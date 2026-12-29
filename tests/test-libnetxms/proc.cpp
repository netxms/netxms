#include <nms_common.h>
#include <nms_util.h>
#include <nxproc.h>
#include <nxcpapi.h>
#include <testtools.h>

#ifndef _WIN32
#include <signal.h>
#endif

/**
 * Worker for process executor test
 */
void TestProcessExecutorWorker()
{
   ThreadSleep(2);
}

/**
 * Test process executor
 */
void TestProcessExecutor(const char *procname)
{
   TCHAR cmdLine[MAX_PATH];
   _sntprintf(cmdLine, MAX_PATH, _T("%hs @proc"), procname);

   StartTest(_T("Process executor - create"));
   ProcessExecutor e(cmdLine);
   AssertTrue(e.execute());
   AssertTrue(e.isRunning());
   EndTest();

   StartTest(_T("Process executor - wait timeout"));
   AssertFalse(e.waitForCompletion(500));
   EndTest();

   StartTest(_T("Process executor - wait"));
   AssertTrue(e.waitForCompletion(5000));
   EndTest();

   StartTest(_T("Process executor - not running"));
   AssertFalse(e.isRunning());
   EndTest();

   StartTest(_T("Process executor - re-run"));
   e.execute();
   AssertTrue(e.isRunning());
   EndTest();

   StartTest(_T("Process executor - stop"));
   e.stop();
   ThreadSleepMs(100);
   AssertFalse(e.isRunning());
   EndTest();

   StartTest(_T("Process executor - wait after stop"));
   AssertTrue(e.waitForCompletion(500));
   EndTest();

   StartTest(_T("Process executor - create without shell"));
   ProcessExecutor e2(cmdLine, false);
   AssertTrue(e2.execute());
   AssertTrue(e2.isRunning());
   e2.stop();
   ThreadSleepMs(100);
   AssertFalse(e2.isRunning());
   EndTest();

   StartTest(_T("Process executor - [] command line syntax"));
   _sntprintf(cmdLine, MAX_PATH, _T("['%hs', '@proc']"), procname);
   ProcessExecutor e3(cmdLine);
   AssertTrue(e3.execute());
   AssertTrue(e3.isRunning());
   e3.stop();
   ThreadSleepMs(100);
   AssertFalse(e3.isRunning());
   EndTest();

#ifndef _WIN32
   // Argument limit is 255 entries including the executable; 256 must fail with E2BIG.
   // Same executable in positive and negative cases so exit code 127 can only mean E2BIG.
   StringBuffer arrayCmd(_T("['/bin/sh', '-c', 'exit 0'"));
   for(int i = 0; i < 252; i++)
      arrayCmd.append(_T(", 'a'"));
   StringBuffer arrayCmd255(arrayCmd);
   arrayCmd255.append(_T("]"));
   StringBuffer arrayCmd256(arrayCmd);
   arrayCmd256.append(_T(", 'a']"));

   StartTest(_T("Process executor - [] command line syntax with 255 arguments"));
   ProcessExecutor e4(arrayCmd255);
   AssertTrue(e4.execute());
   AssertTrue(e4.waitForCompletion(5000));
   AssertEquals(e4.getExitCode(), 0u);
   EndTest();

   StartTest(_T("Process executor - [] command line syntax with 256 arguments"));
   ProcessExecutor e5(arrayCmd256);
   if (e5.execute())   // platforms without vfork cannot report exec failure to the parent
   {
      AssertTrue(e5.waitForCompletion(5000));
      AssertEquals(e5.getExitCode(), 127u);
   }
   EndTest();

   StringBuffer plainCmd255(_T("/bin/sh -c 'exit 0'"));
   for(int i = 0; i < 252; i++)
      plainCmd255.append(_T(" a"));
   StringBuffer plainCmd256(plainCmd255);
   plainCmd256.append(_T(" a"));

   StartTest(_T("Process executor - plain command line with 255 arguments"));
   ProcessExecutor e6(plainCmd255, false);
   AssertTrue(e6.execute());
   AssertTrue(e6.waitForCompletion(5000));
   AssertEquals(e6.getExitCode(), 0u);
   EndTest();

   StartTest(_T("Process executor - plain command line with 256 arguments"));
   ProcessExecutor e7(plainCmd256, false);
   if (e7.execute())   // platforms without vfork cannot report exec failure to the parent
   {
      AssertTrue(e7.waitForCompletion(5000));
      AssertEquals(e7.getExitCode(), 127u);
   }
   EndTest();
#endif

   StartTest(_T("Process executor - [] command line argument boundaries"));
   _sntprintf(cmdLine, MAX_PATH, _T("['%hs', '@args', 'a b', '', 'c\"d', 'd''d', \"c'c\", \"other '\"\"\", 'e f\\', '\\\"f', 'g\th', 'plain']"), procname);
   OutputCapturingProcessExecutor e8(cmdLine);
   AssertTrue(e8.execute());
   AssertTrue(e8.waitForCompletion(5000));
   AssertEquals(e8.getExitCode(), 0u);
   AssertEquals(e8.getOutput(), "a b||c\"d|d'd|c'c|other '\"|e f\\|\\\"f|g\th|plain|");
   EndTest();

   StartTest(_T("Process executor - [] command line with trailing comma"));
   _sntprintf(cmdLine, MAX_PATH, _T("['%hs', '@args', 'a', ]"), procname);
   OutputCapturingProcessExecutor e9(cmdLine);
   AssertTrue(e9.execute());
   AssertTrue(e9.waitForCompletion(5000));
   AssertEquals(e9.getExitCode(), 0u);
   AssertEquals(e9.getOutput(), "a|");
   EndTest();

   // Element with unbalanced quotes never terminates, so it and everything after it is dropped
   StartTest(_T("Process executor - [] command line with unbalanced quotes"));
   static const TCHAR *unbalancedTemplates[] = { _T("['%hs', '@args', 'c'd']"), _T("['%hs', '@args', ''']") };
   for(int i = 0; i < 2; i++)
   {
      _sntprintf(cmdLine, MAX_PATH, unbalancedTemplates[i], procname);
      OutputCapturingProcessExecutor unbalanced(cmdLine);
      AssertTrue(unbalanced.execute());
      AssertTrue(unbalanced.waitForCompletion(5000));
      AssertEquals(unbalanced.getExitCode(), 0u);
      AssertEquals(unbalanced.getOutput(), "");
   }
   EndTest();

   _sntprintf(cmdLine, MAX_PATH, _T("%hs @stderr"), procname);

   StartTest(_T("Process executor - capture standard error with output"));
   OutputCapturingProcessExecutor e10(cmdLine);
   AssertTrue(e10.execute());
   AssertTrue(e10.waitForCompletion(5000));
   AssertEquals(e10.getExitCode(), 0u);
   AssertEquals(e10.getOutput(), "warning|output");
   EndTest();

   StartTest(_T("Process executor - discard standard error"));
   OutputCapturingProcessExecutor e11(cmdLine);
   e11.discardErrorStream();
   AssertTrue(e11.execute());
   AssertTrue(e11.waitForCompletion(5000));
   AssertEquals(e11.getExitCode(), 0u);
   AssertEquals(e11.getOutput(), "output");
   EndTest();
}

/**
 * Sub-process request handler
 */
NXCPMessage *TestSubProcessRequestHandler(UINT16 command, const void *data, size_t dataSize)
{
   if (command == SPC_USER)
   {
      NXCPMessage *response = new NXCPMessage(SPC_REQUEST_COMPLETED, 0);
      return response;
   }
   return NULL;
}

/**
 * Test sub-process
 */
void TestSubProcess(const char *procname, bool debug)
{
   TCHAR cmdLine[MAX_PATH];
   _sntprintf(cmdLine, MAX_PATH, _T("%hs @subproc%s"), procname, debug ? _T(" -debug") : _T(""));

   StartTest(_T("Sub-process executor - create"));
   SubProcessExecutor e(_T("TEST"), cmdLine);
   AssertTrue(e.execute());
   AssertTrue(e.isRunning());
   EndTest();

   StartTest(_T("Sub-process executor - execute request"));
   void *response = nullptr;
   size_t responseLen = 0;
   AssertTrue(e.sendRequest(SPC_USER, "ECHO", 4, &response, &responseLen, 5000));
   MemFree(response);
   EndTest();

   StartTest(_T("Sub-process executor - request timeout"));
   AssertFalse(e.sendRequest(SPC_USER + 1, NULL, 0, NULL, NULL, 2000));
   EndTest();

   StartTest(_T("Sub-process executor - background restart"));
#ifdef _WIN32
   TerminateProcess(e.getProcessHandle(), 127);
#else
   kill(e.getProcessId(), SIGKILL);
#endif
   ThreadSleepMs(200);
   AssertFalse(e.isRunning());
   ThreadSleep(5);
   AssertTrue(e.isRunning());
   EndTest();

   StartTest(_T("Sub-process executor - stop"));
   e.stop();
   ThreadSleepMs(100);
   AssertFalse(e.isRunning());
   EndTest();

   StartTest(_T("Sub-process executor - wait after stop"));
   AssertTrue(e.waitForCompletion(500));
   EndTest();
}

#ifndef _WIN32

/**
 * Count open file descriptors in range used by the test
 */
static int CountOpenFileDescriptors()
{
   int count = 0;
   for(int fd = 0; fd < 1024; fd++)
      if (fcntl(fd, F_GETFD) != -1)
         count++;
   return count;
}

/**
 * Request handler for named pipe listener that should never be called
 */
static void UnexpectedNamedPipeRequestHandler(NamedPipe *pipe, void *userArg)
{
   *static_cast<bool*>(userArg) = true;
}

/**
 * Test that named pipe listener closes connections rejected by user check
 */
void TestNamedPipeRejectedConnections()
{
   StartTest(_T("Named pipe listener - rejected connections are closed"));

   int fdCountBefore = CountOpenFileDescriptors();

   TCHAR name[64];
   _sntprintf(name, 64, _T("nxtest.npipe.%u"), static_cast<unsigned int>(getpid()));
   bool handlerCalled = false;
   NamedPipeListener *listener = NamedPipeListener::create(name, UnexpectedNamedPipeRequestHandler, &handlerCalled, _T("nx-test-no-such-user"));
   AssertNotNull(listener);
   listener->start();

   for(int i = 0; i < 32; i++)
   {
      NamedPipe *pipe = NamedPipe::connect(name);
      AssertNotNull(pipe);
      char buffer[16];
      AssertEquals(RecvEx(pipe->handle(), buffer, sizeof(buffer), 0, 5000), static_cast<ssize_t>(0));   // listener closed the connection
      delete pipe;
   }
   AssertFalse(handlerCalled);

   listener->stop();
   delete listener;

   AssertEquals(CountOpenFileDescriptors(), fdCountBefore);
   EndTest();
}

#endif
