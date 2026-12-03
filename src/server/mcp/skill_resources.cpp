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
** File: skill_resources.cpp
**
**/

#include "mcp.h"

/**
 * Maximum length of skill description allowed by Agent Skills specification
 */
#define MAX_SKILL_DESCRIPTION_LENGTH   1024

/**
 * Check if given name is valid skill name according to Agent Skills specification: 1 to 64 characters,
 * lowercase letters, digits and hyphens, no leading, trailing, or consecutive hyphens.
 * Same rule is applied to names of reference documents.
 */
static bool IsValidSkillName(const char *name)
{
   size_t len = strlen(name);
   if ((len == 0) || (len > 64) || (name[0] == '-') || (name[len - 1] == '-'))
      return false;
   for(const char *p = name; *p != 0; p++)
   {
      if (!(((*p >= 'a') && (*p <= 'z')) || ((*p >= '0') && (*p <= '9')) || (*p == '-')))
         return false;
      if ((*p == '-') && (p[1] == '-'))
         return false;
   }
   return true;
}

/**
 * Build SKILL.md content: YAML frontmatter, skill prompt, and generated list of reference documents.
 * Description is written as YAML double-quoted scalar, which accepts JSON string escapes.
 */
static std::string BuildSkillDocument(const AISkill& skill, const std::vector<MCPSkillFile>& references)
{
   std::string content("---\nname: ");
   content.append(skill.name);
   content.append("\ndescription: ");
   json_t *description = json_string(skill.description.c_str());
   char *quoted = json_dumps(description, JSON_ENCODE_ANY);
   json_decref(description);
   content.append(quoted);
   MemFree(quoted);
   content.append("\n---\n\n");

   content.append(skill.prompt);
   if (!references.empty())
   {
      if (content.back() != '\n')
         content.append("\n");
      content.append("\n## Reference Documents\n\nThis skill has reference documents with further details. Read them when you need them:\n");
      for(const MCPSkillFile& r : references)
      {
         const char *path = r.uri.c_str() + skill.name.length() + 9;  // skip "skill://<name>/"
         content.append("- [").append(path).append("](").append(path).append(") - ").append(r.description).append("\n");
      }
   }
   return content;
}

/**
 * Get skills served over MCP, sorted by name. Skills named <skill>:<document> are served as reference documents
 * of their parent skill at skill://<skill>/references/<document>.md.
 */
std::vector<MCPSkill> GetMCPSkills()
{
   std::vector<shared_ptr<AISkill>> registeredSkills = GetEnabledAISkills();

   std::vector<MCPSkill> skills;
   for(const shared_ptr<AISkill>& s : registeredSkills)
   {
      if (s->name.find(':') != std::string::npos)
         continue;

      if (!IsValidSkillName(s->name.c_str()) || s->description.empty() || (s->description.length() > MAX_SKILL_DESCRIPTION_LENGTH))
      {
         nxlog_debug_tag(DEBUG_TAG_MCP, 4, L"AI skill \"%hs\" is not served over MCP (name or description does not conform to Agent Skills specification)", s->name.c_str());
         continue;
      }

      std::vector<MCPSkillFile> references;
      std::string prefix = s->name + ":";
      for(const shared_ptr<AISkill>& r : registeredSkills)
      {
         if (r->name.compare(0, prefix.length(), prefix))
            continue;

         const char *documentName = r->name.c_str() + prefix.length();
         if (!IsValidSkillName(documentName))
         {
            nxlog_debug_tag(DEBUG_TAG_MCP, 4, L"Reference document \"%hs\" is not served over MCP (invalid document name)", r->name.c_str());
            continue;
         }

         MCPSkillFile file;
         file.uri = std::string("skill://").append(s->name).append("/references/").append(documentName).append(".md");
         file.name = r->name;
         file.description = r->description;
         file.content = r->prompt;
         references.push_back(std::move(file));
      }

      MCPSkill skill;
      skill.name = s->name;
      skill.description = s->description;

      MCPSkillFile document;
      document.uri = std::string("skill://").append(s->name).append("/SKILL.md");
      document.name = s->name;
      document.description = s->description;
      document.content = BuildSkillDocument(*s, references);
      skill.files.push_back(std::move(document));
      for(MCPSkillFile& r : references)
         skill.files.push_back(std::move(r));

      skills.push_back(std::move(skill));
   }
   return skills;
}

/**
 * Create skill descriptor for skills/list and skills/get responses
 */
json_t *CreateSkillDescriptor(const MCPSkill& skill)
{
   json_t *descriptor = json_object();
   json_object_set_new(descriptor, "uri", json_string(skill.files[0].uri.c_str()));

   json_t *frontmatter = json_object();
   json_object_set_new(frontmatter, "name", json_string(skill.name.c_str()));
   json_object_set_new(frontmatter, "description", json_string(skill.description.c_str()));
   json_object_set_new(descriptor, "frontmatter", frontmatter);

   json_t *resources = json_array();
   for(const MCPSkillFile& file : skill.files)
   {
      BYTE hash[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(file.content.data(), file.content.length(), hash);
      char digest[8 + SHA256_DIGEST_SIZE * 2];
      memcpy(digest, "sha256:", 7);
      static const char hexDigits[] = "0123456789abcdef";
      for(int i = 0; i < SHA256_DIGEST_SIZE; i++)
      {
         digest[7 + i * 2] = hexDigits[hash[i] >> 4];
         digest[8 + i * 2] = hexDigits[hash[i] & 0x0F];
      }
      digest[7 + SHA256_DIGEST_SIZE * 2] = 0;

      json_t *resource = json_object();
      json_object_set_new(resource, "uri", json_string(file.uri.c_str()));
      json_object_set_new(resource, "digest", json_string(digest));
      json_object_set_new(resource, "size", json_integer(static_cast<json_int_t>(file.content.length())));
      json_array_append_new(resources, resource);
   }
   json_object_set_new(descriptor, "resources", resources);
   return descriptor;
}

/**
 * Build server instructions: purpose of the server, skill catalogue (for clients without Skills extension),
 * and general guidance shared with the AI assistant
 */
std::string BuildServerInstructions(const std::vector<MCPSkill>& skills)
{
   std::string instructions(
      "NetXMS is a network and infrastructure monitoring system. Tools of this server query and change the NetXMS server "
      "and the objects it monitors (nodes, interfaces, alarms, events, data collection items, and others). "
      "Each call runs with the access rights of the authenticated NetXMS user.\n\n");

   if (!skills.empty())
   {
      instructions.append(
         "SKILLS:\n"
         "Guidance for specific areas is provided as skills - markdown documents served as resources. Before working on a task "
         "in one of the areas below, read the skill's SKILL.md resource, and read the reference documents it lists when you need "
         "their details. Skills mention other skills by name.\n");
      for(const MCPSkill& skill : skills)
      {
         instructions.append("- ").append(skill.name).append(" (").append(skill.files[0].uri).append("): ").append(skill.description).append("\n");
      }
      instructions.append("\n");
   }

   instructions.append(
      "CONFIRMATIONS:\n"
      "When a skill asks to get the operator's sign-off before an action, ask the user and wait for confirmation before calling the tool.\n\n");

   instructions.append(GetAIAssistantGuidance());
   return instructions;
}
