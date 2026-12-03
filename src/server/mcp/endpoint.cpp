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
** File: endpoint.cpp
**
**/

#include "mcp.h"
#include <netxms-version.h>
#include <base64.h>

/**
 * JSON-RPC 2.0 and MCP error codes
 */
#define JSON_RPC_PARSE_ERROR              (-32700)
#define JSON_RPC_INVALID_REQUEST          (-32600)
#define JSON_RPC_METHOD_NOT_FOUND         (-32601)
#define JSON_RPC_INVALID_PARAMS           (-32602)
#define MCP_ERROR_RESOURCE_NOT_FOUND      (-32002)   // Legacy protocol revisions only
#define MCP_ERROR_HEADER_MISMATCH         (-32020)
#define MCP_ERROR_UNSUPPORTED_VERSION     (-32022)

/**
 * Freshness hint for cacheable results (milliseconds)
 */
#define CACHE_TTL_MS    300000

/**
 * MCP request being processed
 */
struct MCPRequest
{
   Context *context;
   json_t *id;
   const char *method;
   json_t *params;
   bool modern;   // true if request uses stateless protocol revision with per-request metadata
};

/**
 * Create server information object
 */
static json_t *CreateServerInfo()
{
   json_t *serverInfo = json_object();
   json_object_set_new(serverInfo, "name", json_string("NetXMS"));
   json_object_set_new(serverInfo, "title", json_string("NetXMS server"));
   json_object_set_new(serverInfo, "version", json_string(NETXMS_VERSION_STRING_A));
   return serverInfo;
}

/**
 * Send JSON-RPC response with given request ID (nullptr if request ID is not known) and consume response body element
 */
static int SendResponse(Context *context, json_t *id, const char *element, json_t *body, int httpCode)
{
   json_t *response = json_object();
   json_object_set_new(response, "jsonrpc", json_string("2.0"));
   json_object_set(response, "id", (id != nullptr) ? id : json_null());
   json_object_set_new(response, element, body);
   context->setResponseData(response);
   json_decref(response);
   return httpCode;
}

/**
 * Send JSON-RPC error (consumes data object)
 */
static int SendError(Context *context, json_t *id, int code, const char *message, int httpCode, json_t *data = nullptr)
{
   json_t *error = json_object();
   json_object_set_new(error, "code", json_integer(code));
   json_object_set_new(error, "message", json_string(message));
   if (data != nullptr)
      json_object_set_new(error, "data", data);
   return SendResponse(context, id, "error", error, httpCode);
}

/**
 * Send JSON-RPC error for request
 */
static inline int SendError(const MCPRequest& request, int code, const char *message, json_t *data = nullptr)
{
   return SendError(request.context, request.id, code, message, 200, data);
}

/**
 * Send JSON-RPC result (consumes result object). Results of stateless protocol revision carry result type,
 * server information, and caching hints for cacheable results.
 */
static int SendResult(const MCPRequest& request, json_t *result, bool cacheable)
{
   if (request.modern)
   {
      json_object_set_new(result, "resultType", json_string("complete"));
      if (cacheable)
      {
         json_object_set_new(result, "ttlMs", json_integer(CACHE_TTL_MS));
         json_object_set_new(result, "cacheScope", json_string("private"));
      }
      json_t *meta = json_object();
      json_object_set_new(meta, "io.modelcontextprotocol/serverInfo", CreateServerInfo());
      json_object_set_new(result, "_meta", meta);
   }
   return SendResponse(request.context, request.id, "result", result, 200);
}

/**
 * Create capabilities object
 */
static json_t *CreateCapabilities(bool modern)
{
   json_t *capabilities = json_object();
   json_object_set_new(capabilities, "tools", json_object());
   json_object_set_new(capabilities, "resources", json_object());
   if (modern)
   {
      json_t *extensions = json_object();
      json_object_set_new(extensions, MCP_SKILLS_EXTENSION, json_object());
      json_object_set_new(capabilities, "extensions", extensions);
   }
   return capabilities;
}

/**
 * Handler for "initialize" method (legacy protocol revisions)
 */
static int MethodInitialize(const MCPRequest& request)
{
   // Revision 2025-03-26 differs from 2025-06-18 only in features this server does not use
   const char *requestedVersion = json_object_get_string_utf8(request.params, "protocolVersion", "");
   const char *version = !strcmp(requestedVersion, "2025-03-26") ? requestedVersion : MCP_LEGACY_PROTOCOL_VERSION;

   json_t *result = json_object();
   json_object_set_new(result, "protocolVersion", json_string(version));
   json_object_set_new(result, "capabilities", CreateCapabilities(false));
   json_object_set_new(result, "serverInfo", CreateServerInfo());
   json_object_set_new(result, "instructions", json_string(BuildServerInstructions(GetMCPSkills()).c_str()));
   return SendResult(request, result, false);
}

