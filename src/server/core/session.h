/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: session.h
**
**/

#ifndef _session_h_
#define _session_h_

#include <nms_users.h>
#include <nxcore_2fa.h>

/**
 * Constants
 */
#define TRAP_CREATE     1
#define TRAP_UPDATE     2
#define TRAP_DELETE     3

/**
 * Client login information
 */
struct LoginInfo
{
   TwoFactorAuthenticationToken *token;
   TCHAR loginName[MAX_USER_NAME];
   uint32_t graceLogins;
   bool changePassword;
   bool closeOtherSessions;
   bool keepOtherSessions;
   bool intruderLockout;

   // RADIUS Access-Challenge state
   bool radiusChallengeActive;
   RADIUSChallengeData radiusChallenge;

   LoginInfo()
   {
      token = nullptr;
      _tcscpy(loginName, _T("(null)"));
      graceLogins = 0;
      changePassword = false;
      closeOtherSessions = false;
      keepOtherSessions = false;
      intruderLockout = false;
      radiusChallengeActive = false;
   }
   ~LoginInfo()
   {
      delete token;
   }
};

/**
 * Externals
 */
extern ThreadPool *g_dataCollectorThreadPool;

/**
 * Maximum number of DCIs in a single last values request
 */
#define MAX_DCI_LIST_REQUEST_SIZE   65536

#endif
