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
 * Initialize module
 */
static bool InitModule(Config *config)
{
   LoadPolicies();
   InitFindings();
   RegisterComponent(ASSESSMENT_COMPONENT);
   RegisterWebAPIRoutes();
   RegisterAITools();
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 2, L"Assessment module initialized");
   return true;
}

/**
 * Server start hook. Advisory data is loaded here and not on module initialization: on a standby server of
 * a cluster it would only take memory and be out of date by the time the server becomes active.
 */
static void OnServerStart()
{
   LoadAdvisoryData();
   StartEvaluation();
}

/**
 * Configuration poll hook: evaluate node if its firmware, device properties or stored configuration were changed
 */
static bool ConfigurationPollHook(Node *node, PollerInfo *poller)
{
   RequestEvaluation(node->getId(), false);
   return false;
}

/**
 * Event handler: evaluate node when change of its configuration is detected
 */
static void EventHandler(Event *event)
{
   if ((event->getCode() == EVENT_RUNNING_CONFIG_CHANGED) || (event->getCode() == EVENT_STARTUP_CONFIG_CHANGED))
      RequestEvaluation(event->getSourceId(), false);
}

/**
 * Custom attribute change hook: attribute can be used by conditions and selections
 */
static void OnCustomAttributeChange(const NetObj& object, const wchar_t *name)
{
   if (object.getObjectClass() == OBJECT_NODE)
      RequestEvaluation(object.getId(), true);
}

/**
 * Object relation change hook: container membership of the child and of all nodes under it was changed
 */
static void OnObjectRelationChange(const NetObj& parent, const NetObj& child, bool linked)
{
   if (child.getObjectClass() == OBJECT_NODE)
   {
      RequestEvaluation(child.getId(), true);
   }
   else if ((child.getObjectClass() == OBJECT_CONTAINER) || (child.getObjectClass() == OBJECT_COLLECTOR))
   {
      SharedObjectArray<Node> nodes(64, 64);
      const_cast<NetObj&>(child).addChildNodesToList(&nodes, 0);
      for(int i = 0; i < nodes.size(); i++)
         RequestEvaluation(nodes.get(i)->getId(), true);
   }
}

/**
 * Object deletion hook
 */
static void OnObjectDelete(NetObj *object)
{
   if (object->getObjectClass() == OBJECT_NODE)
      RequestObjectCleanup(object->getId());
}

/**
 * Get findings of an object for server core (used by NXSL)
 */
static void GetObjectFindingsHook(uint32_t objectId, ObjectArray<FindingDetails> *findings)
{
   LoadObjectFindingDetails(objectId, findings);
}

/**
 * Module entry point
 */
extern "C" bool __EXPORT NXM_Register(NXMODULE *module, Config *config)
{
   module->dwSize = sizeof(NXMODULE);
   wcscpy(module->name, L"ASSESS");
   module->pfInitialize = InitModule;
   module->pfServerStarted = OnServerStart;
   module->pfShutdown = StopEvaluation;
   module->pfConfPollHook = ConfigurationPollHook;
   module->pfEventHandler = EventHandler;
   module->pfOnCustomAttributeChange = OnCustomAttributeChange;
   module->pfOnObjectRelationChange = OnObjectRelationChange;
   module->pfPreObjectDelete = OnObjectDelete;
   module->pfHousekeeperHook = RequestEvaluationOfAllNodes;
   module->pfProcessServerConsoleCommand = ProcessModuleConsoleCommand;
   module->pfClientCommandHandler = ProcessClientCommand;
   module->pfGetObjectFindings = GetObjectFindingsHook;
   module->pfGetInternalTable = GetAssessmentTable;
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
