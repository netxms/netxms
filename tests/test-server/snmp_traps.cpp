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
** File: snmp_traps.cpp
**
** Tests for credential validation in SNMP trap receiver. Notifications are sent to the
** receiver of the running server, and accepted ones are looked up in SNMP trap log
** (logging of traps from unknown sources is enabled by the launcher). Notifications come
** from loopback address, which is never matched to a node, so source is always unknown.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create security context for SNMPv3 without authentication and encryption
 */
static SNMP_SecurityContext CreateUsmContext(bool withEngineId)
{
   SNMP_SecurityContext context("trapuser", nullptr, SNMP_AUTH_NONE);
   if (withEngineId)
   {
      static const BYTE engineId[] = { 0x80, 0x00, 0xDF, 0x4B, 0x05, 0x74, 0x65, 0x73, 0x74 };
      context.setAuthoritativeEngine(SNMP_Engine(engineId, sizeof(engineId), 1, 1));
   }
   return context;
}

/**
 * Create notification. Last element of trap OID is used to identify it in trap log.
 */
static SNMP_PDU CreateNotification(SNMP_Command command, SNMP_Version version, uint32_t id)
{
   return SNMP_PDU(command, version, SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 57163, 4195, 0, id }), 1, id);
}

/**
 * Connect transport to trap receiver
 */
static void ConnectTransport(SNMP_UDPTransport *transport, SNMP_Version version, SNMP_SecurityContext context)
{
   uint16_t port = static_cast<uint16_t>(ConfigReadULong(L"SNMP.Traps.ListenerPort", 162));
   AssertEquals(transport->createUDPTransport(InetAddress::LOOPBACK, port), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   transport->setSecurityContext(std::move(context));
   transport->setSnmpVersion(version);
}

/**
 * Send trap
 */
static void SendTrap(SNMP_Version version, SNMP_SecurityContext context, uint32_t id)
{
   SNMP_UDPTransport transport;
   ConnectTransport(&transport, version, std::move(context));
   SNMP_PDU trap = CreateNotification(SNMP_TRAP, version, id);
   AssertEquals(transport.sendTrap(&trap), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
}

/**
 * Get number of trap log records for given notification
 */
static int GetTrapLogRecordCount(uint32_t id)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM snmp_trap_log WHERE object_id=0 AND trap_oid='1.3.6.1.4.1.57163.4195.0.%u'", id);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Wait until notification is written to trap log
 */
static bool WaitForTrapLogRecord(uint32_t id)
{
   for(int i = 0; i < 100; i++)
   {
      if (GetTrapLogRecordCount(id) > 0)
         return true;
      ThreadSleepMs(100);
   }
   return false;
}

/**
 * Test credential validation in SNMP trap receiver
 */
void TestSnmpTrapReceiver()
{
   StartTest(L"SNMP trap receiver: SNMPv2c trap from unknown source");
   SendTrap(SNMP_VERSION_2C, SNMP_SecurityContext("any"), 1);
   AssertTrue(WaitForTrapLogRecord(1));
   EndTest();

   StartTest(L"SNMP trap receiver: SNMPv3 trap from unknown source");
   SendTrap(SNMP_VERSION_3, CreateUsmContext(true), 2);
   AssertTrue(WaitForTrapLogRecord(2));
   EndTest();

   // Sender discovers engine ID of the receiver first. Response should carry USM security parameters matching the request.
   StartTest(L"SNMP trap receiver: SNMPv3 inform from unknown source");
   SNMP_UDPTransport transport;
   ConnectTransport(&transport, SNMP_VERSION_3, CreateUsmContext(false));
   SNMP_PDU inform = CreateNotification(SNMP_INFORM_REQUEST, SNMP_VERSION_3, 3);
   SNMP_PDU *response = nullptr;
   AssertEquals(transport.doRequest(&inform, &response, 5000, 1), static_cast<uint32_t>(SNMP_ERR_SUCCESS));
   AssertNotNull(response);
   AssertEquals(response->getCommand(), SNMP_RESPONSE);
   AssertEquals(response->getUser(), "trapuser");
   AssertTrue(response->getAuthoritativeEngine().getIdLen() > 0);
   delete response;
   AssertTrue(WaitForTrapLogRecord(3));
   EndTest();
}