/**
 * Handler for "server/discover" method
 */
static int MethodDiscover(const MCPRequest& request)
{
   json_t *result = json_object();
   json_t *versions = json_array();
   json_array_append_new(versions, json_string(MCP_PROTOCOL_VERSION));
   json_array_append_new(versions, json_string(MCP_LEGACY_PROTOCOL_VERSION));
   json_object_set_new(result, "supportedVersions", versions);
   json_object_set_new(result, "capabilities", CreateCapabilities(true));
   json_object_set_new(result, "instructions", json_string(BuildServerInstructions(GetMCPSkills()).c_str()));
   return SendResult(request, result, true);
}

/**
 * Handler for "tools/list" method
 */
static int MethodToolsList(const MCPRequest& request)
{
   json_t *result = json_object();
   json_object_set_new(result, "tools", GetMCPToolsAsJson());
   return SendResult(request, result, true);
}

/**
 * Handler for "tools/call" method
 */
static int MethodToolsCall(const MCPRequest& request)
{
   const char *name = json_object_get_string_utf8(request.params, "name", "");
   if (*name == 0)
      return SendError(request, JSON_RPC_INVALID_PARAMS, "Tool name is required");

   json_t *arguments = json_object_get(request.params, "arguments");
   if ((arguments != nullptr) && !json_is_object(arguments))
      return SendError(request, JSON_RPC_INVALID_PARAMS, "Tool arguments must be an object");

   bool found;
   AIToolResult output = CallMCPTool(name, arguments, request.context->getUserId(), &found);
   if (!found)
   {
      nxlog_debug_tag(DEBUG_TAG_MCP, 5, L"Call to unknown tool \"%hs\"", name);
      return SendError(request, JSON_RPC_INVALID_PARAMS, "Unknown tool");
   }

   if (output.failed && !output.text.empty())
   {
      // Failure text can be long (agent or script output), only beginning of it is recorded
      String failureText(output.text.c_str(), "utf-8");
      request.context->writeAuditLog(AUDIT_AI, false, 0, L"AI tool \"%hs\" called via MCP: %.1000s", name, failureText.cstr());
   }
   else
   {
      request.context->writeAuditLog(AUDIT_AI, !output.failed, 0, L"AI tool \"%hs\" called via MCP", name);
   }
   nxlog_debug_tag(DEBUG_TAG_MCP, 5, L"Tool \"%hs\" executed (%s)", name, output.failed ? L"error" : L"success");

   json_t *result = json_object();
   json_t *content = json_array();
   json_t *item = json_object();
   json_object_set_new(item, "type", json_string("text"));
   json_object_set_new(item, "text", json_string(output.text.c_str()));
   json_array_append_new(content, item);
   json_object_set_new(result, "content", content);
   json_object_set_new(result, "isError", json_boolean(output.failed));
   return SendResult(request, result, false);
}

/**
 * Handler for "resources/list" method. All files of all skills are listed.
 */
static int MethodResourcesList(const MCPRequest& request)
{
   json_t *resources = json_array();
   for(const MCPSkill& skill : GetMCPSkills())
   {
      for(const MCPSkillFile& file : skill.files)
      {
         json_t *resource = json_object();
         json_object_set_new(resource, "uri", json_string(file.uri.c_str()));
         json_object_set_new(resource, "name", json_string(file.name.c_str()));
         json_object_set_new(resource, "description", json_string(file.description.c_str()));
         json_object_set_new(resource, "mimeType", json_string("text/markdown"));
         json_object_set_new(resource, "size", json_integer(static_cast<json_int_t>(file.content.length())));
         json_array_append_new(resources, resource);
      }
   }

   json_t *result = json_object();
   json_object_set_new(result, "resources", resources);
   return SendResult(request, result, true);
}

/**
 * Handler for "resources/templates/list" method (server has no resource templates)
 */
static int MethodResourceTemplatesList(const MCPRequest& request)
{
   json_t *result = json_object();
   json_object_set_new(result, "resourceTemplates", json_array());
   return SendResult(request, result, true);
}

/**
 * Handler for "resources/read" method
 */
static int MethodResourcesRead(const MCPRequest& request)
{
   const char *uri = json_object_get_string_utf8(request.params, "uri", "");
   if (*uri == 0)
      return SendError(request, JSON_RPC_INVALID_PARAMS, "Resource URI is required");

   for(const MCPSkill& skill : GetMCPSkills())
   {
      for(const MCPSkillFile& file : skill.files)
      {
         if (file.uri != uri)
            continue;

         json_t *content = json_object();
         json_object_set_new(content, "uri", json_string(file.uri.c_str()));
         json_object_set_new(content, "mimeType", json_string("text/markdown"));
         json_object_set_new(content, "text", json_string(file.content.c_str()));
         json_t *contents = json_array();
         json_array_append_new(contents, content);
         json_t *result = json_object();
         json_object_set_new(result, "contents", contents);
         return SendResult(request, result, true);
      }
   }

   nxlog_debug_tag(DEBUG_TAG_MCP, 5, L"Request for unknown resource \"%hs\"", uri);
   json_t *data = json_object();
   json_object_set_new(data, "uri", json_string(uri));
   return SendError(request, request.modern ? JSON_RPC_INVALID_PARAMS : MCP_ERROR_RESOURCE_NOT_FOUND, "Resource not found", data);
}

