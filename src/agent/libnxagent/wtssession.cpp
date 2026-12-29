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
** File: wtssession.cpp
**
** User session enumeration, session user identification, and process start in
** user session. Works also when WTS calls fail (Remote Desktop Services /
** Terminal Services is not running).
**
**/

#include "libnxagent.h"
#include <aclapi.h>
#include <tlhelp32.h>
#include <userenv.h>

#define DEBUG_TAG _T("wts")

/**
 * Get active console session. Returns false if there is no active console session.
 */
bool LIBNXAGENT_EXPORTABLE GetConsoleSession(WtsSession *session)
{
   DWORD consoleSessionId = WTSGetActiveConsoleSessionId();
   if (consoleSessionId == 0xFFFFFFFF)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetConsoleSession: no active console session"));
      return false;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("GetConsoleSession: using console session #%u"), consoleSessionId);
   session->id = consoleSessionId;
   session->state = WTSActive;
   _tcslcpy(session->name, _T("Console"), 64);
   session->console = true;
   return true;
}

/**
 * Get groups of given token. Returned structure should be freed by caller with MemFree. Returns nullptr on failure.
 */
static TOKEN_GROUPS *GetTokenGroups(HANDLE token)
{
   DWORD size;
   GetTokenInformation(token, TokenGroups, nullptr, 0, &size);
   if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
      return nullptr;

   TOKEN_GROUPS *groups = static_cast<TOKEN_GROUPS*>(MemAlloc(size));
   if (!GetTokenInformation(token, TokenGroups, groups, size, &size))
   {
      MemFree(groups);
      return nullptr;
   }
   return groups;
}

/**
 * Check if given process token belongs to interactively logged on user (not to system or service account)
 */
static bool IsInteractiveUserToken(HANDLE token)
{
   union
   {
      TOKEN_USER tokenUser;
      BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
   } user;
   DWORD size;
   if (!GetTokenInformation(token, TokenUser, &user, sizeof(user), &size))
      return false;

   PSID userSid = user.tokenUser.User.Sid;
   if (IsWellKnownSid(userSid, WinLocalSystemSid) || IsWellKnownSid(userSid, WinLocalServiceSid) || IsWellKnownSid(userSid, WinNetworkServiceSid))
      return false;

   // Desktop Window Manager (S-1-5-90-*) and font driver host (S-1-5-96-*) virtual accounts are interactive but do not represent a user
   SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
   if (!memcmp(GetSidIdentifierAuthority(userSid), &ntAuthority, sizeof(SID_IDENTIFIER_AUTHORITY)) && (*GetSidSubAuthorityCount(userSid) > 0))
   {
      DWORD rid = *GetSidSubAuthority(userSid, 0);
      if ((rid == 90) || (rid == 96))
         return false;
   }

   TOKEN_GROUPS *groups = GetTokenGroups(token);
   if (groups == nullptr)
      return false;

   bool interactive = false;
   for (DWORD i = 0; i < groups->GroupCount; i++)
   {
      if (IsWellKnownSid(groups->Groups[i].Sid, WinInteractiveSid))
      {
         interactive = true;
         break;
      }
   }
   MemFree(groups);
   return interactive;
}

/**
 * Get DACL of interactive window station (winsta0) in the session of the agent process. Security descriptor that
 * holds the DACL is returned in securityDescriptor and should be freed by caller with LocalFree. Returns nullptr
 * if DACL cannot be retrieved or window station has no DACL.
 */
static PACL GetInteractiveWindowStationDacl(PSECURITY_DESCRIPTOR *securityDescriptor)
{
   *securityDescriptor = nullptr;

   HWINSTA winsta = OpenWindowStation(_T("winsta0"), FALSE, READ_CONTROL);
   if (winsta == nullptr)
   {
      TCHAR buffer[1024];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetInteractiveWindowStationDacl: call to OpenWindowStation failed (%s)"),
            GetSystemErrorText(GetLastError(), buffer, 1024));
      return nullptr;
   }

   PACL dacl = nullptr;
   DWORD rc = GetSecurityInfo(winsta, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, securityDescriptor);
   CloseWindowStation(winsta);
   if (rc != ERROR_SUCCESS)
   {
      TCHAR buffer[1024];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetInteractiveWindowStationDacl: call to GetSecurityInfo failed (%s)"),
            GetSystemErrorText(rc, buffer, 1024));
      *securityDescriptor = nullptr;
      return nullptr;
   }
   return dacl;
}

