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
** File: package_log.cpp
**
** Tests for package deployment log records
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <nms_pkg.h>
#include <testtools.h>

/**
 * Test that install command of maximum length is written to package deployment log without truncation
 */
void TestPackageDeploymentLog()
{
   StartTest(L"Package deployment log - long install command");

   StringBuffer command;
   for(int i = 0; i < 400; i++)
      command.appendFormattedString(L"arg%06d ", i);
   AssertEquals(command.length(), static_cast<size_t>(4000));

   PackageDetails package;
   package.id = 1;
   wcscpy(package.type, L"executable");
   wcscpy(package.name, L"test-package");
   wcscpy(package.version, L"1.0");
   wcscpy(package.platform, L"*");
   package.packageFile = L"test-package.bin";
   package.command = command;
   package.description = L"Test package";

   PackageDeploymentJob job(1, 0, time(nullptr), package);
   job.cancel(L"Test");

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT command FROM package_deployment_log WHERE job_id=%u", job.getId());
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   AssertEquals(DBGetNumRows(hResult), 1);
   String loggedCommand = DBGetFieldAsString(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   AssertEquals(loggedCommand.length(), command.length());
   AssertTrue(loggedCommand.equals(command));

   EndTest();
}
