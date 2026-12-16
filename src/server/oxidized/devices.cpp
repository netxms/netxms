/*
** NetXMS Oxidized integration module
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
** File: devices.cpp
**/

#include "oxidized.h"
#include <nms_objects.h>

/**
 * Reload worker state
 */
static Mutex s_reloadMutex;
static bool s_reloadNeeded = false;
static bool s_reloadWorkerActive = false;

/**
 * Reload worker. Only one instance is running or scheduled at a time.
 */
static void ReloadWorker()
{
   s_reloadMutex.lock();
   while(s_reloadNeeded && !IsShutdownInProgress())
   {
      s_reloadNeeded = false;
      s_reloadMutex.unlock();

      json_t *response = OxidizedApiRequest("reload.json");
      if (response != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, L"Oxidized node list reload triggered");
         json_decref(response);
         InvalidateNodeCache();
         s_reloadMutex.lock();
         continue;
      }

      s_reloadMutex.lock();
      s_reloadNeeded = true;
      if (IsShutdownInProgress())
         break;

      nxlog_debug_tag(DEBUG_TAG, 4, L"Failed to trigger Oxidized node list reload, will retry in 60 seconds");
      ThreadPoolScheduleRelative(g_mainThreadPool, 60000, ReloadWorker);
      s_reloadMutex.unlock();
      return;
   }
   s_reloadWorkerActive = false;
   s_reloadMutex.unlock();
}

/**
 * Request Oxidized to reload its node list from the HTTP source. Does not wait for the reload.
 */
void RequestOxidizedNodeListReload()
{
   LockGuard lockGuard(s_reloadMutex);
   s_reloadNeeded = true;
   if (!s_reloadWorkerActive)
   {
      s_reloadWorkerActive = true;
      ThreadPoolExecute(g_mainThreadPool, ReloadWorker);
   }
}

/**
 * Check if device is registered in Oxidized
 */
bool OxidizedIsDeviceRegistered(const Node& node)
{
   return !node.getCustomAttribute(L"$oxidized.model").isEmpty();
}

/**
 * Read Oxidized group from custom attribute oxidized.group (empty means no group). Returns false and reports
 * the problem in node's poller output if the value is not a valid group name.
 */
static bool GetConfiguredGroup(Node *node, SharedString *group)
{
   SharedString value = node->getCustomAttribute(L"oxidized.group");
   const wchar_t *s = value.cstr();
   bool valid = (wcslen(s) <= 127) && wcscmp(s, L".") && wcscmp(s, L"..");
   for(const wchar_t *p = s; valid && (*p != 0); p++)
   {
      wchar_t ch = *p;
      valid = ((ch >= L'a') && (ch <= L'z')) || ((ch >= L'A') && (ch <= L'Z')) || ((ch >= L'0') && (ch <= L'9')) ||
         (ch == L'.') || (ch == L'_') || (ch == L'-');
   }
   if (valid)
   {
      // Git refuses ".git" as a path component in any case, also with trailing dots (single_repo stores group/name)
      size_t len = wcslen(s);
      while ((len > 0) && (s[len - 1] == L'.'))
         len--;
      valid = (len != 4) || wcsnicmp(s, L".git", 4);
   }
   if (!valid)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"GetConfiguredGroup(%s [%u]): invalid Oxidized group \"%s\"", node->getName(), node->getId(), s);
      node->sendPollerMsg(PollOutputLevel::WARNING,
         L"Invalid Oxidized group in custom attribute oxidized.group (expected 1 to 127 characters A-Z, a-z, 0-9, \".\", \"_\", \"-\", but not \".\", \"..\" or \".git\")");
      return false;
   }
   *group = value;
   return true;
}

/**
 * Update $oxidized.group and $oxidized.model where they differ from given values and request Oxidized reload
 * if anything changed. Group is written first because non-empty $oxidized.model makes the node visible to Oxidized.
 */
static void PublishRegistration(Node *node, const wchar_t *model, const wchar_t *group)
{
   bool changed = false;

   if (wcscmp(node->getCustomAttribute(L"$oxidized.group").cstr(), group))
   {
      if (group[0] != 0)
         node->setCustomAttribute(L"$oxidized.group", group, StateChange::IGNORE);
      else
         node->deleteCustomAttribute(L"$oxidized.group");
      nxlog_debug_tag(DEBUG_TAG, 4, L"PublishRegistration(%s [%u]): group set to \"%s\"", node->getName(), node->getId(), group);
      changed = true;
   }

   if (wcscmp(node->getCustomAttribute(L"$oxidized.model").cstr(), model))
   {
      node->setCustomAttribute(L"$oxidized.model", model, StateChange::IGNORE);
      changed = true;
   }

   if (changed)
      RequestOxidizedNodeListReload();
}

/**
 * Validate device registration
 */
