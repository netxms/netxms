/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2004-2026 Alex Kirhenshtein, Victor Kirhenshtein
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
**/

#undef _XOPEN_SOURCE

#include "freebsd_subagent.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/**
 * Read list of all processes. Returned array should be released by caller with MemFree.
 */
static struct kinfo_proc *ReadProcessList(int *count)
{
   int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC };
   for(int attempt = 0; attempt < 4; attempt++)
   {
      size_t size = 0;
      if (sysctl(mib, 3, nullptr, &size, nullptr, 0) != 0)
         break;

      // Leave room for processes created between the sizing call and the actual read
      size += size / 8 + sizeof(struct kinfo_proc) * 16;
      auto procs = static_cast<struct kinfo_proc*>(MemAlloc(size));
      if (sysctl(mib, 3, procs, &size, nullptr, 0) == 0)
      {
         *count = static_cast<int>(size / sizeof(struct kinfo_proc));
         return procs;
      }
      MemFree(procs);
      if (errno != ENOMEM)
         break;
   }
   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadProcessList: sysctl(KERN_PROC_PROC) failed (%s)"), _tcserror(errno));
   return nullptr;
}

/**
 * Read process command line (arguments separated by spaces). Returns nullptr if command line is not
 * available (for example, for kernel processes). Returned string should be released by caller with MemFree.
 */
static char *ReadProcessCommandLine(pid_t pid)
{
   int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_ARGS, static_cast<int>(pid) };
   size_t size = 0;
   if ((sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0) || (size == 0))
      return nullptr;

   // Arguments can change between the sizing call and the actual read (setproctitle)
   size += 256;
   char *cmdLine = MemAllocArrayNoInit<char>(size + 1);
   if ((sysctl(mib, 4, cmdLine, &size, nullptr, 0) != 0) || (size == 0))
   {
      MemFree(cmdLine);
      return nullptr;
   }

   // Arguments are separated by 0x00, last one is also terminated by 0x00
   for(size_t i = 0; i < size - 1; i++)
   {
      if (cmdLine[i] == 0)
         cmdLine[i] = ' ';
   }
   cmdLine[size] = 0;
   return cmdLine;
}

/**
 * Get name of user with given UID. Returns false if user name cannot be resolved.
 */
bool GetUserName(uid_t uid, char *buffer, size_t size)
{
   struct passwd pwd, *result;
   char pwbuffer[1024];
   if ((getpwuid_r(uid, &pwd, pwbuffer, sizeof(pwbuffer), &result) != 0) || (result == nullptr))
   {
      buffer[0] = 0;
      return false;
   }
   strlcpy(buffer, pwd.pw_name, size);
   return true;
}

/**
 * Check if given process matches filter. Process name is matched exactly when command line filter is not given
 * (nullptr) and as regular expression otherwise. User filter is matched against name of process' real user.
 */
static bool MatchProcess(const struct kinfo_proc *p, const char *nameFilter, const char *cmdLineFilter, const char *userFilter)
{
   if ((nameFilter != nullptr) && (*nameFilter != 0))
   {
      bool match = (cmdLineFilter == nullptr) ? (strcmp(p->ki_comm, nameFilter) == 0) : RegexpMatchA(p->ki_comm, nameFilter, false);
      if (!match)
         return false;
   }

   if ((userFilter != nullptr) && (*userFilter != 0))
   {
      char userName[256];
      GetUserName(p->ki_ruid, userName, sizeof(userName));
      if (!RegexpMatchA(userName, userFilter, true))
         return false;
   }

   if ((cmdLineFilter != nullptr) && (*cmdLineFilter != 0))
   {
      char *cmdLine = ReadProcessCommandLine(p->ki_pid);
      bool match = RegexpMatchA(CHECK_NULL_EX_A(cmdLine), cmdLineFilter, true);
      MemFree(cmdLine);
      if (!match)
         return false;
   }

   return true;
}

/**
 * Handler for Process.Count, Process.CountEx, System.ProcessCount and System.ThreadCount parameters
 */
