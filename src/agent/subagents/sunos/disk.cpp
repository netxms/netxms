/*
** NetXMS subagent for SunOS/Solaris
** Copyright (C) 2004-2026 Raden Solutions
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
** File: disk.cpp
**
**/

#include "sunos_subagent.h"
#include <sys/statvfs.h>
#include <sys/mnttab.h>

/**
 * File system space information in bytes
 */
struct FileSystemSpace
{
   uint64_t total;
   uint64_t free;
   uint64_t available;
   uint64_t used;
};

/**
 * Get file system space information. Block counts in statvfs are in units of f_frsize
 * (f_bsize is preferred I/O size, for example ZFS record size).
 */
static void GetFileSystemSpace(const struct statvfs *sv, FileSystemSpace *space)
{
   uint64_t blockSize = (sv->f_frsize != 0) ? static_cast<uint64_t>(sv->f_frsize) : static_cast<uint64_t>(sv->f_bsize);
   space->total = static_cast<uint64_t>(sv->f_blocks) * blockSize;
   space->free = static_cast<uint64_t>(sv->f_bfree) * blockSize;
   space->available = static_cast<uint64_t>(sv->f_bavail) * blockSize;
   space->used = static_cast<uint64_t>(sv->f_blocks - sv->f_bfree) * blockSize;
}

/**
 * Calculate percentage
 */
static inline double Percentage(uint64_t value, uint64_t total)
{
   return (total > 0) ? static_cast<double>(value) * 100.0 / static_cast<double>(total) : 0;
}

/**
 * Disk used/free space information
 */
LONG H_DiskInfo(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char path[MAX_PATH] = "";
   AgentGetParameterArgA(pszParam, 1, path, sizeof(path));
   if (path[0] == 0)
      return SYSINFO_RC_UNSUPPORTED;

   struct statvfs sv;
   if (statvfs(path, &sv) != 0)
   {
      int error = errno;
      nxlog_debug_tag(DEBUG_TAG, 6, _T("H_DiskInfo: statvfs(\"%hs\") failed (%s)"), path, _tcserror(error));
      return ((error == ENOENT) || (error == ENOTDIR)) ? SYSINFO_RC_NO_SUCH_INSTANCE : SYSINFO_RC_ERROR;
   }

   FileSystemSpace space;
   GetFileSystemSpace(&sv, &space);

   switch(CAST_FROM_POINTER(pArg, int))
   {
      case DISK_TOTAL:
         ret_uint64(pValue, space.total);
         break;
      case DISK_USED:
         ret_uint64(pValue, space.used);
         break;
      case DISK_FREE:
         ret_uint64(pValue, space.free);
         break;
      case DISK_AVAIL:
         ret_uint64(pValue, space.available);
         break;
      case DISK_USED_PERC:
         ret_double(pValue, Percentage(space.used, space.total));
         break;
      case DISK_AVAIL_PERC:
         ret_double(pValue, Percentage(space.available, space.total));
         break;
      case DISK_FREE_PERC:
         ret_double(pValue, Percentage(space.free, space.total));
         break;
      case DISK_TOTAL_INODES:
         ret_uint64(pValue, sv.f_files);
         break;
      case DISK_USED_INODES:
         ret_uint64(pValue, sv.f_files - sv.f_ffree);
         break;
      case DISK_FREE_INODES:
         ret_uint64(pValue, sv.f_ffree);
         break;
      case DISK_AVAIL_INODES:
         ret_uint64(pValue, sv.f_favail);
         break;
      case DISK_USED_INODES_PERC:
         ret_double(pValue, Percentage(sv.f_files - sv.f_ffree, sv.f_files));
         break;
      case DISK_FREE_INODES_PERC:
         ret_double(pValue, Percentage(sv.f_ffree, sv.f_files));
         break;
      case DISK_AVAIL_INODES_PERC:
         ret_double(pValue, Percentage(sv.f_favail, sv.f_files));
         break;
      case DISK_FSTYPE:
         ret_mbstring(pValue, sv.f_basetype);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }

   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for FileSystem.Volumes table
 */
LONG H_FileSystems(const TCHAR *cmd, const TCHAR *arg, Table *table, AbstractCommSession *session)
{
   FILE *in = fopen(MNTTAB, "r");
   if (in == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("H_FileSystems: cannot open %hs (%s)"), MNTTAB, _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   table->addColumn(_T("MOUNTPOINT"), DCI_DT_STRING, _T("Mount Point"), true);
   table->addColumn(_T("VOLUME"), DCI_DT_STRING, _T("Volume"));
   table->addColumn(_T("LABEL"), DCI_DT_STRING, _T("Label"));
   table->addColumn(_T("FSTYPE"), DCI_DT_STRING, _T("FS Type"));
   table->addColumn(_T("SIZE.TOTAL"), DCI_DT_UINT64, _T("Total"));
   table->addColumn(_T("SIZE.FREE"), DCI_DT_UINT64, _T("Free"));
   table->addColumn(_T("SIZE.FREE.PCT"), DCI_DT_FLOAT, _T("Free %"));
   table->addColumn(_T("SIZE.AVAIL"), DCI_DT_UINT64, _T("Available"));
   table->addColumn(_T("SIZE.AVAIL.PCT"), DCI_DT_FLOAT, _T("Available %"));
   table->addColumn(_T("SIZE.USED"), DCI_DT_UINT64, _T("Used"));
   table->addColumn(_T("SIZE.USED.PCT"), DCI_DT_FLOAT, _T("Used %"));

   struct mnttab mt;
   int rc;
   while((rc = getmntent(in, &mt)) != -1)
   {
      if (rc != 0)
         continue;   // malformed entry

      table->addRow();
      table->set(0, mt.mnt_mountp);
      table->set(1, mt.mnt_special);
      table->set(3, mt.mnt_fstype);

      struct statvfs sv;
      if (statvfs(mt.mnt_mountp, &sv) == 0)
      {
         FileSystemSpace space;
         GetFileSystemSpace(&sv, &space);
         table->set(4, space.total);
         table->set(5, space.free);
         table->set(6, Percentage(space.free, space.total));
         table->set(7, space.available);
         table->set(8, Percentage(space.available, space.total));
         table->set(9, space.used);
         table->set(10, Percentage(space.used, space.total));
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("H_FileSystems: call to statvfs(\"%hs\") failed (%s)"), mt.mnt_mountp, _tcserror(errno));
         table->set(4, static_cast<uint64_t>(0));
         table->set(5, static_cast<uint64_t>(0));
         table->set(6, 0.0);
         table->set(7, static_cast<uint64_t>(0));
         table->set(8, 0.0);
         table->set(9, static_cast<uint64_t>(0));
         table->set(10, 0.0);
      }
   }
   fclose(in);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for FileSystem.MountPoints list
 */
LONG H_MountPoints(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   FILE *in = fopen(MNTTAB, "r");
   if (in == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("H_MountPoints: cannot open %hs (%s)"), MNTTAB, _tcserror(errno));
      return SYSINFO_RC_ERROR;
   }

   struct mnttab mt;
   int rc;
   while((rc = getmntent(in, &mt)) != -1)
   {
      if (rc == 0)
         value->addMBString(mt.mnt_mountp);
   }
   fclose(in);
   return SYSINFO_RC_SUCCESS;
}
