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
** File: ai_provider.cpp
**
** Tests for LLM providers. Requests are sent to a minimal HTTP server listening on loopback.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <ai_provider.h>
#include <testtools.h>
#include <string>

/**
 * Accept one HTTP request on given listening socket, store its body, and send chat completion response.
 * Returns without request if there is no connection within 10 seconds (provider can fail before connecting).
 */
static void ServeChatRequest(SOCKET listener, std::string *requestBody)
{
   SocketPoller sp;
   sp.add(listener);
   if (sp.poll(10000) <= 0)
      return;

   SOCKET s = accept(listener, nullptr, nullptr);
   if (s == INVALID_SOCKET)
      return;

   std::string data;
   size_t bodyStart = std::string::npos, bodySize = 0;
   while((bodyStart == std::string::npos) || (data.length() < bodyStart + bodySize))
   {
      char buffer[4096];
      ssize_t bytes = RecvEx(s, buffer, sizeof(buffer), 0, 10000);
      if (bytes <= 0)
         break;
      data.append(buffer, bytes);
      if (bodyStart == std::string::npos)
      {
         size_t headerEnd = data.find("\r\n\r\n");
         if (headerEnd != std::string::npos)
         {
            bodyStart = headerEnd + 4;
            size_t p = data.find("Content-Length: ");
            if (p < headerEnd)
               bodySize = strtoul(&data.c_str()[p + 16], nullptr, 10);
         }
      }
   }
   if (bodyStart != std::string::npos)
      *requestBody = data.substr(bodyStart);

   static const char body[] = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"ok\"}}]}";
   char response[256];
   snprintf(response, sizeof(response), "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s",
      static_cast<int>(strlen(body)), body);
   SendEx(s, response, strlen(response), 0, nullptr);
   shutdown(s, SHUT_WR);
   closesocket(s);
}

/**
 * Send chat request with one tool using OpenAI provider and check value of "reasoning_effort" in it (nullptr if should not be sent)
 */
static void CheckReasoningEffort(SOCKET listener, uint16_t port, const char *model, const char *configured, const char *expected)
{
   LLMProviderConfig config;
   config.name = L"test";
   config.type = LLMProviderType::OPENAI;
   config.timeout = 10;
   snprintf(config.url, sizeof(config.url), "http://127.0.0.1:%u/chat", port);
   strlcpy(config.model, model, sizeof(config.model));
   strlcpy(config.reasoningEffort, configured, sizeof(config.reasoningEffort));
   OpenAIProvider provider(config);

   std::string requestBody;
   THREAD thread = ThreadCreateEx(ServeChatRequest, listener, &requestBody);

   json_t *messages = json_loads("[{\"role\":\"user\",\"content\":\"test\"}]", 0, nullptr);
   json_t *tools = json_loads("[{\"type\":\"function\",\"function\":{\"name\":\"test\"}}]", 0, nullptr);
   json_t *response = provider.chat(nullptr, messages, tools, nullptr);
   ThreadJoin(thread);
   AssertNotNull(response);
   json_decref(response);
   json_decref(messages);
   json_decref(tools);

   json_t *request = json_loads(requestBody.c_str(), 0, nullptr);
   AssertNotNull(request);
   AssertEquals(json_object_get_string_utf8(request, "model", ""), model);
   AssertEquals(json_array_size(json_object_get(request, "tools")), static_cast<size_t>(1));
   if (expected != nullptr)
      AssertEquals(json_object_get_string_utf8(request, "reasoning_effort", ""), expected);
   else
      AssertNull(json_object_get(request, "reasoning_effort"));
   json_decref(request);
}

/**
 * Test reasoning effort in requests sent by OpenAI provider
 */
void TestOpenAIReasoningEffort()
{
   StartTest(L"OpenAI provider - reasoning effort");

   SOCKET listener = CreateSocket(AF_INET, SOCK_STREAM, 0);
   AssertTrue(listener != INVALID_SOCKET);
   struct sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   AssertEquals(bind(listener, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)), 0);
   AssertEquals(listen(listener, 5), 0);
   socklen_t addrLen = sizeof(addr);
   AssertEquals(getsockname(listener, reinterpret_cast<struct sockaddr*>(&addr), &addrLen), 0);
   uint16_t port = ntohs(addr.sin_port);

   CheckReasoningEffort(listener, port, "gpt-6-luna", "", "none");
   CheckReasoningEffort(listener, port, "gpt-6-luna", "low", "low");
   CheckReasoningEffort(listener, port, "gpt-5.4", "", nullptr);
   CheckReasoningEffort(listener, port, "gpt-5.4", "high", "high");

   closesocket(listener);
   EndTest();
}
