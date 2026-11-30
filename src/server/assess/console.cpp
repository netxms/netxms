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
** File: console.cpp
**
**/

#include "assess.h"

/**
 * Parse JSON document given as command argument
 */
static json_t *ParseJsonArgument(ServerConsole *console, const wchar_t *text)
{
   char *utf8text = UTF8StringFromWideString(text);
   json_error_t error;
   json_t *json = json_loads(utf8text, 0, &error);
   MemFree(utf8text);
   if (json == nullptr)
      console->printf(L"Cannot parse JSON document (%hs)\n", error.text);
   return json;
}

/**
 * Print result of operation on policy or assignment
 */
static void PrintOperationResult(ServerConsole *console, PolicyOperationResult result, const StringBuffer& error)
{
   switch(result)
   {
      case PolicyOperationResult::SUCCESS:
         console->print(L"Done\n");
         break;
      case PolicyOperationResult::INVALID_DEFINITION:
         console->printf(L"Invalid definition (%s)\n", error.cstr());
         break;
      case PolicyOperationResult::NOT_FOUND:
         console->print(L"Policy or assignment not found\n");
         break;
      default:
         console->print(L"Database failure\n");
         break;
   }
}

/**
 * Console command "assess evaluate <object> <condition>": evaluate condition given as JSON against an object
 */
static void HandleEvaluateCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   const wchar_t *definition = ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectById(wcstoul(buffer, nullptr, 0));
   if (object == nullptr)
   {
      console->print(L"Invalid object ID\n");
      return;
   }

   json_t *json = ParseJsonArgument(console, definition);
   if (json == nullptr)
      return;

   StringBuffer error;
   AssessmentCondition *condition = AssessmentCondition::parse(json, &error);
   json_decref(json);
   if (condition == nullptr)
   {
      console->printf(L"Invalid condition (%s)\n", error.cstr());
      return;
   }

   json_t *evidence = json_array();
   ConditionOutcome outcome = condition->evaluate(ObjectSubject(object), evidence);
   delete condition;

   console->printf(L"Result:   %hs\n", ConditionResultName(outcome.result));
   if (outcome.result == ConditionResult::UNKNOWN)
      console->printf(L"Reason:   %hs\n", AssessmentReasonName(outcome.reason));
   char *text = json_dumps(evidence, JSON_COMPACT);
   console->printf(L"Evidence: %hs\n", text);
   MemFree(text);
   json_decref(evidence);
}

/**
 * Console command "assess policies": list policies and their assignments
 */
static void HandlePoliciesCommand(ServerConsole *console)
{
   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   for(int i = 0; i < policies->size(); i++)
   {
      const Policy *policy = policies->get(i);
      console->printf(L"%s (revision %d, %hs, %s): %s\n", policy->getId(), policy->getDefinition().getRevision(),
         PolicySeverityName(policy->getDefinition().getSeverity()), policy->isEnabled() ? L"enabled" : L"disabled", policy->getDefinition().getTitle());
      for(int j = 0; j < policy->getAssignments().size(); j++)
      {
         const PolicyAssignment *a = policy->getAssignments().get(j);
         char *selection = json_dumps(a->selectionJson, JSON_COMPACT);
         console->printf(L"   assignment [%u] (%s, severity %hs): %hs\n", a->id, a->enabled ? L"enabled" : L"disabled",
            (a->severityOverride != -1) ? PolicySeverityName(a->severityOverride) : "not changed", selection);
         MemFree(selection);
      }
   }
   console->printf(L"%d policies\n", policies->size());
}

/**
 * Console command "assess policy set <definition> | enable <id> | disable <id> | delete <id>"
 */
static void HandlePolicyCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   arg = ExtractWord(arg, buffer);
   StringBuffer error;
   if (IsCommand(L"SET", buffer, 1))
   {
      json_t *json = ParseJsonArgument(console, arg);
      if (json == nullptr)
         return;
      PrintOperationResult(console, UpdatePolicy(json, &error), error);
      json_decref(json);
   }
   else if (IsCommand(L"ENABLE", buffer, 1) || IsCommand(L"DISABLE", buffer, 2))
   {
      bool enable = IsCommand(L"ENABLE", buffer, 1);
      ExtractWord(arg, buffer);
      PrintOperationResult(console, SetPolicyEnabled(buffer, enable), error);
   }
   else if (IsCommand(L"DELETE", buffer, 3))
   {
      ExtractWord(arg, buffer);
      PrintOperationResult(console, DeletePolicy(buffer), error);
   }
   else
   {
      console->print(L"Invalid policy command\n");
   }
}

/**
 * Console command "assess assign <policy> <severity or -> <selection>": create assignment
 */
static void HandleAssignCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t policyId[256], severityName[256];
   arg = ExtractWord(arg, policyId);
   arg = ExtractWord(arg, severityName);

   int severity = -1;
   if (wcscmp(severityName, L"-") != 0)
   {
      char name[32];
      wchar_to_ASCII(severityName, -1, name, sizeof(name));
      name[sizeof(name) - 1] = 0;
      severity = PolicySeverityFromName(name);
      if (severity == -1)
      {
         console->print(L"Invalid severity\n");
         return;
      }
   }

   json_t *json = ParseJsonArgument(console, arg);
   if (json == nullptr)
      return;

   StringBuffer error;
   uint32_t id;
   PolicyOperationResult result = UpdateAssignment(0, policyId, json, severity, true, 0, &id, &error);
   json_decref(json);
   if (result == PolicyOperationResult::SUCCESS)
      console->printf(L"Assignment [%u] created\n", id);
   else
      PrintOperationResult(console, result, error);
}

/**
 * Console command "assess scope <policy>": list nodes in scope of the policy
 */
static void HandleScopeCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t policyId[256];
   ExtractWord(arg, policyId);
   shared_ptr<Policy> policy = FindPolicy(policyId);
   if (policy == nullptr)
   {
      console->print(L"Policy not found\n");
      return;
   }

   int count = 0;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
   {
      int severity;
      if (policy->isInScope(ObjectSubject(nodes->getShared(i)), &severity))
      {
         console->printf(L"%s [%u] severity %hs\n", nodes->get(i)->getName(), nodes->get(i)->getId(), PolicySeverityName(severity));
         count++;
      }
   }
   console->printf(L"%d nodes in scope\n", count);
}

/**
 * Process server console command
 */
bool ProcessModuleConsoleCommand(const wchar_t *command, ServerConsole *console)
{
   wchar_t buffer[256];
   const wchar_t *arg = ExtractWord(command, buffer);
   if (!IsCommand(L"ASSESS", buffer, 6))
      return false;

   arg = ExtractWord(arg, buffer);
   if (IsCommand(L"EVALUATE", buffer, 2))
   {
      HandleEvaluateCommand(console, arg);
   }
   else if (IsCommand(L"POLICIES", buffer, 8))
   {
      HandlePoliciesCommand(console);
   }
   else if (IsCommand(L"POLICY", buffer, 6))
   {
      HandlePolicyCommand(console, arg);
   }
   else if (IsCommand(L"ASSIGN", buffer, 2))
   {
      HandleAssignCommand(console, arg);
   }
   else if (IsCommand(L"UNASSIGN", buffer, 3))
   {
      ExtractWord(arg, buffer);
      PrintOperationResult(console, DeleteAssignment(wcstoul(buffer, nullptr, 0)), StringBuffer());
   }
   else if (IsCommand(L"SCOPE", buffer, 2))
   {
      HandleScopeCommand(console, arg);
   }
   else
   {
      console->print(L"Invalid ASSESS module command\n");
   }
   return true;
}
