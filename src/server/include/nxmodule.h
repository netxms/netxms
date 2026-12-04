/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: nxmodule.h
**
**/

#ifndef _nxmodule_h_
#define _nxmodule_h_

/**
 * Module metadata
 */
struct NXMODULE_METADATA
{
   uint32_t size;   // structure size in bytes
   uint32_t unicode;  // unicode flag
   char tagBegin[16];
   char name[MAX_OBJECT_NAME];
   char vendor[128];
   char coreVersion[16];
   char coreBuildTag[32];
   char moduleVersion[16];
   char moduleBuildTag[32];
   char compiler[256];
   char tagEnd[16];
};

#ifndef MODULE_NXDBMGR_EXTENSION

#include <nxdbapi.h>
#include "server_console.h"

/**
 * Forward declaration of server classes
 */
class ClientSession;
class GenericClientSession;
class MobileDeviceSession;
class DataCollectionTarget;
class Node;
class Event;
class Alarm;
class NetObj;
class PollerInfo;
class NXSL_Environment;
class NXSL_VM;
class PredictionEngine;
struct NXCORE_LOG;

/**
 * Session ID
 */
typedef int session_id_t;

/**
 * Command handler return codes
 */
#define NXMOD_COMMAND_IGNORED          -1
#define NXMOD_COMMAND_PROCESSED        0
#define NXMOD_COMMAND_ACCEPTED_ASYNC   1

/**
 * Module-specific object data
 */
class NXCORE_EXPORTABLE ModuleData
{
public:
   ModuleData();
   virtual ~ModuleData();

   virtual void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   virtual json_t *toJson() const;

   virtual bool saveToDatabase(DB_HANDLE hdb, uint32_t objectId);
   virtual bool saveRuntimeData(DB_HANDLE hdb, uint32_t objectId);
   virtual bool deleteFromDatabase(DB_HANDLE hdb, uint32_t objectId);
};

struct AssessmentFinding;
struct FindingDetails;
enum class FindingState;
struct DeviceBackupInterface;
struct ResponsibleUser;
struct WirelessControllerBridge;
struct CloudConnectorInterface;
struct TrafficConnectorInterface;

/**
 * Module registration structure.
 *
 * Lifecycle in cluster mode (docs/design/HA_Design.md section 5): pfInitialize,
 * pfLoadObjects, pfLinkObjects and pfPostObjectLoad run during passive
 * bring-up on every cluster node, including a standby that may never become
 * active. They may read the database and build in-memory state, but must not
 * write to the database, start threads that write or send anything, open
 * listeners, generate events, or contact agents and external systems. All
 * such role-sensitive work belongs in pfServerStarted, which runs only on the
 * active node after it has won the cluster lease. Standalone servers call
 * the same hooks in the same order, so a module written to this rule needs
 * no cluster-specific code.
 */
