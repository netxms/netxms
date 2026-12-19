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
** File: hypervisor.cpp
**
**/

#include "sunos_subagent.h"

// libv12n headers include conflicting declaration of struct uuid
// the following define will hide it
#define uuid ___uuid
#include <libv12n.h>
#undef uuid

#ifndef __sparc

/**
 * CPUID data structure
 */
struct cpuid_data
{
   uint32_t eax;
   uint32_t ebx;
   uint32_t ecx;
   uint32_t edx;
};

/**
 * CPU vendor ID
 */
static char s_cpuVendorId[16] = "UNKNOWN";

/**
 * Read CPU vendor ID
 */
void ReadCPUVendorId()
{
   int fd = open("/dev/cpu/self/cpuid", O_RDONLY);
   if (fd == -1)
      return;

   cpuid_data cd;
   if (pread(fd, &cd, sizeof(cd), 0) == sizeof(cd))
   {
      memcpy(s_cpuVendorId, &cd.ebx, 4);
      memcpy(&s_cpuVendorId[4], &cd.edx, 4);
      memcpy(&s_cpuVendorId[8], &cd.ecx, 4);
      s_cpuVendorId[12]= 0;
   }

   close(fd);
}

/**
 * Check for VMware host
 */
static bool IsVMware()
{
   return !strcmp(SMBIOS_GetHardwareProduct(), "VMware Virtual Platform") ||
          !strncmp(s_cpuVendorId, "VMware", 6);
}

/**
 * Get VMware host version
 */
static bool GetVMwareVersionString(TCHAR *value)
{
   KeyValueOutputProcessExecutor pe(_T("vmware-toolbox-cmd stat raw text session"));
   if (!pe.execute())
      return false;
   if (!pe.waitForCompletion(1000))
      return false;

   const TCHAR *v = pe.getData().get(_T("version"));
   if (v != nullptr)
   {
      _tcslcpy(value, v, MAX_RESULT_LENGTH);
      return true;
   }
   return false;
}

/**
 * Check for VirtualBox host
 */
static bool IsVirtualBox()
{
   return !strcmp(SMBIOS_GetHardwareProduct(), "VirtualBox");
}

/**
 * Get VirtualBox host version
 */
static bool GetVirtualBoxVersionString(TCHAR *value)
{
   const char * const *oemStrings = SMBIOS_GetOEMStrings();
   for(int i = 0; oemStrings[i] != nullptr; i++)
   {
      if (!strncmp(oemStrings[i], "vboxVer_", 8))
      {
         _sntprintf(value, MAX_RESULT_LENGTH, _T("VirtualBox %hs"), oemStrings[i] + 8);
         return true;
      }
   }
   return false;
}

#endif

/**
 * Check if running within container
 */
static bool IsContainer()
{
   return (g_flags & SF_GLOBAL_ZONE) == 0;
}

#ifdef __sparc

/**
 * Check if running in logical domain (Oracle VM Server for SPARC). Control domain is not counted as
 * virtual, same as host of other hypervisors.
 */
static bool IsLogicalDomain(bool includeControlDomain)
{
   int caps = v12n_capabilities();
   if (!(caps & V12N_CAP_ENABLED) || !(caps & V12N_CAP_IMPL_LDOMS))
      return false;
   return includeControlDomain || !(v12n_domain_roles() & V12N_ROLE_CONTROL);
}

#endif

/**
 * Check if running in virtual environment
 */
static VirtualizationType IsVirtual()
{
   // Check for container virtualization
   if (IsContainer())
      return VTYPE_CONTAINER;

   if (v12n_is_current_env_kz())
      return VTYPE_FULL;

#ifdef __sparc
   return IsLogicalDomain(false) ? VTYPE_FULL : VTYPE_NONE;
#else
   // Check for hardware virtualization
   int fd = open("/dev/cpu/self/cpuid", O_RDONLY);
   if (fd == -1)
      return VTYPE_NONE;

   VirtualizationType type = VTYPE_NONE;
   cpuid_data cd;
   if (pread(fd, &cd, sizeof(cd), 1) == sizeof(cd))
   {
      if ((cd.ecx & 0x80000000) != 0)
         type = VTYPE_FULL;
   }

   close(fd);
   return type;
#endif
}