/**
 * Handler for "skills/list" method
 */
static int MethodSkillsList(const MCPRequest& request)
{
   json_t *skills = json_array();
   for(const MCPSkill& skill : GetMCPSkills())
      json_array_append_new(skills, CreateSkillDescriptor(skill));

   json_t *result = json_object();
   json_object_set_new(result, "skills", skills);
   return SendResult(request, result, true);
}

/**
 * Handler for "skills/get" method
 */
static int MethodSkillsGet(const MCPRequest& request)
{
   const char *uri = json_object_get_string_utf8(request.params, "uri", "");
   if (*uri == 0)
      return SendError(request, JSON_RPC_INVALID_PARAMS, "Skill URI is required");

   for(const MCPSkill& skill : GetMCPSkills())
   {
      if (skill.files[0].uri == uri)
      {
         json_t *result = json_object();
         json_object_set_new(result, "skill", CreateSkillDescriptor(skill));
         return SendResult(request, result, true);
      }
   }

   nxlog_debug_tag(DEBUG_TAG_MCP, 5, L"Request for unknown skill \"%hs\"", uri);
   return SendError(request, JSON_RPC_INVALID_PARAMS, (std::string("No skill is served at ") + uri).c_str());
}

/**
 * Validate Origin header (protection against DNS rebinding). Requests without Origin header come from
 * non-browser clients and are allowed; browser requests are allowed only from the origin of the endpoint itself.
 */
static bool IsOriginAllowed(Context *context)
{
   const char *origin = context->getRequestHeader("Origin");
   if (origin == nullptr)
      return true;

   const char *host = context->getRequestHeader("Host");
   const char *originHost = strstr(origin, "://");
   return (host != nullptr) && (originHost != nullptr) && !stricmp(originHost + 3, host);
}

/**
 * Decode header value, which may use base64 sentinel encoding (=?base64?...?=) for values that are not header-safe.
 * Returns false if encoded value is malformed.
 */
static bool DecodeHeaderValue(const char *value, std::string *decoded)
{
   size_t len = strlen(value);
   if ((len < 11) || strncmp(value, "=?base64?", 9) || strcmp(&value[len - 2], "?="))
   {
      decoded->assign(value);
      return true;
   }

   char *buffer;
   size_t size;
   if (!base64_decode_alloc(&value[9], len - 11, &buffer, &size) || (buffer == nullptr))
      return false;
   decoded->assign(buffer, size);
   MemFree(buffer);
   return true;
}

/**
 * Validate request of stateless protocol revision: protocol version in header and metadata, and
 * routing headers mirroring request body. Returns 0 if request is valid, otherwise sends error and returns HTTP code.
 */
static int ValidateRequest(const MCPRequest& request, const char *headerVersion, json_t *meta)
{
   Context *context = request.context;
   if (headerVersion == nullptr)
      return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Missing required MCP-Protocol-Version header", 400);

   if (strcmp(headerVersion, MCP_PROTOCOL_VERSION))
   {
      json_t *data = json_object();
      json_t *supported = json_array();
      json_array_append_new(supported, json_string(MCP_PROTOCOL_VERSION));
      json_array_append_new(supported, json_string(MCP_LEGACY_PROTOCOL_VERSION));
      json_object_set_new(data, "supported", supported);
      json_object_set_new(data, "requested", json_string(headerVersion));
      return SendError(context, request.id, MCP_ERROR_UNSUPPORTED_VERSION, "Unsupported protocol version", 400, data);
   }

   const char *metaVersion = json_object_get_string_utf8(meta, "io.modelcontextprotocol/protocolVersion", nullptr);
   if ((metaVersion == nullptr) || !json_is_object(json_object_get(meta, "io.modelcontextprotocol/clientCapabilities")))
      return SendError(context, request.id, JSON_RPC_INVALID_PARAMS, "Missing required _meta field (protocolVersion or clientCapabilities)", 400);

   if (strcmp(metaVersion, headerVersion))
      return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Header mismatch: MCP-Protocol-Version header does not match protocol version in request metadata", 400);

   const char *headerMethod = context->getRequestHeader("Mcp-Method");
   if (headerMethod == nullptr)
      return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Missing required Mcp-Method header", 400);
   if (strcmp(headerMethod, request.method))
      return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Header mismatch: Mcp-Method header does not match request method", 400);

   const char *nameField = !strcmp(request.method, "tools/call") ? "name" : (!strcmp(request.method, "resources/read") ? "uri" : nullptr);
   if (nameField != nullptr)
   {
      const char *headerName = context->getRequestHeader("Mcp-Name");
      if (headerName == nullptr)
         return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Missing required Mcp-Name header", 400);
      std::string name;
      if (!DecodeHeaderValue(headerName, &name))
         return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Malformed Mcp-Name header", 400);
      if (name != json_object_get_string_utf8(request.params, nameField, ""))
         return SendError(context, request.id, MCP_ERROR_HEADER_MISMATCH, "Header mismatch: Mcp-Name header does not match request body", 400);
   }

   return 0;
}