DeviceBackupApiStatus OxidizedValidateDeviceRegistration(Node *node)
{
   SharedString model = node->getCustomAttribute(L"$oxidized.model");
   if (model.isEmpty())
      return DeviceBackupApiStatus::DEVICE_NOT_REGISTERED;

   json_t *nodeList = GetCachedNodeList();
   if (nodeList == nullptr)
      return DeviceBackupApiStatus::EXTERNAL_API_ERROR;

   char nodeIdText[16];
   snprintf(nodeIdText, sizeof(nodeIdText), "%u", node->getId());

   json_t *oxidizedNode = FindOxidizedNodeByName(nodeList, nodeIdText);
   if (oxidizedNode == nullptr)
   {
      json_decref(nodeList);
      nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedValidateDeviceRegistration(%s [%u]): device not found in Oxidized, clearing registration",
         node->getName(), node->getId());
      node->deleteCustomAttribute(L"$oxidized.model");
      node->deleteCustomAttribute(L"$oxidized.group");
      return DeviceBackupApiStatus::DEVICE_NOT_REGISTERED;
   }

   // Keep current model if it cannot be resolved anymore
   WCHAR wmodel[64];
   const wchar_t *publishedModel = model.cstr();
   std::string resolvedModel = ResolveOxidizedModel(node);
   if (!resolvedModel.empty())
   {
      utf8_to_wchar(resolvedModel.c_str(), -1, wmodel, 64);
      if (wcscmp(model.cstr(), wmodel))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"OxidizedValidateDeviceRegistration(%s [%u]): updated model to %hs (driver: %s, vendor: %s)",
            node->getName(), node->getId(), resolvedModel.c_str(), node->getDriverName(), node->getVendor().cstr());
      }
      publishedModel = wmodel;
   }

   SharedString group;
   if (!GetConfiguredGroup(node, &group))
      group = node->getCustomAttribute(L"$oxidized.group");

   PublishRegistration(node, publishedModel, group);

   json_decref(nodeList);
   nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedValidateDeviceRegistration(%s [%u]): device found in Oxidized", node->getName(), node->getId());
   return DeviceBackupApiStatus::SUCCESS;
}

/**
 * Register device in Oxidized
 */
DeviceBackupApiStatus OxidizedRegisterDevice(Node *node)
{
   std::string model = ResolveOxidizedModel(node);
   if (model.empty())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"OxidizedRegisterDevice(%s [%u]): cannot register - no model mapping for driver \"%s\", vendor \"%s\", and no DefaultModel configured",
         node->getName(), node->getId(), node->getDriverName(), node->getVendor().cstr());
      return DeviceBackupApiStatus::EXTERNAL_API_ERROR;
   }

   SharedString group;
   if (!GetConfiguredGroup(node, &group))
      return DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED;

   WCHAR wmodel[64];
   utf8_to_wchar(model.c_str(), -1, wmodel, 64);
   PublishRegistration(node, wmodel, group);

   nxlog_debug_tag(DEBUG_TAG, 4, L"OxidizedRegisterDevice(%s [%u]): registered with model %hs, group \"%s\" (driver: %s, vendor: %s)",
      node->getName(), node->getId(), model.c_str(), group.cstr(), node->getDriverName(), node->getVendor().cstr());
   return DeviceBackupApiStatus::SUCCESS;
}

/**
 * Delete device from Oxidized
 */
DeviceBackupApiStatus OxidizedDeleteDevice(Node *node)
{
   if (node->getCustomAttribute(L"$oxidized.model").isEmpty())
      return DeviceBackupApiStatus::DEVICE_NOT_REGISTERED;

   node->deleteCustomAttribute(L"$oxidized.model");
   node->deleteCustomAttribute(L"$oxidized.group");

   nxlog_debug_tag(DEBUG_TAG, 5, L"OxidizedDeleteDevice(%s [%u]): device unregistered", node->getName(), node->getId());

   RequestOxidizedNodeListReload();
   return DeviceBackupApiStatus::SUCCESS;
}

/**
 * WebAPI handler: GET /oxidized/nodes
 * Returns JSON array of registered nodes for Oxidized HTTP source, including SSH credentials of each node.
 * Requires system access right "External tool integration account".
 */
int H_OxidizedNodes(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_EXTERNAL_INTEGRATION))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"H_OxidizedNodes: access denied for user %s [%u]", context->getLoginName(), context->getUserId());
      return 403;
   }

   json_t *nodes = json_array();

   g_idxNodeById.forEach([nodes](NetObj *obj) -> EnumerationCallbackResult {
      Node *node = static_cast<Node*>(obj);
      SharedString model = node->getCustomAttribute(L"$oxidized.model");
      if (!model.isEmpty())
      {
         json_t *entry = json_object();

         char nodeId[16];
         snprintf(nodeId, sizeof(nodeId), "%u", node->getId());
         json_object_set_new(entry, "name", json_string(nodeId));

         char ip[64];
         node->getPrimaryIpAddress().toStringA(ip);
         json_object_set_new(entry, "ip", json_string(ip));

         char modelUtf8[64];
         wchar_to_utf8(model.cstr(), -1, modelUtf8, sizeof(modelUtf8));
         json_object_set_new(entry, "model", json_string(modelUtf8));

         SharedString group = node->getCustomAttribute(L"$oxidized.group");
         if (!group.isEmpty())
         {
            char groupUtf8[128];
            wchar_to_utf8(group.cstr(), -1, groupUtf8, sizeof(groupUtf8));
            json_object_set_new(entry, "group", json_string(groupUtf8));
         }

         SharedString sshLogin = node->getSshLogin();
         if (!sshLogin.isEmpty())
         {
            char loginUtf8[128];
            wchar_to_utf8(sshLogin.cstr(), -1, loginUtf8, sizeof(loginUtf8));
            json_object_set_new(entry, "username", json_string(loginUtf8));
         }

         SharedString sshPassword = node->getSshPassword();
         if (!sshPassword.isEmpty())
         {
            char passwordUtf8[128];
            wchar_to_utf8(sshPassword.cstr(), -1, passwordUtf8, sizeof(passwordUtf8));
            json_object_set_new(entry, "password", json_string(passwordUtf8));
         }

         json_array_append_new(nodes, entry);
      }
      return _CONTINUE;
   });

   context->setResponseData(nodes);
   json_decref(nodes);
   return 200;
}
