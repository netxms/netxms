/*
** NetXMS subagent for SunOS/Solaris
** Copyright (C) 2004-2026 Victor Kirhenshtein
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
** File: process.cpp
**
**/

#include "sunos_subagent.h"
#include <procfs.h>
#include <pwd.h>
#include <sys/proc.h>

/**
 * Constants
 */
#define INFOTYPE_MIN 0
#define INFOTYPE_MAX 1
#define INFOTYPE_AVG 2
#define INFOTYPE_SUM 3

/**
 * Maximum length of user name
 */
#define MAX_USER_NAME_LEN 256

/**
 * Maximum size of command line read from /proc/<pid>/cmdline
 */
#define MAX_CMDLINE_SIZE   65536

/**
 * Process list entry
 */
struct ProcessEntry
{
   pid_t pid;
   psinfo_t info;
   char *cmdLine;

   ProcessEntry(pid_t _pid, const psinfo_t *_info, char *_cmdLine)
   {
      pid = _pid;
      memcpy(&info, _info, sizeof(psinfo_t));
      cmdLine = _cmdLine;
   }

   ~ProcessEntry()
   {
      MemFree(cmdLine);
   }
};

/**
 * Reads process information file from /proc
 * T = psinfo_t OR prusage_t
 * fileName = psinfo OR usage
 */
template <typename T>
static bool ReadProcInfo(const char *fileName, pid_t pid, T *buff)
{
   char fullFileName[MAX_PATH];
   snprintf(fullFileName, MAX_PATH, "/proc/%d/%s", static_cast<int>(pid), fileName);
   int hFile = _open(fullFileName, O_RDONLY);
   if (hFile == -1)
      return false;
   bool result = (_read(hFile, buff, sizeof(T)) == sizeof(T));
   _close(hFile);
   return result;
}

/**
 * Read full command line of a process from /proc/<pid>/cmdline (arguments are separated by spaces).
 * Falls back to psinfo.pr_psargs (first 80 characters) if command line file is not available.
 */
static char *ReadProcessCommandLine(pid_t pid, const psinfo_t *info)
{
   char fileName[MAX_PATH];
   snprintf(fileName, MAX_PATH, "/proc/%d/cmdline", static_cast<int>(pid));
   int hFile = _open(fileName, O_RDONLY);
   if (hFile != -1)
   {
      size_t allocated = 4096;
      size_t size = 0;
      char *buffer = static_cast<char*>(MemAlloc(allocated));
      while(true)
      {
         ssize_t bytes = _read(hFile, &buffer[size], allocated - size - 1);
         if (bytes <= 0)
            break;
         size += bytes;
         if ((size == allocated - 1) && (allocated < MAX_CMDLINE_SIZE))
         {
            allocated *= 2;
            buffer = static_cast<char*>(MemRealloc(buffer, allocated));
         }
         else if (size == allocated - 1)
         {
            break;
         }
      }
      _close(hFile);

      // Arguments are separated by NUL characters
      while((size > 0) && (buffer[size - 1] == 0))
         size--;
      for(size_t i = 0; i < size; i++)
         if (buffer[i] == 0)
            buffer[i] = ' ';
      buffer[size] = 0;
      if (size > 0)
         return buffer;
      MemFree(buffer);
   }
   return MemCopyStringA(info->pr_psargs);
}

/**
 * Reads process user name.
 */
static bool ReadProcUser(uid_t uid, char *userName)
{
   passwd resultbuf;
   char buffer[4096];
   passwd *userInfo = nullptr;
   if ((getpwuid_r(uid, &resultbuf, buffer, sizeof(buffer), &userInfo) == 0) && (userInfo != nullptr))
   {
      strlcpy(userName, userInfo->pw_name, MAX_USER_NAME_LEN);
      return true;
   }
   return false;
}

/**
 * Count handles
 */
static bool CountProcessHandles(pid_t pid, uint64_t *count)
{
   char path[MAX_PATH];
   snprintf(path, MAX_PATH, "/proc/%d/fd", static_cast<int>(pid));
   int result = CountFilesInDirectoryA(path);
   if (result < 0)
      return false;
   *count = result;
   return true;
}