/**
 * Check if logon SID of given token is granted access by given DACL
 */
static bool IsLogonSidInDacl(HANDLE token, PACL dacl)
{
   TOKEN_GROUPS *groups = GetTokenGroups(token);
   if (groups == nullptr)
      return false;

   bool found = false;
   for (DWORD i = 0; (i < groups->GroupCount) && !found; i++)
   {
      if ((groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) != SE_GROUP_LOGON_ID)
         continue;

      for (DWORD j = 0; j < dacl->AceCount; j++)
      {
         ACCESS_ALLOWED_ACE *ace;
         if (GetAce(dacl, j, reinterpret_cast<void**>(&ace)) && (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE) &&
             EqualSid(&ace->SidStart, groups->Groups[i].Sid))
         {
            found = true;
            break;
         }
      }
   }
   MemFree(groups);
   return found;
}

/**
 * Find token of interactively logged on user in given session by scanning processes running in that session.
 * Returned token handle should be closed by caller. Returns nullptr if there are no interactive user processes in the session.
 */
static HANDLE FindInteractiveUserToken(DWORD sessionId)
{
   HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
   if (snapshot == INVALID_HANDLE_VALUE)
   {
      TCHAR buffer[1024];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("FindInteractiveUserToken: call to CreateToolhelp32Snapshot failed (%s)"),
            GetSystemErrorText(GetLastError(), buffer, 1024));
      return nullptr;
   }

   // Logon sequence grants logon SID of console user access to winsta0 and its default desktop, so token with
   // logon SID not listed in winsta0 DACL cannot start processes there. Window station of another session
   // cannot be opened from the agent, so this check is only possible when target session is agent's own session.
   PSECURITY_DESCRIPTOR winstaSecurityDescriptor = nullptr;
   PACL winstaDacl = nullptr;
   DWORD agentSessionId;
   if (ProcessIdToSessionId(GetCurrentProcessId(), &agentSessionId) && (agentSessionId == sessionId))
      winstaDacl = GetInteractiveWindowStationDacl(&winstaSecurityDescriptor);

   // Earliest created process is the one started by logon sequence for console user; processes started later
   // via runas or elevation may have logon SID without access to winsta0\default, so their token is unusable
   HANDLE userToken = nullptr;
   FILETIME userTokenProcessCreationTime;
   DWORD userTokenProcessId = 0;
   TCHAR userTokenProcessName[MAX_PATH];

   PROCESSENTRY32 pe;
   pe.dwSize = sizeof(PROCESSENTRY32);
   if (Process32First(snapshot, &pe))
   {
      do
      {
         DWORD processSessionId;
         if (!ProcessIdToSessionId(pe.th32ProcessID, &processSessionId) || (processSessionId != sessionId))
            continue;

         HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
         if (hProcess == nullptr)
            continue;

         // Process ID could be reused after session check above, so session is checked again on the token itself
         HANDLE token;
         if (OpenProcessToken(hProcess, TOKEN_QUERY | TOKEN_DUPLICATE, &token))
         {
            DWORD tokenSessionId, size;
            FILETIME creationTime, exitTime, kernelTime, userTime;
            bool candidate = GetTokenInformation(token, TokenSessionId, &tokenSessionId, sizeof(DWORD), &size) && (tokenSessionId == sessionId) &&
                  IsInteractiveUserToken(token) && GetProcessTimes(hProcess, &creationTime, &exitTime, &kernelTime, &userTime) &&
                  ((userToken == nullptr) || (CompareFileTime(&creationTime, &userTokenProcessCreationTime) < 0));
            if (candidate && (winstaDacl != nullptr) && !IsLogonSidInDacl(token, winstaDacl))
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("FindInteractiveUserToken: token of process %s (PID %u) in session #%u skipped: logon SID has no access to winsta0"),
                     pe.szExeFile, pe.th32ProcessID, sessionId);
               candidate = false;
            }

            if (candidate)
            {
               if (userToken != nullptr)
                  CloseHandle(userToken);
               userToken = token;
               userTokenProcessCreationTime = creationTime;
               userTokenProcessId = pe.th32ProcessID;
               _tcslcpy(userTokenProcessName, pe.szExeFile, MAX_PATH);
            }
            else
            {
               CloseHandle(token);
            }
         }
         CloseHandle(hProcess);
      } while (Process32Next(snapshot, &pe));
   }
   CloseHandle(snapshot);
   if (winstaSecurityDescriptor != nullptr)
      LocalFree(winstaSecurityDescriptor);

   if (userToken != nullptr)
      nxlog_debug_tag(DEBUG_TAG, 6, _T("FindInteractiveUserToken: using token of process %s (PID %u) in session #%u"),
            userTokenProcessName, userTokenProcessId, sessionId);
   return userToken;
}

