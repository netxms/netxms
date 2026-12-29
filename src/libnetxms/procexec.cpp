/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Raden Solutions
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
** File: procexec.cpp
**
**/

#include "libnetxms.h"
#include <nxproc.h>
#include <signal.h>

#ifndef _WIN32
#include <sys/wait.h>
#endif

#define DEBUG_TAG _T("procexec")

#ifdef _WIN32

/**
 * Next free pipe ID
 */
static VolatileCounter s_pipeId = 0;

/**
 * Create pipe
 */
static bool CreatePipeEx(LPHANDLE lpReadPipe, LPHANDLE lpWritePipe, bool asyncRead)
{
   TCHAR name[MAX_PATH];
   _sntprintf(name, MAX_PATH, _T("\\\\.\\Pipe\\nxexec.%08x.%08x"), GetCurrentProcessId(), InterlockedIncrement(&s_pipeId));

	SECURITY_ATTRIBUTES sa;
	sa.nLength = sizeof(SECURITY_ATTRIBUTES);
	sa.lpSecurityDescriptor = NULL;
	sa.bInheritHandle = TRUE;

   HANDLE readHandle = CreateNamedPipe(
      name,
      PIPE_ACCESS_INBOUND | (asyncRead ? FILE_FLAG_OVERLAPPED : 0),
      PIPE_TYPE_BYTE | PIPE_WAIT,
      1,           // Number of pipes
      8192,        // Out buffer size
      8192,        // In buffer size
      60000,       // Timeout in ms
      &sa
   );
   if (readHandle == INVALID_HANDLE_VALUE)
      return false;

   HANDLE writeHandle = CreateFile(
      name,
      GENERIC_WRITE,
      0,                         // No sharing
      &sa,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL,
      NULL                       // Template file
   );
   if (writeHandle == INVALID_HANDLE_VALUE)
   {
      DWORD error = GetLastError();
      CloseHandle(readHandle);
      SetLastError(error);
      return false;
   }

   *lpReadPipe = readHandle;
   *lpWritePipe = writeHandle;
   return true;
}

#endif /* _WIN32 */

/**
 * Next free executor ID
 */
static VolatileCounter s_executorId = 0;

/**
 * Create new process executor object for given command line
 */
ProcessExecutor::ProcessExecutor(const TCHAR *cmd, bool shellExec, bool selfDestruct) : m_initLock(MutexType::FAST), m_completed(true)
{
   m_id = InterlockedIncrement(&s_executorId);
#ifdef _WIN32
   m_phandle = INVALID_HANDLE_VALUE;
   m_jobHandle = nullptr;
   m_pipe = INVALID_HANDLE_VALUE;
#else
   m_pid = 0;
   m_pipe[0] = -1;
   m_pipe[1] = -1;
#endif
   m_cmd = MemCopyString(cmd);
   m_workingDirectory = nullptr;
   Trim(m_cmd);
   m_shellExec = shellExec && (m_cmd[0] != '[');
   m_sendOutput = false;
   m_replaceNullCharacters = false;
   m_selfDestruct = selfDestruct;
   m_discardErrorStream = false;
   m_outputThread = INVALID_THREAD_HANDLE;
   m_started = false;
   m_running = false;
   m_exitCode = -1;
}

/**
 * Destructor
 */
ProcessExecutor::~ProcessExecutor()
{
   stop();
   if (m_selfDestruct)
      ThreadDetach(m_outputThread);
   else
      ThreadJoin(m_outputThread);
   MemFree(m_cmd);
   MemFree(m_workingDirectory);
#ifdef _WIN32
   if (m_phandle != INVALID_HANDLE_VALUE)
      CloseHandle(m_phandle);
   if (m_jobHandle != nullptr)
      CloseHandle(m_jobHandle);
#endif
}

#ifdef _WIN32

#if (_WIN32_WINNT >= 0x0600)

/**
 * Set explicit list of inherited handles (array should stay valid until process is created)
 */
static bool SetInheritedHandles(STARTUPINFOEX *si, HANDLE *handles, size_t count, uint32_t executorId)
{
   SIZE_T size;
   if (!InitializeProcThreadAttributeList(nullptr, 1, 0, &size))
   {
      if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
      {
         TCHAR buffer[1024];
         nxlog_debug_tag_object(DEBUG_TAG, executorId, 4, _T("ProcessExecutor::execute(): InitializeProcThreadAttributeList failed (%s)"), GetSystemErrorText(GetLastError(), buffer, 1024));
         return false;
      }
   }
   si->lpAttributeList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(MemAlloc(size));

   if (!InitializeProcThreadAttributeList(si->lpAttributeList, 1, 0, &size))
   {
      TCHAR buffer[1024];
      nxlog_debug_tag_object(DEBUG_TAG, executorId, 4, _T("ProcessExecutor::execute(): InitializeProcThreadAttributeList failed (%s)"), GetSystemErrorText(GetLastError(), buffer, 1024));
      MemFree(si->lpAttributeList);
      return false;
   }

   if (!UpdateProcThreadAttribute(si->lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, count * sizeof(HANDLE), nullptr, nullptr))
   {
      TCHAR buffer[1024];
      nxlog_debug_tag_object(DEBUG_TAG, executorId, 4, _T("ProcessExecutor::execute(): UpdateProcThreadAttribute failed (%s)"), GetSystemErrorText(GetLastError(), buffer, 1024));
      MemFree(si->lpAttributeList);
      return false;
   }

   return true;
}

#endif   /* _WIN32_WINNT >= 0x0600 */

/**
 * Append command line argument quoted so that CommandLineToArgvW in the child yields exactly this string
 */