/**
 * Handler for System.IsVirtual parameter
 */
LONG H_IsVirtual(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   ret_int(value, IsVirtual());
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hypervisor.Type parameter
 */
LONG H_HypervisorType(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (IsContainer())
   {
      ret_mbstring(value, "Solaris Zones");
      return SYSINFO_RC_SUCCESS;
   }

   if (v12n_is_current_env_kz())
   {
      ret_mbstring(value, "Solaris Kernel Zones");
      return SYSINFO_RC_SUCCESS;
   }

#ifdef __sparc
   // Every domain on LDoms enabled system, including control domain, runs on top of hypervisor
   if (IsLogicalDomain(true))
   {
      ret_mbstring(value, "LDoms");
      return SYSINFO_RC_SUCCESS;
   }
   return SYSINFO_RC_UNSUPPORTED;
#else
   if (!IsVirtual())
      return SYSINFO_RC_UNSUPPORTED;

   const char *mf = SMBIOS_GetHardwareManufacturer();
   const char *prod = SMBIOS_GetHardwareProduct();

   if ((!strcmp(mf, "Xen") && !strcmp(prod, "HVM domU")) ||
        !strncmp(s_cpuVendorId, "XenVMM", 6))
   {
      ret_mbstring(value, "XEN");
      return SYSINFO_RC_SUCCESS;
   }

   if (IsVMware())
   {
      ret_mbstring(value, "VMware");
      return SYSINFO_RC_SUCCESS;
   }

   if ((!strcmp(mf, "Microsoft Corporation") && !strcmp(prod, "Virtual Machine")) ||
        !strcmp(s_cpuVendorId, "Microsoft Hv"))
   {
      ret_mbstring(value, "Hyper-V");
      return SYSINFO_RC_SUCCESS;
   }

   if ((!strcmp(mf, "Red Hat") && !strcmp(prod, "KVM")) ||
       !strncmp(s_cpuVendorId, "KVM", 3))
   {
      ret_mbstring(value, "KVM");
      return SYSINFO_RC_SUCCESS;
   }

   if (IsVirtualBox())
   {
      ret_mbstring(value, "VirtualBox");
      return SYSINFO_RC_SUCCESS;
   }

   if (!strncmp(s_cpuVendorId, "bhyve", 5))
   {
      ret_mbstring(value, "bhyve");
      return SYSINFO_RC_SUCCESS;
   }

   if (!strcmp(s_cpuVendorId, " lrpepyh vr"))
   {
      ret_mbstring(value, "Parallels");
      return SYSINFO_RC_SUCCESS;
   }

   return SYSINFO_RC_UNSUPPORTED;
#endif
}

/**
 * Handler for Hypervisor.Version parameter
 */
LONG H_HypervisorVersion(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
#ifndef __sparc
   if (IsVMware() && GetVMwareVersionString(value))
      return SYSINFO_RC_SUCCESS;
   if (IsVirtualBox() && GetVirtualBoxVersionString(value))
      return SYSINFO_RC_SUCCESS;
#endif
   return SYSINFO_RC_UNSUPPORTED;
}

#ifdef __sparc

/**
 * Handler for Hardware.System.MachineId parameter (UUID of logical domain)
 */
LONG H_MachineId(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (!IsLogicalDomain(true))
      return SYSINFO_RC_UNSUPPORTED;

   uuid_t domainId;
   if (v12n_domain_uuid(domainId) != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("H_MachineId: v12n_domain_uuid failed (%s)"), _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }
   uuid(domainId).toString(value);
   return SYSINFO_RC_SUCCESS;
}

#endif