typedef struct
{
   uint32_t dwSize;           // Size of structure in bytes
   wchar_t name[MAX_OBJECT_NAME];
   bool (*pfInitialize)(Config *config);
   void (*pfServerStarted)();
	void (*pfShutdown)();
	void (*pfLoadObjects)();
	void (*pfLinkObjects)();
   int (*pfClientCommandHandler)(uint32_t command, NXCPMessage *request, ClientSession *session);
   int (*pfMobileDeviceCommandHandler)(uint32_t dwCommand, const NXCPMessage& request, MobileDeviceSession *pSession);
   bool (*pfTrapHandler)(SNMP_PDU *pdu, const shared_ptr<Node>& node);
   void (*pfEventHandler)(Event *event);
   void (*pfAlarmChangeHook)(uint32_t changeCode, const Alarm *alarm);
	void (*pfStatusPollHook)(Node *node, PollerInfo *poller);
	bool (*pfConfPollHook)(Node *node, PollerInfo *poller);
	void (*pfTopologyPollHook)(Node *node, PollerInfo *poller);
	int (*pfCalculateObjectStatus)(NetObj *object);
   DataCollectionError (*pfGetInternalMetric)(DataCollectionTarget *object, const TCHAR *metric, TCHAR *value, size_t size);
   DataCollectionError (*pfGetInternalList)(DataCollectionTarget *object, const TCHAR *metric, StringList **value);
   DataCollectionError (*pfGetInternalTable)(DataCollectionTarget *object, const TCHAR *metric, shared_ptr<Table> *value);
   bool (*pfNetObjInsert)(const shared_ptr<NetObj>& object);
	bool (*pfNetObjDelete)(const NetObj& object);
	void (*pfPostObjectCreate)(const shared_ptr<NetObj>& object);
	void (*pfPostObjectLoad)(const shared_ptr<NetObj>& object);
	void (*pfPreObjectDelete)(NetObj *object);
	shared_ptr<NetObj> (*pfCreateObject)(int objectClass, const TCHAR *name, const shared_ptr<NetObj>& parent, const NXCPMessage& request);
	bool (*pfIsValidParentClass)(int childClass, int parentClass);
	bool (*pfGetObjectAttribute)(const NetObj& object, const TCHAR *name, TCHAR **value, bool *isAllocated);
	bool (*pfAcceptNewNode)(const InetAddress& addr, uint32_t zoneId, const MacAddress& macAddr);
	uint32_t (*pfValidateObjectCreation)(int objectClass, const TCHAR *name, const InetAddress& ipAddr, uint32_t zoneId, const NXCPMessage& request);
   uint32_t (*pfAdditionalLoginCheck)(uint32_t userId, const NXCPMessage& request);
   void (*pfOnNodeMgmtStatusChange)(const shared_ptr<Node>& node, bool isManaged);
   void (*pfOnResponsibleUserListChange)(NetObj *object, const StructArray<ResponsibleUser> *oldList, const StructArray<ResponsibleUser> *newList, GenericClientSession *session);
   void (*pfClientSessionClose)(GenericClientSession *session);
   void (*pfNXSLServerEnvConfig)(NXSL_Environment *env);
   void (*pfNXSLServerVMConfig)(NXSL_VM *vm);
   void (*pfOnConnectToAgent)(const shared_ptr<Node>& node, const shared_ptr<AgentConnection>& conn);
   bool (*pfOnAgentMessage)(NXCPMessage *msg, uint32_t nodeId);
   void (*pfHousekeeperHook)();
   bool (*pfProcessServerConsoleCommand)(const TCHAR *command, ServerConsole *console);
   void (*pfProcessAuditRecord)(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
            session_id_t sessionId, uint32_t objectId, const TCHAR *oldValue, const TCHAR *newValue, char valueType, const TCHAR *text);
   WirelessControllerBridge *(*pfGetWLCBridgeInterface)(const wchar_t *bridgeName);
   FindingState (*pfAdjustFindingState)(const AssessmentFinding& finding, FindingState state);   // Returns effective state of assessment finding, given state computed so far
   void (*pfGetObjectFindings)(uint32_t objectId, ObjectArray<FindingDetails> *findings);   // Adds assessment findings of the object kept by the module
   void (*pfOnCustomAttributeChange)(const NetObj& object, const wchar_t *name);   // Custom attribute of the object was set, changed or deleted
   void (*pfOnObjectRelationChange)(const NetObj& parent, const NetObj& child, bool linked);   // Child object was linked to or unlinked from parent
   void (*pfOnObjectChange)(const NetObj& object, bool accessChange);   // Object was modified, deleted or published, or effective access rights to it could change; called on every change (often with object locks held), so it must only queue work
   DeviceBackupInterface *deviceBackupInterface;
   CloudConnectorInterface *cloudConnector;
   TrafficConnectorInterface *trafficConnector;
   NXCORE_LOG *logs;
   HMODULE hModule;
   NXMODULE_METADATA *metadata;
} NXMODULE;

#ifdef UNICODE
#define METADATA_UNICODE   1
#else
#define METADATA_UNICODE   0
#endif

/**
 * Define module metadata
 */
#define DEFINE_MODULE_METADATA(name,vendor,version,tag) \
extern "C" __EXPORT NXMODULE_METADATA NXM_metadata; \
__EXPORT NXMODULE_METADATA NXM_metadata = \
{ sizeof(struct NXMODULE_METADATA), METADATA_UNICODE, \
   "$$$NXMINFO>$$$", \
   name, vendor, \
   NETXMS_VERSION_STRING_A, NETXMS_BUILD_TAG_A, \
   version, tag, \
   CPP_COMPILER_VERSION, \
   "$$$NXMINFO<$$$" \
};

/**
 * Enumerate all modules where given entry point available
 */
#define ENUMERATE_MODULES(e) if (!(g_flags & AF_SHUTDOWN)) \
   for(int __i = 0; __i < g_moduleList.size(); __i++) \
      if (g_moduleList.get(__i)-> e != nullptr)

/**
 * Reference to current module in ENUMERATE_MODULES
 */
#define CURRENT_MODULE (*g_moduleList.get(__i))

/**
 * Call module entry point for all loaded modules
 */
#define CALL_ALL_MODULES(e, p) if (!(g_flags & AF_SHUTDOWN)) { \
   for(int __i = 0; __i < g_moduleList.size(); __i++) { \
      if (g_moduleList.get(__i)-> e != nullptr) { g_moduleList.get(__i)-> e p; } \
   } \
}

/**
 * Functions
 */
bool LoadNetXMSModules();

/**
 * Global variables
 */
extern StructArray<NXMODULE> g_moduleList;

#endif   /* MODULE_NXDBMGR_EXTENSION */

#endif   /* _nxmodule_h_ */
