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
** File: main.cpp
**
**/

#include "assess.h"
#include <netxms-version.h>

/**
 * Module metadata
 */
DEFINE_MODULE_METADATA("ASSESS", "Raden Solutions", NETXMS_VERSION_STRING_A, NETXMS_BUILD_TAG_A)

/**
 * Console command "assess evaluate <object> <condition>": evaluate condition given as JSON against an object
 */
static void EvaluateConditionCommand(ServerConsole *console, const wchar_t *arg)
{
   wchar_t buffer[256];
   const wchar_t *definition = ExtractWord(arg, buffer);
   shared_ptr<NetObj> object = FindObjectById(wcstoul(buffer, nullptr, 0));
   if (object == nullptr)
   {
      console->print(L"Invalid object ID\n");
      return;
   }

   char *utf8definition = UTF8StringFromWideString(definition);
   json_error_t jsonError;
   json_t *json = json_loads(utf8definition, 0, &jsonError);
   MemFree(utf8definition);
   if (json == nullptr)
   {
      console->printf(L"Cannot parse condition (%hs)\n", jsonError.text);
      return;
   }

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
 * Process server console command
 */
static bool ProcessModuleConsoleCommand(const wchar_t *command, ServerConsole *console)
{
   wchar_t buffer[256];
   const wchar_t *arg = ExtractWord(command, buffer);
   if (!IsCommand(L"ASSESS", buffer, 6))
      return false;

   arg = ExtractWord(arg, buffer);
   if (IsCommand(L"EVALUATE", buffer, 2))
      EvaluateConditionCommand(console, arg);
   else
      console->print(L"Invalid ASSESS module command\n");
   return true;
}

/**
 * Initialize module
 */
static bool InitModule(Config *config)
{
   RegisterComponent(ASSESSMENT_COMPONENT);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 2, L"Assessment module initialized");
   return true;
}

/**
 * Module entry point
 */
extern "C" bool __EXPORT NXM_Register(NXMODULE *module, Config *config)
{
   module->dwSize = sizeof(NXMODULE);
   wcscpy(module->name, L"ASSESS");
   module->pfInitialize = InitModule;
   module->pfProcessServerConsoleCommand = ProcessModuleConsoleCommand;
   return true;
}

#ifdef _WIN32

/**
 * DLL Entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
   if (dwReason == DLL_PROCESS_ATTACH)
      DisableThreadLibraryCalls(hInstance);
   return TRUE;
}

#endif