LONG H_ProcessCount(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char name[MAX_PATH] = "", cmdLine[MAX_PATH] = "", userName[256] = "";
   if ((*arg != 'S') && (*arg != 'T')) // Not System.ProcessCount nor System.ThreadCount
   {
      AgentGetParameterArgA(param, 1, name, sizeof(name));
      if (*arg == 'E') // Process.CountEx
      {
         AgentGetParameterArgA(param, 2, cmdLine, sizeof(cmdLine));
         AgentGetParameterArgA(param, 3, userName, sizeof(userName));
      }
   }

   int procCount;
   struct kinfo_proc *procs = ReadProcessList(&procCount);
   if (procs == nullptr)
      return SYSINFO_RC_ERROR;

   int result = 0;
   switch(*arg)
   {
      case 'S':   // System.ProcessCount
         result = procCount;
         break;
      case 'T':   // System.ThreadCount
         for(int i = 0; i < procCount; i++)
            result += procs[i].ki_numthreads;
         break;
      default:    // Process.Count and Process.CountEx
         for(int i = 0; i < procCount; i++)
         {
            if (MatchProcess(&procs[i], name, (*arg == 'E') ? cmdLine : nullptr, (*arg == 'E') ? userName : nullptr))
               result++;
         }
         break;
   }
   MemFree(procs);

   ret_int(value, result);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get number of resident pages private to given process. Private pages are not shared with
 * other processes, so unlike the resident set size they can be summed across processes
 * without counting shared mappings once per process. Requires walking the process VM map,
 * which is noticeably more expensive than reading the resident set size from kinfo_proc.
 */
static bool GetProcessPrivateRSS(pid_t pid, int64_t *privatePages)
{
   int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, static_cast<int>(pid) };
   size_t size = 0;
   if (sysctl(mib, 4, nullptr, &size, nullptr, 0) != 0)
      return false;

   // Mappings can be added between the sizing call and the actual read
   size = size + size / 3 + sizeof(struct kinfo_vmentry);
   char *buffer = static_cast<char*>(MemAlloc(size));
   if (sysctl(mib, 4, buffer, &size, nullptr, 0) != 0)
   {
      MemFree(buffer);
      return false;
   }

   int64_t pages = 0;
   for(char *curr = buffer, *limit = buffer + size; curr < limit;)
   {
      struct kinfo_vmentry *entry = reinterpret_cast<struct kinfo_vmentry*>(curr);
      if (entry->kve_structsize == 0)
         break;
      pages += entry->kve_private_resident;
      curr += entry->kve_structsize;
   }
   MemFree(buffer);

   *privatePages = pages;
   return true;
}

/**
 * Read open file descriptors of given process. Returned buffer contains variable size kinfo_file structures
 * and should be released by caller with MemFree.
 */
static char *ReadProcessFileDescriptors(pid_t pid, size_t *size)
{
   int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_FILEDESC, static_cast<int>(pid) };
   *size = 0;
   if (sysctl(mib, 4, nullptr, size, nullptr, 0) != 0)
      return nullptr;

   // Descriptors can be opened between the sizing call and the actual read
   *size += *size / 4 + sizeof(struct kinfo_file) * 4;
   char *buffer = static_cast<char*>(MemAlloc(*size));
   if (sysctl(mib, 4, buffer, size, nullptr, 0) != 0)
   {
      MemFree(buffer);
      return nullptr;
   }
   return buffer;
}

/**
 * Get number of open file descriptors in given process. Returns -1 if information is not accessible
 * (descriptors of processes owned by other users are only visible when agent runs as root).
 */
static int GetProcessHandleCount(pid_t pid)
{
   size_t size;
   char *files = ReadProcessFileDescriptors(pid, &size);
   if (files == nullptr)
      return -1;

   int count = 0;
   for(char *curr = files, *limit = files + size; curr < limit;)
   {
      struct kinfo_file *kf = reinterpret_cast<struct kinfo_file*>(curr);
      if (kf->kf_structsize == 0)
         break;
      if (kf->kf_fd >= 0)  // skip current/root/jail directory, text file, and controlling terminal
         count++;
      curr += kf->kf_structsize;
   }
   MemFree(files);
   return count;
}

/**
 * Format IP socket address as address:port. Returns false if address is not set.
 */