static void AppendQuotedArgument(StringBuffer& cmdLine, const TCHAR *arg)
{
   if ((*arg != 0) && (_tcspbrk(arg, _T(" \t\"")) == nullptr))
   {
      cmdLine.append(arg);
      return;
   }

   cmdLine.append(_T('"'));
   size_t backslashes = 0;
   for(const TCHAR *p = arg; *p != 0; p++)
   {
      if (*p == _T('\\'))
      {
         backslashes++;
         continue;
      }
      if (*p == _T('"'))
      {
         for(size_t i = 0; i < backslashes * 2 + 1; i++)
            cmdLine.append(_T('\\'));
      }
      else
      {
         for(size_t i = 0; i < backslashes; i++)
            cmdLine.append(_T('\\'));
      }
      backslashes = 0;
      cmdLine.append(*p);
   }
   for(size_t i = 0; i < backslashes * 2; i++)
      cmdLine.append(_T('\\'));
   cmdLine.append(_T('"'));
}

/**
 * Build process command line. For argument array form each element becomes exactly one argument of the
 * child process; the raw first element is returned as application name for CreateProcess.
 */
static const TCHAR *BuildCommandLine(const TCHAR *cmd, StringBuffer& appNameBuffer, StringBuffer& cmdLine)
{
   const TCHAR *appName;
   if (cmd[0] == _T('['))
   {
      bool squotes = false, dquotes = false, firstElement = true, hasElement = false;
      StringBuffer element;
      for (const TCHAR *p = cmd + 1; *p != 0; p++)
      {
         if (!squotes && !dquotes)
         {
            if ((*p == ']') || (*p == ','))
            {
               if (hasElement)
               {
                  if (firstElement)
                  {
                     appNameBuffer = element;
                     firstElement = false;
                  }
                  else
                  {
                     cmdLine.append(_T(' '));
                  }
                  AppendQuotedArgument(cmdLine, element);
                  element.clear();
                  hasElement = false;
               }
               if (*p == ']')
                  break;
            }
            else if (*p == '\'')
            {
               squotes = true;
               hasElement = true;
            }
            else if (*p == '"')
            {
               dquotes = true;
               hasElement = true;
            }
            continue;
         }

         if (squotes && (*p == _T('\'')))
         {
            if (*(p + 1) == _T('\''))
            {
               element.append(_T('\''));
               p++;
            }
            else
            {
               squotes = false;
            }
         }
         else if (dquotes && (*p == _T('"')))
         {
            if (*(p + 1) == _T('"'))
            {
               element.append(_T('"'));
               p++;
            }
            else
            {
               dquotes = false;
            }
         }
         else
         {
            element.append(*p);
         }
      }
      appName = appNameBuffer.cstr();
   }
   else
   {
      cmdLine.append(cmd);
      appName = nullptr;
   }
   return appName;
}

/**
 * Build environment block for child process by merging the current process
 * environment with caller-supplied overrides. Returns a newly allocated,
 * double-null-terminated UNICODE environment block (caller frees with MemFree),
 * or nullptr if no overrides were supplied (child inherits environment as-is).
 * Override matching is case-insensitive, per Windows environment semantics.
 */
static TCHAR *BuildEnvironmentBlock(const StringMap& env)
{
   if (env.isEmpty())
      return nullptr;

   StringList overrideKeys, entries;
   env.forEach([&overrideKeys, &entries](const TCHAR *key, const void *value) -> EnumerationCallbackResult
      {
         overrideKeys.add(key);
         StringBuffer kv(key);
         kv.append(_T('='));
         kv.append(static_cast<const TCHAR*>(value));
         entries.add(kv);
         return _CONTINUE;
      });

   // Copy inherited entries, skipping any whose key is overridden. Entries that
   // start with '=' (Windows per-drive working-directory vars) are kept as-is.
   LPWCH current = GetEnvironmentStringsW();
   if (current != nullptr)
   {
      for(const WCHAR *p = current; *p != 0; p += wcslen(p) + 1)
      {
         const WCHAR *eq = wcschr(p, L'=');
         bool overridden = false;
         if ((eq != nullptr) && (eq != p))
         {
            size_t keyLen = static_cast<size_t>(eq - p);
            for(int i = 0; i < overrideKeys.size(); i++)
            {
               const TCHAR *k = overrideKeys.get(i);
               if ((_tcslen(k) == keyLen) && (_tcsnicmp(k, p, keyLen) == 0))
               {
                  overridden = true;
                  break;
               }
            }
         }
         if (!overridden)
            entries.add(p);
      }
      FreeEnvironmentStringsW(current);
   }

   size_t total = 1;   // final terminating null
   for(int i = 0; i < entries.size(); i++)
      total += _tcslen(entries.get(i)) + 1;

   TCHAR *block = MemAllocArray<TCHAR>(total);
   TCHAR *w = block;
   for(int i = 0; i < entries.size(); i++)
   {
      size_t len = _tcslen(entries.get(i));
      memcpy(w, entries.get(i), (len + 1) * sizeof(TCHAR));
      w += len + 1;
   }
   *w = 0;   // double-null termination
   return block;
}

/**
 * Execute command with output capture
 */
