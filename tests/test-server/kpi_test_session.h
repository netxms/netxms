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
** File: kpi_test_session.h
**
**/

#ifndef _kpi_test_session_h_
#define _kpi_test_session_h_

#include <server_console.h>

/**
 * Client session of a user (audit records are written by core functions from session's user ID and workstation)
 */
class KpiTestSession : public GenericClientSession
{
public:
   KpiTestSession(uint32_t userId, const wchar_t *loginName) : GenericClientSession()
   {
      m_id = 77;
      m_userId = userId;
      wcslcpy(m_loginName, loginName, MAX_USER_NAME);
      wcslcpy(m_workstation, L"kpi-test-workstation", 64);
      m_systemAccessRights = SYSTEM_ACCESS_SERVER_CONSOLE;
   }

   virtual void writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const override { }
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const override { }
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const override { }
};

/**
 * Server console running in a client session
 */
class KpiTestConsole : public StringBufferConsole
{
private:
   const GenericClientSession *m_session;

public:
   KpiTestConsole(const GenericClientSession *session) : StringBufferConsole()
   {
      m_session = session;
   }

   virtual const GenericClientSession *getClientSession() const override
   {
      return m_session;
   }
};

#endif