/**
 * Handler for MCP requests (POST /mcp). Implements streamable HTTP transport without sessions: one JSON-RPC 2.0 message
 * per POST, single application/json response. Requests with per-request protocol metadata are served under protocol
 * revision 2026-07-28; "initialize" and requests without metadata are served under legacy revision 2025-06-18.
 */
int H_MCPRequest(Context *context)
{
   if (!IsOriginAllowed(context))
   {
      nxlog_debug_tag(DEBUG_TAG_MCP, 4, L"Request rejected: origin \"%hs\" is not allowed", context->getRequestHeader("Origin"));
      return SendError(context, nullptr, JSON_RPC_INVALID_REQUEST, "Origin not allowed", 403);
   }

   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
      return 403;

   json_t *document = context->getRequestDocument();
   if (document == nullptr)
      return SendError(context, nullptr, JSON_RPC_PARSE_ERROR, "Parse error", 400);

   if (json_is_array(document))
      return SendError(context, nullptr, JSON_RPC_INVALID_REQUEST, "JSON-RPC batch requests are not supported", 400);

   if (!json_is_object(document) || strcmp(json_object_get_string_utf8(document, "jsonrpc", ""), "2.0"))
      return SendError(context, nullptr, JSON_RPC_INVALID_REQUEST, "Invalid request", 400);

   MCPRequest request;
   request.context = context;
   request.method = json_object_get_string_utf8(document, "method", "");
   if (*request.method == 0)
   {
      // Message without a method can only be a client-sent JSON-RPC response; accept and ignore it
      if ((json_object_get(document, "result") != nullptr) || (json_object_get(document, "error") != nullptr))
         return 202;
      return SendError(context, nullptr, JSON_RPC_INVALID_REQUEST, "Invalid request", 400);
   }

   nxlog_debug_tag(DEBUG_TAG_MCP, 6, L"Request method \"%hs\" (user ID %u)", request.method, context->getUserId());

   request.id = json_object_get(document, "id");
   if ((request.id == nullptr) || !strncmp(request.method, "notifications/", 14))
      return 202;    // Notification - accepted, no response body

   request.params = json_object_get(document, "params");
   if (!strcmp(request.method, "initialize"))
   {
      request.modern = false;
      return MethodInitialize(request);
   }

   // Legacy clients send negotiated version in MCP-Protocol-Version header (or no header at all before 2025-06-18)
   const char *headerVersion = context->getRequestHeader("MCP-Protocol-Version");
   json_t *meta = json_object_get(request.params, "_meta");
   request.modern = (json_object_get(meta, "io.modelcontextprotocol/protocolVersion") != nullptr) ||
      ((headerVersion != nullptr) && strcmp(headerVersion, MCP_LEGACY_PROTOCOL_VERSION) && strcmp(headerVersion, "2025-03-26"));
   if (request.modern)
   {
      int rc = ValidateRequest(request, headerVersion, meta);
      if (rc != 0)
         return rc;
   }

   if (!strcmp(request.method, "tools/list"))
      return MethodToolsList(request);
   if (!strcmp(request.method, "tools/call"))
      return MethodToolsCall(request);
   if (!strcmp(request.method, "resources/list"))
      return MethodResourcesList(request);
   if (!strcmp(request.method, "resources/read"))
      return MethodResourcesRead(request);
   if (!strcmp(request.method, "resources/templates/list"))
      return MethodResourceTemplatesList(request);

   if (request.modern)
   {
      if (!strcmp(request.method, "server/discover"))
         return MethodDiscover(request);
      if (!strcmp(request.method, "skills/list"))
         return MethodSkillsList(request);
      if (!strcmp(request.method, "skills/get"))
         return MethodSkillsGet(request);
      return SendError(context, request.id, JSON_RPC_METHOD_NOT_FOUND, "Method not found", 404);
   }

   if (!strcmp(request.method, "ping"))
      return SendResult(request, json_object(), false);
   return SendError(request, JSON_RPC_METHOD_NOT_FOUND, "Method not found");
}