bool ProcessExecutor::executeWithOutput()
{
   SECURITY_ATTRIBUTES sa;
   sa.nLength = sizeof(SECURITY_ATTRIBUTES);
   sa.lpSecurityDescriptor = nullptr;
   sa.bInheritHandle = TRUE;

   HANDLE stdoutRead, stdoutWrite;
   if (!CreatePipeEx(&stdoutRead, &stdoutWrite, true))
   {
      TCHAR buffer[1024];
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::execute(): cannot create pipe (%s)"), GetSystemErrorText(GetLastError(), buffer, 1024));
      return false;
   }

   // Ensure the read handle to the pipe for STDOUT is not inherited.
   SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

   HANDLE stderrWrite = stdoutWrite;
   if (m_discardErrorStream)
   {
      stderrWrite = CreateFile(_T("NUL"), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (stderrWrite == INVALID_HANDLE_VALUE)
      {
         TCHAR buffer[1024];
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::execute(): cannot open NUL device (%s)"), GetSystemErrorText(GetLastError(), buffer, 1024));
         CloseHandle(stdoutRead);
         CloseHandle(stdoutWrite);
         return false;
      }
   }

#if (_WIN32_WINNT >= 0x0600)
   STARTUPINFOEX si;
   PROCESS_INFORMATION pi;

   memset(&si, 0, sizeof(STARTUPINFOEX));
   si.StartupInfo.cb = sizeof(STARTUPINFOEX);
   si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
   si.StartupInfo.hStdOutput = stdoutWrite;
   si.StartupInfo.hStdError = stderrWrite;
   HANDLE inheritedHandles[2] = { stdoutWrite, stderrWrite };
   SetInheritedHandles(&si, inheritedHandles, m_discardErrorStream ? 2 : 1, m_id);
#else
   // Windows XP: PROC_THREAD_ATTRIBUTE_HANDLE_LIST (scoped handle inheritance)
   // is unavailable. Use a plain STARTUPINFO and inherit all inheritable
   // handles; the pipe read handle was already marked non-inheritable above.
   STARTUPINFO si;
   PROCESS_INFORMATION pi;

   memset(&si, 0, sizeof(STARTUPINFO));
   si.cb = sizeof(STARTUPINFO);
   si.dwFlags = STARTF_USESTDHANDLES;
   si.hStdOutput = stdoutWrite;
   si.hStdError = stderrWrite;
#endif

   bool success = false;

   StringBuffer appNameBuffer;
   StringBuffer cmdLine(m_shellExec ? _T("CMD.EXE /C ") : _T(""));
   const TCHAR *appName = BuildCommandLine(m_cmd, appNameBuffer, cmdLine);
   TCHAR *envBlock = BuildEnvironmentBlock(m_environment);
   DWORD creationFlags = CREATE_SUSPENDED | ((envBlock != nullptr) ? CREATE_UNICODE_ENVIRONMENT : 0);
#if (_WIN32_WINNT >= 0x0600)
   creationFlags |= EXTENDED_STARTUPINFO_PRESENT;
   BOOL created = CreateProcess(appName, cmdLine.getBuffer(), nullptr, nullptr, TRUE, creationFlags, envBlock, m_workingDirectory, &si.StartupInfo, &pi);
#else
   BOOL created = CreateProcess(appName, cmdLine.getBuffer(), nullptr, nullptr, TRUE, creationFlags, envBlock, m_workingDirectory, &si, &pi);
#endif
   MemFree(envBlock);
   if (created)
   {
      if (appName != nullptr)
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::executeWithOutput(): process [exec=\"%s\" cmdline=\"%s\"] started (PID=%u)"), appName, cmdLine.cstr(), pi.dwProcessId);
      else
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::executeWithOutput(): process \"%s\" started (PID=%u)"), cmdLine.cstr(), pi.dwProcessId);

      m_phandle = pi.hProcess;

      m_jobHandle = CreateJobObject(nullptr, nullptr);
      if (m_jobHandle != nullptr)
      {
         JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
         memset(&jeli, 0, sizeof(jeli));
         jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
         if (!SetInformationJobObject(m_jobHandle, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) ||
             !AssignProcessToJobObject(m_jobHandle, pi.hProcess))
         {
            TCHAR emsg[1024];
            nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithOutput(): cannot configure job object (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
            CloseHandle(m_jobHandle);
            m_jobHandle = nullptr;
         }
      }
      else
      {
         TCHAR emsg[1024];
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithOutput(): cannot create job object (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
      }

      ResumeThread(pi.hThread);
      CloseHandle(pi.hThread);
      CloseHandle(stdoutWrite);
      m_pipe = stdoutRead;
      m_outputThread = ThreadCreateEx(readOutput, this);
      success = true;
   }
   else
   {
      TCHAR buffer[1024];
      if (appName != nullptr)
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithOutput(): cannot create process [exec=\"%s\" cmdline=\"%s\"] (Error 0x%08x: %s)"),
            appName, cmdLine.cstr(), GetLastError(), GetSystemErrorText(GetLastError(), buffer, 1024));
      else
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithOutput(): cannot create process \"%s\" (Error 0x%08x: %s)"),
            cmdLine.cstr(), GetLastError(), GetSystemErrorText(GetLastError(), buffer, 1024));

      CloseHandle(stdoutRead);
      CloseHandle(stdoutWrite);
   }

   if (m_discardErrorStream)
      CloseHandle(stderrWrite);

#if (_WIN32_WINNT >= 0x0600)
   DeleteProcThreadAttributeList(si.lpAttributeList);
   MemFree(si.lpAttributeList);
#endif
   return success;
}

/**
 * Execute command without output capture
 */