/**
 * Get name and domain of interactively logged on user in given session
 */
static bool GetInteractiveUserName(DWORD sessionId, MutableString *user, MutableString *domain)
{
   HANDLE token = FindInteractiveUserToken(sessionId);
   if (token == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetInteractiveUserName: no interactive user process in session #%u"), sessionId);
      return false;
   }

   union
   {
      TOKEN_USER tokenUser;
      BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
   } tokenInfo;
   DWORD size;
   TCHAR userName[256], domainName[256];
   DWORD userNameSize = 256, domainNameSize = 256;
   SID_NAME_USE use;
   bool success = GetTokenInformation(token, TokenUser, &tokenInfo, sizeof(tokenInfo), &size) &&
         LookupAccountSid(nullptr, tokenInfo.tokenUser.User.Sid, userName, &userNameSize, domainName, &domainNameSize, &use);
   DWORD error = success ? ERROR_SUCCESS : GetLastError();
   CloseHandle(token);
   if (!success)
   {
      TCHAR errorText[1024];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetInteractiveUserName: cannot get logged on user in session #%u (%s)"),
            sessionId, GetSystemErrorText(error, errorText, 1024));
      return false;
   }

   *user = userName;
   *domain = domainName;
   return true;
}

/**
 * Get name of the user logged on to given session in DOMAIN\user form. Returns false (and logs the reason) if nobody is
 * logged on to the session or logged on user cannot be determined.
 */
bool LIBNXAGENT_EXPORTABLE GetSessionUserName(const WtsSession& session, MutableString *qualifiedUser)
{
   MutableString user, domain;
   LPTSTR wtsUser;
   DWORD bytes;
   if (WTSQuerySessionInformation(WTS_CURRENT_SERVER_HANDLE, session.id, WTSUserName, &wtsUser, &bytes))
   {
      user = wtsUser;
      WTSFreeMemory(wtsUser);
      if (user.isEmpty())
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("GetSessionUserName: no logged on user in session #%u (%s)"), session.id, session.name);
         return false;
      }

      LPTSTR wtsDomain;
      if (!WTSQuerySessionInformation(WTS_CURRENT_SERVER_HANDLE, session.id, WTSDomainName, &wtsDomain, &bytes))
      {
         TCHAR errorText[1024];
         nxlog_debug_tag(DEBUG_TAG, 6, _T("GetSessionUserName: cannot get domain of logged on user %s in session #%u (%s): %s"),
               user.cstr(), session.id, session.name, GetSystemErrorText(GetLastError(), errorText, 1024));
         return false;
      }
      domain = wtsDomain;
      WTSFreeMemory(wtsDomain);
   }
   else if (!GetInteractiveUserName(session.id, &user, &domain))
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("GetSessionUserName: cannot determine logged on user in session #%u (%s)"), session.id, session.name);
      return false;
   }

   StringBuffer name(domain);
   name.append(_T("\\"));
   name.append(user);
   *qualifiedUser = name;
   return true;
}

/**
 * Check if given user (in DOMAIN\user form) is in the list. List entries are matched case-insensitively either as bare
 * user name or as DOMAIN\user.
 */
bool LIBNXAGENT_EXPORTABLE IsUserInList(const TCHAR *qualifiedUser, const StringList& users)
{
   if (users.containsIgnoreCase(qualifiedUser))
      return true;
   const TCHAR *user = _tcsrchr(qualifiedUser, _T('\\'));
   return (user != nullptr) && users.containsIgnoreCase(user + 1);
}

/**
 * Enumerate user sessions. When WTS enumeration is not available (for example, Terminal Services
 * service is stopped), active console session is returned as the only session.
 */