/**
 * Count memory regions (mappings) of a process. Size of /proc/<pid>/map is number of mappings
 * multiplied by size of mapping descriptor.
 */
static bool CountProcessMemoryRegions(pid_t pid, uint64_t *count)
{
   char path[MAX_PATH];
   snprintf(path, MAX_PATH, "/proc/%d/map", static_cast<int>(pid));
   struct stat st;
   if (stat(path, &st) != 0)
      return false;
   *count = static_cast<uint64_t>(st.st_size) / sizeof(prmap_t);
   return true;
}

/**
 * Check if directory entry name is a process ID
 */
static bool IsProcessDirectory(const char *name)
{
   if (*name == 0)
      return false;
   for(const char *c = name; *c != 0; c++)
      if (!isdigit(*c))
         return false;
   return true;
}

/**
 * Read process information from /proc. Process name filter is an exact match if command line
 * filter is nullptr and case-insensitive regular expression otherwise (same as on Linux).
 *
 * @param list - if not nullptr, matched processes will be added to this list
 * @param procNameFilter - if not empty, only processes with matching name will be counted
 * @param cmdLineFilter - if not nullptr, process name filter is a regular expression; if not empty,
 *                        only processes with command line matching this regular expression will be counted
 * @param userNameFilter - if not empty, only processes with user name matching this regular expression will be counted
 * @param state - if non-zero, only processes in this state (pr_lwp.pr_state) will be counted
 * @param readCmdLine - read command line of each matched process
 * @return number of matched processes or -1 in case of error
 */
static int ProcRead(ObjectArray<ProcessEntry> *list, const char *procNameFilter, const char *cmdLineFilter,
         const char *userNameFilter, int state, bool readCmdLine)
{
   DIR *dir = opendir("/proc");
   if (dir == nullptr)
      return -1;

   bool hasNameFilter = (procNameFilter != nullptr) && (*procNameFilter != 0);
   bool hasCmdLineFilter = (cmdLineFilter != nullptr) && (*cmdLineFilter != 0);
   bool hasUserFilter = (userNameFilter != nullptr) && (*userNameFilter != 0);

   int count = 0;
   struct dirent *entry;
   while ((entry = readdir(dir)) != nullptr)
   {
      if (!IsProcessDirectory(entry->d_name))
         continue;

      pid_t pid = static_cast<pid_t>(strtol(entry->d_name, nullptr, 10));
      psinfo_t psi;
      if (!ReadProcInfo("psinfo", pid, &psi))
         continue;

      if (hasNameFilter)
      {
         bool match = (cmdLineFilter == nullptr) ? (strcmp(psi.pr_fname, procNameFilter) == 0) : RegexpMatchA(psi.pr_fname, procNameFilter, false);
         if (!match)
            continue;
      }

      if ((state != 0) && (psi.pr_lwp.pr_state != state))
         continue;

      if (hasUserFilter)
      {
         char userName[MAX_USER_NAME_LEN];
         if (!ReadProcUser(psi.pr_uid, userName) || !RegexpMatchA(userName, userNameFilter, true))
            continue;
      }

      char *cmdLine = (hasCmdLineFilter || readCmdLine) ? ReadProcessCommandLine(pid, &psi) : nullptr;
      if (hasCmdLineFilter && !RegexpMatchA(cmdLine, cmdLineFilter, true))
      {
         MemFree(cmdLine);
         continue;
      }

      if (list != nullptr)
         list->add(new ProcessEntry(pid, &psi, cmdLine));
      else
         MemFree(cmdLine);
      count++;
   }
   closedir(dir);
   return count;
}

/**
 * Handler for System.ProcessList and System.Processes lists
 */