bool ProcessExecutor::executeWithoutOutput()
{
   StringBuffer appNameBuffer;
   StringBuffer cmdLine(m_shellExec ? _T("CMD.EXE /C ") : _T(""));
   const TCHAR *appName = BuildCommandLine(m_cmd, appNameBuffer, cmdLine);

   STARTUPINFO si;
   memset(&si, 0, sizeof(STARTUPINFO));
   si.cb = sizeof(STARTUPINFO);

   PROCESS_INFORMATION pi;
   TCHAR *envBlock = BuildEnvironmentBlock(m_environment);
   DWORD creationFlags = CREATE_SUSPENDED | ((envBlock != nullptr) ? CREATE_UNICODE_ENVIRONMENT : 0);
   BOOL created = CreateProcess(appName, cmdLine.getBuffer(), nullptr, nullptr, FALSE, creationFlags, envBlock, m_workingDirectory, &si, &pi);
   MemFree(envBlock);
   if (!created)
   {
      TCHAR buffer[1024];
      if (appName != nullptr)
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithoutOutput(): cannot create process [exec=\"%s\" cmdline=\"%s\"] (Error 0x%08x: %s)"),
            appName, cmdLine.cstr(), GetLastError(), GetSystemErrorText(GetLastError(), buffer, 1024));
      else
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithoutOutput(): cannot create process \"%s\" (Error 0x%08x: %s)"),
            cmdLine.cstr(), GetLastError(), GetSystemErrorText(GetLastError(), buffer, 1024));
      return false;
   }

   if (appName != nullptr)
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::executeWithoutOutput(): process [exec=\"%s\" cmdline=\"%s\"] started (PID=%u)"), appName, cmdLine.cstr(), pi.dwProcessId);
   else
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::executeWithoutOutput(): process \"%s\" started (PID=%u)"), cmdLine.cstr(), pi.dwProcessId);

   m_phandle = pi.hProcess;

   m_jobHandle = CreateJobObject(nullptr, nullptr);
   if (m_jobHandle != nullptr)
   {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
      memset(&jeli, 0, sizeof(jeli));
      jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      if (!SetInformationJobObject(m_jobHandle, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli)) ||
          !AssignProcessToJobObject(m_jobHandle, pi.hProcess))
      {
         TCHAR emsg[1024];
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithoutOutput(): cannot configure job object (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
         CloseHandle(m_jobHandle);
         m_jobHandle = nullptr;
      }
   }
   else
   {
      TCHAR emsg[1024];
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::executeWithoutOutput(): cannot create job object (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
   }

   ResumeThread(pi.hThread);
   CloseHandle(pi.hThread);
   return true;
}

#else

#if defined(__linux__) && !WITH_ADDRESS_SANITIZER
#define USE_VFORK 1
#else
#define USE_VFORK 0
#endif

extern char **environ;

/**
 * Build environment block for child process by merging the current process
 * environment with caller-supplied overrides. Returns a newly allocated,
 * nullptr-terminated array of "KEY=VALUE" strings (free with FreeEnvironmentBlock),
 * or nullptr if no overrides were supplied (child inherits environment as-is).
 * The block is built in the parent so the child only reads it before exec().
 */
static char **BuildEnvironmentBlock(const StringMap& env)
{
   if (env.isEmpty())
      return nullptr;

   int overrideCount = env.size();
   char **overrides = MemAllocArray<char*>(overrideCount);
   size_t *keyLengths = MemAllocArray<size_t>(overrideCount);

   int idx = 0;
   env.forEach([&overrides, &keyLengths, &idx](const TCHAR *key, const void *value) -> EnumerationCallbackResult
      {
         StringBuffer kv(key);
         kv.append(_T('='));
         kv.append(static_cast<const TCHAR*>(value));
#ifdef UNICODE
         char *mb = MBStringFromWideStringSysLocale(kv);
#else
         char *mb = MemCopyStringA(kv);
#endif
         const char *eq = strchr(mb, '=');
         keyLengths[idx] = (eq != nullptr) ? static_cast<size_t>(eq - mb) : strlen(mb);
         overrides[idx] = mb;
         idx++;
         return _CONTINUE;
      });

   int baseCount = 0;
   for(char **e = environ; *e != nullptr; e++)
      baseCount++;

   char **block = MemAllocArray<char*>(baseCount + overrideCount + 1);
   int n = 0;

   // Copy inherited entries, skipping any whose key is overridden (case-sensitive)
   for(char **e = environ; *e != nullptr; e++)
   {
      bool overridden = false;
      for(int i = 0; i < overrideCount; i++)
      {
         if (!strncmp(*e, overrides[i], keyLengths[i]) && ((*e)[keyLengths[i]] == '='))
         {
            overridden = true;
            break;
         }
      }
      if (!overridden)
         block[n++] = MemCopyStringA(*e);
   }

   // Append overrides (ownership of the rendered strings transfers to the block)
   for(int i = 0; i < overrideCount; i++)
      block[n++] = overrides[i];
   block[n] = nullptr;

   MemFree(overrides);
   MemFree(keyLengths);
   return block;
}

/**
 * Free environment block created by BuildEnvironmentBlock
 */
static void FreeEnvironmentBlock(char **block)
{
   if (block == nullptr)
      return;
   for(char **e = block; *e != nullptr; e++)
      MemFree(*e);
   MemFree(block);
}

/**
 * Detect address sanitizer instrumentation
 */
#if defined(__SANITIZE_ADDRESS__)
#define ASAN_BUILD 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ASAN_BUILD 1
#endif
#endif

/**
 * Arguments for process entry
 */
struct ProcessEntryArgs
{
   char *cmdline;
   bool shellExec;
   bool discardErrorStream;
   int pipe[2];
   const char *workingDirectory;
   char **envp;
   int *execError;
#if USE_VFORK
   sigset_t oldmask;
#endif
};

/**
 * Entry for cloned process. This function never returns.
 */
