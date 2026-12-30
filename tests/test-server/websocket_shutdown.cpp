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
** File: websocket_shutdown.cpp
**
** Test closing of web API WebSocket connections on server shutdown: thread reading from idle
** client has to be woken up, and server has to wait until connection is closed by its owner.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <netxms-webapi.h>
#include <testtools.h>

/**
 * Test connection states. Client socket is left open until process exit.
 */
static Condition s_connected(true);
static bool s_readerStopped = false;
static bool s_connectionClosed = false;
static SOCKET s_clientSocket = INVALID_SOCKET;

/**
 * Upgrade handler for test endpoint: starts thread reading from client, which closes connection when read fails.
 * Delay before closing exposes shutdown that does not wait for connection to be closed.
 */
static void TestConnectionHandler(void *cls, MHD_Connection *connection, void *connectionContext, const char *extraData, size_t extraDataSize,
   MHD_socket socketHandle, MHD_UpgradeResponseHandle *responseHandle)
{
   ThreadCreate(
      [socketHandle, responseHandle] () -> void
      {
         s_connected.set();
         WebSocketReader reader(static_cast<SOCKET>(socketHandle));
         ByteStream buffer;
         BYTE opcode;
         while(reader.read(&buffer, &opcode))
            buffer.clear();
         s_readerStopped = true;
         ThreadSleepMs(1000);
         CloseWebsocketConnection(responseHandle);
         s_connectionClosed = true;
      });
}

/**
 * Open WebSocket connection that stays open until server shutdown
 */
void TestWebSocketConnect(uint16_t port)
{
   StartTest(L"WebSocket connection to web API");

   RouteBuilder("test/websocket")
      .GET([] (Context *context) -> int { return 400; })
      .upgradeProtocol(TestConnectionHandler)
      .noauth()
      .build();

   s_clientSocket = ConnectToHost(InetAddress::LOOPBACK, port, 5000);
   AssertTrue(s_clientSocket != INVALID_SOCKET);

   static const char request[] =
      "GET /test/websocket HTTP/1.1\r\n"
      "Host: 127.0.0.1\r\n"
      "Connection: Upgrade\r\n"
      "Upgrade: websocket\r\n"
      "Sec-WebSocket-Version: 13\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "\r\n";
   ssize_t requestSize = static_cast<ssize_t>(sizeof(request) - 1);
   AssertEquals(SendEx(s_clientSocket, request, requestSize, 0, nullptr, 5000), requestSize);

   char response[1024];
   ssize_t bytes = RecvEx(s_clientSocket, response, sizeof(response) - 1, 0, 5000);
   AssertTrue(bytes > 0);
   response[bytes] = 0;
   AssertTrue(!strncmp(response, "HTTP/1.1 101 ", 13));
   AssertTrue(s_connected.wait(5000));
   AssertFalse(s_readerStopped);

   EndTest();
}

/**
 * Check that connection was closed by its owner. Called after server shutdown.
 */
void CheckWebSocketShutdown()
{
   AssertTrue(s_readerStopped);
   AssertTrue(s_connectionClosed);
}
