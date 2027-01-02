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
** File: webapi_openapi.cpp
**
** Test OpenAPI specification served by web API core: it is available without authentication and
** server URL in it is set from the request.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <netxms-webapi.h>
#include <testtools.h>

/**
 * Request specification with given headers and check server URL in it
 */
static void CheckSpecification(uint16_t port, const char *headers, const char *expectedURL)
{
   SOCKET s = ConnectToHost(InetAddress::LOOPBACK, port, 5000);
   AssertTrue(s != INVALID_SOCKET);

   std::string request("GET /v1/openapi.yaml HTTP/1.1\r\nConnection: close\r\n");
   request.append(headers).append("\r\n");
   AssertEquals(SendEx(s, request.c_str(), request.length(), 0, nullptr, 5000), static_cast<ssize_t>(request.length()));

   std::string response;
   char buffer[16384];
   ssize_t bytes;
   while((bytes = RecvEx(s, buffer, sizeof(buffer), 0, 5000)) > 0)
      response.append(buffer, bytes);
   AssertEquals(bytes, static_cast<ssize_t>(0));
   closesocket(s);

   AssertTrue(!strncmp(response.c_str(), "HTTP/1.1 200 ", 13));
   AssertTrue(response.find("Content-Type: application/yaml\r\n") != std::string::npos);

   size_t bodyStart = response.find("\r\n\r\n");
   AssertTrue(bodyStart != std::string::npos);
   std::string body = response.substr(bodyStart + 4);
   AssertTrue(!strncmp(body.c_str(), "openapi: 3.", 11));

   // Generated element should be the only one and should be followed by next top level element
   std::string servers("\nservers:\n  - url: \"");
   servers.append(expectedURL).append("\"\ntags:");
   AssertTrue(body.find(servers) != std::string::npos);
   AssertTrue(body.find("\nservers:") == body.rfind("\nservers:"));

   AssertTrue(body.find("\n  /v1/openapi.yaml:") != std::string::npos);
   AssertTrue(body.find("\ncomponents:") != std::string::npos);
}

/**
 * Test OpenAPI specification endpoint
 */
void TestWebApiOpenApiSpecification(uint16_t port)
{
   StartTest(L"Web API OpenAPI specification: server URL from Host header");
   CheckSpecification(port, "Host: netxms.example.com:8000\r\n", "http://netxms.example.com:8000");
   CheckSpecification(port, "Host: [::1]:8000\r\n", "http://[::1]:8000");
   EndTest();

   StartTest(L"Web API OpenAPI specification: server URL from forwarding headers");
   // Headers as set by reproxy, which always reports port 443
   CheckSpecification(port,
      "Host: 127.0.0.1:8000\r\nX-Forwarded-Host: netxms.example.com:8443\r\nX-Forwarded-Proto: https\r\nX-Forwarded-Port: 443\r\n",
      "https://netxms.example.com:8443");
   CheckSpecification(port,
      "Host: 127.0.0.1:8000\r\nX-Forwarded-Host: outer.example.com, inner.example.com\r\nX-Forwarded-Proto: https, http\r\n",
      "https://outer.example.com");
   EndTest();

   StartTest(L"Web API OpenAPI specification: invalid host name");
   CheckSpecification(port, "Host: 127.0.0.1\r\nX-Forwarded-Host: a\"b\r\n", "/");
   EndTest();
}
