/* 
** NetXMS subagent for FreeBSD
** Copyright (C) 2004-2020 Alex Kirhenshtein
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

#include "freebsd_subagent.h"
#include <sys/mount.h>

LONG H_DiskInfo(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	int nRet = SYSINFO_RC_ERROR;
	char szArg[512] = {0};
	struct statfs s;

	AgentGetParameterArgA(pszParam, 1, szArg, sizeof(szArg));

	if (szArg[0] != 0 && statfs(szArg, &s) == 0)
	{
		nRet = SYSINFO_RC_SUCCESS;

		// Available block and free inode counts are signed and become negative when file system usage
		// goes into space reserved for superuser
		uint64_t usedBlocks = s.f_blocks - s.f_bfree;
		uint64_t totalBlocks = s.f_blocks;
		uint64_t blockSize = s.f_bsize;
		uint64_t freeBlocks = s.f_bfree;
		uint64_t availableBlocks = (s.f_bavail > 0) ? static_cast<uint64_t>(s.f_bavail) : 0;
		uint64_t totalInodes = s.f_files;
		uint64_t freeInodes = (s.f_ffree > 0) ? static_cast<uint64_t>(s.f_ffree) : 0;

		switch(CAST_FROM_POINTER(pArg, int))
		{
			case DISK_TOTAL:
				ret_uint64(pValue, totalBlocks * blockSize);
				break;
			case DISK_USED:
				ret_uint64(pValue, usedBlocks * blockSize);
				break;
			case DISK_FREE:
				ret_uint64(pValue, freeBlocks * blockSize);
				break;
			case DISK_AVAIL:
				ret_uint64(pValue, availableBlocks * blockSize);
				break;
			case DISK_USED_PERC:
				ret_double(pValue, (totalBlocks > 0) ? (usedBlocks * 100.0) / totalBlocks : 0);
				break;
			case DISK_AVAIL_PERC:
				ret_double(pValue, (totalBlocks > 0) ? (availableBlocks * 100.0) / totalBlocks : 0);
				break;
			case DISK_FREE_PERC:
				ret_double(pValue, (totalBlocks > 0) ? (freeBlocks * 100.0) / totalBlocks : 0);
				break;
			case DISK_TOTAL_INODES:
				ret_uint64(pValue, totalInodes);
				break;
			case DISK_FREE_INODES:
			case DISK_AVAIL_INODES:
				ret_uint64(pValue, freeInodes);
				break;
			case DISK_FREE_INODES_PERC:
			case DISK_AVAIL_INODES_PERC:
				ret_double(pValue, (totalInodes > 0) ? freeInodes * 100.0 / totalInodes : 0);
				break;
			case DISK_USED_INODES:
				ret_uint64(pValue, totalInodes - freeInodes);
				break;
			case DISK_USED_INODES_PERC:
				ret_double(pValue, (totalInodes > 0) ? (totalInodes - freeInodes) * 100.0 / totalInodes : 0);
				break;
			default:
				nRet = SYSINFO_RC_ERROR;
				break;
		}
	}

	return nRet;
}

/**
 * Read list of mounted file systems. Returned array should be released by caller with MemFree.
 * getmntinfo() is not used because it keeps result in static buffer shared between threads.
 */
static struct statfs *ReadFileSystemList(int *count)
{
   for(int attempt = 0; attempt < 4; attempt++)
   {
      int expected = getfsstat(nullptr, 0, MNT_NOWAIT);
      if (expected < 0)
         break;

      // Leave room for file systems mounted between the sizing call and the actual read
      expected += 4;
      struct statfs *fs = MemAllocArrayNoInit<struct statfs>(expected);
      int actual = getfsstat(fs, sizeof(struct statfs) * expected, MNT_NOWAIT);
      if (actual < 0)
      {
         MemFree(fs);
         break;
      }
      if (actual < expected)
      {
         *count = actual;
         return fs;
      }
      MemFree(fs);   // Buffer may be too small, retry
   }

   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 4, _T("ReadFileSystemList: call to getfsstat() failed (%s)"), _tcserror(errno));
   return nullptr;
}

/**
 * Handler for FileSystem.MountPoints list
 */
LONG H_MountPoints(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   int count;
   struct statfs *fs = ReadFileSystemList(&count);
   if (fs == nullptr)
      return SYSINFO_RC_ERROR;

   for(int i = 0; i < count; i++)
      value->addMBString(fs[i].f_mntonname);
   MemFree(fs);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for FileSystem.Volumes table
 */
LONG H_FileSystems(const TCHAR *cmd, const TCHAR *arg, Table *table, AbstractCommSession *session)
{
   int count;
   struct statfs *fs = ReadFileSystemList(&count);
   if (fs == nullptr)
      return SYSINFO_RC_ERROR;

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

   for(int i = 0; i < count; i++)
   {
      const struct statfs *s = &fs[i];
      table->addRow();
      table->set(0, s->f_mntonname);
      table->set(1, s->f_mntfromname);
      table->set(3, s->f_fstypename);

      // Statistics returned with MNT_NOWAIT can be stale for network file systems, but querying them may block
      uint64_t totalBlocks = s->f_blocks;
      uint64_t freeBlocks = s->f_bfree;
      uint64_t availableBlocks = (s->f_bavail > 0) ? static_cast<uint64_t>(s->f_bavail) : 0;
      uint64_t usedBlocks = totalBlocks - freeBlocks;
      uint64_t blockSize = s->f_bsize;
      table->set(4, totalBlocks * blockSize);
      table->set(5, freeBlocks * blockSize);
      table->set(6, (totalBlocks > 0) ? (freeBlocks * 100.0) / totalBlocks : 0.0);
      table->set(7, availableBlocks * blockSize);
      table->set(8, (totalBlocks > 0) ? (availableBlocks * 100.0) / totalBlocks : 0.0);
      table->set(9, usedBlocks * blockSize);
      table->set(10, (totalBlocks > 0) ? (usedBlocks * 100.0) / totalBlocks : 0.0);
   }
   MemFree(fs);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for FileSystem.Type parameter (argument can be either mount point or device)
 */
LONG H_FileSystemType(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char path[MNAMELEN];
   if (!AgentGetParameterArgA(cmd, 1, path, sizeof(path)) || (path[0] == 0))
      return SYSINFO_RC_UNSUPPORTED;

   int count;
   struct statfs *fs = ReadFileSystemList(&count);
   if (fs == nullptr)
      return SYSINFO_RC_ERROR;

   LONG rc = SYSINFO_RC_NO_SUCH_INSTANCE;
   for(int i = 0; i < count; i++)
   {
      if (!strcmp(fs[i].f_mntonname, path) || !strcmp(fs[i].f_mntfromname, path))
      {
         ret_mbstring(value, fs[i].f_fstypename);
         rc = SYSINFO_RC_SUCCESS;
         break;
      }
   }
   MemFree(fs);
   return rc;
}