static int ProcessEntry(void *argsp)
{
   ProcessEntryArgs *args = static_cast<ProcessEntryArgs*>(argsp);

   setpgid(0, 0); // new process group
   close(args->pipe[0]);
   dup2(args->pipe[1], STDOUT_FILENO);
   dup2(args->pipe[1], STDERR_FILENO);
   close(args->pipe[1]);
   int fd = open("/dev/null", O_RDONLY);
   if (fd != -1)
   {
      dup2(fd, STDIN_FILENO);
      close(fd);
   }
   else
   {
      close(STDIN_FILENO);
   }
   if (args->discardErrorStream)
   {
      fd = open("/dev/null", O_WRONLY);
      if (fd != -1)
      {
         dup2(fd, STDERR_FILENO);
         close(fd);
      }
      else
      {
         close(STDERR_FILENO);
      }
   }
   if (args->workingDirectory != nullptr)
   {
      if (chdir(args->workingDirectory) != 0)
      {
         *args->execError = errno;
         char errorMessage[1024];
         snprintf(errorMessage, sizeof(errorMessage), "Cannot change working directory to \"%s\" (%s)\n", args->workingDirectory, strerror(errno));
         write(STDERR_FILENO, errorMessage, strlen(errorMessage));
         _exit(127);
      }
   }

#ifdef ASAN_BUILD
   // Do not pass sanitizer variables set by nx-run-asan-binary into spawned commands -
   // preloaded LeakSanitizer would alter their exit code and discard buffered stdout
   char *sanitizedEnv[1024];
   char **sourceEnv = (args->envp != nullptr) ? args->envp : environ;
   int ecount = 0;
   for(int i = 0; (sourceEnv[i] != nullptr) && (ecount < 1023); i++)
   {
      if ((strncmp(sourceEnv[i], "LD_PRELOAD=", 11) != 0) && (strncmp(sourceEnv[i], "ASAN_OPTIONS=", 13) != 0))
         sanitizedEnv[ecount++] = sourceEnv[i];
   }
   sanitizedEnv[ecount] = nullptr;
   args->envp = sanitizedEnv;
#endif

#if USE_VFORK
   pthread_sigmask(SIG_SETMASK, &args->oldmask, nullptr);
#endif

   // Signal mask survives exec. Agent and server threads block termination signals (they are
   // handled by a dedicated signal thread), so unblock them to keep the child terminable with
   // SIGTERM. SIGPIPE stays as inherited, so a child writing into a pipe nobody reads gets EPIPE
   // instead of being killed.
   sigset_t terminationSignals;
   sigemptyset(&terminationSignals);
   sigaddset(&terminationSignals, SIGTERM);
   sigaddset(&terminationSignals, SIGINT);
   sigaddset(&terminationSignals, SIGHUP);
   sigaddset(&terminationSignals, SIGQUIT);
   pthread_sigmask(SIG_UNBLOCK, &terminationSignals, nullptr);

   if (args->shellExec)
   {
      if (args->envp != nullptr)
      {
         char *argv[] = { const_cast<char*>("/bin/sh"), const_cast<char*>("-c"), args->cmdline, nullptr };
         execve("/bin/sh", argv, args->envp);
      }
      else
      {
         execl("/bin/sh", "/bin/sh", "-c", args->cmdline, nullptr);
      }
   }
   else
   {
      char *argv[256];
      const int maxArgs = sizeof(argv) / sizeof(argv[0]) - 1;   // last slot holds terminating nullptr
      bool tooManyArgs = false;
      if (args->cmdline[0] == '[')
      {
         int index = 0;
         bool squotes = false, dquotes = false;
         char *start = nullptr;
         for(char *p = args->cmdline + 1; *p != 0; p++)
         {
            if (!squotes && !dquotes)
            {
               if (*p == ']')
               {
                  if (index == maxArgs)
                  {
                     tooManyArgs = true;
                     break;
                  }
                  argv[index++] = start;
                  break;
               }
               if (*p == ',')
               {
                  if (index == maxArgs)
                  {
                     tooManyArgs = true;
                     break;
                  }
                  argv[index++] = start;
                  start = nullptr;
               }
               else if (*p == '\'')
               {
                  squotes = true;
                  start = p + 1;
               }
               else if (*p == '"')
               {
                  dquotes = true;
                  start = p + 1;
               }
               continue;
            }

            if (squotes && (*p == '\''))
            {
               if (*(p + 1) != '\'')
               {
                  *p = 0;
                  squotes = false;
               }
               else
               {
                  memmove(p, p + 1, strlen(p));
               }
            }
            else if (dquotes && (*p == '"'))
            {
               if (*(p + 1) != '"')
               {
                  *p = 0;
                  dquotes = false;
               }
               else
               {
                  memmove(p, p + 1, strlen(p));
               }
            }
         }
         argv[index] = nullptr;
      }
      else
      {
         argv[0] = args->cmdline;

         int index = 1;
         bool squotes = false, dquotes = false;
         for(char *p = args->cmdline; *p != 0;)
         {
            if ((*p == ' ') && !squotes && !dquotes)
            {
               *p = 0;
               p++;
               while(*p == ' ')
                  p++;
               if (index == maxArgs)
               {
                  tooManyArgs = true;
                  break;
               }
               argv[index++] = p;
            }
            else if ((*p == '\'') && !dquotes)
            {
               squotes = !squotes;
               memmove(p, p + 1, strlen(p));
            }
            else if ((*p == '"') && !squotes)
            {
               dquotes = !dquotes;
               memmove(p, p + 1, strlen(p));
            }
            else if ((*p == '\\') && !squotes)
            {
               // Follow shell convention for backslash:
               // A backslash preserves the literal meaning of the following character, with the exception of ⟨newline⟩.
               // Enclosing characters within double quotes preserves the literal meaning of all characters except dollarsign ($), backquote (`), and backslash (\).
               // The backslash inside double quotes is historically weird, and serves to quote only the following characters:
               //          $ ` " \ <newline>.
               // Otherwise it remains literal.
               if (!dquotes || ((*(p + 1) == '"') || (*(p + 1) == '\\') || (*(p + 1) == '`') || (*(p + 1) == '$')))
               {
                  memmove(p, p + 1, strlen(p));
                  p++;
               }
            }
            else
            {
               p++;
            }
         }
         argv[index] = nullptr;
      }
      if (tooManyArgs)
         errno = E2BIG;
      else if (args->envp != nullptr)
         execve(argv[0], argv, args->envp);
      else
         execv(argv[0], argv);
   }

   // exec failed
   *args->execError = errno;
   char errorMessage[1024];
   snprintf(errorMessage, 1024, "Cannot start process (%s)\n", strerror(errno));
   write(STDERR_FILENO, errorMessage, strlen(errorMessage));
   _exit(127);
   return 0; // never reached
}