static bool FormatSocketAddress(const struct sockaddr_storage *sa, char *buffer, size_t size)
{
   char addr[INET6_ADDRSTRLEN];
   if (sa->ss_family == AF_INET)
   {
      auto sin = reinterpret_cast<const struct sockaddr_in*>(sa);
      inet_ntop(AF_INET, &sin->sin_addr, addr, sizeof(addr));
      snprintf(buffer, size, "%s:%u", addr, ntohs(sin->sin_port));
      return sin->sin_port != 0;
   }
   if (sa->ss_family == AF_INET6)
   {
      auto sin6 = reinterpret_cast<const struct sockaddr_in6*>(sa);
      inet_ntop(AF_INET6, &sin6->sin6_addr, addr, sizeof(addr));
      snprintf(buffer, size, "[%s]:%u", addr, ntohs(sin6->sin6_port));
      return sin6->sin6_port != 0;
   }
   buffer[0] = 0;
   return false;
}

/**
 * Get name of open socket: protocol, local and remote address for IP sockets and path for UNIX domain sockets
 */
static const char *GetSocketName(const struct kinfo_file *kf, char *buffer, size_t size)
{
   switch(kf->kf_sock_domain)
   {
      case AF_INET:
      case AF_INET6:
      {
         const char *protocol = (kf->kf_sock_protocol == IPPROTO_TCP) ? "tcp" : ((kf->kf_sock_protocol == IPPROTO_UDP) ? "udp" : "ip");
         char local[64], peer[64];
         FormatSocketAddress(&kf->kf_sa_local, local, sizeof(local));
         if (FormatSocketAddress(&kf->kf_sa_peer, peer, sizeof(peer)))
            snprintf(buffer, size, "socket:%s%s %s -> %s", protocol, (kf->kf_sock_domain == AF_INET6) ? "6" : "", local, peer);
         else
            snprintf(buffer, size, "socket:%s%s %s", protocol, (kf->kf_sock_domain == AF_INET6) ? "6" : "", local);
         break;
      }
      case AF_UNIX:
      {
         auto local = reinterpret_cast<const struct sockaddr_un*>(&kf->kf_sa_local);
         auto peer = reinterpret_cast<const struct sockaddr_un*>(&kf->kf_sa_peer);
         const char *path = (local->sun_path[0] != 0) ? local->sun_path : peer->sun_path;
         snprintf(buffer, size, "socket:unix %.*s", static_cast<int>(sizeof(local->sun_path)), path);
         break;
      }
      default:
         snprintf(buffer, size, "socket:%d", kf->kf_sock_domain);
         break;
   }
   return buffer;
}

/**
 * Get name of open file
 */
static const char *GetOpenFileName(const struct kinfo_file *kf, char *buffer, size_t size)
{
   if (kf->kf_type == KF_TYPE_SOCKET)
      return GetSocketName(kf, buffer, size);

   if (kf->kf_path[0] != 0)
      return kf->kf_path;

   switch(kf->kf_type)
   {
      case KF_TYPE_PIPE:
         return "pipe";
      case KF_TYPE_FIFO:
         return "fifo";
      case KF_TYPE_KQUEUE:
         return "kqueue";
      case KF_TYPE_MQUEUE:
         return "mqueue";
      case KF_TYPE_SHM:
         return "shm";
      case KF_TYPE_SEM:
         return "sem";
      case KF_TYPE_PTS:
         return "pts";
      case KF_TYPE_PROCDESC:
         return "procdesc";
      case KF_TYPE_DEV:
         return "dev";
      case KF_TYPE_EVENTFD:
         return "eventfd";
      default:
         return "unknown";
   }
}

/**
 * Get total memory size (in pages)
 */
static uint64_t GetTotalMemorySize()
{
   uint64_t pageCount;
   return ReadSysctlCounter("vm.stats.vm.v_page_count", &pageCount) ? pageCount : 0;
}

/**
 * Handler for Process.* parameters
 */
