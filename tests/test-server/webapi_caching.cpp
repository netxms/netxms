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
** File: webapi_caching.cpp
**
** Test HTTP caching support in web API core: responses are not cacheable unless request handler
** sets its own Cache-Control header, and If-None-Match request header is matched against entity tag.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <netxms-webapi.h>
#include <testtools.h>

/**
 * Entity tag of test resource
 */
#define TEST_TAG "0123456789abcdef"

/**
 * Send GET request and read complete response (server closes connection after sending it)
 */
static void SendRequest(uint16_t port, const char *path, const char *ifNoneMatch, char *response, size_t size)
{
   SOCKET s = ConnectToHost(InetAddress::LOOPBACK, port, 5000);
   AssertTrue(s != INVALID_SOCKET);

   std::string request("GET ");
   request.append(path).append(" HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n");
   if (ifNoneMatch != nullptr)
      request.append("If-None-Match: ").append(ifNoneMatch).append("\r\n");
   request.append("\r\n");
   AssertEquals(SendEx(s, request.c_str(), request.length(), 0, nullptr, 5000), static_cast<ssize_t>(request.length()));

   size_t total = 0;
   ssize_t bytes;
   while((bytes = RecvEx(s, &response[total], size - total - 1, 0, 5000)) > 0)
      total += bytes;
   response[total] = 0;
   AssertEquals(bytes, static_cast<ssize_t>(0));
   closesocket(s);
}

/**
 * Check response of cacheable resource to request with given If-None-Match header
 */
static void CheckConditionalRequest(uint16_t port, const char *ifNoneMatch, bool matched)
{
   char response[4096];
   SendRequest(port, "/test/cacheable", ifNoneMatch, response, sizeof(response));
   AssertTrue(!strncmp(response, matched ? "HTTP/1.1 304 " : "HTTP/1.1 200 ", 13));
   AssertNotNull(strstr(response, "Cache-Control: private, no-cache\r\n"));
   AssertNull(strstr(response, "no-store"));
   AssertNotNull(strstr(response, "ETag: \"" TEST_TAG "\"\r\n"));

#if MHD_VERSION >= 0x00097701
   AssertEquals(strstr(response, "Content-Length:") == nullptr, matched);
#endif

   const char *body = strstr(response, "\r\n\r\n");
   AssertNotNull(body);
   AssertTrue(!strcmp(body + 4, matched ? "" : "data"));
}

/**
 * Test HTTP caching support
 */
void TestWebApiCaching(uint16_t port)
{
   RouteBuilder("test/default")
      .GET([] (Context *context) -> int { context->setResponseData("data", 4, "text/plain"); return 200; })
      .noauth()
      .build();
   RouteBuilder("test/cacheable")
      .GET(
         [] (Context *context) -> int
         {
            context->setResponseHeader(L"ETag", L"\"" TEST_TAG L"\"");
            context->setResponseHeader(L"Cache-Control", L"private, no-cache");
            if (context->isEntityTagMatched(TEST_TAG))
               return 304;
            context->setResponseData("data", 4, "text/plain");
            return 200;
         })
      .noauth()
      .build();

   StartTest(L"Web API caching: disabled by default");
   char response[4096];
   SendRequest(port, "/test/default", nullptr, response, sizeof(response));
   AssertTrue(!strncmp(response, "HTTP/1.1 200 ", 13));
   AssertNotNull(strstr(response, "Cache-Control: no-store\r\n"));
   EndTest();

   StartTest(L"Web API caching: Cache-Control set by handler");
   CheckConditionalRequest(port, nullptr, false);
   EndTest();

   StartTest(L"Web API caching: If-None-Match");
   CheckConditionalRequest(port, "\"" TEST_TAG "\"", true);
   CheckConditionalRequest(port, "W/\"" TEST_TAG "\"", true);
   CheckConditionalRequest(port, "\"a,b\", W/\"other\" ,\"" TEST_TAG "\"", true);
   CheckConditionalRequest(port, "*", true);
   CheckConditionalRequest(port, "\"other\"", false);
   CheckConditionalRequest(port, "\"0123\"", false);
   CheckConditionalRequest(port, "\"" TEST_TAG "0\"", false);
   CheckConditionalRequest(port, TEST_TAG, false);
   CheckConditionalRequest(port, "\"" TEST_TAG, false);
   CheckConditionalRequest(port, "W/", false);
   EndTest();
}