/**
 * Spawn new process
 */
static pid_t spawn(char *cmdline, bool shellExec, bool discardErrorStream, int *pipe, const char *workingDirectory, char **envp, int *execError)
{
   ProcessEntryArgs args;
   args.cmdline = cmdline;
   args.shellExec = shellExec;
   args.discardErrorStream = discardErrorStream;
   memcpy(args.pipe, pipe, sizeof(int) * 2);
   args.workingDirectory = workingDirectory;
   args.envp = envp;
   args.execError = execError;

#if USE_VFORK
   int cs;
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);

   sigset_t set;
   sigfillset(&set);
   pthread_sigmask(SIG_BLOCK, &set, &args.oldmask);

   char *stack = MemAllocStringA(65536);
   pid_t pid = clone(ProcessEntry, stack + 65536, CLONE_VM | CLONE_VFORK | SIGCHLD, &args);
   MemFree(stack);

   pthread_sigmask(SIG_SETMASK, &args.oldmask, nullptr);
   pthread_setcancelstate(cs, 0);

#else
   pid_t pid = fork();
   if (pid != 0)
      return pid;
   ProcessEntry(&args);
#endif

   return pid;
}

#endif   /* _WIN32 */

/**
 * Execute command
 */
bool ProcessExecutor::execute()
{
   if (isRunning())
      return false;  // Process already running

   if (m_outputThread != INVALID_THREAD_HANDLE)
   {
      ThreadJoin(m_outputThread);
      m_outputThread = INVALID_THREAD_HANDLE;
   }
   m_completed.reset();

   bool success = false;

#ifdef _WIN32  /* Windows implementation */

   if (m_phandle != INVALID_HANDLE_VALUE)
   {
      CloseHandle(m_phandle);
      m_phandle = INVALID_HANDLE_VALUE;
   }
   if (m_jobHandle != nullptr)
   {
      CloseHandle(m_jobHandle);
      m_jobHandle = nullptr;
   }

   m_initLock.lock();

   success = m_sendOutput ? executeWithOutput() : executeWithoutOutput();

#else /* UNIX implementation */

   if (pipe(m_pipe) == -1)
   {
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::execute(): pipe() call for process \"%s\" failed (%s)"), m_cmd, _tcserror(errno));
      return false;
   }

   // Prevent pipe descriptors from leaking into children spawned concurrently by other
   // threads — an inherited write end would keep the pipe open after our child terminates,
   // and readOutput() would never see EOF (child's stdout/stderr copies made by dup2 in
   // ProcessEntry() do not carry FD_CLOEXEC)
   fcntl(m_pipe[0], F_SETFD, fcntl(m_pipe[0], F_GETFD) | FD_CLOEXEC);
   fcntl(m_pipe[1], F_SETFD, fcntl(m_pipe[1], F_GETFD) | FD_CLOEXEC);

   m_initLock.lock();

#ifdef UNICODE
   char *cmdline = MBStringFromWideStringSysLocale(m_cmd);
#else
   char *cmdline = MemCopyStringA(m_cmd);
#endif
   int execError = 0;
   char **envp = BuildEnvironmentBlock(m_environment);
   m_pid = spawn(cmdline, m_shellExec, m_discardErrorStream, m_pipe, m_workingDirectory, envp, &execError);
   MemFree(cmdline);
   FreeEnvironmentBlock(envp);

   if (m_pid != -1)
   {
      close(m_pipe[1]);
      if (execError == 0)
      {
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::execute(): process \"%s\" started (PID=%u)"), m_cmd, m_pid);
         if (m_sendOutput)
         {
            m_outputThread = ThreadCreateEx(readOutput, this);
         }
         else
         {
            close(m_pipe[0]);
            m_outputThread = ThreadCreateEx(waitForProcess, this);
         }
         if (m_outputThread != INVALID_THREAD_HANDLE)
         {
            success = true;
         }
         else
         {
            nxlog_debug_tag_object(DEBUG_TAG, m_id, 5, _T("ProcessExecutor::execute(): cannot start monitoring thread"));
            if (m_sendOutput)
               close(m_pipe[0]);
            if (kill(-m_pid, SIGKILL) == 0)  // kill all processes in group
               nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::stop(): SIGKILL signal sent to process group %u"), m_pid);
            else
               nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::stop(): cannot send SIGKILL signal to process group %u (%s)"), m_pid, _tcserror(errno));
            waitpid(m_pid, nullptr, 0);
            m_pid = 0;
         }
      }
      else
      {
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::execute(): spawn() call for process \"%s\" failed (%s)"), m_cmd, _tcserror(execError));
         close(m_pipe[0]);
         waitpid(m_pid, nullptr, 0);
         m_pid = 0;
      }
   }
   else
   {
      nxlog_debug_tag_object(DEBUG_TAG, m_id, 4, _T("ProcessExecutor::execute(): fork() call for process \"%s\" failed (%s)"), m_cmd, _tcserror(errno));
      close(m_pipe[0]);
      close(m_pipe[1]);
   }

