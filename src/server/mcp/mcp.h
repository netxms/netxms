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
** File: mcp.h
**
**/

#ifndef _mcp_h_
#define _mcp_h_

#include <nms_core.h>
#include <netxms-webapi.h>
#include <nxai.h>

#define DEBUG_TAG_MCP L"mcp"

/**
 * MCP protocol revision served statelessly with per-request metadata
 */
#define MCP_PROTOCOL_VERSION "2026-07-28"

/**
 * Legacy MCP protocol revision served after "initialize" handshake
 */
#define MCP_LEGACY_PROTOCOL_VERSION "2025-06-18"

/**
 * Skills extension identifier
 */
#define MCP_SKILLS_EXTENSION "io.modelcontextprotocol/skills"

/**
 * File of a skill served as MCP resource
 */
struct MCPSkillFile
{
   std::string uri;
   std::string name;
   std::string description;
   std::string content;
};

/**
 * Skill served over MCP. First file is always SKILL.md.
 */
struct MCPSkill
{
   std::string name;
   std::string description;
   std::vector<MCPSkillFile> files;
};

std::vector<MCPSkill> GetMCPSkills();
json_t *CreateSkillDescriptor(const MCPSkill& skill);
std::string BuildServerInstructions(const std::vector<MCPSkill>& skills);

int H_MCPRequest(Context *context);

#endif