LONG H_ProcessList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   bool useCmdLine = (*arg == '2');
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, useCmdLine) == -1)
      return SYSINFO_RC_ERROR;

   for (int i = 0; i < list.size(); i++)
   {
      ProcessEntry *p = list.get(i);
      const char *text = (useCmdLine && (p->cmdLine != nullptr) && (*p->cmdLine != 0)) ? p->cmdLine : p->info.pr_fname;
      size_t len = strlen(text) + 32;
      char *buffer = static_cast<char*>(MemAllocLocal(len));
      snprintf(buffer, len, "%d %s", static_cast<int>(p->pid), text);
      value->addMBString(buffer);
      MemFreeLocal(buffer);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Process.Count(*), Process.CountEx(*), and Process.ZombieCount parameters
 */
LONG H_ProcessCount(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char procName[MAX_PATH] = "";
   AgentGetParameterArgA(param, 1, procName, sizeof(procName));

   int count;
   if (*arg == _T('Z')) // Process.ZombieCount
   {
      count = ProcRead(nullptr, procName, nullptr, nullptr, SZOMB, false);
   }
   else if (*arg == _T('E')) // Process.CountEx()
   {
      char cmdLine[MAX_PATH] = "", userName[MAX_USER_NAME_LEN] = "";
      AgentGetParameterArgA(param, 2, cmdLine, sizeof(cmdLine));
      AgentGetParameterArgA(param, 3, userName, sizeof(userName));
      count = ProcRead(nullptr, procName, cmdLine, userName, 0, false);
   }
   else // Process.Count()
   {
      count = ProcRead(nullptr, procName, nullptr, nullptr, 0, false);
   }

   if (count < 0)
      return SYSINFO_RC_ERROR;

   ret_int(value, count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ProcessCount parameter
 */
LONG H_SysProcCount(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   return ReadKStatValue("unix", 0, "system_misc", "nproc", pValue, nullptr);
}

/**
 * Read private resident set size of a process from /proc/<pid>/xmap: resident
 * anonymous pages of mappings that are not shared with other processes. Unlike
 * the resident set size reported by psinfo this can be summed across processes
 * without counting shared mappings once per process. Shared anonymous mappings
 * (System V shared memory, MAP_SHARED|MAP_ANON areas) also report resident pages
 * in pr_anon but are mapped by every process using them, so they are skipped.
 */
static bool ReadPrivateRSS(pid_t pid, uint64_t *privateRss)
{
   char fileName[MAX_PATH];
   snprintf(fileName, MAX_PATH, "/proc/%d/xmap", static_cast<int>(pid));
   int hFile = _open(fileName, O_RDONLY);
   if (hFile == -1)
      return false;

   struct stat st;
   if (fstat(hFile, &st) != 0)
   {
      _close(hFile);
      return false;
   }

   // Mappings can be added between fstat() and read(), so allow for some growth
   size_t bufferSize = st.st_size + 32 * sizeof(prxmap_t);
   prxmap_t *maps = static_cast<prxmap_t*>(MemAlloc(bufferSize));
   ssize_t bytes = _read(hFile, maps, bufferSize);
   _close(hFile);
   if (bytes <= 0)
   {
      MemFree(maps);
      return false;
   }

   uint64_t pageSize = getpagesize();
   uint64_t value = 0;
   for(size_t i = 0; i < static_cast<size_t>(bytes) / sizeof(prxmap_t); i++)
   {
      if (!(maps[i].pr_mflags & MA_SHARED))
         value += static_cast<uint64_t>(maps[i].pr_anon) * pageSize;
   }
   MemFree(maps);

   *privateRss = value;
   return true;
}

/**
 * Convert timestruc_t to milliseconds
 */
static inline uint64_t TimeToMs(const timestruc_t &t)
{
   return static_cast<uint64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

/**
 * Get total physical memory size in kilobytes
 */
static uint64_t GetTotalMemoryKB()
{
   return static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * sysconf(_SC_PAGESIZE) / 1024;
}

/**
 * Get specific process attribute. Only files readable by any user (psinfo, usage) are used for attributes
 * that do not require privileged access. Returns false if attribute cannot be read (process is gone or
 * access is denied).
 */
static bool GetProcessAttribute(const ProcessEntry *p, int attr, uint64_t *value)
{
   prusage_t usage;
   switch (attr)
   {
      case PROCINFO_VMSIZE:
         *value = static_cast<uint64_t>(p->info.pr_size) * 1024;
         return true;
      case PROCINFO_RSS:
         *value = static_cast<uint64_t>(p->info.pr_rssize) * 1024;
         return true;
      case PROCINFO_MEMPERC:
         // Returned as size in kilobytes and converted to percentage after aggregation
         *value = static_cast<uint64_t>(p->info.pr_rssize);
         return true;
      case PROCINFO_PRIVATE_RSS:
      case PROCINFO_PRIVATE_MEMPERC:
         // Returned as bytes and converted to percentage after aggregation - converting per
         // process would truncate each process to whole hundredths of a percent, which rounds
         // down to zero for processes using little private memory
         return ReadPrivateRSS(p->pid, value);
      case PROCINFO_THREADS:
         *value = p->info.pr_nlwp;
         return true;
      case PROCINFO_HANDLES:
         return CountProcessHandles(p->pid, value);
      case PROCINFO_VMREGIONS:
         return CountProcessMemoryRegions(p->pid, value);
      case PROCINFO_PF:
         if (!ReadProcInfo("usage", p->pid, &usage))
            return false;
         *value = usage.pr_minf + usage.pr_majf;
         return true;
      case PROCINFO_SYSCALLS:
         if (!ReadProcInfo("usage", p->pid, &usage))
            return false;
         *value = usage.pr_sysc;
         return true;
      case PROCINFO_KTIME:
         if (!ReadProcInfo("usage", p->pid, &usage))
            return false;
         *value = TimeToMs(usage.pr_stime);
         return true;
      case PROCINFO_UTIME:
         if (!ReadProcInfo("usage", p->pid, &usage))
            return false;
         *value = TimeToMs(usage.pr_utime);
         return true;
      case PROCINFO_CPUTIME:
         if (!ReadProcInfo("usage", p->pid, &usage))
            return false;
         *value = TimeToMs(usage.pr_utime) + TimeToMs(usage.pr_stime);
         return true;
      default:
         return false;
   }
}

/**
 * Handler for Process.XXX parameters
 */
LONG H_ProcessInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   static const char *typeList[] = { "min", "max", "avg", "sum", nullptr };

   // Get parameter type arguments
   char buffer[256] = "";
   AgentGetParameterArgA(param, 2, buffer, sizeof(buffer));
   int type;
   if (buffer[0] == 0) // Omited type
   {
      type = INFOTYPE_SUM;
   }
   else
   {
      for (type = 0; typeList[type] != nullptr; type++)
         if (!stricmp(typeList[type], buffer))
            break;
      if (typeList[type] == nullptr)
         return SYSINFO_RC_UNSUPPORTED; // Unsupported type
   }

   char procName[MAX_PATH] = "", cmdLine[MAX_PATH] = "", userName[MAX_USER_NAME_LEN] = "";
   AgentGetParameterArgA(param, 1, procName, sizeof(procName));
   AgentGetParameterArgA(param, 3, cmdLine, sizeof(cmdLine));
   AgentGetParameterArgA(param, 4, userName, sizeof(userName));
   TrimA(cmdLine);

   ObjectArray<ProcessEntry> list(64, 64, Ownership::True);
   if (ProcRead(&list, procName, (cmdLine[0] != 0) ? cmdLine : nullptr, userName, 0, false) == -1)
      return SYSINFO_RC_ERROR;

   int attribute = CAST_FROM_POINTER(arg, int);
   uint64_t result = 0;
   int count = 0;
   for (int i = 0; i < list.size(); i++)
   {
      uint64_t v;
      if (!GetProcessAttribute(list.get(i), attribute, &v))
         continue;   // process is gone or not accessible

      if (count == 0)
      {
         result = v;
      }
      else
      {
         switch (type)
         {
            case INFOTYPE_MIN:
               result = std::min(result, v);
               break;
            case INFOTYPE_MAX:
               result = std::max(result, v);
               break;
            case INFOTYPE_AVG:
            case INFOTYPE_SUM:
               result += v;
               break;
         }
      }
      count++;
   }

   if ((type == INFOTYPE_AVG) && (count > 0))
      result /= count;

   if (attribute == PROCINFO_MEMPERC)
   {
      uint64_t totalMemory = GetTotalMemoryKB();
      ret_double(value, (totalMemory > 0) ? static_cast<double>(result) * 100.0 / totalMemory : 0, 2);
   }
   else if (attribute == PROCINFO_PRIVATE_MEMPERC)
   {
      uint64_t totalMemory = GetTotalMemoryKB();
      ret_double(value, (totalMemory > 0) ? static_cast<double>(result) * 100.0 / (totalMemory * 1024) : 0, 2);
   }
   else
   {
      ret_uint64(value, result);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.Processes table
 */
LONG H_ProcessTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, true) == -1)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("PID"), DCI_DT_UINT, _T("PID"), true);
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));
   value->addColumn(_T("USER"), DCI_DT_STRING, _T("User"));
   value->addColumn(_T("THREADS"), DCI_DT_UINT, _T("Threads"));
   value->addColumn(_T("HANDLES"), DCI_DT_UINT, _T("Handles"));
   value->addColumn(_T("KTIME"), DCI_DT_UINT64, _T("Kernel Time"));
   value->addColumn(_T("UTIME"), DCI_DT_UINT64, _T("User Time"));
   value->addColumn(_T("VMSIZE"), DCI_DT_UINT64, _T("VM Size"));
   value->addColumn(_T("RSS"), DCI_DT_UINT64, _T("RSS"));
   value->addColumn(_T("MEMORY_USAGE"), DCI_DT_FLOAT, _T("Memory Usage"));
   value->addColumn(_T("PAGE_FAULTS"), DCI_DT_UINT64, _T("Page Faults"));
   value->addColumn(_T("CMDLINE"), DCI_DT_STRING, _T("Command Line"));
   value->addColumn(_T("ZONE"), DCI_DT_STRING, _T("Zone"));

   uint64_t totalMemory = GetTotalMemoryKB();
   std::map<zoneid_t, std::string> zoneNames;
   for (int i = 0; i < list.size(); i++)
   {
      ProcessEntry *p = list.get(i);
      value->addRow();
      value->set(0, static_cast<uint32_t>(p->pid));
      value->set(1, p->info.pr_fname);

      char user[MAX_USER_NAME_LEN];
      if (!ReadProcUser(p->info.pr_uid, user))
         snprintf(user, MAX_USER_NAME_LEN, "%u", static_cast<unsigned int>(p->info.pr_uid));
      value->set(2, user);

      value->set(3, static_cast<uint32_t>(p->info.pr_nlwp));

      uint64_t handles;
      value->set(4, CountProcessHandles(p->pid, &handles) ? static_cast<uint32_t>(handles) : 0);

      prusage_t usage;
      if (ReadProcInfo("usage", p->pid, &usage))
      {
         value->set(5, TimeToMs(usage.pr_stime));
         value->set(6, TimeToMs(usage.pr_utime));
         value->set(10, static_cast<uint64_t>(usage.pr_majf + usage.pr_minf));
      }
      else
      {
         value->set(5, static_cast<uint64_t>(0));
         value->set(6, static_cast<uint64_t>(0));
         value->set(10, static_cast<uint64_t>(0));
      }

      value->set(7, static_cast<uint64_t>(p->info.pr_size) * 1024);
      value->set(8, static_cast<uint64_t>(p->info.pr_rssize) * 1024);
      value->set(9, (totalMemory > 0) ? static_cast<double>(p->info.pr_rssize) * 100.0 / totalMemory : 0, 2);
      value->set(11, CHECK_NULL_EX_A(p->cmdLine));

      auto it = zoneNames.find(p->info.pr_zoneid);
      if (it == zoneNames.end())
      {
         char zoneName[ZONENAME_MAX];
         if (getzonenamebyid(p->info.pr_zoneid, zoneName, sizeof(zoneName)) < 0)
            snprintf(zoneName, sizeof(zoneName), "%d", static_cast<int>(p->info.pr_zoneid));
         it = zoneNames.emplace(p->info.pr_zoneid, zoneName).first;
      }
      value->set(12, it->second.c_str());
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.HandleCount parameter
 */
LONG H_HandleCount(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, false) == -1)
      return SYSINFO_RC_ERROR;

   uint64_t sum = 0;
   for (int i = 0; i < list.size(); i++)
   {
      uint64_t count;
      if (CountProcessHandles(list.get(i)->pid, &count))
         sum += count;
   }
   ret_uint64(value, sum);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ThreadCount
 */