#endif   /* _WIN32 */

   m_started = true;
   m_running = success;

   m_initLock.unlock();
   return success;
}

#ifndef _WIN32

/**
 * Process waiting thread
 */
void ProcessExecutor::waitForProcess(ProcessExecutor *executor)
{
   executor->m_initLock.lock();
   executor->m_initLock.unlock();

   int status;
   waitpid(executor->m_pid, &status, 0);
   if (WIFEXITED(status))
      executor->m_exitCode = WEXITSTATUS(status);
   else
      executor->m_exitCode = -1;
   executor->m_pid = 0;
   executor->m_running = false;
   executor->m_completed.set();
   if (executor->m_selfDestruct)
      delete executor;
}

#endif

/**
 * Output reading thread
 */
void ProcessExecutor::readOutput(ProcessExecutor *executor)
{
   executor->m_initLock.lock();
   executor->m_initLock.unlock();

   char buffer[4096];

#ifdef _WIN32  /* Windows implementation */

   OVERLAPPED ov;
   memset(&ov, 0, sizeof(OVERLAPPED));
   ov.hEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);

   HANDLE pipe = executor->getOutputPipe();
   while(true)
   {
      if (!ReadFile(pipe, buffer, sizeof(buffer) - 1, nullptr, &ov))
      {
         if (GetLastError() != ERROR_IO_PENDING)
         {
            TCHAR emsg[1024];
            nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): stopped on ReadFile (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
            break;
         }
      }

      HANDLE handles[2];
      handles[0] = ov.hEvent;
      handles[1] = executor->m_phandle;
      DWORD rc;

do_wait:
      rc = WaitForMultipleObjects(2, handles, FALSE, 5000);
      if (rc == WAIT_TIMEOUT)
      {
         // Send empty output on timeout
         executor->onOutput("", 0);
         goto do_wait;
      }
      if (rc == WAIT_OBJECT_0 + 1)
      {
         nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): process termination detected"));
         break;   // Process terminated
      }
      if (rc == WAIT_OBJECT_0)
      {
         DWORD bytes;
         if (GetOverlappedResult(pipe, &ov, &bytes, TRUE))
         {
            if (executor->m_replaceNullCharacters)
            {
               for (DWORD i = 0; i < bytes; i++)
                  if (buffer[i] == 0)
                     buffer[i] = ' ';
            }
            buffer[bytes] = 0;
            executor->onOutput(buffer, bytes);
         }
         else
         {
            TCHAR emsg[1024];
            nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): stopped on GetOverlappedResult (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
            break;
         }
      }
   }

   // Output pipe can be closed before process object is signaled, and then GetExitCodeProcess would return STILL_ACTIVE
   WaitForSingleObject(executor->m_phandle, INFINITE);

   DWORD exitCode;
   if (GetExitCodeProcess(executor->m_phandle, &exitCode))
      executor->m_exitCode = exitCode;
   else
      executor->m_exitCode = -1;

   CloseHandle(ov.hEvent);
   CloseHandle(pipe);

   CloseHandle(executor->m_phandle);
   executor->m_phandle = INVALID_HANDLE_VALUE;

   if (executor->m_jobHandle != nullptr)
   {
      CloseHandle(executor->m_jobHandle);
      executor->m_jobHandle = nullptr;
   }

#else /* UNIX implementation */

   int pipe = executor->getOutputPipe();
   fcntl(pipe, F_SETFD, fcntl(pipe, F_GETFD) | O_NONBLOCK);

   int status = 0;
   bool childReaped = false;
   SocketPoller sp;
   while(true)
   {
      sp.reset();
      sp.add(pipe);
      int rc = sp.poll(10000);
      if (rc > 0)
      {
         rc = read(pipe, buffer, sizeof(buffer) - 1);
         if (rc > 0)
         {
            if (executor->m_replaceNullCharacters)
            {
               for (int i = 0; i < rc; i++)
                  if (buffer[i] == 0)
                     buffer[i] = ' ';
            }
            buffer[rc] = 0;
            executor->onOutput(buffer, rc);
         }
         else
         {
            if ((rc == -1) && ((errno == EAGAIN) || (errno == EINTR)))
            {
               executor->onOutput("", 0);
               continue;
            }
            nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): stopped on read (rc=%d error=\"%s\")"), rc, _tcserror(errno));
            break;
         }
      }
      else if (rc == 0)
      {
         // Send empty output on timeout
         executor->onOutput("", 0);

         // Pipe will never report EOF if its write end is held open by an unrelated
         // process (leaked descriptor or detached grandchild); reap the dead child
         // here so waitForCompletion() in stop() does not block indefinitely
         if (waitpid(executor->m_pid, &status, WNOHANG) == executor->m_pid)
         {
            childReaped = true;
            nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): process %u terminated without closing output pipe"), executor->m_pid);
            break;
         }
      }
      else
      {
         nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): stopped on poll (%s)"), _tcserror(errno));
         break;
      }
   }
   close(pipe);

#endif

   executor->endOfOutput();

