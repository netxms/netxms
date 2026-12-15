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
 * Handler for FileSystem.MountPoints list
 */
LONG H_MountPoints(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   // getmntinfo() is not used because it keeps result in static buffer shared between threads
   for(int attempt = 0; attempt < 4; attempt++)
   {
      int count = getfsstat(nullptr, 0, MNT_NOWAIT);
      if (count < 0)
         break;

      // Leave room for file systems mounted between the sizing call and the actual read
      count += 4;
      struct statfs *fs = MemAllocArrayNoInit<struct statfs>(count);
      int actualCount = getfsstat(fs, sizeof(struct statfs) * count, MNT_NOWAIT);
      if (actualCount < 0)
      {
         MemFree(fs);
         break;
      }
      if (actualCount < count)
      {
         for(int i = 0; i < actualCount; i++)
            value->addMBString(fs[i].f_mntonname);
         MemFree(fs);
         return SYSINFO_RC_SUCCESS;
      }
      MemFree(fs);   // Buffer may be too small, retry
   }

   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 4, _T("H_MountPoints: call to getfsstat() failed (%s)"), _tcserror(errno));
   return SYSINFO_RC_ERROR;
}