StructArray<WtsSession> LIBNXAGENT_EXPORTABLE EnumerateUserSessions()
{
   StructArray<WtsSession> result;
   DWORD consoleSessionId = WTSGetActiveConsoleSessionId();

   WTS_SESSION_INFO *sessions;
   DWORD sessionCount;
   if (WTSEnumerateSessions(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &sessionCount))
   {
      for (DWORD i = 0; i < sessionCount; i++)
      {
         WtsSession *s = result.addPlaceholder();
         s->id = sessions[i].SessionId;
         s->state = sessions[i].State;
         _tcslcpy(s->name, sessions[i].pWinStationName, 64);
         s->console = (sessions[i].SessionId == consoleSessionId);
      }
      WTSFreeMemory(sessions);
      return result;
   }

   TCHAR buffer[1024];
   nxlog_debug_tag(DEBUG_TAG, 6, _T("EnumerateUserSessions: call to WTSEnumerateSessions failed (%s)"),
         GetSystemErrorText(GetLastError(), buffer, 1024));
   WtsSession console;
   if (GetConsoleSession(&console))
      result.add(console);
   return result;
}

/**
 * Log error for ExecuteInSession
 */
static inline void LogExecuteInSessionError(const TCHAR *message)
{
   TCHAR buffer[1024];
   nxlog_debug_tag(DEBUG_TAG, 4, _T("ExecuteInSession: %s (%s)"),
         message, GetSystemErrorText(GetLastError(), buffer, 1024));
}

/**
 * Execute given command in specific session under account of the user logged on to that session. Command buffer can
 * be modified during the call. If process handle is requested, it should be closed by the caller.
 */
bool LIBNXAGENT_EXPORTABLE ExecuteInSession(const WtsSession& session, TCHAR *command, HANDLE *processHandle, DWORD *pid)
{
   nxlog_debug_tag(DEBUG_TAG, 7, _T("ExecuteInSession: attempting to execute command in session #%u (%s)"),
         session.id, session.name);

   HANDLE sessionToken;
   if (!WTSQueryUserToken(session.id, &sessionToken))
   {
      TCHAR buffer[1024];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("ExecuteInSession: call to WTSQueryUserToken for session #%u (%s) failed (%s)"),
            session.id, session.name, GetSystemErrorText(GetLastError(), buffer, 1024));
      sessionToken = FindInteractiveUserToken(session.id);
      if (sessionToken == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("ExecuteInSession: no interactive user in session #%u (%s)"), session.id, session.name);
         return false;
      }
   }

   bool success = false;
   HANDLE primaryToken;
   if (DuplicateTokenEx(sessionToken, TOKEN_ALL_ACCESS, NULL, SecurityDelegation, TokenPrimary, &primaryToken))
   {
      // Without explicit environment block new process inherits environment of the agent service (USERPROFILE,
      // APPDATA, etc. of the service account), and per-user folder lookup in it then resolves to service profile
      // or fails, depending on token elevation
      void *environment = nullptr;
      if (!CreateEnvironmentBlock(&environment, primaryToken, FALSE))
      {
         LogExecuteInSessionError(_T("call to CreateEnvironmentBlock failed"));
         environment = nullptr;
      }

      STARTUPINFO si;
      memset(&si, 0, sizeof(si));
      si.cb = sizeof(si);
      TCHAR desktop[] = _T("winsta0\\default");
      si.lpDesktop = desktop;
      PROCESS_INFORMATION pi;
      if (CreateProcessAsUser(primaryToken, NULL, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE | CREATE_UNICODE_ENVIRONMENT, environment, _T("C:\\"), &si, &pi))
      {
         nxlog_debug_tag(DEBUG_TAG, 7, _T("ExecuteInSession: process created in session #%u (%s), PID %u"),
               session.id, session.name, pi.dwProcessId);
         if (pid != nullptr)
            *pid = pi.dwProcessId;
         CloseHandle(pi.hThread);
         if (processHandle != nullptr)
            *processHandle = pi.hProcess;   // caller takes ownership of the handle
         else
            CloseHandle(pi.hProcess);
         success = true;
      }
      else
      {
         LogExecuteInSessionError(_T("call to CreateProcessAsUser failed"));
      }
      if (environment != nullptr)
         DestroyEnvironmentBlock(environment);
      CloseHandle(primaryToken);
   }
   else
   {
      LogExecuteInSessionError(_T("call to DuplicateTokenEx failed"));
   }
   CloseHandle(sessionToken);
   return success;
}
