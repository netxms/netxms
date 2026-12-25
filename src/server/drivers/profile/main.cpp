/*
** NetXMS - Network Management System
** Data driven network device driver (device profiles)
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: main.cpp
**
**/

#include "profile.h"

/**
 * Module API version
 */
extern "C" __EXPORT int nddAPIVersion;
__EXPORT int nddAPIVersion = NDDRV_API_VERSION;

/**
 * Number of errors found in profile files by last call to nddCreateInstances() (read by nddload)
 */
extern "C" __EXPORT int nddProfileErrorCount;
__EXPORT int nddProfileErrorCount = 0;

/**
 * Module entry point: create one driver instance for each device profile. Profiles are read from directory
 * "device-profiles" in NetXMS shared data directory, or from directory given by environment variable
 * NETXMS_DEVICE_PROFILES.
 */
extern "C" __EXPORT ObjectArray<NetworkDeviceDriver> *nddCreateInstances()
{
   wchar_t directory[MAX_PATH];
   String override = GetEnvironmentVariableEx(L"NETXMS_DEVICE_PROFILES");
   if (!override.isEmpty())
   {
      wcslcpy(directory, override, MAX_PATH);
   }
   else
   {
      GetNetXMSDirectory(nxDirShare, directory);
      wcslcat(directory, FS_PATH_SEPARATOR L"device-profiles", MAX_PATH);
   }

   ObjectArray<DeviceProfile> profiles(256, 256, Ownership::False);
   LoadDeviceProfiles(directory, &profiles, &nddProfileErrorCount);
   nxlog_write_tag((nddProfileErrorCount > 0) ? NXLOG_WARNING : NXLOG_INFO, DEBUG_TAG, L"%d device profiles loaded from %s (%d errors)", profiles.size(), directory, nddProfileErrorCount);

   auto drivers = new ObjectArray<NetworkDeviceDriver>(profiles.size(), 64, Ownership::False);
   for(int i = 0; i < profiles.size(); i++)
      drivers->add(new ProfileDriver(profiles.get(i)));
   return drivers;
}

#ifdef _WIN32

/**
 * DLL entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
   if (dwReason == DLL_PROCESS_ATTACH)
      DisableThreadLibraryCalls(hInstance);
   return TRUE;
}

#endif