LONG H_ProcessInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   static const char *typeList[] = { "min", "max", "avg", "sum", nullptr };

   // Get parameter type arguments
   char buffer[64] = "";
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

   char name[MAX_PATH] = "", cmdLine[MAX_PATH] = "", userName[256] = "";
   AgentGetParameterArgA(param, 1, name, sizeof(name));
   AgentGetParameterArgA(param, 3, cmdLine, sizeof(cmdLine));
   AgentGetParameterArgA(param, 4, userName, sizeof(userName));
   TrimA(cmdLine);

   int attribute = CAST_FROM_POINTER(arg, int);
   uint64_t totalMemory = 0;
   if ((attribute == PROCINFO_MEMPERC) || (attribute == PROCINFO_PRIVATE_MEMPERC))
   {
      totalMemory = GetTotalMemorySize();
      if (totalMemory == 0)
         return SYSINFO_RC_ERROR;
   }

   int procCount;
   struct kinfo_proc *procs = ReadProcessList(&procCount);
   if (procs == nullptr)
      return SYSINFO_RC_ERROR;

   int64_t pageSize = getpagesize();
   int64_t result = 0;
   int matched = 0;
   for(int i = 0; i < procCount; i++)
   {
      struct kinfo_proc *p = &procs[i];
      if (!MatchProcess(p, name, (cmdLine[0] != 0) ? cmdLine : nullptr, (userName[0] != 0) ? userName : nullptr))
         continue;

      // Memory usage percentages are accumulated as pages and converted to percentage after aggregation -
      // converting per process would truncate each process to whole hundredths of a percent, rounding
      // down to zero for processes with small working sets
      int64_t currValue;
      switch(attribute)
      {
         case PROCINFO_CPUTIME:
            currValue = p->ki_runtime / 1000; // microsec -> millisec
            break;
         case PROCINFO_HANDLES:
            currValue = GetProcessHandleCount(p->ki_pid);
            if (currValue < 0)
               currValue = 0;
            break;
         case PROCINFO_KTIME:
            currValue = static_cast<int64_t>(p->ki_rusage.ru_stime.tv_sec) * 1000 + p->ki_rusage.ru_stime.tv_usec / 1000;
            break;
         case PROCINFO_PAGEFAULTS:
            currValue = static_cast<int64_t>(p->ki_rusage.ru_minflt) + static_cast<int64_t>(p->ki_rusage.ru_majflt);
            break;
         case PROCINFO_UTIME:
            currValue = static_cast<int64_t>(p->ki_rusage.ru_utime.tv_sec) * 1000 + p->ki_rusage.ru_utime.tv_usec / 1000;
            break;
         case PROCINFO_MEMPERC:
            currValue = p->ki_rssize;
            break;
         case PROCINFO_PRIVATE_MEMPERC:
            if (!GetProcessPrivateRSS(p->ki_pid, &currValue))
               currValue = 0;
            break;
         case PROCINFO_PRIVATE_RSS:
            if (GetProcessPrivateRSS(p->ki_pid, &currValue))
               currValue *= pageSize;
            else
               currValue = 0;
            break;
         case PROCINFO_RSS:
            currValue = static_cast<int64_t>(p->ki_rssize) * pageSize;
            break;
         case PROCINFO_THREADS:
            currValue = p->ki_numthreads;
            break;
         case PROCINFO_VMSIZE:
            currValue = p->ki_size;
            break;
         default:
            currValue = 0;
            break;
      }

      switch(type)
      {
         case INFOTYPE_SUM:
         case INFOTYPE_AVG:
            result += currValue;
            break;
         case INFOTYPE_MIN:
            result = (matched == 0) ? currValue : std::min(result, currValue);
            break;
         case INFOTYPE_MAX:
            result = std::max(result, currValue);
            break;
      }
      matched++;
   }
   MemFree(procs);

   if ((type == INFOTYPE_AVG) && (matched > 0))
      result /= matched;

   if ((attribute == PROCINFO_MEMPERC) || (attribute == PROCINFO_PRIVATE_MEMPERC))
   {
      result = result * 10000 / static_cast<int64_t>(totalMemory);
      _sntprintf(value, MAX_RESULT_LENGTH, _T("%d.%02d"), static_cast<int>(result) / 100, static_cast<int>(result) % 100);
   }
   else
   {
      ret_int64(value, result);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ProcessList and System.Processes lists
 */
LONG H_ProcessList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   int procCount;
   struct kinfo_proc *procs = ReadProcessList(&procCount);
   if (procs == nullptr)
      return SYSINFO_RC_ERROR;

   bool useCmdLine = (*arg == '2');
   TCHAR buffer[2048];
   for(int i = 0; i < procCount; i++)
   {
      char *cmdLine = useCmdLine ? ReadProcessCommandLine(procs[i].ki_pid) : nullptr;
      _sntprintf(buffer, 2048, _T("%d %hs"), procs[i].ki_pid, ((cmdLine != nullptr) && (*cmdLine != 0)) ? cmdLine : procs[i].ki_comm);
      MemFree(cmdLine);
      value->add(buffer);
   }
   MemFree(procs);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.Processes table
 */
LONG H_ProcessTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   uint64_t totalMemory = GetTotalMemorySize();
   if (totalMemory == 0)
      return SYSINFO_RC_ERROR;

   int procCount;
   struct kinfo_proc *procs = ReadProcessList(&procCount);
   if (procs == nullptr)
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

   uint64_t pageSize = getpagesize();
   for(int i = 0; i < procCount; i++)
   {
      struct kinfo_proc *p = &procs[i];
      value->addRow();
      value->set(0, static_cast<uint32_t>(p->ki_pid));
      value->set(1, p->ki_comm);
      char userName[256];
      if (GetUserName(p->ki_ruid, userName, sizeof(userName)))
         value->set(2, userName);
      value->set(3, static_cast<uint32_t>(p->ki_numthreads));
      int handles = GetProcessHandleCount(p->ki_pid);
      if (handles >= 0)
         value->set(4, static_cast<uint32_t>(handles));
      // tv_sec are seconds, tv_usec are microseconds => converting both to milliseconds
      value->set(5, static_cast<uint64_t>(p->ki_rusage.ru_stime.tv_sec) * 1000 + p->ki_rusage.ru_stime.tv_usec / 1000);
      value->set(6, static_cast<uint64_t>(p->ki_rusage.ru_utime.tv_sec) * 1000 + p->ki_rusage.ru_utime.tv_usec / 1000);
      value->set(7, static_cast<uint64_t>(p->ki_size));
      value->set(8, static_cast<uint64_t>(p->ki_rssize) * pageSize);
      value->set(9, static_cast<double>(static_cast<uint64_t>(p->ki_rssize) * 10000 / totalMemory) / 100, 2);
      value->set(10, static_cast<uint64_t>(p->ki_rusage.ru_minflt) + static_cast<uint64_t>(p->ki_rusage.ru_majflt));
      char *cmdLine = ReadProcessCommandLine(p->ki_pid);
      if (cmdLine != nullptr)
      {
         value->set(11, cmdLine);
         MemFree(cmdLine);
      }
   }
   MemFree(procs);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.HandleCount parameter
 */
LONG H_HandleCount(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int count;
   if (ExecSysctl("kern.openfiles", &count, sizeof(count)) != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;
   ret_int(value, count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.OpenFiles table. Descriptors of processes owned by other users are only visible when agent runs as root.
 */
LONG H_OpenFilesTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   int procCount;
   struct kinfo_proc *procs = ReadProcessList(&procCount);
   if (procs == nullptr)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("PID"), DCI_DT_UINT, _T("PID"), true);
   value->addColumn(_T("PROCNAME"), DCI_DT_STRING, _T("Process"));
   value->addColumn(_T("HANDLE"), DCI_DT_UINT, _T("Handle"), true);
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));

   for(int i = 0; i < procCount; i++)
   {
      size_t size;
      char *files = ReadProcessFileDescriptors(procs[i].ki_pid, &size);
      if (files == nullptr)
         continue;

      for(char *curr = files, *limit = files + size; curr < limit;)
      {
         struct kinfo_file *kf = reinterpret_cast<struct kinfo_file*>(curr);
         if (kf->kf_structsize == 0)
            break;
         curr += kf->kf_structsize;
         if (kf->kf_fd < 0)
            continue;   // current/root/jail directory, text file, or controlling terminal

         char nameBuffer[256];
         value->addRow();
         value->set(0, static_cast<uint32_t>(procs[i].ki_pid));
         value->set(1, procs[i].ki_comm);
         value->set(2, static_cast<uint32_t>(kf->kf_fd));
         value->set(3, GetOpenFileName(kf, nameBuffer, sizeof(nameBuffer)));
      }
      MemFree(files);
   }
   MemFree(procs);
   return SYSINFO_RC_SUCCESS;
}