#ifndef _WIN32
   if (!childReaped)
      waitpid(executor->m_pid, &status, 0);
   if (WIFEXITED(status))
      executor->m_exitCode = WEXITSTATUS(status);
   else
      executor->m_exitCode = -1;
   nxlog_debug_tag_object(DEBUG_TAG, executor->m_id, 6, _T("ProcessExecutor::readOutput(): waitpid(%u) completed (exit code = %d)"), executor->m_pid, executor->m_exitCode);
   executor->m_pid = 0;
#endif

   executor->m_running = false;
   executor->m_completed.set();
   if (executor->m_selfDestruct)
      delete executor;
}

/**
 * Terminate process without waiting for readOutput thread to finish.
 * Safe to call from within onOutput() callback (i.e., from readOutput thread itself).
 */
void ProcessExecutor::terminateProcess()
{
#ifdef _WIN32
   if (m_jobHandle != nullptr)
   {
      if (TerminateJobObject(m_jobHandle, 127))
      {
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): job object successfully terminated"));
      }
      else
      {
         TCHAR emsg[1024];
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): cannot terminate job object (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
      }
   }
   else if (m_phandle != INVALID_HANDLE_VALUE)
   {
      if (TerminateProcess(m_phandle, 127))
      {
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): process successfully terminated"));
      }
      else
      {
         TCHAR emsg[1024];
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): cannot terminate process (%s)"), GetSystemErrorText(GetLastError(), emsg, 1024));
      }
   }
#else
   if (m_pid != 0)
   {
      if (kill(-m_pid, SIGKILL) == 0)  // kill all processes in group
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): SIGKILL signal sent to process group %u"), m_pid);
      else
         nxlog_debug_tag_object(DEBUG_TAG, m_id, 6, _T("ProcessExecutor::terminateProcess(): cannot send SIGKILL signal to process group %u (%s)"), m_pid, _tcserror(errno));
   }
#endif
}

/**
 * Force stop process
 */
void ProcessExecutor::stop()
{
   terminateProcess();
   waitForCompletion(INFINITE);
   m_started = false;
   m_running = false;
#ifdef _WIN32
   if (m_phandle != INVALID_HANDLE_VALUE)
   {
      CloseHandle(m_phandle);
      m_phandle = INVALID_HANDLE_VALUE;
   }
   if (m_jobHandle != nullptr)
   {
      CloseHandle(m_jobHandle);
      m_jobHandle = nullptr;
   }
#else
   m_pid = 0;
#endif
}

/**
 * Perform action when output is generated
 */
void ProcessExecutor::onOutput(const char *text, size_t length)
{
}

/**
 * Perform action after output is generated
 */
void ProcessExecutor::endOfOutput()
{
}

/**
 * Check that process is still running
 */
bool ProcessExecutor::isRunning()
{
   if (!m_running)
      return false;
#ifdef _WIN32
   if (m_phandle == INVALID_HANDLE_VALUE)
      return false;
   DWORD exitCode;
   if (!GetExitCodeProcess(m_phandle, &exitCode))
      return false;
   return exitCode == STILL_ACTIVE;
#else
   return kill(m_pid, 0) == 0;
#endif
}

/**
 * Wait for process completion
 */
bool ProcessExecutor::waitForCompletion(uint32_t timeout)
{
   if (!m_running)
      return true;

#ifdef _WIN32
   if (m_sendOutput)
      return m_completed.wait(timeout);
   if (m_phandle == INVALID_HANDLE_VALUE)
      return true;
   if (WaitForSingleObject(m_phandle, timeout) != WAIT_OBJECT_0)
      return false;
   DWORD exitCode;
   m_exitCode = GetExitCodeProcess(m_phandle, &exitCode) ? exitCode : -1;
   return true;
#else
   return m_completed.wait(timeout);
#endif
}

#ifdef _WIN32

/**
 * Detach from process (Windows only)
 */
void ProcessExecutor::detach()
{
   if (!m_running || m_sendOutput)
      return;

   CloseHandle(m_phandle);
   m_phandle = INVALID_HANDLE_VALUE;
   if (m_jobHandle != nullptr)
   {
      // Remove KILL_ON_JOB_CLOSE limit so detached processes are not killed when handle is closed
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
      memset(&jeli, 0, sizeof(jeli));
      SetInformationJobObject(m_jobHandle, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
      CloseHandle(m_jobHandle);
      m_jobHandle = nullptr;
   }
   m_started = false;
   m_running = false;
}

#endif

/**
 * Execute command and forget
 */
bool ProcessExecutor::execute(const TCHAR *cmdLine, bool shellExec)
{
#ifdef _WIN32
   ProcessExecutor executor(cmdLine, shellExec);
   if (!executor.execute())
      return false;
   executor.detach();
   return true;
#else
   auto executor = new ProcessExecutor(cmdLine, shellExec, true);
   executor->m_sendOutput = true; // To avoid process failure because of missing output channel
   if (executor->execute())
      return true;   // Executor object will be destroyed by wait thread
   delete executor;
   return false;
#endif
}

/**
 * Execute command, wait for completion, and return exit code or (uint32_t)(-1) on failure
 */
uint32_t ProcessExecutor::executeAndWait(const TCHAR *cmdLine, uint32_t timeout, bool shellExec)
{
   ProcessExecutor executor(cmdLine, shellExec);
   executor.m_sendOutput = true; // To avoid process failure because of missing output channel
   if (!executor.execute())
      return static_cast<uint32_t>(-1);
   if (!executor.waitForCompletion(timeout))
      return static_cast<uint32_t>(-1);
   return executor.getExitCode();
}