LONG H_ThreadCount(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, false) == -1)
      return SYSINFO_RC_ERROR;

   uint32_t count = 0;
   for (int i = 0; i < list.size(); i++)
      count += list.get(i)->info.pr_nlwp;
   ret_uint(value, count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get name of file open by process. Path is available for files and directories, for other
 * descriptors type of object is returned.
 */
static void GetOpenFileName(pid_t pid, const char *fd, char *name, size_t size)
{
   char path[MAX_PATH];
   snprintf(path, MAX_PATH, "/proc/%d/path/%s", static_cast<int>(pid), fd);
   ssize_t len = readlink(path, name, size - 1);
   if (len > 0)
   {
      name[len] = 0;
      return;
   }

   snprintf(path, MAX_PATH, "/proc/%d/fd/%s", static_cast<int>(pid), fd);
   struct stat st;
   if (stat(path, &st) != 0)
      strlcpy(name, "", size);
   else if (S_ISSOCK(st.st_mode))
      strlcpy(name, "socket", size);
   else if (S_ISFIFO(st.st_mode))
      strlcpy(name, "pipe", size);
   else if (S_ISDOOR(st.st_mode))
      strlcpy(name, "door", size);
   else
      strlcpy(name, "", size);
}

/**
 * Handler for System.OpenFiles table
 */
LONG H_OpenFilesTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, false) == -1)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("PID"), DCI_DT_UINT, _T("PID"), true);
   value->addColumn(_T("PROCNAME"), DCI_DT_STRING, _T("Process"));
   value->addColumn(_T("HANDLE"), DCI_DT_UINT, _T("Handle"), true);
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));

   for (int i = 0; i < list.size(); i++)
   {
      ProcessEntry *p = list.get(i);
      char path[MAX_PATH];
      snprintf(path, MAX_PATH, "/proc/%d/fd", static_cast<int>(p->pid));
      DIR *dir = opendir(path);
      if (dir == nullptr)
         continue;   // process exited or agent has no access to its descriptors

      struct dirent *e;
      while((e = readdir(dir)) != nullptr)
      {
         if (!IsProcessDirectory(e->d_name))   // descriptor entries are numbers as well
            continue;
         char name[MAX_PATH];
         GetOpenFileName(p->pid, e->d_name, name, sizeof(name));
         value->addRow();
         value->set(0, static_cast<uint32_t>(p->pid));
         value->set(1, p->info.pr_fname);
         value->set(2, static_cast<uint32_t>(strtoul(e->d_name, nullptr, 10)));
         value->set(3, name);
      }
      closedir(dir);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get main process of each process contract. Main process is the process with lowest PID among
 * processes in the contract whose parent is not in the same contract. Used to find processes of
 * SMF service instances.
 */
void GetContractMainProcesses(std::map<int, ContractProcess> *processes)
{
   ObjectArray<ProcessEntry> list(256, 256, Ownership::True);
   if (ProcRead(&list, nullptr, nullptr, nullptr, 0, false) == -1)
      return;

   std::map<pid_t, int> contracts;
   for (int i = 0; i < list.size(); i++)
      contracts[list.get(i)->pid] = static_cast<int>(list.get(i)->info.pr_contract);

   for (int i = 0; i < list.size(); i++)
   {
      ProcessEntry *p = list.get(i);
      int contract = static_cast<int>(p->info.pr_contract);
      auto parent = contracts.find(p->info.pr_ppid);
      if ((parent != contracts.end()) && (parent->second == contract))
         continue;

      auto it = processes->find(contract);
      if ((it != processes->end()) && (it->second.pid < p->pid))
         continue;

      ContractProcess& cp = (*processes)[contract];
      cp.pid = p->pid;
      if (!ReadProcUser(p->info.pr_euid, cp.user))
         snprintf(cp.user, sizeof(cp.user), "%u", static_cast<unsigned int>(p->info.pr_euid));

      // Executable is first element of argument list
      strlcpy(cp.binary, p->info.pr_psargs, sizeof(cp.binary));
      char *s = strchr(cp.binary, ' ');
      if (s != nullptr)
         *s = 0;
   }
}
