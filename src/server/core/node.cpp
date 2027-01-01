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
** File: node.cpp
**
**/

#include "nxcore.h"
#include <nxbacnet.h>
#include <nxcore_agent_tunnel.h>
#include <netxms-regex.h>
#include <entity_mib.h>
#include <ethernet_ip.h>
#include <netxms_maps.h>
#include <asset_management.h>
#include <device-backup.h>
#include <netxms_maps.h>

#define ROUTING_TABLE_CACHE_TIMEOUT  600  // Maximum age of cached routing table that can be returned without reading it from node, in seconds

#define SMCLP_ALLOWED_SYMBOLS L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/-_"

#define DEBUG_TAG_DC_AGENT_CACHE    _T("dc.agent.cache")
#define DEBUG_TAG_DC_SNMP           _T("dc.snmp")
#define DEBUG_TAG_ICMP_POLL         _T("poll.icmp")
#define DEBUG_TAG_NODE_INTERFACES   _T("node.iface")
#define DEBUG_TAG_SNMP_TRAP_FLOOD   _T("snmp.trap.flood")

/**
 * AI provider table (used by getInternalTable)
 */
void GetAIProviderTable(Table *table);

/**
 * Get local management server metric (defined in server_stats.cpp)
 */
DataCollectionError GetLocalManagementServerMetric(const wchar_t *name, wchar_t *buffer, size_t size);

/**
 * Unbind agent tunnel from node
 */
uint32_t UnbindAgentTunnel(uint32_t nodeId, uint32_t userId);

/**
 * Software package management functions
 */
int PackageNameVersionComparator(const SoftwarePackage **p1, const SoftwarePackage **p2);
ObjectArray<SoftwarePackage> *CalculatePackageChanges(ObjectArray<SoftwarePackage> *oldSet, ObjectArray<SoftwarePackage> *newSet);

/**
 * Hardware inventory management functions
 */
int HardwareComponentComparator(const HardwareComponent **c1, const HardwareComponent **c2);
ObjectArray<HardwareComponent> *CalculateHardwareChanges(ObjectArray<HardwareComponent> *oldSet, ObjectArray<HardwareComponent> *newSet);

/**
 * Get attribute via EtherNet/IP
 */
DataCollectionError GetEtherNetIPAttribute(const InetAddress& addr, uint16_t port, const TCHAR *symbolicPath, uint32_t timeout, TCHAR *buffer, size_t size);
DataCollectionError GetEtherNetIPAttributeViaProxy(const shared_ptr<AgentConnectionEx>& conn, const InetAddress& addr, uint16_t port, const TCHAR *symbolicPath, TCHAR *buffer, size_t size);

/**
 * EtherNet/IP identity probe via proxy agent
 */
CIP_Identity *EIP_ListIdentityViaProxy(const shared_ptr<AgentConnectionEx>& conn, const InetAddress& addr, uint16_t port, EIP_Status *status);

/**
 * Poll cancellation checkpoint
 */
#define POLL_CANCELLATION_CHECKPOINT() \
         do { if (g_flags & AF_SHUTDOWN) { pollerUnlock(); return; } } while(0)

/**
 * Poll cancellation checkpoint with additional hook
 */
#define POLL_CANCELLATION_CHECKPOINT_EX(hook) \
         do { if (g_flags & AF_SHUTDOWN) { hook; pollerUnlock(); return; } } while(0)

/**
 * Convert hook script load error to text
 */
static const TCHAR *HookScriptLoadErrorToText(ScriptVMFailureReason reason)
{
   switch(reason)
   {
      case ScriptVMFailureReason::SCRIPT_IS_EMPTY:
         return _T("is empty");
      case ScriptVMFailureReason::SCRIPT_NOT_FOUND:
         return _T("not found");
      default:
         return _T("cannot be loaded");
   }
}

static uint32_t ApplySnmpCredentialFields(json_t *json, SNMP_SecurityContext *security, bool *changed);

/**
 * Create security context of additional SNMP agent from separate credential fields
 */
void AdditionalSnmpAgent::createSecurityContext(const char *authName, const char *authPassword, const char *privPassword, int usmMethods, const char *contextName)
{
   if (m_version == SNMP_VERSION_3)
   {
      m_securityContext = SNMP_SecurityContext(authName, authPassword, privPassword,
         static_cast<SNMP_AuthMethod>(usmMethods & 0xFF), static_cast<SNMP_EncryptionMethod>(usmMethods >> 8));
      m_securityContext.recalculateKeys();
   }
   else
   {
      // Create security context with V2C security model; USM fields are preserved but keys are not calculated
      m_securityContext = SNMP_SecurityContext(authName);
      m_securityContext.setAuthMethod(static_cast<SNMP_AuthMethod>(usmMethods & 0xFF));
      m_securityContext.setAuthPassword(authPassword);
      m_securityContext.setPrivMethod(static_cast<SNMP_EncryptionMethod>(usmMethods >> 8));
      m_securityContext.setPrivPassword(privPassword);
   }
   if ((contextName != nullptr) && (contextName[0] != 0))
      m_securityContext.setContextName(contextName);
}

/**
 * Create additional SNMP agent configuration from database record.
 * Expected column order: name,ip_addr,port,snmp_version,auth_name,auth_password,priv_password,usm_methods,context_name
 */
AdditionalSnmpAgent::AdditionalSnmpAgent(DB_RESULT hResult, int row)
{
   DBGetField(hResult, row, 0, m_name, MAX_OBJECT_NAME);
   m_ipAddress = DBGetFieldInetAddr(hResult, row, 1);
   m_port = DBGetFieldUInt16(hResult, row, 2);
   m_version = SNMP_VersionFromInt(DBGetFieldLong(hResult, row, 3));
   char authName[256], authPassword[256], privPassword[256], contextName[256];
   DBGetFieldA(hResult, row, 4, authName, 256);
   DBGetFieldA(hResult, row, 5, authPassword, 256);
   DBGetFieldA(hResult, row, 6, privPassword, 256);
   int usmMethods = DBGetFieldLong(hResult, row, 7);
   DBGetFieldA(hResult, row, 8, contextName, 256);
   createSecurityContext(authName, authPassword, privPassword, usmMethods, contextName);
}

/**
 * Create additional SNMP agent configuration from NXCP message
 */
AdditionalSnmpAgent::AdditionalSnmpAgent(const NXCPMessage& msg, uint32_t baseId)
{
   msg.getFieldAsString(baseId, m_name, MAX_OBJECT_NAME);
   m_ipAddress = msg.isFieldExist(baseId + 1) ? msg.getFieldAsInetAddress(baseId + 1) : InetAddress();
   m_port = msg.getFieldAsUInt16(baseId + 2);
   m_version = SNMP_VersionFromInt(msg.getFieldAsInt16(baseId + 3));
   char authName[256], authPassword[256], privPassword[256], contextName[256];
   msg.getFieldAsMBString(baseId + 4, authName, 256);
   msg.getFieldAsMBString(baseId + 5, authPassword, 256);
   msg.getFieldAsMBString(baseId + 6, privPassword, 256);
   int usmMethods = msg.getFieldAsUInt16(baseId + 7);
   msg.getFieldAsMBString(baseId + 8, contextName, 256);
   createSecurityContext(authName, authPassword, privPassword, usmMethods, contextName);
}

/**
 * Copy constructor for additional SNMP agent configuration
 */
AdditionalSnmpAgent::AdditionalSnmpAgent(const AdditionalSnmpAgent& src) : m_ipAddress(src.m_ipAddress), m_securityContext(src.m_securityContext)
{
   wcscpy(m_name, src.m_name);
   m_port = src.m_port;
   m_version = src.m_version;
}

/**
 * Create additional SNMP agent configuration from JSON document (WebAPI path).
 * Returns nullptr and sets *rcc on validation failure.
 */
AdditionalSnmpAgent *AdditionalSnmpAgent::createFromJson(json_t *json, uint32_t *rcc)
{
   if (!json_is_object(json))
   {
      *rcc = RCC_INVALID_ARGUMENT;
      return nullptr;
   }

   AdditionalSnmpAgent *agent = new AdditionalSnmpAgent();

   json_t *value = json_object_get(json, "name");
   if (json_is_string(value))
   {
      wchar_t name[MAX_OBJECT_NAME];
      utf8_to_wchar(json_string_value(value), -1, name, MAX_OBJECT_NAME);
      name[MAX_OBJECT_NAME - 1] = 0;
      wcscpy(agent->m_name, name);
   }
   if (agent->m_name[0] == 0)
   {
      *rcc = RCC_INVALID_ARGUMENT;
      delete agent;
      return nullptr;
   }

   value = json_object_get(json, "address");
   if (json_is_string(value))
   {
      agent->m_ipAddress = InetAddress::parse(json_string_value(value));
      if (!agent->m_ipAddress.isValidUnicast())
      {
         *rcc = RCC_INVALID_ARGUMENT;
         delete agent;
         return nullptr;
      }
   }
   else if ((value != nullptr) && !json_is_null(value))
   {
      *rcc = RCC_INVALID_ARGUMENT;
      delete agent;
      return nullptr;
   }

   value = json_object_get(json, "port");
   if (json_is_integer(value))
   {
      json_int_t port = json_integer_value(value);
      if ((port < 1) || (port > 65535))
      {
         *rcc = RCC_INVALID_ARGUMENT;
         delete agent;
         return nullptr;
      }
      agent->m_port = static_cast<uint16_t>(port);
   }
   else if (value != nullptr)
   {
      *rcc = RCC_INVALID_ARGUMENT;
      delete agent;
      return nullptr;
   }

   value = json_object_get(json, "version");
   if (!json_is_string(value) || !SnmpVersionFromName(json_string_value(value), &agent->m_version))
   {
      *rcc = RCC_INVALID_ARGUMENT;
      delete agent;
      return nullptr;
   }

   agent->m_securityContext.setSecurityModel((agent->m_version == SNMP_VERSION_3) ? SNMP_SECURITY_MODEL_USM : SNMP_SECURITY_MODEL_V2C);
   bool changed = false;
   uint32_t fieldStatus = ApplySnmpCredentialFields(json, &agent->m_securityContext, &changed);
   if (fieldStatus != RCC_SUCCESS)
   {
      *rcc = fieldStatus;
      delete agent;
      return nullptr;
   }

   value = json_object_get(json, "contextName");
   if (json_is_string(value))
   {
      agent->m_securityContext.setContextName(json_string_value(value));
   }
   else if ((value != nullptr) && !json_is_null(value))
   {
      *rcc = RCC_INVALID_ARGUMENT;
      delete agent;
      return nullptr;
   }

   if (agent->m_version == SNMP_VERSION_3)
      agent->m_securityContext.recalculateKeys();

   return agent;
}

/**
 * Fill NXCP message with additional SNMP agent configuration
 */
void AdditionalSnmpAgent::fillMessage(NXCPMessage *msg, uint32_t baseId) const
{
   msg->setField(baseId, m_name);
   if (m_ipAddress.isValidUnicast())
      msg->setField(baseId + 1, m_ipAddress);
   msg->setField(baseId + 2, m_port);
   msg->setField(baseId + 3, static_cast<int16_t>(m_version));
   msg->setFieldFromMBString(baseId + 4, m_securityContext.getAuthName());
   msg->setFieldFromMBString(baseId + 5, m_securityContext.getAuthPassword());
   msg->setFieldFromMBString(baseId + 6, m_securityContext.getPrivPassword());
   msg->setField(baseId + 7, static_cast<uint16_t>(m_securityContext.getAuthMethod() | (m_securityContext.getPrivMethod() << 8)));
   msg->setFieldFromMBString(baseId + 8, m_securityContext.getContextName());
}

/**
 * Save additional SNMP agent configuration to database. Expects prepared INSERT statement
 * with node_id already bound at index 1; binds indexes 2..10 and executes the statement.
 */
bool AdditionalSnmpAgent::saveToDatabase(DB_STATEMENT hStmt) const
{
   wchar_t ipAddr[64];
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_ipAddress.isValidUnicast() ? m_ipAddress.toString(ipAddr) : nullptr, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_port);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_version));
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_securityContext.getAuthName()), DB_BIND_DYNAMIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_securityContext.getAuthPassword()), DB_BIND_DYNAMIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_securityContext.getPrivPassword()), DB_BIND_DYNAMIC);
   DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, m_securityContext.getAuthMethod() | (m_securityContext.getPrivMethod() << 8));
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_securityContext.getContextName()), DB_BIND_DYNAMIC);
   return DBExecute(hStmt);
}

/**
 * Serialize additional SNMP agent configuration to JSON. Credential passwords and community
 * string (authName for SNMP v1/v2c) are included only when includeSensitiveData is set.
 */
json_t *AdditionalSnmpAgent::toJson(bool includeSensitiveData) const
{
   json_t *json = json_object();
   json_object_set_new(json, "name", json_string_t(m_name));
   if (m_ipAddress.isValidUnicast())
   {
      wchar_t ipAddr[64];
      json_object_set_new(json, "address", json_string_t(m_ipAddress.toString(ipAddr)));
   }
   else
   {
      json_object_set_new(json, "address", json_null());
   }
   json_object_set_new(json, "port", json_integer(m_port));
   json_object_set_new(json, "version", json_string(SnmpVersionToName(m_version)));
   if (includeSensitiveData || (m_securityContext.getSecurityModel() == SNMP_SECURITY_MODEL_USM))
      json_object_set_new(json, "authName", json_string_a(m_securityContext.getAuthName()));
   json_object_set_new(json, "authMethod", json_string(SnmpAuthMethodToName(m_securityContext.getAuthMethod())));
   json_object_set_new(json, "privMethod", json_string(SnmpPrivMethodToName(m_securityContext.getPrivMethod())));
   json_object_set_new(json, "contextName", json_string(m_securityContext.getContextName()));
   if (includeSensitiveData)
   {
      json_object_set_new(json, "authPassword", json_string_a(m_securityContext.getAuthPassword()));
      json_object_set_new(json, "privPassword", json_string_a(m_securityContext.getPrivPassword()));
   }
   return json;
}

/**
 * Node class default constructor
 */
Node::Node() : super(Pollable::STATUS | Pollable::CONFIGURATION | Pollable::DISCOVERY | Pollable::TOPOLOGY | Pollable::ROUTING_TABLE | Pollable::ICMP),
         m_additionalSnmpAgents(0, 8, Ownership::True), m_routingTableMutex(MutexType::FAST), m_topologyMutex(MutexType::FAST)
{
   m_status = STATUS_UNKNOWN;
   m_type = NODE_TYPE_UNKNOWN;
   m_subType[0] = 0;
   m_hypervisorType[0] = 0;
   m_capabilities = 0;
   m_expectedCapabilities = 0;
   m_zoneUIN = 0;
   m_agentPort = AGENT_LISTEN_PORT;
   m_agentCacheMode = AGENT_CACHE_DEFAULT;
   m_agentSecret[0] = 0;
   m_snmpVersion = SNMP_VERSION_2C;
   m_snmpPort = SNMP_DEFAULT_PORT;
   m_snmpSecurity = SNMP_SecurityContext("public");
   m_snmpTrapSecurity = nullptr;
   m_snmpTrapVersion = SNMP_VERSION_2C;
   m_snmpCodepage[0] = 0;
   m_ospfRouterId = 0;
   m_downSince = 0;
   m_savedDownSince = 0;
   m_bootTime = 0;
   m_sysUpTime = 0;
   m_agentUpTime = 0;
   m_proxyConnections = new ProxyAgentConnection[MAX_PROXY_TYPE];
   m_pendingDataConfigurationSync = 0;
   m_lastDataCollectionSyncTime = 0;
   m_agentCacheElementCount = 0;
   m_lastAgentTrapId = 0;
   m_lastSNMPTrapId = 0;
   m_lastSyslogMessageId = 0;
   m_lastWindowsEventId = 0;
   m_lastAgentPushRequestId = 0;
   m_agentCertSubject = nullptr;
   m_agentTlsMode = AGENT_TLS_MODE_ALLOWED;
   m_agentEnforcesTls = false;
   m_agentCertFingerprintSet = false;
   memset(m_mismatchedCertFingerprint, 0, SHA256_DIGEST_SIZE);
   m_agentCertMappingMethod = MAP_CERTIFICATE_BY_CN;
   m_agentCertMappingData = nullptr;
   m_agentVersion[0] = 0;
   m_platformName[0] = 0;
   m_agentPlatformName[0] = 0;
   m_sysDescription = nullptr;
   m_sysName = nullptr;
   m_sysContact = nullptr;
   m_sysLocation = nullptr;
   m_lldpNodeId = nullptr;
   m_lldpLocalPortInfo = nullptr;
   m_agentParameters = nullptr;
   m_agentTables = nullptr;
   m_agentLists = nullptr;
   m_agentAIToolsSchema = nullptr;
   m_driverParameters = nullptr;
   m_smclpMetrics = nullptr;
   m_pollerNode = 0;
   m_agentProxy = 0;
   m_snmpProxy = 0;
   m_eipProxy = 0;
   m_mqttProxy = 0;
   m_modbusProxy = 0;
   m_bacnetProxy = 0;
   m_icmpProxy = 0;
   memset(m_lastEvents, 0, sizeof(m_lastEvents));
   m_routingLoopEvents = new ObjectArray<RoutingLoopEvent>(0, 16, Ownership::True);
   m_failTimeAgent = TIMESTAMP_NEVER;
   m_failTimeSNMP = TIMESTAMP_NEVER;
   m_failTimeSSH = TIMESTAMP_NEVER;
   m_failTimeNetconf = TIMESTAMP_NEVER;
   m_failTimeEtherNetIP = TIMESTAMP_NEVER;
   m_failTimeModbus = TIMESTAMP_NEVER;
   m_failTimeBACnet = TIMESTAMP_NEVER;
   m_recoveryTime = TIMESTAMP_NEVER;
   m_lastAgentCommTime = TIMESTAMP_NEVER;
   m_lastAgentConnectAttempt = TIMESTAMP_NEVER;
   m_agentRestartTime = TIMESTAMP_NEVER;
   m_topologyRebuildTimestamp = TIMESTAMP_NEVER;
   m_l1TopologyUsed = false;
   m_topologyDepth = -1;
   m_pendingState = -1;
   m_pollCountAgent = 0;
   m_pollCountSNMP = 0;
   m_pollCountSSH = 0;
   m_pollCountNetconf = 0;
   m_pollCountEtherNetIP = 0;
   m_pollCountModbus = 0;
   m_pollCountBACnet = 0;
   m_pollCountICMP = 0;
   m_requiredPollCount = 0; // Use system default
   m_pollsAfterIpUpdate = 0;
   m_nUseIfXTable = IFXTABLE_DEFAULT;  // Use system default
   m_radioInterfaces = nullptr;
   m_wirelessStations = nullptr;
   m_driver = FindDriverByName(nullptr);
   m_softwarePackages = nullptr;
   m_hardwareComponents = nullptr;
   m_winPerfObjects = nullptr;
   m_winPerfObjectsTimestamp = 0;
   m_physicalContainer = 0;
   m_rackPosition = 0;
   m_rackHeight = 1;
   m_syslogCodepage[0] = 0;
   m_syslogMessageCount = 0;
   m_snmpTrapCount = 0;
   m_snmpTrapLastTotal = 0;
   m_snmpTrapStormLastCheckTime = 0;
   m_snmpTrapStormActualDuration = 0;
   m_lastSnmpTrapAuthFailureEventTime = 0;
   m_agentTrafficBytesSent = 0;
   m_agentTrafficBytesReceived = 0;
   m_sshKeyId = 0;
   m_sshPort = SSH_PORT;
   m_sshProxy = 0;
   m_netconfPort = NETCONF_DEFAULT_PORT;
   m_netconfProxy = 0;
   m_vncPort = 5900;
   m_vncProxy = 0;
   m_portNumberingScheme = NDD_PN_UNKNOWN;
   m_portRowCount = 0;
   m_agentCompressionMode = NODE_AGENT_COMPRESSION_DEFAULT;
   m_rackOrientation = FILL;
   m_icmpStatCollectionMode = IcmpStatCollectionMode::DEFAULT;
   m_icmpStatCollectors = nullptr;
   m_chassisPlacementConf = nullptr;
   m_eipPort = ETHERNET_IP_DEFAULT_PORT;
   m_cipDeviceType = 0;
   m_cipState = 0;
   m_cipStatus = 0;
   m_cipVendorCode = 0;
   m_modbusTcpPort = MODBUS_TCP_DEFAULT_PORT;
   m_modbusUnitId = 255;
   m_bacnetPort = BACNET_DEFAULT_PORT;
   m_bacnetDeviceInstance = BACNET_WILDCARD_INSTANCE;
   m_bacnetSystemStatus = -1;
   m_decommissionTime = 0;
   m_lastConfigBackupJobStatus = DeviceBackupJobStatus::UNKNOWN;
   m_lastConfigBackupJobTime = 0;
   m_reconciliation = nullptr;
}

/**
 * Create new node from new node data
 */
Node::Node(const NewNodeData *newNodeData, uint32_t flags) : super(Pollable::STATUS | Pollable::CONFIGURATION | Pollable::DISCOVERY | Pollable::TOPOLOGY | Pollable::ROUTING_TABLE | Pollable::ICMP),
         m_ipAddress(newNodeData->ipAddr), m_primaryHostName(newNodeData->ipAddr.toString()), m_additionalSnmpAgents(0, 8, Ownership::True),
         m_routingTableMutex(MutexType::FAST), m_topologyMutex(MutexType::FAST),
         m_sshLogin(newNodeData->sshLogin), m_sshPassword(newNodeData->sshPassword), m_vncPassword(newNodeData->vncPassword)
{
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PENDING;
   m_status = STATUS_UNKNOWN;
   m_type = NODE_TYPE_UNKNOWN;
   m_subType[0] = 0;
   m_hypervisorType[0] = 0;
   m_capabilities = 0;
   m_expectedCapabilities = 0;
   m_flags = flags;
   m_zoneUIN = newNodeData->zoneUIN;
   m_agentPort = newNodeData->agentPort;
   m_agentCacheMode = AGENT_CACHE_DEFAULT;
   _tcslcpy(m_agentSecret, newNodeData->agentSecret, MAX_SECRET_LENGTH);
   m_snmpVersion = newNodeData->snmpVersion;
   m_snmpPort = newNodeData->snmpPort;
   if (newNodeData->snmpSecurity != nullptr)
      m_snmpSecurity = *newNodeData->snmpSecurity;
   else
      m_snmpSecurity = SNMP_SecurityContext("public");
   m_snmpTrapSecurity = nullptr;
   m_snmpTrapVersion = SNMP_VERSION_2C;
   if (newNodeData->name[0] != 0)
      _tcslcpy(m_name, newNodeData->name, MAX_OBJECT_NAME);
   else
      newNodeData->ipAddr.toString(m_name);    // Make default name from IP address
   m_snmpCodepage[0] = 0;
   m_ospfRouterId = 0;
   m_downSince = 0;
   m_savedDownSince = 0;
   m_bootTime = 0;
   m_sysUpTime = 0;
   m_agentUpTime = 0;
   m_proxyConnections = new ProxyAgentConnection[MAX_PROXY_TYPE];
   m_pendingDataConfigurationSync = 0;
   m_lastDataCollectionSyncTime = 0;
   m_agentCacheElementCount = 0;
   m_lastAgentTrapId = 0;
   m_lastSNMPTrapId = 0;
   m_lastSyslogMessageId = 0;
   m_lastWindowsEventId = 0;
   m_lastAgentPushRequestId = 0;
   m_agentCertSubject = nullptr;
   m_agentTlsMode = AGENT_TLS_MODE_ALLOWED;
   m_agentEnforcesTls = false;
   m_agentCertFingerprintSet = false;
   memset(m_mismatchedCertFingerprint, 0, SHA256_DIGEST_SIZE);
   m_agentCertMappingMethod = MAP_CERTIFICATE_BY_CN;
   m_agentCertMappingData = nullptr;
   m_agentVersion[0] = 0;
   m_platformName[0] = 0;
   m_agentPlatformName[0] = 0;
   m_sysDescription = nullptr;
   m_sysName = nullptr;
   m_sysContact = nullptr;
   m_sysLocation = nullptr;
   m_lldpNodeId = nullptr;
   m_lldpLocalPortInfo = nullptr;
   m_agentParameters = nullptr;
   m_agentTables = nullptr;
   m_agentLists = nullptr;
   m_agentAIToolsSchema = nullptr;
   m_driverParameters = nullptr;
   m_smclpMetrics = nullptr;
   m_pollerNode = 0;
   m_agentProxy = newNodeData->agentProxyId;
   m_snmpProxy = newNodeData->snmpProxyId;
   m_eipProxy = newNodeData->eipProxyId;
   m_mqttProxy = newNodeData->mqttProxyId;
   m_modbusProxy = newNodeData->modbusProxyId;
   m_bacnetProxy = newNodeData->bacnetProxyId;
   m_icmpProxy = newNodeData->icmpProxyId;
   memset(m_lastEvents, 0, sizeof(m_lastEvents));
   m_routingLoopEvents = new ObjectArray<RoutingLoopEvent>(0, 16, Ownership::True);
   m_isUnpublished = true;
   m_failTimeAgent = TIMESTAMP_NEVER;
   m_failTimeSNMP = TIMESTAMP_NEVER;
   m_failTimeSSH = TIMESTAMP_NEVER;
   m_failTimeNetconf = TIMESTAMP_NEVER;
   m_failTimeEtherNetIP = TIMESTAMP_NEVER;
   m_failTimeModbus = TIMESTAMP_NEVER;
   m_failTimeBACnet = TIMESTAMP_NEVER;
   m_recoveryTime = TIMESTAMP_NEVER;
   m_lastAgentCommTime = TIMESTAMP_NEVER;
   m_lastAgentConnectAttempt = TIMESTAMP_NEVER;
   m_agentRestartTime = TIMESTAMP_NEVER;
   m_topologyRebuildTimestamp = TIMESTAMP_NEVER;
   m_l1TopologyUsed = false;
   m_topologyDepth = -1;
   m_pendingState = -1;
   m_pollCountAgent = 0;
   m_pollCountSNMP = 0;
   m_pollCountSSH = 0;
   m_pollCountNetconf = 0;
   m_pollCountEtherNetIP = 0;
   m_pollCountModbus = 0;
   m_pollCountBACnet = 0;
   m_pollCountICMP = 0;
   m_requiredPollCount = 0; // Use system default
   m_pollsAfterIpUpdate = 0;
   m_nUseIfXTable = IFXTABLE_DEFAULT;  // Use system default
   m_radioInterfaces = nullptr;
   m_wirelessStations = nullptr;
   m_driver = FindDriverByName(nullptr);
   m_softwarePackages = nullptr;
   m_hardwareComponents = nullptr;
   m_winPerfObjects = nullptr;
   m_winPerfObjectsTimestamp = 0;
   m_physicalContainer = 0;
   m_rackPosition = 0;
   m_rackHeight = 1;
   m_syslogCodepage[0] = 0;
   m_syslogMessageCount = 0;
   m_snmpTrapCount = 0;
   m_snmpTrapLastTotal = 0;
   m_snmpTrapStormLastCheckTime = 0;
   m_snmpTrapStormActualDuration = 0;
   m_lastSnmpTrapAuthFailureEventTime = 0;
   m_agentTrafficBytesSent = 0;
   m_agentTrafficBytesReceived = 0;
   m_sshKeyId = newNodeData->sshKeyId;
   m_sshPort = newNodeData->sshPort;
   m_sshProxy = newNodeData->sshProxyId;
   m_netconfPort = NETCONF_DEFAULT_PORT;
   m_netconfProxy = 0;
   m_vncPort = newNodeData->vncPort;
   m_vncProxy = newNodeData->vncProxyId;
   m_portNumberingScheme = NDD_PN_UNKNOWN;
   m_portRowCount = 0;
   m_agentCompressionMode = NODE_AGENT_COMPRESSION_DEFAULT;
   m_rackOrientation = FILL;
   m_agentId = newNodeData->agentId;
   m_icmpStatCollectionMode = IcmpStatCollectionMode::DEFAULT;
   m_icmpStatCollectors = nullptr;
   setCreationTime();
   m_chassisPlacementConf = nullptr;
   m_eipPort = newNodeData->eipPort;
   m_eipAddress = newNodeData->eipAddress;
   m_cipDeviceType = 0;
   m_cipState = 0;
   m_cipStatus = 0;
   m_cipVendorCode = 0;
   m_webServiceProxy = newNodeData->webServiceProxyId;
   m_modbusTcpPort = newNodeData->modbusTcpPort;
   m_modbusUnitId = newNodeData->modbusUnitId;
   m_bacnetPort = newNodeData->bacnetPort;
   m_bacnetDeviceInstance = BACNET_WILDCARD_INSTANCE;
   m_bacnetSystemStatus = -1;
   m_l1TopologyUsed = false;
   m_topologyDepth = -1;
   m_decommissionTime = 0;
   m_lastConfigBackupJobStatus = DeviceBackupJobStatus::UNKNOWN;
   m_lastConfigBackupJobTime = 0;
   m_reconciliation = nullptr;
}

/**
 * Node destructor
 */
Node::~Node()
{
   delete[] m_proxyConnections;
   delete m_agentParameters;
   delete m_agentTables;
   delete m_agentLists;
   MemFree(m_agentAIToolsSchema);
   delete m_driverParameters;
   delete m_smclpMetrics;
   MemFree(m_sysDescription);
   delete m_snmpTrapSecurity;
   delete m_radioInterfaces;
   delete m_wirelessStations;
   MemFree(m_lldpNodeId);
   delete m_lldpLocalPortInfo;
   delete m_softwarePackages;
   delete m_hardwareComponents;
   delete m_winPerfObjects;
   MemFree(m_sysName);
   MemFree(m_sysContact);
   MemFree(m_sysLocation);
   delete m_routingLoopEvents;
   MemFree(m_agentCertSubject);
   MemFree(m_agentCertMappingData);
   delete m_icmpStatCollectors;
   MemFree(m_chassisPlacementConf);
   delete m_reconciliation;
}

/**
 * Create object from database data
 */
bool Node::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   int i, iNumRows;
   bool bResult = false;

   m_id = id;

   if (!loadCommonProperties(hdb, preparedStatements) || !super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   if (Pollable::loadFromDatabase(hdb, m_id))
   {
      if (static_cast<uint32_t>(time(nullptr) - m_configurationPollState.getLastCompleted()) < g_configurationPollingInterval)
         m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;
   }

   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_NODE,
      _T("SELECT primary_name,primary_ip,snmp_version,secret,agent_port,snmp_oid,agent_version,")
      _T("platform_name,poller_node_id,zone_guid,proxy_node,snmp_proxy,required_polls,uname,use_ifxtable,")
      _T("snmp_port,community,usm_auth_password,usm_priv_password,usm_methods,snmp_sys_name,bridge_base_addr,")
      _T("down_since,boot_time,driver_name,icmp_proxy,agent_cache_mode,snmp_sys_contact,snmp_sys_location,")
      _T("physical_container_id,rack_image_front,rack_position,rack_height,last_agent_comm_time,syslog_msg_count,")
      _T("snmp_trap_count,node_type,node_subtype,ssh_login,ssh_password,ssh_proxy,port_rows,port_numbering_scheme,")
      _T("agent_comp_mode,tunnel_id,lldp_id,capabilities,fail_time_snmp,fail_time_agent,fail_time_ssh,rack_orientation,")
      _T("rack_image_rear,agent_id,agent_cert_subject,hypervisor_type,hypervisor_info,icmp_poll_mode,")
      _T("chassis_placement_config,vendor,product_code,product_name,product_version,serial_number,cip_device_type,")
      _T("cip_status,cip_state,eip_proxy,eip_port,hardware_id,cip_vendor_code,agent_cert_mapping_method,")
      _T("agent_cert_mapping_data,snmp_engine_id,ssh_port,ssh_key_id,syslog_codepage,snmp_codepage,ospf_router_id,")
      _T("mqtt_proxy,modbus_proxy,modbus_tcp_port,modbus_unit_id,snmp_context_engine_id,vnc_password,vnc_port,")
      _T("vnc_proxy,path_check_reason,path_check_node_id,path_check_iface_id,expected_capabilities,last_events,decommission_time,")
      _T("eip_address,trap_snmp_version,trap_community,trap_usm_auth_password,trap_usm_priv_password,trap_usm_methods,agent_platform_name,stp_bridge_id,netconf_proxy,netconf_port,fail_time_netconf,")
      _T("agent_tls_mode,agent_cert_fingerprint,bacnet_port,bacnet_device_instance,bacnet_proxy FROM nodes WHERE id=?"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;     // Query failed

   if (DBGetNumRows(hResult) == 0)
   {
      DBFreeResult(hResult);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Missing record in \"nodes\" table for node object %d"), id);
      return false;
   }

   TCHAR buffer[256];

   m_primaryHostName = DBGetFieldAsSharedString(hResult, 0, 0);
   m_ipAddress = DBGetFieldInetAddr(hResult, 0, 1);
   m_snmpVersion = static_cast<SNMP_Version>(DBGetFieldLong(hResult, 0, 2));
   DBGetField(hResult, 0, 3, m_agentSecret, MAX_SECRET_LENGTH);
   m_agentPort = static_cast<uint16_t>(DBGetFieldLong(hResult, 0, 4));
   m_snmpObjectId = SNMP_ObjectId::parse(DBGetField(hResult, 0, 5, buffer, 256));
   DBGetField(hResult, 0, 6, m_agentVersion, MAX_AGENT_VERSION_LEN);
   DBGetField(hResult, 0, 7, m_platformName, MAX_PLATFORM_NAME_LEN);
   m_pollerNode = DBGetFieldUInt32(hResult, 0, 8);
   m_zoneUIN = DBGetFieldUInt32(hResult, 0, 9);
   m_agentProxy = DBGetFieldUInt32(hResult, 0, 10);
   m_snmpProxy = DBGetFieldUInt32(hResult, 0, 11);
   m_requiredPollCount = DBGetFieldLong(hResult, 0, 12);
   m_sysDescription = DBGetField(hResult, 0, 13, nullptr, 0);
   m_nUseIfXTable = (BYTE)DBGetFieldLong(hResult, 0, 14);
   m_snmpPort = static_cast<uint16_t>(DBGetFieldLong(hResult, 0, 15));

   // SNMP authentication parameters
   char snmpAuthObject[256], snmpAuthPassword[256], snmpPrivPassword[256], snmpEngineId[256];
   DBGetFieldA(hResult, 0, 16, snmpAuthObject, 256);
   DBGetFieldA(hResult, 0, 17, snmpAuthPassword, 256);
   DBGetFieldA(hResult, 0, 18, snmpPrivPassword, 256);
   int snmpMethods = DBGetFieldLong(hResult, 0, 19);
   DBGetFieldA(hResult, 0, 72, snmpEngineId, 256);
   if (m_snmpVersion == SNMP_VERSION_3)
   {
      m_snmpSecurity = SNMP_SecurityContext(snmpAuthObject, snmpAuthPassword, snmpPrivPassword,
               static_cast<SNMP_AuthMethod>(snmpMethods & 0xFF), static_cast<SNMP_EncryptionMethod>(snmpMethods >> 8));
      if (snmpEngineId[0] != 0)
      {
         BYTE engineId[128];
         size_t engineIdLen = StrToBinA(snmpEngineId, engineId, 128);
         if (engineIdLen > 0)
            m_snmpSecurity.setAuthoritativeEngine(SNMP_Engine(engineId, engineIdLen, 0, 0));
      }
      m_snmpSecurity.recalculateKeys();

      DBGetFieldA(hResult, 0, 82, snmpEngineId, 256);
      if (snmpEngineId[0] != 0)
      {
         BYTE engineId[128];
         size_t engineIdLen = StrToBinA(snmpEngineId, engineId, 128);
         if (engineIdLen > 0)
            m_snmpSecurity.setContextEngine(SNMP_Engine(engineId, engineIdLen));
      }
   }
   else
   {
      // This will create security context with V2C security model
      // USM fields will be loaded but keys will not be calculated
      m_snmpSecurity = SNMP_SecurityContext(snmpAuthObject);
      m_snmpSecurity.setAuthMethod(static_cast<SNMP_AuthMethod>(snmpMethods & 0xFF));
      m_snmpSecurity.setAuthPassword(snmpAuthPassword);
      m_snmpSecurity.setPrivMethod(static_cast<SNMP_EncryptionMethod>(snmpMethods >> 8));
      m_snmpSecurity.setPrivPassword(snmpPrivPassword);
   }

   m_sysName = DBGetField(hResult, 0, 20, nullptr, 0);
   m_baseBridgeAddress = DBGetFieldMacAddr(hResult, 0, 21);
   m_stpBridgeId = DBGetFieldMacAddr(hResult, 0, 99);
   m_netconfProxy = DBGetFieldUInt32(hResult, 0, 100);
   m_netconfPort = DBGetFieldUInt16(hResult, 0, 101);
   m_failTimeNetconf = DBGetFieldLong(hResult, 0, 102);

   m_agentTlsMode = DBGetFieldInt16(hResult, 0, 103);
   if ((m_agentTlsMode < AGENT_TLS_MODE_DISABLED) || (m_agentTlsMode > AGENT_TLS_MODE_REQUIRED))
      m_agentTlsMode = AGENT_TLS_MODE_ALLOWED;
   TCHAR fingerprintText[80];
   DBGetField(hResult, 0, 104, fingerprintText, 80);
   m_agentCertFingerprintSet = (StrToBin(fingerprintText, m_agentCertFingerprint, SHA256_DIGEST_SIZE) == SHA256_DIGEST_SIZE);
   m_bacnetPort = DBGetFieldUInt16(hResult, 0, 105);
   m_bacnetDeviceInstance = DBGetFieldUInt32(hResult, 0, 106);
   m_bacnetProxy = DBGetFieldUInt32(hResult, 0, 107);
   m_savedDownSince = m_downSince = DBGetFieldLong(hResult, 0, 22);
   m_bootTime = DBGetFieldLong(hResult, 0, 23);

   // Setup driver
   TCHAR driverName[34];
   DBGetField(hResult, 0, 24, driverName, 34);
   Trim(driverName);
   if (driverName[0] != 0)
      m_driver = FindDriverByName(driverName);

   m_icmpProxy = DBGetFieldUInt32(hResult, 0, 25);
   m_agentCacheMode = DBGetFieldInt16(hResult, 0, 26);
   if ((m_agentCacheMode != AGENT_CACHE_ON) && (m_agentCacheMode != AGENT_CACHE_OFF))
      m_agentCacheMode = AGENT_CACHE_DEFAULT;

   m_sysContact = DBGetField(hResult, 0, 27, nullptr, 0);
   m_sysLocation = DBGetField(hResult, 0, 28, nullptr, 0);

   m_physicalContainer = DBGetFieldUInt32(hResult, 0, 29);
   m_rackImageFront = DBGetFieldGUID(hResult, 0, 30);
   m_rackPosition = DBGetFieldInt16(hResult, 0, 31);
   m_rackHeight = DBGetFieldInt16(hResult, 0, 32);
   m_lastAgentCommTime = DBGetFieldLong(hResult, 0, 33);
   m_syslogMessageCount = DBGetFieldInt64(hResult, 0, 34);
   m_snmpTrapCount = DBGetFieldInt64(hResult, 0, 35);
   m_snmpTrapLastTotal = m_snmpTrapCount;
   m_type = (NodeType)DBGetFieldInt32(hResult, 0, 36);
   DBGetField(hResult, 0, 37, m_subType, MAX_NODE_SUBTYPE_LENGTH);
   m_sshLogin = DBGetFieldAsSharedString(hResult, 0, 38);
   m_sshPassword = DBGetFieldAsSharedString(hResult, 0, 39);
   m_sshProxy = DBGetFieldUInt32(hResult, 0, 40);
   m_portRowCount = DBGetFieldUInt32(hResult, 0, 41);
   m_portNumberingScheme = DBGetFieldUInt32(hResult, 0, 42);
   m_agentCompressionMode = DBGetFieldInt16(hResult, 0, 43);
   m_tunnelId = DBGetFieldGUID(hResult, 0, 44);
   m_lldpNodeId = DBGetField(hResult, 0, 45, nullptr, 0);
   if ((m_lldpNodeId != nullptr) && (*m_lldpNodeId == 0))
      MemFreeAndNull(m_lldpNodeId);
   m_capabilities = DBGetFieldUInt64(hResult, 0, 46);
   m_failTimeSNMP = DBGetFieldLong(hResult, 0, 47);
   m_failTimeAgent = DBGetFieldLong(hResult, 0, 48);
   m_failTimeSSH = DBGetFieldLong(hResult, 0, 49);
   m_rackOrientation = static_cast<RackOrientation>(DBGetFieldLong(hResult, 0, 50));
   m_rackImageRear = DBGetFieldGUID(hResult, 0, 51);
   m_agentId = DBGetFieldGUID(hResult, 0, 52);
   m_agentCertSubject = DBGetField(hResult, 0, 53, nullptr, 0);
   if ((m_agentCertSubject != nullptr) && (m_agentCertSubject[0] == 0))
      MemFreeAndNull(m_agentCertSubject);
   DBGetField(hResult, 0, 54, m_hypervisorType, MAX_HYPERVISOR_TYPE_LENGTH);
   m_hypervisorInfo = DBGetFieldAsSharedString(hResult, 0, 55);

   switch(DBGetFieldLong(hResult, 0, 56))
   {
      case 1:
         m_icmpStatCollectionMode = IcmpStatCollectionMode::ON;
         break;
      case 2:
         m_icmpStatCollectionMode = IcmpStatCollectionMode::OFF;
         break;
      default:
         m_icmpStatCollectionMode = IcmpStatCollectionMode::DEFAULT;
         break;
   }
   m_chassisPlacementConf = DBGetFieldUTF8(hResult, 0, 57, nullptr, 0);

   m_vendor = DBGetFieldAsSharedString(hResult, 0, 58);
   m_productCode = DBGetFieldAsSharedString(hResult, 0, 59);
   m_productName = DBGetFieldAsSharedString(hResult, 0, 60);
   m_productVersion = DBGetFieldAsSharedString(hResult, 0, 61);
   m_serialNumber = DBGetFieldAsSharedString(hResult, 0, 62);
   m_cipDeviceType = DBGetFieldUInt16(hResult, 0, 63);
   m_cipStatus = DBGetFieldUInt16(hResult, 0, 64);
   m_cipState = static_cast<uint8_t>(DBGetFieldUInt16(hResult, 0, 65));
   m_eipProxy = DBGetFieldUInt32(hResult, 0, 66);
   m_eipPort = DBGetFieldUInt16(hResult, 0, 67);
   BYTE hardwareId[HARDWARE_ID_LENGTH];
   DBGetFieldByteArray2(hResult, 0, 68, hardwareId, HARDWARE_ID_LENGTH, 0);
   m_hardwareId = NodeHardwareId(hardwareId);
   m_cipVendorCode = DBGetFieldUInt16(hResult, 0, 69);
   m_agentCertMappingMethod = static_cast<CertificateMappingMethod>(DBGetFieldLong(hResult, 0, 70));

   m_agentCertMappingData = DBGetField(hResult, 0, 71, nullptr, 0);
   if ((m_agentCertMappingData != nullptr) && (m_agentCertMappingData[0] == 0))
      MemFreeAndNull(m_agentCertMappingData);

   m_sshPort = DBGetFieldUInt16(hResult, 0, 73);
   m_sshKeyId = DBGetFieldLong(hResult, 0, 74);
   DBGetFieldUTF8(hResult, 0, 75, m_syslogCodepage, 16);
   DBGetFieldUTF8(hResult, 0, 76, m_snmpCodepage, 16);
   m_ospfRouterId = DBGetFieldIPAddr(hResult, 0, 77);
   m_mqttProxy = DBGetFieldUInt32(hResult, 0, 78);
   m_modbusProxy = DBGetFieldUInt32(hResult, 0, 79);
   m_modbusTcpPort = DBGetFieldUInt16(hResult, 0, 80);
   m_modbusUnitId = DBGetFieldUInt16(hResult, 0, 81);
   m_vncPassword = DBGetFieldAsSharedString(hResult, 0, 83);
   m_vncPort = DBGetFieldUInt16(hResult, 0, 84);
   m_vncProxy = DBGetFieldUInt32(hResult, 0, 85);
   m_pathCheckResult.reason = static_cast<NetworkPathFailureReason>(DBGetFieldInt32(hResult, 0, 86));
   if (m_pathCheckResult.reason != NetworkPathFailureReason::NONE)
   {
      m_pathCheckResult.rootCauseFound = true;
      m_pathCheckResult.rootCauseNodeId = DBGetFieldUInt32(hResult, 0, 87);
      m_pathCheckResult.rootCauseInterfaceId = DBGetFieldUInt32(hResult, 0, 88);
   }
   m_expectedCapabilities = DBGetFieldUInt64(hResult, 0, 89);
   StringList elements = DBGetFieldAsString(hResult, 0, 90).split(L";");
   for (i = 0; i < MIN(elements.size(), MAX_LAST_EVENTS); i++)
      m_lastEvents[i] = _tcstoul(elements.get(i), nullptr, 10);
   m_decommissionTime = static_cast<time_t>(DBGetFieldInt64(hResult, 0, 91));
   m_eipAddress = DBGetFieldInetAddr(hResult, 0, 92);
   DBGetField(hResult, 0, 98, m_agentPlatformName, MAX_PLATFORM_NAME_LEN);

   // SNMP trap credential columns (null = use polling credentials)
   char trapAuthObject[256], trapAuthPassword[256], trapPrivPassword[256];
   DBGetFieldA(hResult, 0, 94, trapAuthObject, 256);
   DBGetFieldA(hResult, 0, 95, trapAuthPassword, 256);
   DBGetFieldA(hResult, 0, 96, trapPrivPassword, 256);
   if (trapAuthObject[0] != 0)
   {
      m_snmpTrapVersion = static_cast<SNMP_Version>(DBGetFieldLong(hResult, 0, 93));
      int trapMethods = DBGetFieldLong(hResult, 0, 97);
      delete m_snmpTrapSecurity;
      if (m_snmpTrapVersion == SNMP_VERSION_3)
      {
         m_snmpTrapSecurity = new SNMP_SecurityContext(trapAuthObject, trapAuthPassword, trapPrivPassword,
                  static_cast<SNMP_AuthMethod>(trapMethods & 0xFF), static_cast<SNMP_EncryptionMethod>(trapMethods >> 8));
         m_snmpTrapSecurity->recalculateKeys();
      }
      else
      {
         m_snmpTrapSecurity = new SNMP_SecurityContext(trapAuthObject);
         m_snmpTrapSecurity->setAuthMethod(static_cast<SNMP_AuthMethod>(trapMethods & 0xFF));
         m_snmpTrapSecurity->setAuthPassword(trapAuthPassword);
         m_snmpTrapSecurity->setPrivMethod(static_cast<SNMP_EncryptionMethod>(trapMethods >> 8));
         m_snmpTrapSecurity->setPrivPassword(trapPrivPassword);
      }
   }

   DBFreeResult(hResult);

   if (m_isDeleted)
   {
      return true;
   }

   // Link node to subnets
   hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_SUBNET_MAPPING, _T("SELECT subnet_id FROM nsmap WHERE node_id=?"));
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;     // Query failed

   iNumRows = DBGetNumRows(hResult);
   for(i = 0; i < iNumRows; i++)
   {
      uint32_t subnetId = DBGetFieldUInt32(hResult, i, 0);
      shared_ptr<NetObj> subnet = FindObjectById(subnetId, OBJECT_SUBNET);
      if (subnet != nullptr)
      {
         linkObjects(subnet, self());
      }
      else
      {
         nxlog_write(NXLOG_ERROR, _T("Inconsistent database: node %s [%u] linked to non-existing subnet [%u]"), m_name, m_id, subnetId);
      }
   }

   DBFreeResult(hResult);

   loadItemsFromDB(hdb, preparedStatements);
   loadACLFromDB(hdb, preparedStatements);

   // Walk through all items in the node and load appropriate thresholds
   bResult = true;
   for(i = 0; i < m_dcObjects.size(); i++)
   {
      if (!m_dcObjects.get(i)->loadThresholdsFromDB(hdb, preparedStatements))
      {
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load thresholds for DCI %u of node %s [%u]"), m_dcObjects.get(i)->getId(), m_name, id);
         bResult = false;
      }
   }
   loadDCIListForCleanup(hdb);

   updatePhysicalContainerBinding();

   if (bResult)
   {
      // Load components
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_NODE_COMPONENTS,
         _T("SELECT component_index,parent_index,position,component_class,if_index,name,description,model,serial_number,vendor,firmware FROM node_components WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            if (count > 0)
            {
               ObjectArray<Component> elements(count);
               for(int i = 0; i < count; i++)
               {
                  TCHAR name[256], description[256], model[256], serial[64], vendor[64], firmware[128];
                  elements.add(new Component(
                           DBGetFieldUInt32(hResult, i, 0), // index
                           DBGetFieldUInt32(hResult, i, 3), // class
                           DBGetFieldUInt32(hResult, i, 1), // parent index
                           DBGetFieldUInt32(hResult, i, 2), // position
                           DBGetFieldUInt32(hResult, i, 4), // ifIndex
                           DBGetField(hResult, i, 5, name, 256),
                           DBGetField(hResult, i, 6, description, 256),
                           DBGetField(hResult, i, 7, model, 256),
                           DBGetField(hResult, i, 8, serial, 64),
                           DBGetField(hResult, i, 9, vendor, 64),
                           DBGetField(hResult, i, 10, firmware, 128)
                           ));
               }

               Component *root = nullptr;
               for(int i = 0; i < elements.size(); i++)
                  if (elements.get(i)->getParentIndex() == 0)
                  {
                     root = elements.get(i);
                     break;
                  }

               if (root != nullptr)
               {
                  root->buildTree(&elements);
                  m_components = make_shared<ComponentTree>(root);
               }
               else
               {
                  nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 6, _T("Node::loadFromDatabase(%s [%u]): root element for component tree not found"), m_name, m_id);
                  elements.setOwner(Ownership::True);   // cause element destruction on exit
               }
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load components for node %s [%u]"), m_name, m_id);
   }

   if (bResult)
   {
      // Load software packages
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_SOFTWARE_INVENTORY,
         _T("SELECT name,version,user_name,vendor,install_date,url,description,uninstall_key FROM software_inventory WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            if (count > 0)
            {
               m_softwarePackages = new ObjectArray<SoftwarePackage>(count, 64, Ownership::True);
               for(int i = 0; i < count; i++)
                  m_softwarePackages->add(new SoftwarePackage(hResult, i));
               m_softwarePackages->sort(PackageNameVersionComparator);
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load software package list for node %s [%u]"), m_name, m_id);
   }

   if (bResult)
   {
      // Load hardware components
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_HARDWARE_INVENTORY,
         _T("SELECT category,component_index,hw_type,vendor,model,location,capacity,part_number,serial_number,description FROM hardware_inventory WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            if (count > 0)
            {
               m_hardwareComponents = new ObjectArray<HardwareComponent>(count, 16, Ownership::True);
               for(int i = 0; i < count; i++)
                  m_hardwareComponents->add(new HardwareComponent(hResult, i));
               m_hardwareComponents->sort(HardwareComponentComparator);
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load hardware information for node %s [%u]"), m_name, m_id);
   }

   if (bResult)
   {
      // Load firmware information
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_FIRMWARE,
         L"SELECT component_index,fw_role,name,platform,version,raw_version FROM object_firmware WHERE object_id=? ORDER BY sequence_number");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               FirmwareInfo *fw = m_firmware.addPlaceholder();
               memset(fw, 0, sizeof(FirmwareInfo));
               fw->componentIndex = DBGetFieldLong(hResult, i, 0);
               uint32_t role = DBGetFieldULong(hResult, i, 1);
               fw->role = (role <= static_cast<uint32_t>(FirmwareRole::OTHER)) ? static_cast<FirmwareRole>(role) : FirmwareRole::OTHER;
               DBGetField(hResult, i, 2, fw->name, 64);
               DBGetField(hResult, i, 3, fw->platform, 64);
               DBGetField(hResult, i, 4, fw->version, 64);
               DBGetField(hResult, i, 5, fw->raw, 256);
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, L"Cannot load firmware information for node %s [%u]", m_name, m_id);
   }

   if (bResult)
   {
      // Load additional SNMP agents
      hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_NODE_SNMP_AGENTS,
         L"SELECT name,ip_addr,port,snmp_version,auth_name,auth_password,priv_password,usm_methods,context_name FROM node_snmp_agents WHERE node_id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
               m_additionalSnmpAgents.add(new AdditionalSnmpAgent(hResult, i));
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, L"Cannot load additional SNMP agent list for node %s [%u]", m_name, m_id);
   }

   if (bResult && isOSPFSupported())
   {
      // Load OSPF areas
      hStmt = DBPrepare(hdb, _T("SELECT area_id FROM ospf_areas WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            if (count > 0)
            {
               for(int i = 0; i < count; i++)
               {
                  OSPFArea *a = m_ospfAreas.addPlaceholder();
                  memset(a, 0, sizeof(OSPFArea));
                  a->id = DBGetFieldIPAddr(hResult, i, 0);
               }
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load OSPF area information for node %s [%u]"), m_name, m_id);
   }

   if (bResult && isOSPFSupported())
   {
      // Load OSPF neighbors
      hStmt = DBPrepare(hdb, _T("SELECT router_id,area_id,ip_address,remote_node_id,if_index,is_virtual,neighbor_state FROM ospf_neighbors WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            if (count > 0)
            {
               for(int i = 0; i < count; i++)
               {
                  OSPFNeighbor *n = m_ospfNeighbors.addPlaceholder();
                  n->routerId = DBGetFieldIPAddr(hResult, i, 0);
                  n->areaId = DBGetFieldIPAddr(hResult, i, 1);
                  n->ipAddress = DBGetFieldInetAddr(hResult, i, 2);
                  n->nodeId = DBGetFieldUInt32(hResult, i, 3);
                  n->ifIndex = DBGetFieldUInt32(hResult, i, 4);
                  n->isVirtual = DBGetFieldLong(hResult, i, 5) ? true : false;
                  n->state = static_cast<OSPFNeighborState>(DBGetFieldLong(hResult, i, 6));
                  n->ifObject = 0;
               }
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         bResult = false;
      }

      if (!bResult)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load OSPF area information for node %s [%u]"), m_name, m_id);
   }

   if (bResult)
   {
      // Link layer neighbors are optional - node is loaded without them if they cannot be read
      m_linkLayerNeighbors = LinkLayerNeighbors::loadFromDatabase(hdb, m_id);
      if (m_linkLayerNeighbors != nullptr)
         nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 6, L"Loaded %d link layer neighbor records and %d neighbors for node %s [%u]",
               m_linkLayerNeighbors->getObservationCount(), m_linkLayerNeighbors->size(), m_name, m_id);
   }

   if (bResult && isIcmpStatCollectionEnabled())
   {
      m_icmpStatCollectors = new StringObjectMap<IcmpStatCollector>(Ownership::True);
      hStmt = DBPrepare(hdb, _T("SELECT poll_target FROM icmp_statistics WHERE object_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int period = ConfigReadInt(_T("ICMP.StatisticPeriod"), 60);
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               TCHAR target[128];
               DBGetField(hResult, i, 0, target, 128);
               IcmpStatCollector *c = IcmpStatCollector::loadFromDatabase(hdb, m_id, target, period);
               if (c != nullptr)
                  m_icmpStatCollectors->set(target, c);
               else
                  nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 3, _T("Cannot load ICMP statistic collector %s for node %s [%u]"), target, m_name, m_id);
            }
            DBFreeResult(hResult);

            // Check that primary target exist
            if (!m_icmpStatCollectors->contains(_T("PRI")))
               m_icmpStatCollectors->set(_T("PRI"), new IcmpStatCollector(period));
         }
         else
         {
            bResult = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         bResult = false;
      }
   }

   if (bResult)
   {
      hStmt = DBPrepare(hdb, _T("SELECT ip_addr FROM icmp_target_address_list WHERE node_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count; i++)
            {
               InetAddress addr = DBGetFieldInetAddr(hResult, i, 0);
               if (addr.isValidUnicast() && !m_icmpTargets.hasAddress(addr))
                  m_icmpTargets.add(addr);
            }
            DBFreeResult(hResult);
         }
         else
         {
            bResult = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         bResult = false;
      }
   }

   // Load radio interfaces
   if (bResult)
   {
      DB_RESULT hResult = executeSelectOnObject(hdb, _T("SELECT radio_index,if_index,name,bssid,ssid,frequency,band,channel,power_dbm,power_mw FROM radios WHERE owner_id={id}"));
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         if (count > 0)
         {
            m_radioInterfaces = new StructArray<RadioInterfaceInfo>(count);
            for(int i = 0; i < count; i++)
            {
               RadioInterfaceInfo *rif = m_radioInterfaces->addPlaceholder();
               rif->index = DBGetFieldULong(hResult, i, 0);
               rif->ifIndex = DBGetFieldULong(hResult, i, 1);
               DBGetField(hResult, i, 2, rif->name, MAX_OBJECT_NAME);

               TCHAR bssid[16];
               DBGetField(hResult, i, 3, bssid, 16);
               StrToBin(bssid, rif->bssid, MAC_ADDR_LENGTH);

               DBGetField(hResult, i, 4, rif->ssid, MAX_SSID_LENGTH);
               rif->frequency = static_cast<uint16_t>(DBGetFieldULong(hResult, i, 5));
               rif->band = static_cast<RadioBand>(DBGetFieldLong(hResult, i, 6));
               rif->channel = static_cast<uint16_t>(DBGetFieldULong(hResult, i, 7));
               rif->powerDBm = DBGetFieldLong(hResult, i, 8);
               rif->powerMW = DBGetFieldLong(hResult, i, 9);
            }
         }
         DBFreeResult(hResult);
      }
      else
      {
         bResult = false;
      }
   }

   return bResult;
}

/**
 * Post-load hook
 */
void Node::postLoad()
{
   super::postLoad();

   for(int i = 0; i < m_ospfNeighbors.size(); i++)
   {
      OSPFNeighbor *n = m_ospfNeighbors.get(i);
      if (!n->isVirtual)
      {
         shared_ptr<Interface> iface = findInterfaceByIndex(n->ifIndex);
         if (iface != nullptr)
            n->ifObject = iface->getId();
      }
   }
}

/**
 * Save component
 */
static bool SaveComponent(DB_STATEMENT hStmt, const Component *component)
{
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, component->getIndex());
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, component->getParentIndex());
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, component->getPosition());
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, component->getClass());
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, component->getIfIndex());
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, component->getName(), DB_BIND_STATIC, 255);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, component->getDescription(), DB_BIND_STATIC, 255);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, component->getModel(), DB_BIND_STATIC, 255);
   DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, component->getSerial(), DB_BIND_STATIC, 63);
   DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, component->getVendor(), DB_BIND_STATIC, 63);
   DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, component->getFirmware(), DB_BIND_STATIC, 127);
   if (!DBExecute(hStmt))
      return false;

   const ObjectArray<Component>& children = component->getChildren();
   for(int i = 0; i < children.size(); i++)
      if (!SaveComponent(hStmt, children.get(i)))
         return false;
   return true;
}

/**
 * Save object to database
 */
bool Node::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_NODE_PROPERTIES))
   {
      static const wchar_t *columns[] = {
         _T("primary_ip"), _T("primary_name"), _T("snmp_port"), _T("capabilities"), _T("snmp_version"), _T("community"),
         _T("agent_port"), _T("secret"), _T("snmp_oid"), _T("uname"), _T("agent_version"), _T("platform_name"),
         _T("poller_node_id"), _T("zone_guid"), _T("proxy_node"), _T("snmp_proxy"),
         _T("icmp_proxy"), _T("required_polls"), _T("use_ifxtable"), _T("usm_auth_password"), _T("usm_priv_password"),
         _T("usm_methods"), _T("snmp_sys_name"), _T("bridge_base_addr"), _T("down_since"), _T("driver_name"),
         _T("rack_image_front"), _T("rack_position"), _T("rack_height"), _T("physical_container_id"), _T("boot_time"), _T("agent_cache_mode"),
         _T("snmp_sys_contact"), _T("snmp_sys_location"), _T("last_agent_comm_time"), _T("syslog_msg_count"),
         _T("snmp_trap_count"), _T("node_type"), _T("node_subtype"), _T("ssh_login"), _T("ssh_password"), _T("ssh_key_id"), _T("ssh_port"),
         _T("ssh_proxy"), _T("port_rows"), _T("port_numbering_scheme"), _T("agent_comp_mode"), _T("tunnel_id"), _T("lldp_id"),
         _T("fail_time_snmp"), _T("fail_time_agent"), _T("fail_time_ssh"), _T("rack_orientation"), _T("rack_image_rear"), _T("agent_id"),
         _T("agent_cert_subject"), _T("hypervisor_type"), _T("hypervisor_info"), _T("icmp_poll_mode"), _T("chassis_placement_config"),
         _T("vendor"), _T("product_code"), _T("product_name"), _T("product_version"), _T("serial_number"), _T("cip_device_type"),
         _T("cip_status"), _T("cip_state"), _T("eip_proxy"), _T("eip_port"), _T("hardware_id"), _T("cip_vendor_code"),
         _T("agent_cert_mapping_method"), _T("agent_cert_mapping_data"), _T("snmp_engine_id"), _T("snmp_context_engine_id"),
         _T("syslog_codepage"), _T("snmp_codepage"), _T("ospf_router_id"), _T("mqtt_proxy"), _T("modbus_proxy"), _T("modbus_tcp_port"),
         L"modbus_unit_id", L"vnc_password", L"vnc_port", L"vnc_proxy", L"path_check_reason", L"path_check_node_id",
         L"path_check_iface_id", L"expected_capabilities", L"last_events", L"decommission_time",
         L"trap_snmp_version", L"trap_community", L"trap_usm_auth_password", L"trap_usm_priv_password", L"trap_usm_methods",
         L"eip_address", L"agent_platform_name", L"stp_bridge_id", L"netconf_proxy", L"netconf_port", L"fail_time_netconf",
         L"agent_tls_mode", L"agent_cert_fingerprint", L"bacnet_port", L"bacnet_device_instance", L"bacnet_proxy", nullptr
      };

      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"nodes", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();

         int32_t snmpMethods = m_snmpSecurity.getAuthMethod() | (m_snmpSecurity.getPrivMethod() << 8);
         TCHAR ipAddr[64], cacheMode[16], compressionMode[16], hardwareId[HARDWARE_ID_LENGTH * 2 + 1], routerId[16];

         const TCHAR *icmpPollMode;
         switch(m_icmpStatCollectionMode)
         {
            case IcmpStatCollectionMode::ON:
               icmpPollMode = L"1";
               break;
            case IcmpStatCollectionMode::OFF:
               icmpPollMode = L"2";
               break;
            default:
               icmpPollMode = L"0";
               break;
         }

         const TCHAR *agentCertMappingMethod;
         switch(m_agentCertMappingMethod)
         {
            case MAP_CERTIFICATE_BY_CN:
               agentCertMappingMethod = L"2";
               break;
            case MAP_CERTIFICATE_BY_PUBKEY:
               agentCertMappingMethod = L"1";
               break;
            case MAP_CERTIFICATE_BY_TEMPLATE_ID:
               agentCertMappingMethod = L"3";
               break;
            default:
               agentCertMappingMethod = L"0";
               break;
         }

         wchar_t oidText[256];

         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_ipAddress.toString(ipAddr), DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_primaryHostName, DB_BIND_TRANSIENT);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_snmpPort);
         DBBind(hStmt, 4, DB_SQLTYPE_BIGINT, m_capabilities);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_snmpVersion));
         DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpSecurity.getAuthName()), DB_BIND_DYNAMIC);
         DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_agentPort);
         DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, m_agentSecret, DB_BIND_STATIC);
         DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, m_snmpObjectId.toString(oidText, 256), DB_BIND_STATIC);
         DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, m_sysDescription, DB_BIND_STATIC);
         DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, m_agentVersion, DB_BIND_STATIC);
         DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, m_platformName, DB_BIND_STATIC);
         DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, m_pollerNode);
         DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, m_zoneUIN);
         DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, m_agentProxy);
         DBBind(hStmt, 16, DB_SQLTYPE_INTEGER, m_snmpProxy);
         DBBind(hStmt, 17, DB_SQLTYPE_INTEGER, m_icmpProxy);
         DBBind(hStmt, 18, DB_SQLTYPE_INTEGER, m_requiredPollCount);
         DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, m_nUseIfXTable);
         DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpSecurity.getAuthPassword()), DB_BIND_DYNAMIC);
         DBBind(hStmt, 21, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpSecurity.getPrivPassword()), DB_BIND_DYNAMIC);
         DBBind(hStmt, 22, DB_SQLTYPE_INTEGER, snmpMethods);
         DBBind(hStmt, 23, DB_SQLTYPE_VARCHAR, m_sysName, DB_BIND_STATIC, 127);
         DBBind(hStmt, 24, DB_SQLTYPE_VARCHAR, m_baseBridgeAddress);
         DBBind(hStmt, 25, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_downSince));
         DBBind(hStmt, 26, DB_SQLTYPE_VARCHAR, m_driver->getName(), DB_BIND_STATIC);
         DBBind(hStmt, 27, DB_SQLTYPE_VARCHAR, m_rackImageFront);   // rack image front
         DBBind(hStmt, 28, DB_SQLTYPE_INTEGER, m_rackPosition); // rack position
         DBBind(hStmt, 29, DB_SQLTYPE_INTEGER, m_rackHeight);   // device height in rack units
         DBBind(hStmt, 30, DB_SQLTYPE_INTEGER, m_physicalContainer);   // rack ID
         DBBind(hStmt, 31, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_bootTime));
         DBBind(hStmt, 32, DB_SQLTYPE_VARCHAR, IntegerToString(m_agentCacheMode, cacheMode), DB_BIND_STATIC, 1);
         DBBind(hStmt, 33, DB_SQLTYPE_VARCHAR, m_sysContact, DB_BIND_STATIC, 127);
         DBBind(hStmt, 34, DB_SQLTYPE_VARCHAR, m_sysLocation, DB_BIND_STATIC, 255);
         DBBind(hStmt, 35, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastAgentCommTime));
         DBBind(hStmt, 36, DB_SQLTYPE_BIGINT, m_syslogMessageCount);
         DBBind(hStmt, 37, DB_SQLTYPE_BIGINT, m_snmpTrapCount);
         DBBind(hStmt, 38, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_type));
         DBBind(hStmt, 39, DB_SQLTYPE_VARCHAR, m_subType, DB_BIND_STATIC);
         DBBind(hStmt, 40, DB_SQLTYPE_VARCHAR, m_sshLogin, DB_BIND_STATIC, 63);
         DBBind(hStmt, 41, DB_SQLTYPE_VARCHAR, m_sshPassword, DB_BIND_STATIC, 63);
         DBBind(hStmt, 42, DB_SQLTYPE_INTEGER, m_sshKeyId);
         DBBind(hStmt, 43, DB_SQLTYPE_INTEGER, m_sshPort);
         DBBind(hStmt, 44, DB_SQLTYPE_INTEGER, m_sshProxy);
         DBBind(hStmt, 45, DB_SQLTYPE_INTEGER, m_portRowCount);
         DBBind(hStmt, 46, DB_SQLTYPE_INTEGER, m_portNumberingScheme);
         DBBind(hStmt, 47, DB_SQLTYPE_VARCHAR, IntegerToString(m_agentCompressionMode, compressionMode), DB_BIND_STATIC, 1);
         DBBind(hStmt, 48, DB_SQLTYPE_VARCHAR, m_tunnelId);
         DBBind(hStmt, 49, DB_SQLTYPE_VARCHAR, m_lldpNodeId, DB_BIND_STATIC);
         DBBind(hStmt, 50, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_failTimeSNMP));
         DBBind(hStmt, 51, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_failTimeAgent));
         DBBind(hStmt, 52, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_failTimeSSH));
         DBBind(hStmt, 53, DB_SQLTYPE_INTEGER, m_rackOrientation);
         DBBind(hStmt, 54, DB_SQLTYPE_VARCHAR, m_rackImageRear);
         DBBind(hStmt, 55, DB_SQLTYPE_VARCHAR, m_agentId);
         DBBind(hStmt, 56, DB_SQLTYPE_VARCHAR, m_agentCertSubject, DB_BIND_STATIC, MAX_CERT_MAPPING_DATA_LENGTH);
         DBBind(hStmt, 57, DB_SQLTYPE_VARCHAR, m_hypervisorType, DB_BIND_STATIC);
         DBBind(hStmt, 58, DB_SQLTYPE_VARCHAR, m_hypervisorInfo, DB_BIND_STATIC);
         DBBind(hStmt, 59, DB_SQLTYPE_VARCHAR, icmpPollMode, DB_BIND_STATIC);
         DBBind(hStmt, 60, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, m_chassisPlacementConf, DB_BIND_STATIC);
         DBBind(hStmt, 61, DB_SQLTYPE_VARCHAR, m_vendor, DB_BIND_STATIC, 127);
         DBBind(hStmt, 62, DB_SQLTYPE_VARCHAR, m_productCode, DB_BIND_STATIC, 31);
         DBBind(hStmt, 63, DB_SQLTYPE_VARCHAR, m_productName, DB_BIND_STATIC, 127);
         DBBind(hStmt, 64, DB_SQLTYPE_VARCHAR, m_productVersion, DB_BIND_STATIC, 15);
         DBBind(hStmt, 65, DB_SQLTYPE_VARCHAR, m_serialNumber, DB_BIND_STATIC, 127);
         DBBind(hStmt, 66, DB_SQLTYPE_INTEGER, m_cipDeviceType);
         DBBind(hStmt, 67, DB_SQLTYPE_INTEGER, m_cipStatus);
         DBBind(hStmt, 68, DB_SQLTYPE_INTEGER, m_cipState);
         DBBind(hStmt, 69, DB_SQLTYPE_INTEGER, m_eipProxy);
         DBBind(hStmt, 70, DB_SQLTYPE_INTEGER, m_eipPort);
         DBBind(hStmt, 71, DB_SQLTYPE_VARCHAR, BinToStr(m_hardwareId.value(), HARDWARE_ID_LENGTH, hardwareId), DB_BIND_STATIC);
         DBBind(hStmt, 72, DB_SQLTYPE_INTEGER, m_cipVendorCode);
         DBBind(hStmt, 73, DB_SQLTYPE_VARCHAR, agentCertMappingMethod, DB_BIND_STATIC);
         DBBind(hStmt, 74, DB_SQLTYPE_VARCHAR, m_agentCertMappingData, DB_BIND_STATIC, MAX_CERT_MAPPING_DATA_LENGTH);
         DBBind(hStmt, 75, DB_SQLTYPE_VARCHAR, m_snmpSecurity.getAuthoritativeEngine().toString(), DB_BIND_TRANSIENT);
         DBBind(hStmt, 76, DB_SQLTYPE_VARCHAR, m_snmpSecurity.getContextEngine().toString(), DB_BIND_TRANSIENT);
         DBBind(hStmt, 77, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, m_syslogCodepage, DB_BIND_STATIC);
         DBBind(hStmt, 78, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, m_snmpCodepage, DB_BIND_STATIC);
         if (m_ospfRouterId != 0)
            DBBind(hStmt, 79, DB_SQLTYPE_VARCHAR, IpToStr(m_ospfRouterId, routerId), DB_BIND_STATIC);
         else
            DBBind(hStmt, 79, DB_SQLTYPE_VARCHAR, _T(""), DB_BIND_STATIC);
         DBBind(hStmt, 80, DB_SQLTYPE_INTEGER, m_mqttProxy);
         DBBind(hStmt, 81, DB_SQLTYPE_INTEGER, m_modbusProxy);
         DBBind(hStmt, 82, DB_SQLTYPE_INTEGER, m_modbusTcpPort);
         DBBind(hStmt, 83, DB_SQLTYPE_INTEGER, m_modbusUnitId);
         DBBind(hStmt, 84, DB_SQLTYPE_VARCHAR, m_vncPassword, DB_BIND_STATIC, 63);
         DBBind(hStmt, 85, DB_SQLTYPE_INTEGER, m_vncPort);
         DBBind(hStmt, 86, DB_SQLTYPE_INTEGER, m_vncProxy);
         DBBind(hStmt, 87, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_pathCheckResult.reason));
         DBBind(hStmt, 88, DB_SQLTYPE_INTEGER, m_pathCheckResult.rootCauseNodeId);
         DBBind(hStmt, 89, DB_SQLTYPE_INTEGER, m_pathCheckResult.rootCauseInterfaceId);
         DBBind(hStmt, 90, DB_SQLTYPE_BIGINT, m_expectedCapabilities);
         StringList lastEvents;
         for (int i = 0; i < MAX_LAST_EVENTS; i++)
         {
            lastEvents.add(m_lastEvents[i]);
         }
         DBBind(hStmt, 91, DB_SQLTYPE_VARCHAR, lastEvents.join(L";"), DB_BIND_DYNAMIC);
         DBBind(hStmt, 92, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_decommissionTime));
         if (m_snmpTrapSecurity != nullptr)
         {
            int32_t trapMethods = m_snmpTrapSecurity->getAuthMethod() | (m_snmpTrapSecurity->getPrivMethod() << 8);
            DBBind(hStmt, 93, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_snmpTrapVersion));
            DBBind(hStmt, 94, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpTrapSecurity->getAuthName()), DB_BIND_DYNAMIC);
            DBBind(hStmt, 95, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpTrapSecurity->getAuthPassword()), DB_BIND_DYNAMIC);
            DBBind(hStmt, 96, DB_SQLTYPE_VARCHAR, WideStringFromMBString(m_snmpTrapSecurity->getPrivPassword()), DB_BIND_DYNAMIC);
            DBBind(hStmt, 97, DB_SQLTYPE_INTEGER, trapMethods);
         }
         else
         {
            DBBind(hStmt, 93, DB_SQLTYPE_INTEGER, static_cast<int32_t>(0));
            DBBind(hStmt, 94, DB_SQLTYPE_VARCHAR, L"", DB_BIND_STATIC);
            DBBind(hStmt, 95, DB_SQLTYPE_VARCHAR, L"", DB_BIND_STATIC);
            DBBind(hStmt, 96, DB_SQLTYPE_VARCHAR, L"", DB_BIND_STATIC);
            DBBind(hStmt, 97, DB_SQLTYPE_INTEGER, static_cast<int32_t>(0));
         }
         wchar_t eipAddr[64];
         DBBind(hStmt, 98, DB_SQLTYPE_VARCHAR, m_eipAddress.isValidUnicast() ? m_eipAddress.toString(eipAddr) : nullptr, DB_BIND_STATIC);
         DBBind(hStmt, 99, DB_SQLTYPE_VARCHAR, m_agentPlatformName, DB_BIND_STATIC);
         DBBind(hStmt, 100, DB_SQLTYPE_VARCHAR, m_stpBridgeId);
         DBBind(hStmt, 101, DB_SQLTYPE_INTEGER, m_netconfProxy);
         DBBind(hStmt, 102, DB_SQLTYPE_INTEGER, m_netconfPort);
         DBBind(hStmt, 103, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_failTimeNetconf));
         TCHAR agentTlsMode[16], agentCertFingerprint[SHA256_DIGEST_SIZE * 2 + 1];
         DBBind(hStmt, 104, DB_SQLTYPE_VARCHAR, IntegerToString(m_agentTlsMode, agentTlsMode), DB_BIND_STATIC, 1);
         if (m_agentCertFingerprintSet)
            DBBind(hStmt, 105, DB_SQLTYPE_VARCHAR, BinToStr(m_agentCertFingerprint, SHA256_DIGEST_SIZE, agentCertFingerprint), DB_BIND_STATIC);
         else
            DBBind(hStmt, 105, DB_SQLTYPE_VARCHAR, _T(""), DB_BIND_STATIC);
         DBBind(hStmt, 106, DB_SQLTYPE_INTEGER, m_bacnetPort);
         DBBind(hStmt, 107, DB_SQLTYPE_INTEGER, m_bacnetDeviceInstance);
         DBBind(hStmt, 108, DB_SQLTYPE_INTEGER, m_bacnetProxy);
         DBBind(hStmt, 109, DB_SQLTYPE_INTEGER, m_id);

         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);

         if (success)
         {
            m_savedDownSince = m_downSince;
         }

         unlockProperties();
      }
      else
      {
         success = false;
      }
   }

   if (success && (m_saveFlags & MODIFY_COMPONENTS))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM node_components WHERE node_id=?");
      lockProperties();
      if (success && (m_components != nullptr))
      {
         const Component *root = m_components->getRoot();
         if (root != nullptr)
         {
            DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO node_components (node_id,component_index,parent_index,position,component_class,if_index,name,description,model,serial_number,vendor,firmware) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)");
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
               success = SaveComponent(hStmt, root);
               DBFreeStatement(hStmt);
            }
            else
            {
               success = false;
            }
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_SOFTWARE_INVENTORY))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM software_inventory WHERE node_id=?");
      lockProperties();
      if ((m_softwarePackages != nullptr) && !m_softwarePackages->isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb,
                  L"INSERT INTO software_inventory (node_id,package_id,name,version,user_name,vendor,install_date,url,description,uninstall_key) VALUES (?,?,?,?,?,?,?,?,?,?)",
                  m_softwarePackages->size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && (i < m_softwarePackages->size()); i++)
               success = m_softwarePackages->get(i)->saveToDatabase(hStmt);
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_HARDWARE_INVENTORY))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM hardware_inventory WHERE node_id=?"));
      lockProperties();
      if (success && (m_hardwareComponents != nullptr) && !m_hardwareComponents->isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb,
                  _T("INSERT INTO hardware_inventory (node_id,category,component_index,hw_type,vendor,model,location,capacity,part_number,serial_number,description) VALUES (?,?,?,?,?,?,?,?,?,?,?)"),
                  m_hardwareComponents->size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && i < m_hardwareComponents->size(); i++)
               success = m_hardwareComponents->get(i)->saveToDatabase(hStmt);
            DBFreeStatement(hStmt);
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_FIRMWARE))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM object_firmware WHERE object_id=?");
      lockProperties();
      if (success && !m_firmware.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb,
                  L"INSERT INTO object_firmware (object_id,sequence_number,component_index,fw_role,name,platform,version,raw_version) VALUES (?,?,?,?,?,?,?,?)",
                  m_firmware.size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && i < m_firmware.size(); i++)
            {
               const FirmwareInfo *fw = m_firmware.get(i);
               wchar_t role[2] = { static_cast<wchar_t>(static_cast<int>(fw->role) + L'0'), 0 };
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
               DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, fw->componentIndex);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, role, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, fw->name, DB_BIND_STATIC);
               DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, fw->platform, DB_BIND_STATIC);
               DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, fw->version, DB_BIND_STATIC);
               DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, fw->raw, DB_BIND_STATIC);
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_SNMP_AGENT_LIST))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM node_snmp_agents WHERE node_id=?");
      lockProperties();
      if (success && !m_additionalSnmpAgents.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb,
                  L"INSERT INTO node_snmp_agents (node_id,name,ip_addr,port,snmp_version,auth_name,auth_password,priv_password,usm_methods,context_name) VALUES (?,?,?,?,?,?,?,?,?,?)",
                  m_additionalSnmpAgents.size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && (i < m_additionalSnmpAgents.size()); i++)
               success = m_additionalSnmpAgents.get(i)->saveToDatabase(hStmt);
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_OSPF_AREAS))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM ospf_areas WHERE node_id=?"));
      lockProperties();
      if (success && !m_ospfAreas.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO ospf_areas (node_id,area_id) VALUES (?,?)"));
         if (hStmt != nullptr)
         {
            TCHAR areaId[16];
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_ospfAreas.size()) && success; i++)
            {
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, IpToStr(m_ospfAreas.get(i)->id, areaId), DB_BIND_STATIC);
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_OSPF_NEIGHBORS))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM ospf_neighbors WHERE node_id=?"));
      lockProperties();
      if (success && !m_ospfNeighbors.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO ospf_neighbors (node_id,router_id,area_id,ip_address,remote_node_id,if_index,is_virtual,neighbor_state) VALUES (?,?,?,?,?,?,?,?)"));
         if (hStmt != nullptr)
         {
            TCHAR routerId[16], areaId[16];
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_ospfNeighbors.size()) && success; i++)
            {
               OSPFNeighbor *n = m_ospfNeighbors.get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, IpToStr(n->routerId, routerId), DB_BIND_STATIC);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, n->isVirtual ? IpToStr(n->areaId, areaId) : nullptr, DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, n->ipAddress);
               DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, n->nodeId);
               DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, n->ifIndex);
               DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, n->isVirtual ? _T("1") : _T("0"), DB_BIND_STATIC);
               DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, static_cast<int32_t>(n->state));
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_LINK_LAYER_NEIGHBORS))
   {
      success = executeQueryOnObject(hdb, L"DELETE FROM link_layer_observations WHERE node_id=?");
      if (success)
         success = executeQueryOnObject(hdb, L"DELETE FROM link_layer_neighbors WHERE node_id=?");
      if (success)
      {
         shared_ptr<LinkLayerNeighbors> nbs = getLinkLayerNeighbors();
         if (nbs != nullptr)
            success = nbs->saveToDatabase(hdb, m_id);
      }
   }

   // Save ICMP pollers
   if (success && (m_saveFlags & MODIFY_ICMP_POLL_SETTINGS))
   {
      lockProperties();

      success = executeQueryOnObject(hdb, L"DELETE FROM icmp_statistics WHERE object_id=?");
      if (success && isIcmpStatCollectionEnabled() && (m_icmpStatCollectors != nullptr) && !m_icmpStatCollectors->isEmpty())
      {
         success = (m_icmpStatCollectors->forEach(
            [hdb, this] (const TCHAR *target, IcmpStatCollector *collector) -> EnumerationCallbackResult
            {
               return collector->saveToDatabase(hdb, m_id, target) ? _CONTINUE : _STOP;
            }) == _CONTINUE);
      }

      if (success)
         success = executeQueryOnObject(hdb, L"DELETE FROM icmp_target_address_list WHERE node_id=?");

      if (success && !m_icmpTargets.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO icmp_target_address_list (node_id,ip_addr) VALUES (?,?)", m_icmpTargets.size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && i < m_icmpTargets.size(); i++)
            {
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_icmpTargets.get(i));
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }

      unlockProperties();
   }

   if (success && (m_saveFlags & MODIFY_RADIO_INTERFACES))
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM radios WHERE owner_id=?"));
      lockProperties();
      if (success && (m_radioInterfaces != nullptr) && !m_radioInterfaces->isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO radios (owner_id,radio_index,if_index,name,bssid,ssid,frequency,band,channel,power_dbm,power_mw) VALUES (?,?,?,?,?,?,?,?,?,?,?)"));
         if (hStmt != nullptr)
         {
            TCHAR bssid[16];
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; (i < m_radioInterfaces->size()) && success; i++)
            {
               RadioInterfaceInfo *rif = m_radioInterfaces->get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, rif->index);
               DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, rif->ifIndex);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, rif->name, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, BinToStr(rif->bssid, MAC_ADDR_LENGTH, bssid), DB_BIND_STATIC);
               DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, rif->ssid, DB_BIND_STATIC);
               DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, rif->frequency);
               DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, rif->band);
               DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, rif->channel);
               DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, rif->powerDBm);
               DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, rif->powerMW);
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockProperties();
   }

   return success;
}

/**
 * Save runtime data to database. Called only on server shutdown to save
 * less important but frequently changing runtime data when it is not feasible
 * to mark object as modified on each change of such data.
 */
bool Node::saveRuntimeData(DB_HANDLE hdb)
{
   if (!super::saveRuntimeData(hdb))
      return false;

   lockProperties();
   if (isIcmpStatCollectionEnabled() && (m_icmpStatCollectors != nullptr) && !m_icmpStatCollectors->isEmpty())
   {
      if (m_icmpStatCollectors->forEach(
         [hdb, this] (const TCHAR *target, IcmpStatCollector *collector) -> EnumerationCallbackResult
         {
            return collector->saveToDatabase(hdb, m_id, target) ? _CONTINUE : _STOP;
         }) == _STOP)
      {
         unlockProperties();
         return false;
      }
   }

   unlockProperties();

   DB_STATEMENT hStmt = DBPrepare(hdb, _T("UPDATE nodes SET last_agent_comm_time=?,syslog_msg_count=?,snmp_trap_count=?,snmp_engine_id=?,snmp_context_engine_id=?,down_since=? WHERE id=?"));
   if (hStmt == nullptr)
      return false;

   lockProperties();
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastAgentCommTime));
   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, m_syslogMessageCount);
   DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, m_snmpTrapCount);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_snmpSecurity.getAuthoritativeEngine().toString(), DB_BIND_TRANSIENT);
   DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_snmpSecurity.getContextEngine().toString(), DB_BIND_TRANSIENT);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_downSince));
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_id);
   m_savedDownSince = m_downSince;
   unlockProperties();

   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);

   return success;
}

/**
 * Delete object from database
 */
bool Node::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM nodes WHERE id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM nsmap WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM icmp_statistics WHERE object_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM icmp_target_address_list WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM software_inventory WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM hardware_inventory WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM object_firmware WHERE object_id=?");
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM node_components WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM ospf_areas WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM ospf_neighbors WHERE node_id=?"));
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM link_layer_observations WHERE node_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM link_layer_neighbors WHERE node_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM node_snmp_agents WHERE node_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM agent_config_cache WHERE node_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM device_configs WHERE node_id=?");
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM radios WHERE owner_id=?"));
   return success;
}

/**
 * Find MAC address in node's ARP cache. If there is no valid cached version of ARP cache,
 * attempt to read single ARP record instead of retrieving full ARP cache.
 */
MacAddress Node::findMacAddressInArpCache(const InetAddress& ipAddr)
{
   if (ipAddr.getFamily() != AF_INET)
      return MacAddress::NONE;

   TCHAR ipAddrText[64];
   ipAddr.toString(ipAddrText);
   nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): Search MAC address for IP address %s"), m_name, m_id, ipAddrText);

   shared_ptr<ArpCache> arpCache;
   lockProperties();
   if ((m_arpCache != nullptr) && (m_arpCache->timestamp() > time(nullptr) - 3600))
   {
      arpCache = m_arpCache;
   }
   unlockProperties();
   if (arpCache != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): using cached ARP table"), m_name, m_id);
      const ArpEntry *e = arpCache->findByIP(ipAddr);
      if (e != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): MAC address %s for IP address %s found in cached ARP table"),
               m_name, m_id, e->macAddr.toString().cstr(), ipAddrText);
         return e->macAddr;
      }
      return MacAddress::NONE;
   }

   MacAddress macAddr;
   if (isSNMPSupported())
   {
      // Find matching interface
      shared_ptr<Interface> iface = findInterfaceInSameSubnet(ipAddr);
      if (iface != nullptr)
      {
         SNMP_Transport *snmp = createSnmpTransport();
         if (snmp != nullptr)
         {
            uint32_t oid[] = { 1, 3, 6, 1, 2, 1, 4, 22, 1, 2, 0, 0, 0, 0, 0 };
            oid[10] = iface->getIfIndex();
            ipAddr.toOID(&oid[11]);

            SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
            request.bindVariable(new SNMP_Variable(oid, sizeof(oid) / sizeof(uint32_t)));

            SNMP_PDU *response;
            if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
            {
               SNMP_Variable *v = response->getVariable(0);
               if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
               {
                  macAddr = v->getValueAsMACAddr();
                  nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): found MAC address %s  for IP address %s using direct SNMP request"),
                        m_name, m_id, macAddr.toString().cstr(), ipAddrText);
               }
               delete response;
            }
            delete snmp;
         }
      }
   }
   else if (isNativeAgent())
   {
      arpCache = getArpCache();
      if (arpCache != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): ARP cache retrieved from node"), m_name, m_id);
         const ArpEntry *e = arpCache->findByIP(ipAddr);
         if (e != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Node::findMacAddressInArpCache(%s [%u]): MAC address %s for IP address %s found in retrieved ARP table"),
                  m_name, m_id, e->macAddr.toString().cstr(), ipAddrText);
            return e->macAddr;
         }
         return MacAddress::NONE;
      }
   }

   return macAddr;
}

/**
 * Get ARP cache from node
 */
shared_ptr<ArpCache> Node::getArpCache(bool forceRead)
{
   nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Requested ARP cache for node %s [%u] (forceRead=%s)"), m_name, m_id, BooleanToString(forceRead));

   shared_ptr<ArpCache> arpCache;
   if (!forceRead)
   {
      lockProperties();
      if ((m_arpCache != nullptr) && (m_arpCache->timestamp() > time(nullptr) - 3600))
      {
         arpCache = m_arpCache;
      }
      unlockProperties();
      if (arpCache != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Valid ARP cache found for node %s [%u] (%d entries)"), m_name, m_id, arpCache->size());
         return arpCache;
      }
   }

   if (m_capabilities & NC_IS_LOCAL_MGMT)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Reading local ARP cache for node %s [%u]"), m_name, m_id);
      arpCache = GetLocalArpCache();
   }
   else if (m_capabilities & NC_IS_NATIVE_AGENT)
   {
      shared_ptr<AgentConnectionEx> conn = getAgentConnection();
      if (conn != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Reading ARP cache for node %s [%u] via agent"), m_name, m_id);
         arpCache = conn->getArpCache();
      }
   }
   else
   {
      NodeDeviceContext context(self());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Reading ARP cache for node %s [%u] via device driver %s"), m_name, m_id, driver.first->getName());
         arpCache = driver.first->getArpCache(&context, driver.second.get());
      }
   }

   if (arpCache != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Read ARP cache from node %s [%u] (%d entries)"), m_name, m_id, arpCache->size());
      arpCache->dumpToLog();

      lockProperties();
      m_arpCache = arpCache;
      unlockProperties();
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_ARP, 6, _T("Cannot read ARP cache from node %s [%u]"), m_name, m_id);
   }
   return arpCache;
}

/**
 * Get list of interfaces from node
 * @return Dynamically allocated list of interfaces. Must be freed by the caller.
 */
InterfaceList *Node::getInterfaceList()
{
   InterfaceList *ifList = nullptr;

   if ((m_capabilities & NC_IS_NATIVE_AGENT) && (!(m_flags & NF_DISABLE_NXCP)))
   {
      shared_ptr<AgentConnectionEx> conn = getAgentConnection();
      if (conn != nullptr)
      {
         ifList = conn->getInterfaceList();
      }
   }
   if ((ifList == nullptr) && (m_capabilities & NC_IS_LOCAL_MGMT))
   {
      ifList = GetLocalInterfaceList();
   }
   if (ifList == nullptr)
   {
      NodeDeviceContext context(self());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         bool useIfXTable;
         if (m_nUseIfXTable == IFXTABLE_DEFAULT)
         {
            useIfXTable = ConfigReadBoolean(_T("Objects.Interfaces.UseIfXTable"), true);
         }
         else
         {
            useIfXTable = (m_nUseIfXTable == IFXTABLE_ENABLED);
         }

         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, L"Node::getInterfaceList(node=%s [%u]): calling driver %s (useIfXTable=%s)",
                  m_name, m_id, driver.first->getName(), BooleanToString(useIfXTable));
         ifList = driver.first->getInterfaces(&context, this, driver.second.get(), useIfXTable);
         if (ifList != nullptr)
         {
            SNMP_Transport *snmpTransport = context.getSNMPTransport();
            if ((snmpTransport != nullptr) && ConfigReadBoolean(L"Objects.Interfaces.IgnoreIfNotPresent", false))
            {
               uint32_t oid[11] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 8, 0 };
               for(int i = 0; i < ifList->size(); i++)
               {
                  InterfaceInfo *ifInfo = ifList->get(i);
                  oid[10] = ifInfo->index;
                  uint32_t state = 0;
                  if (SnmpGetEx(snmpTransport, nullptr, oid, 11, &state, sizeof(uint32_t), 0) == SNMP_ERR_SUCCESS)
                  {
                     if (state == 6) // not present
                     {
                        sendPollerMsg(_T("   Interface \"%s\" (ifIndex = %u) ignored because it is in NOT PRESENT state"), ifInfo->name, ifInfo->index);
                        nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::getInterfaceList(node=%s [%u]): interface \"%s\" ifIndex=%u ignored because it is in NOT PRESENT state"),
                           m_name, m_id, ifInfo->name, ifInfo->index);
                        ifList->remove(i);
                        i--;
                     }
                  }
               }
            }

            if (m_capabilities & NC_IS_BRIDGE)
            {
               // Map port numbers from dot1dBasePortTable to interface indexes
               StructArray<BridgePort> *bridgePorts = driver.first->getBridgePorts(&context, this, driver.second.get());
               if (bridgePorts != nullptr)
               {
                  for(int i = 0; i < bridgePorts->size(); i++)
                  {
                     BridgePort *p = bridgePorts->get(i);
                     InterfaceInfo *ifInfo = ifList->findByIfIndex(p->ifIndex);
                     if (ifInfo != nullptr)
                        ifInfo->bridgePort = p->portNumber;
                  }
                  delete bridgePorts;
               }
            }
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::getInterfaceList(node=%s [%u]): device driver cannot be used with available transports"), m_name, m_id);
      }
   }

   if (ifList != nullptr)
   {
      checkInterfaceNames(ifList);
      addVrrpInterfaces(ifList);
   }

   return ifList;
}

/**
 * Add VRRP interfaces to interface list
 */
void Node::addVrrpInterfaces(InterfaceList *ifList)
{
   int i, j, k;
   TCHAR buffer[32];

   lockProperties();
   if (m_vrrpInfo != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::addVrrpInterfaces(node=%s [%u]): m_vrrpInfo->size()=%d"), m_name, m_id, m_vrrpInfo->size());

      for(i = 0; i < m_vrrpInfo->size(); i++)
      {
         VrrpRouter *router = m_vrrpInfo->getRouter(i);
         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::addVrrpInterfaces(node=%s [%u]): vrouter %d state=%d"), m_name, m_id, i, router->getState());
         if (router->getState() != VRRP_STATE_MASTER)
            continue;   // Do not add interfaces if router is not in master state

         // Get netmask for this VR
         int maskBits = 0;
         for(j = 0; j < ifList->size(); j++)
         {
            InterfaceInfo *iface = ifList->get(j);
            if (iface->index == router->getIfIndex())
            {
               for(int k = 0; k < iface->ipAddrList.size(); k++)
               {
                  const InetAddress& addr = iface->ipAddrList.get(k);
                  if (addr.getSubnetAddress().contains(router->getVip(0)))
                  {
                     maskBits = addr.getMaskBits();
                  }
               }
               break;
            }
         }

         // Walk through all VR virtual IPs
         for(j = 0; j < router->getVipCount(); j++)
         {
            uint32_t vip = router->getVip(j);
            nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::addVrrpInterfaces(node=%s [%u]): checking VIP %s@%d"), m_name, m_id, IpToStr(vip, buffer), i);
            if (vip != 0)
            {
               for(k = 0; k < ifList->size(); k++)
                  if (ifList->get(k)->hasAddress(vip))
                     break;
               if (k == ifList->size())
               {
                  InterfaceInfo *iface = new InterfaceInfo(0);
                  _sntprintf(iface->name, MAX_DB_STRING, _T("vrrp.%u.%u.%d"), router->getId(), router->getIfIndex(), j);
                  memcpy(iface->macAddr, router->getVirtualMacAddr(), MAC_ADDR_LENGTH);
                  InetAddress addr(vip);
                  addr.setMaskBits(maskBits);
                  iface->ipAddrList.add(addr);
                  ifList->add(iface);
                  nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::addVrrpInterfaces(node=%s [%u]): added interface %s"), m_name, m_id, iface->name);
               }
            }
         }
      }
   }
   unlockProperties();
}

/**
 * Find interface by index.
 *
 * @param ifIndex interface index to match
 * @return pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByIndex(uint32_t ifIndex) const
{
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      if (getChildList().get(i)->getObjectClass() == OBJECT_INTERFACE)
      {
         auto iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         if (iface->getIfIndex() == ifIndex)
         {
            unlockChildList();
            return iface;
         }
      }
   unlockChildList();
   return shared_ptr<Interface>();
}

/**
 * Find interface by name or description
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByName(const TCHAR *name) const
{
   if ((name == nullptr) || (name[0] == 0))
      return shared_ptr<Interface>();

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      if (getChildList().get(i)->getObjectClass() == OBJECT_INTERFACE)
      {
         auto iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         if (!_tcsicmp(iface->getIfName(), name) || !_tcsicmp(iface->getDescription(), name) || !_tcsicmp(iface->getName(), name))
         {
            unlockChildList();
            return iface;
         }
      }
   unlockChildList();
   return shared_ptr<Interface>();
}

/**
 * Find interface by alias
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByAlias(const TCHAR *alias) const
{
   if ((alias == nullptr) || (alias[0] == 0))
      return shared_ptr<Interface>();

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      if (getChildList().get(i)->getObjectClass() == OBJECT_INTERFACE)
      {
         auto iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         if (!_tcsicmp(iface->getAlias(), alias))
         {
            unlockChildList();
            return iface;
         }
      }
   unlockChildList();
   return shared_ptr<Interface>();
}

/**
 * Find interface by physical location
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByLocation(const InterfacePhysicalLocation& location) const
{
   if (!location.valid)
      return shared_ptr<Interface>();

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
      if (getChildList().get(i)->getObjectClass() == OBJECT_INTERFACE)
      {
         auto iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         if (iface->isPhysicalPort() && iface->getPhysicalLocation().equals(location))
         {
            unlockChildList();
            return iface;
         }
      }
   unlockChildList();
   return shared_ptr<Interface>();
}

/**
 * Find interface by MAC address
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByMAC(const MacAddress& macAddr) const
{
   shared_ptr<Interface> iface;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
          static_cast<Interface*>(curr)->getMacAddress().equals(macAddr))
      {
         iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return iface;
}

/**
 * Find interface by IP address
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceByIP(const InetAddress& addr) const
{
   shared_ptr<Interface> iface;

   if (!addr.isValid())
      return iface;

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
          static_cast<Interface*>(curr)->hasIpAddress(addr))
      {
         iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return iface;
}

/**
 * Find interface by IP subnet
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceBySubnet(const InetAddress& subnet) const
{
   shared_ptr<Interface> iface;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
          static_cast<Interface*>(curr)->hasAddressInSubnet(subnet))
      {
         iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return iface;
}

/**
 * Find interface on this node that is in same subnet as given interface (using mask bits from interface object on node).
 * Returns pointer to interface object or nullptr if appropriate interface couldn't be found
 */
shared_ptr<Interface> Node::findInterfaceInSameSubnet(const InetAddress& addr) const
{
   shared_ptr<Interface> iface;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
          static_cast<Interface*>(curr)->hasAddressInSameSubnet(addr))
      {
         iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return iface;
}

/**
 * Find interface by bridge port number
 */
shared_ptr<Interface> Node::findBridgePort(uint32_t bridgePortNumber) const
{
   shared_ptr<Interface> iface;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) && (static_cast<Interface*>(curr)->getBridgePortNumber() == bridgePortNumber))
      {
         iface = static_pointer_cast<Interface>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return iface;
}

/**
 * Find connection point for node
 */
shared_ptr<NetObj> Node::findConnectionPoint(UINT32 *localIfId, BYTE *localMacAddr, int *type)
{
   shared_ptr<NetObj> cp;

   // Child list should not be locked during search: search in forwarding databases covers all nodes, including this one
   unique_ptr<SharedObjectArray<NetObj>> interfaces = getChildren(OBJECT_INTERFACE);

   // First pass: interfaces with known link layer peer - direct connection information
   // from topology poll takes precedence over the FDB heuristic
   for(int i = 0; i < interfaces->size(); i++)
   {
      auto iface = static_cast<Interface*>(interfaces->get(i));
      if (iface->getPeerInterfaceId() != 0)
      {
         shared_ptr<NetObj> peerIface = FindObjectById(iface->getPeerInterfaceId(), OBJECT_INTERFACE);
         if (peerIface != nullptr)
         {
            *localIfId = iface->getId();
            memcpy(localMacAddr, iface->getMacAddress().value(), MAC_ADDR_LENGTH);
            *type = CP_TYPE_DIRECT;
            cp = peerIface;
            break;
         }
      }
   }

   // Second pass: search for interface MAC addresses in switch forwarding databases
   if (cp == nullptr)
   {
      for(int i = 0; i < interfaces->size(); i++)
      {
         auto iface = static_cast<Interface*>(interfaces->get(i));
         MacAddress macAddress = iface->getMacAddress();
         cp = FindInterfaceConnectionPoint(macAddress, type);
         if (cp != nullptr)
         {
            *localIfId = iface->getId();
            memcpy(localMacAddr, macAddress.value(), MAC_ADDR_LENGTH);
            break;
         }
      }
   }

   return cp;
}

/**
 * Check if given IP address is one of node's interfaces
 */
bool Node::isMyIP(const InetAddress& addr) const
{
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
          static_cast<Interface*>(curr)->hasIpAddress(addr))
      {
         unlockChildList();
         return true;
      }
   }
   unlockChildList();
   return false;
}

/**
 * Build interface object name based on alias usage settings and actual interface information
 */
static void BuildInterfaceObjectName(TCHAR *ifObjectName, const InterfaceInfo& ifInfo, int useAliases)
{
   // Use interface description if name is not set
   const TCHAR *ifName = (ifInfo.name[0] != 0) ? ifInfo.name : ifInfo.description;

   switch(useAliases)
   {
      case 1:  // Use only alias if available, otherwise name
         _tcslcpy(ifObjectName, (ifInfo.alias[0] != 0) ? ifInfo.alias : ifName, MAX_OBJECT_NAME);
         break;
      case 2:  // Concatenate alias with name
         if (ifInfo.alias[0] != 0)
         {
            _sntprintf(ifObjectName, MAX_OBJECT_NAME, _T("%s (%s)"), ifInfo.alias, ifName);
            ifObjectName[MAX_OBJECT_NAME - 1] = 0;
         }
         else
         {
            _tcslcpy(ifObjectName, ifName, MAX_OBJECT_NAME);
         }
         break;
      case 3:  // Concatenate name with alias
         if (ifInfo.alias[0] != 0)
         {
            _sntprintf(ifObjectName, MAX_OBJECT_NAME, _T("%s (%s)"), ifName, ifInfo.alias);
            ifObjectName[MAX_OBJECT_NAME - 1] = 0;
         }
         else
         {
            _tcslcpy(ifObjectName, ifName, MAX_OBJECT_NAME);
         }
         break;
      default: // Do not use alias
         _tcslcpy(ifObjectName, ifName, MAX_OBJECT_NAME);
         break;
   }
}

/**
 * Create interface object. Can return nullptr if interface creation hook
 * blocks interface creation.
 */
shared_ptr<Interface> Node::createInterfaceObject(const InterfaceInfo& info, bool manuallyCreated, bool fakeInterface, bool syntheticMask)
{
   shared_ptr<Interface> iface;
   if (info.name[0] != 0)
   {
      TCHAR ifObjectName[MAX_OBJECT_NAME];
      BuildInterfaceObjectName(ifObjectName, info, ConfigReadInt(_T("Objects.Interfaces.UseAliases"), 0));
      iface = make_shared<Interface>(ifObjectName, info.name, (info.description[0] != 0) ? info.description : info.name,
               info.index, info.ipAddrList, info.type, m_zoneUIN);
   }
   else
   {
      iface = make_shared<Interface>(info.ipAddrList, m_zoneUIN, syntheticMask);
   }
   iface->setAlias(info.alias);
   iface->setIfAlias(info.alias);
   iface->setMacAddress(MacAddress(info.macAddr, MAC_ADDR_LENGTH), false);
   iface->setBridgePortNumber(info.bridgePort);
   iface->setPhysicalLocation(info.location);
   iface->setPhysicalPortFlag(info.isPhysicalPort);
   iface->setManualCreationFlag(manuallyCreated);
   iface->setExcludeFromTopology(info.excludeFromTopology);
   iface->setMTU(info.mtu);
   iface->setSpeed(info.speed);
   iface->setIfTableSuffix(info.ifTableSuffixLength, info.ifTableSuffix);

   // Expand interface name
   TCHAR expandedName[MAX_OBJECT_NAME];
   iface->expandName(iface->getName(), expandedName);
   iface->setName(expandedName);

   int defaultExpectedState = ConfigReadInt(L"Objects.Interfaces.DefaultExpectedState", IF_DEFAULT_EXPECTED_STATE_UP);
   switch(defaultExpectedState)
   {
      case IF_DEFAULT_EXPECTED_STATE_AUTO:
         iface->setExpectedState(fakeInterface ? IF_EXPECTED_STATE_UP : IF_EXPECTED_STATE_AUTO);
         break;
      case IF_DEFAULT_EXPECTED_STATE_IGNORE:
         iface->setExpectedState(IF_EXPECTED_STATE_IGNORE);
         break;
      default:
         iface->setExpectedState(IF_EXPECTED_STATE_UP);
         break;
   }

   // Call hook script if interface is automatically created
   if (!manuallyCreated)
   {
      ScriptVMHandle vm = CreateServerScriptVM(L"Hook::CreateInterface", self());
      if (!vm.isValid())
      {
         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 7, _T("Node::createInterfaceObject(%s [%u]): hook script \"Hook::CreateInterface\" %s"), m_name, m_id, HookScriptLoadErrorToText(vm.failureReason()));
         return iface;
      }

      bool pass;
      vm->setUserData(this);
      NXSL_Value *argv = iface->createNXSLObject(vm);
      if (vm->run(1, &argv))
      {
         pass = vm->getResult()->getValueAsBoolean();
      }
      else
      {
         pass = false;  // Consider hook runtime error as blocking
         ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, vm->getErrorText(), _T("Hook::CreateInterface"));
         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 4, _T("Node::createInterfaceObject(%s [%u]): hook script execution error: %s"), m_name, m_id, vm->getErrorText());
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Runtime error in interface creation hook script for interface \"%s\" (%s)"), iface->getName(), vm->getErrorText());
      }
      vm.destroy();
      nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 6, _T("Node::createInterfaceObject(%s [%u]): interface \"%s\" (ifIndex=%d) %s by filter"),
                m_name, m_id, iface->getName(), info.index, pass ? _T("accepted") : _T("rejected"));
      if (!pass)
      {
         sendPollerMsg(PollOutputLevel::WARNING, _T("   Creation of interface object \"%s\" blocked by filter"), iface->getName());
         iface.reset();
      }
   }
   return iface;
}

/**
 * Create new interface - convenience wrapper
 */
shared_ptr<Interface> Node::createNewInterface(const InetAddress& ipAddr, const MacAddress& macAddr, bool fakeInterface)
{
   InterfaceInfo info(1);
   info.ipAddrList.add(ipAddr);
   if (macAddr.isValid() && (macAddr.length() == MAC_ADDR_LENGTH))
      memcpy(info.macAddr, macAddr.value(), MAC_ADDR_LENGTH);
   return createNewInterface(&info, false, fakeInterface);
}

/**
 * Create new interface
 */
shared_ptr<Interface> Node::createNewInterface(InterfaceInfo *info, bool manuallyCreated, bool fakeInterface)
{
   bool bSyntheticMask = false;
   TCHAR buffer[64];

   nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 5, L"Node::createNewInterface(\"%s\", ifIndex=%u, ifType=%u, bp=%d, location=\"%s\") called for node %s [%u]",
         info->name, info->index, info->type, info->bridgePort, info->location.toString(buffer, 64), m_name, m_id);
   for(int i = 0; i < info->ipAddrList.size(); i++)
   {
      const InetAddress& addr = info->ipAddrList.get(i);
      nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 5, _T("Node::createNewInterface(%s): IP address %s/%d"), info->name, addr.toString(buffer), addr.getMaskBits());
   }

   SharedObjectArray<Subnet> bindList;
   InetAddressList createList;

   // Find subnet(s) to place this node to
   if (info->type != IFTYPE_SOFTWARE_LOOPBACK)
   {
      shared_ptr<Cluster> cluster = getCluster();
      for(int i = 0; i < info->ipAddrList.size(); i++)
      {
         InetAddress addr = info->ipAddrList.get(i);
         bool addToSubnet = addr.isValidUnicast() && !addr.isReserved() && ((cluster == nullptr) || !cluster->isSyncAddr(addr));
         if (addToSubnet && IsAddressInTopologyExcludedSubnet(m_zoneUIN, addr))
            addToSubnet = false;
         nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 5, _T("Node::createNewInterface: node=%s [%d] ip=%s/%d cluster=%s [%d] add=%s"),
                   m_name, m_id, addr.toString(buffer), addr.getMaskBits(),
                   (cluster != nullptr) ? cluster->getName() : _T("(null)"),
                   (cluster != nullptr) ? cluster->getId() : 0, BooleanToString(addToSubnet));
         if (addToSubnet)
         {
            shared_ptr<Subnet> pSubnet = FindSubnetForNode(m_zoneUIN, addr);
            if (pSubnet == nullptr)
            {
               // Check if netmask is 0 (detect), and if yes, create
               // new subnet with default mask
               if (addr.getMaskBits() == 0)
               {
                  bSyntheticMask = true;
                  addr.setMaskBits((addr.getFamily() == AF_INET) ? ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv4"), 24) : ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv6"), 64));
                  info->ipAddrList.replace(addr);
               }

               // Create new subnet object
               if (addr.getHostBits() > 1)
               {
                  if (AdjustSubnetBaseAddress(addr, m_zoneUIN))
                  {
                     info->ipAddrList.replace(addr);  // mask could be adjusted
                     createList.add(addr);
                  }
               }
            }
            else
            {
               // Set correct netmask if we were asked for it
               if (addr.getMaskBits() == 0)
               {
                  bSyntheticMask = pSubnet->isSyntheticMask();
                  addr.setMaskBits(pSubnet->getIpAddress().getMaskBits());
                  info->ipAddrList.replace(addr);
               }
            }
            if (pSubnet != nullptr)
            {
               bindList.add(pSubnet);
            }
         }  // addToSubnet
      } // loop by address list
   }

   // Insert to objects' list and generate event
   shared_ptr<Interface>  iface = createInterfaceObject(*info, manuallyCreated, fakeInterface, bSyntheticMask);
   if (iface == nullptr)
      return iface;

   NetObjInsert(iface, true, false);
   if (!linkObjects(self(), iface))
   {
      iface->deleteObject();
      return shared_ptr<Interface>();
   }
   if (!m_isUnpublished)
      iface->publish();

   const InetAddress& addr = iface->getFirstIpAddress();
   EventBuilder(EVENT_INTERFACE_ADDED, m_id)
      .param(_T("interfaceObjectId"), iface->getId())
      .param(_T("interfaceName"), iface->getName())
      .param(_T("interfaceIpAddress"), addr)
      .param(_T("interfaceNetmask"), addr.getMaskBits())
      .param(_T("interfaceIndex"), iface->getIfIndex())
      .post();

   if (!iface->isExcludedFromTopology())
   {
      for(int i = 0; i < bindList.size(); i++)
         bindList.get(i)->addNode(self());

      for(int i = 0; i < createList.size(); i++)
      {
         InetAddress addr = InetAddress(createList.get(i));
         createSubnet(addr, bSyntheticMask);
      }
   }
   return iface;
}

/**
 * Delete interface from node
 */
void Node::deleteInterface(Interface *iface)
{
   nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 5, _T("Node::deleteInterface(node=%s [%u], interface=%s [%u])"), m_name, m_id, iface->getName(), iface->getId());

   // Check if we should unlink node from interface's subnet
   if (!iface->isExcludedFromTopology())
   {
      InetAddressList addrList = iface->getIpAddressList();
      for(int i = 0; i < addrList.size(); i++)
      {
         bool doUnlink = true;
         InetAddress addr = addrList.get(i);

         readLockChildList();
         for(int j = 0; j < getChildList().size(); j++)
         {
            NetObj *curr = getChildList().get(j);
            if ((curr->getObjectClass() == OBJECT_INTERFACE) && (curr != iface) &&
                static_cast<Interface*>(curr)->findSameSubnetAddress(addr).isValid())
            {
               doUnlink = false;
               break;
            }
         }
         unlockChildList();

         if (doUnlink)
         {
            // Last interface in subnet, should unlink node
            shared_ptr<Subnet> subnet = FindSubnetByIP(m_zoneUIN, addr.getSubnetAddress());
            if (subnet != nullptr)
            {
               unlinkObjects(subnet.get(), this);
            }
            nxlog_debug_tag(DEBUG_TAG_NODE_INTERFACES, 5, _T("Node::deleteInterface(node=%s [%u], interface=%s [%u]): unlinked from subnet %s [%u]"),
                      m_name, m_id, iface->getName(), iface->getId(),
                      (subnet != nullptr) ? subnet->getName() : _T("(null)"),
                      (subnet != nullptr) ? subnet->getId() : 0);
         }
      }
   }
   iface->deleteObject();
}

/**
 * Delete interface that is no longer reported by the node and generate SYS_IF_DELETED event
 */
void Node::deleteObsoleteInterface(Interface *iface)
{
   sendPollerMsg(PollOutputLevel::WARNING, L"   Interface \"%s\" no longer exists", iface->getName());
   InetAddress addr = iface->getFirstIpAddress();
   EventBuilder(EVENT_INTERFACE_DELETED, m_id)
      .param(L"interfaceIndex", iface->getIfIndex())
      .param(L"interfaceName", iface->getName())
      .param(L"interfaceIpAddress", addr)
      .param(L"interfaceMask", addr.getMaskBits())
      .post();
   deleteInterface(iface);
}

/**
 * Check if management status change is allowed
 */
bool Node::isManagementStatusChangeAllowed(bool isManaged)
{
   return !isManaged || !isDecommissioned();
}

/**
 * Set object's management status
 */
void Node::onMgmtStatusChange(bool isManaged, int oldStatus)
{
   // Generate event if current object is a node
   EventBuilder(isManaged ? EVENT_NODE_UNKNOWN : EVENT_NODE_UNMANAGED, m_id)
      .param(_T("previousNodeStatus"), oldStatus)
      .post();

   if (IsZoningEnabled())
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         zone->updateProxyStatus(self(), true);
      }
   }

   // call to onDataCollectionChange will force data collection
   // configuration upload to this node or relevant proxy nodes
   onDataCollectionChange();

   CALL_ALL_MODULES(pfOnNodeMgmtStatusChange, (self(), isManaged));
}

/**
 * Calculate node status based on child objects status
 */
void Node::calculateCompoundStatus(bool forcedRecalc)
{
   static uint32_t eventCodes[] = { EVENT_NODE_NORMAL, EVENT_NODE_WARNING,
      EVENT_NODE_MINOR, EVENT_NODE_MAJOR, EVENT_NODE_CRITICAL,
      EVENT_NODE_UNKNOWN, EVENT_NODE_UNMANAGED };

   int oldStatus = m_status;
   super::calculateCompoundStatus(forcedRecalc);
   if (m_status != oldStatus)
      EventBuilder(eventCodes[m_status], m_id)
         .param(_T("previousNodeStatus"), oldStatus)
         .post();
}

/**
 * Delete node in background
 */
static void BackgroundDeleteNode(const shared_ptr<Node>& node)
{
   node->deleteObject();
}

/**
 * Lock node for status poll
 */
bool Node::lockForStatusPoll()
{
   bool success = false;

   // Parent list is read before locking properties: the opposite order can deadlock with relation changes
   bool inCluster = (getCluster() != nullptr);

   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated)
   {
      if (m_runtimeFlags & ODF_FORCE_STATUS_POLL)
      {
         success = m_statusPollState.schedule();
         if (success)
            m_runtimeFlags &= ~ODF_FORCE_STATUS_POLL;
      }
      else if ((m_status != STATUS_UNMANAGED) &&
               !(m_flags & DCF_DISABLE_STATUS_POLL) &&
               !inCluster &&
               !(m_runtimeFlags & ODF_CONFIGURATION_POLL_PENDING) &&
               (static_cast<uint32_t>(time(nullptr) - m_statusPollState.getLastCompleted()) > getCustomAttributeAsUInt32(_T("SysConfig:Objects.StatusPollingInterval"), g_statusPollingInterval)) &&
               !isAgentRestarting() && !isProxyAgentRestarting())
      {
         success = m_statusPollState.schedule();
      }
   }
   unlockProperties();
   return success;
}

/**
 * Lock object for configuration poll
 */
bool Node::lockForConfigurationPoll()
{
   bool success = false;

   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated)
   {
      if (m_runtimeFlags & ODF_FORCE_CONFIGURATION_POLL)
      {
         success = m_configurationPollState.schedule();
         if (success)
            m_runtimeFlags &= ~ODF_FORCE_CONFIGURATION_POLL;
      }
      else if ((m_status != STATUS_UNMANAGED) &&
               !(m_flags & DCF_DISABLE_CONF_POLL) &&
               (static_cast<uint32_t>(time(nullptr) - m_configurationPollState.getLastCompleted()) > getCustomAttributeAsUInt32(_T("SysConfig:Objects.ConfigurationPollingInterval"), g_configurationPollingInterval)) &&
               !isAgentRestarting() && !isProxyAgentRestarting())
      {
         success = m_configurationPollState.schedule();
      }
   }
   unlockProperties();
   return success;
}

/**
 * Lock node for discovery poll
 */
bool Node::lockForDiscoveryPoll()
{
   bool success = false;
   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated &&
       (g_flags & AF_PASSIVE_NETWORK_DISCOVERY) &&
       (m_status != STATUS_UNMANAGED) &&
       !(m_flags & NF_DISABLE_DISCOVERY_POLL) &&
       (m_runtimeFlags & ODF_CONFIGURATION_POLL_PASSED) &&
       (static_cast<uint32_t>(time(nullptr) - m_discoveryPollState.getLastCompleted()) > getCustomAttributeAsUInt32(L"SysConfig:NetworkDiscovery.PassiveDiscovery.Interval", g_discoveryPollingInterval)) &&
       !isAgentRestarting() && !isProxyAgentRestarting())
   {
      success = m_discoveryPollState.schedule();
   }
   unlockProperties();
   return success;
}

/**
 * Lock node for routing table poll
 */
bool Node::lockForRoutingTablePoll()
{
   bool success = false;
   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated &&
       (m_status != STATUS_UNMANAGED) &&
       !(m_flags & NF_DISABLE_ROUTE_POLL) &&
       (m_runtimeFlags & ODF_CONFIGURATION_POLL_PASSED) &&
       (static_cast<uint32_t>(time(nullptr) - m_routingPollState.getLastCompleted()) > getCustomAttributeAsUInt32(L"SysConfig:Topology.RoutingTable.UpdateInterval", g_routingTableUpdateInterval)) &&
       !isAgentRestarting() && !isProxyAgentRestarting())
   {
      success = m_routingPollState.schedule();
   }
   unlockProperties();
   return success;
}

/**
 * Lock node for topology poll
 */
bool Node::lockForTopologyPoll()
{
   bool success = false;
   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated &&
       (m_status != STATUS_UNMANAGED) &&
       !(m_flags & NF_DISABLE_TOPOLOGY_POLL) &&
       (m_runtimeFlags & ODF_CONFIGURATION_POLL_PASSED) &&
       (static_cast<uint32_t>(time(nullptr) - m_topologyPollState.getLastCompleted()) > getCustomAttributeAsUInt32(_T("SysConfig:Topology.PollingInterval"), g_topologyPollingInterval)) &&
       !isAgentRestarting() && !isProxyAgentRestarting())
   {
      success = m_topologyPollState.schedule();
   }
   unlockProperties();
   return success;
}

/*
 * Lock node for ICMP poll
 */
bool Node::lockForIcmpPoll()
{
   bool success = false;

   lockProperties();
   if (!m_isDeleted && !m_isDeleteInitiated &&
       (m_status != STATUS_UNMANAGED) &&
       isIcmpStatCollectionEnabled() &&
       !(m_runtimeFlags & ODF_CONFIGURATION_POLL_PENDING) &&
       (static_cast<uint32_t>(time(nullptr) - m_icmpPollState.getLastCompleted()) > getCustomAttributeAsUInt32(L"SysConfig:ICMP.PollingInterval", g_icmpPollingInterval)) &&
       !isProxyAgentRestarting())
   {
      success = m_icmpPollState.schedule();
   }
   unlockProperties();
   return success;
}

/**
 * Reset cached SNMPv3 authoritative engine boots and time (engine ID and localized keys are kept), so that next
 * SNMP transport synchronizes them with the agent before sending authenticated request. Returns false if there
 * was nothing to reset.
 */
bool Node::resetSnmpEngineTime()
{
   LockGuard lockGuard(m_mutexProperties);
   const SNMP_Engine& engine = m_snmpSecurity.getAuthoritativeEngine();
   if (!m_snmpSecurity.needAuthentication() || (engine.getTime() == 0))
      return false;
   m_snmpSecurity.setAuthoritativeEngine(SNMP_Engine(engine.getId(), engine.getIdLen()));
   return true;
}

/**
 * Perform status poll on node
 */
void Node::statusPoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_statusPollState.complete(0);
      unlockProperties();
      return;
   }
   // Poller can be called directly - in that case poll flag will not be set
   unlockProperties();

   checkTrapShouldBeProcessed();

   ObjectQueue<Event> *eventQueue = new ObjectQueue<Event>(64, Ownership::True);     // Delayed event queue
   poller->setStatus(_T("wait for lock"));
   pollerLock(status, output);

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   uint64_t oldCapabilities = m_capabilities;
   uint32_t oldState = m_state;
   NetworkPathCheckResult oldPathCheckResult = m_pathCheckResult;

   poller->setStatus(_T("preparing"));

   if (m_status == STATUS_UNMANAGED)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Node %s is unmanaged, status poll aborted"), m_name);
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node %s [%u] is unmanaged, status poll aborted"), m_name, m_id);
      delete eventQueue;
      pollerUnlock();
      return;
   }

   sendPollerMsg(_T("Starting status poll of node %s"), m_name);
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Starting status poll of node %s (ID: %d)"), m_name, m_id);

   // Read capability expiration time and current time
   time_t capabilityExpirationTime = static_cast<time_t>(ConfigReadULong(_T("Objects.Nodes.CapabilityExpirationTime"), 604800));
   time_t capabilityExpirationGracePeriod = static_cast<time_t>(ConfigReadULong(_T("Objects.Nodes.CapabilityExpirationGracePeriod"), 3600));
   time_t now = time(nullptr);

   bool agentConnected = false;
   bool snmpReachable = false;
   bool resyncDataCollectionConfiguration = false;
   bool forceResolveHostName = false;

   // Proxies used by failed poll attempts, for root cause analysis by network path check
   StatusPollProxyEvidence proxyEvidence;

   int retryCount = 5;

restart_status_poll:
   snmpReachable = false;
   if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ALWAYS)
   {
      if (m_pollsAfterIpUpdate >= g_pollsBetweenPrimaryIpUpdate)
      {
         poller->setStatus(_T("updating primary IP"));
         updatePrimaryIpAddr();
         m_pollsAfterIpUpdate = 0;
      }
      else
      {
         m_pollsAfterIpUpdate++;
      }
   }
   else if (forceResolveHostName)
   {
      poller->setStatus(_T("updating primary IP"));
      updatePrimaryIpAddr();
      forceResolveHostName = false;
   }

   uint32_t requiredPolls = (m_requiredPollCount > 0) ? m_requiredPollCount : g_requiredPolls;

   // Check SNMP agent connectivity
   if ((m_capabilities & NC_IS_SNMP) && (!(m_flags & NF_DISABLE_SNMP)) && m_ipAddress.isValidUnicast())
   {
      poller->setStatus(_T("check SNMP"));
      sendPollerMsg(_T("Checking SNMP agent connectivity"));
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): check SNMP"), m_name);

      uint32_t snmpProxyId;
      bool snmpProxyConnectionFailed;
      SNMP_Transport *pTransport = createSnmpTransportForPoller(&snmpProxyId, &snmpProxyConnectionFailed);
      if (pTransport != nullptr)
      {
         SharedString testOid = getCustomAttribute(_T("snmp.testoid"));
         if (testOid.isEmpty())
         {
            testOid = _T(".1.3.6.1.2.1.1.2.0");
         }

         TCHAR buffer[256];
         uint32_t snmpErr = SnmpGet(m_snmpVersion, pTransport, testOid, nullptr, 0, buffer, sizeof(buffer), 0);
         if ((snmpErr == SNMP_ERR_SUCCESS) || (snmpErr == SNMP_ERR_NO_OBJECT))
         {
            snmpReachable = true;
            if (m_state & NSF_SNMP_UNREACHABLE)
            {
               m_pollCountSNMP++;
               if (m_pollCountSNMP >= requiredPolls)
               {
                  m_state &= ~NSF_SNMP_UNREACHABLE;
                  PostSystemEventEx(eventQueue, EVENT_SNMP_OK, m_id);
                  sendPollerMsg(PollOutputLevel::INFO, _T("Connectivity with SNMP agent restored"));
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): Connectivity with SNMP agent restored"), m_name);
                  m_pollCountSNMP = 0;
               }
            }
            else
            {
               m_pollCountSNMP = 0;
            }

            // Update authoritative engine data for SNMPv3
            if ((pTransport->getSnmpVersion() == SNMP_VERSION_3) && (pTransport->getAuthoritativeEngine() != nullptr))
            {
               lockProperties();
               m_snmpSecurity.setAuthoritativeEngine(*pTransport->getAuthoritativeEngine());
               m_snmpSecurity.recalculateKeys();
               if (pTransport->getContextEngine() != nullptr)
               {
                  m_snmpSecurity.setContextEngine(*pTransport->getContextEngine());
               }
               unlockProperties();
            }
         }
         else if ((snmpErr == SNMP_ERR_ENGINE_ID) && (m_snmpVersion == SNMP_VERSION_3) && (retryCount > 0))
         {
            // Reset authoritative engine data
            lockProperties();
            m_snmpSecurity.setAuthoritativeEngine(SNMP_Engine());
            m_snmpSecurity.setContextEngine(SNMP_Engine());
            unlockProperties();
            delete pTransport;
            retryCount--;
            goto restart_status_poll;
         }
         else if ((snmpErr == SNMP_ERR_TIMEOUT) && (m_snmpVersion == SNMP_VERSION_3) && (retryCount > 0) && resetSnmpEngineTime())
         {
            // Some agents silently drop requests with outdated boots or time (for example, after device reboot) instead of
            // sending notInTimeWindows report; new transport will synchronize engine time before sending request
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): SNMPv3 request timeout, cached engine boots and time reset", m_name);
            delete pTransport;
            retryCount--;
            goto restart_status_poll;
         }
         else
         {
            if ((snmpErr == SNMP_ERR_COMM) && pTransport->isProxyTransport() && (retryCount > 0))
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): got communication error on proxy transport, checking connection to proxy"), m_name);
               uint32_t proxyNodeId = getEffectiveSnmpProxy();
               shared_ptr<NetObj> proxyNode = FindObjectById(proxyNodeId, OBJECT_NODE);
               if (proxyNode != nullptr)
               {
                  shared_ptr<AgentConnectionEx> pconn = static_cast<Node*>(proxyNode.get())->acquireProxyConnection(SNMP_PROXY, true);
                  if (pconn != nullptr)
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): proxy connection for SNMP is valid"), m_name);
                     retryCount--;
                     delete pTransport;
                     goto restart_status_poll;
                  }
                  else
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): cannot acquire proxy connection for SNMP"), m_name);
                     proxyEvidence.record(proxyNodeId, true);
                  }
               }
               else
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): cannot find SNMP proxy node object %u"), m_name, proxyNodeId);
               }
            }

            proxyEvidence.record(snmpProxyId, false);
            sendPollerMsg(PollOutputLevel::FAILURE, _T("SNMP agent unreachable"));
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): SNMP agent unreachable (poll count %d of %d)"), m_name, m_pollCountSNMP, requiredPolls);
            if (m_state & NSF_SNMP_UNREACHABLE)
            {
               if (!(m_expectedCapabilities & NC_IS_SNMP) && (now > m_failTimeSNMP + capabilityExpirationTime) &&
                   !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
               {
                  m_capabilities &= ~NC_IS_SNMP;
                  m_state &= ~NSF_SNMP_UNREACHABLE;
                  m_snmpObjectId = SNMP_ObjectId();
                  sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isSNMP set to FALSE"));
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 4, _T("StatusPoll(%s): Attribute isSNMP set to FALSE"), m_name);
               }
            }
            else
            {
               m_pollCountSNMP++;
               if (m_pollCountSNMP >= requiredPolls)
               {
                  if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ON_FAILURE)
                  {
                     InetAddress addr = ResolveHostName(m_zoneUIN, m_primaryHostName);
                     if (addr.isValidUnicast() && !m_ipAddress.equals(addr))
                     {
                        nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): primary IP address changed, restarting poll"), m_name);
                        forceResolveHostName = true;
                        goto restart_status_poll;
                     }
                  }

                  m_state |= NSF_SNMP_UNREACHABLE;
                  PostSystemEventEx(eventQueue, EVENT_SNMP_FAIL, m_id);
                  m_failTimeSNMP = now;
                  m_pollCountSNMP = 0;
               }
            }
         }
         delete pTransport;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): cannot create SNMP transport"), m_name);
         if (snmpProxyConnectionFailed)
            proxyEvidence.record(snmpProxyId, true);
      }
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): SNMP check finished"), m_name);
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Check SSH connectivity
   if ((m_capabilities & NC_IS_SSH) && (!(m_flags & NF_DISABLE_SSH)) && m_ipAddress.isValidUnicast())
   {
      sendPollerMsg(_T("Checking SSH connectivity..."));
      if (checkSshConnection())
      {
         sendPollerMsg(_T("SSH connection avaliable"));
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): SSH connected"), m_name);
         if (m_state & NSF_SSH_UNREACHABLE)
         {
            m_pollCountSSH++;
            if (m_pollCountSSH >= requiredPolls)
            {
               m_state &= ~NSF_SSH_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_SSH_OK, m_id);
               m_pollCountSSH = 0;
            }
         }
      }
      else
      {
         sendPollerMsg(_T("Cannot connect to SSH"));
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): SSH unreachable"), m_name);
         if (m_state & NSF_SSH_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_SSH) && (now > m_failTimeSSH + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_SSH;
               m_state &= ~NSF_SSH_UNREACHABLE;
               sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isSSH set to FALSE"));
               if (m_capabilities & NC_IS_SMCLP)
               {
                  m_capabilities &= ~NC_IS_SMCLP;
                  sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isSM-CLP set to FALSE"));
               }
            }
         }
         else
         {
            m_pollCountSSH++;
            if (m_pollCountSSH >= requiredPolls)
            {
               m_state |= NSF_SSH_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_SSH_UNREACHABLE, m_id);
               m_failTimeSSH = now;
               m_pollCountSSH = 0;
            }
         }
      }
   }

   // Check NETCONF connectivity
   if ((m_capabilities & NC_IS_NETCONF) && (!(m_flags & (NF_DISABLE_SSH | NF_DISABLE_NETCONF))) && m_ipAddress.isValidUnicast())
   {
      sendPollerMsg(_T("Checking NETCONF connectivity..."));
      if (checkNetconfConnection())
      {
         sendPollerMsg(_T("NETCONF connection available"));
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): NETCONF connected"), m_name);
         if (m_state & NSF_NETCONF_UNREACHABLE)
         {
            m_pollCountNetconf++;
            if (m_pollCountNetconf >= requiredPolls)
            {
               m_state &= ~NSF_NETCONF_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_NETCONF_OK, m_id);
               m_pollCountNetconf = 0;
            }
         }
      }
      else
      {
         sendPollerMsg(_T("Cannot connect to NETCONF"));
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): NETCONF unreachable"), m_name);
         if (m_state & NSF_NETCONF_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_NETCONF) && (now > m_failTimeNetconf + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_NETCONF;
               m_state &= ~NSF_NETCONF_UNREACHABLE;
               sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isNetconf set to FALSE"));
            }
         }
         else
         {
            m_pollCountNetconf++;
            if (m_pollCountNetconf >= requiredPolls)
            {
               m_state |= NSF_NETCONF_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_NETCONF_UNREACHABLE, m_id);
               m_failTimeNetconf = now;
               m_pollCountNetconf = 0;
            }
         }
      }
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Check native agent connectivity
   if ((m_capabilities & NC_IS_NATIVE_AGENT) && (!(m_flags & NF_DISABLE_NXCP)))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): checking agent"), m_name);
      poller->setStatus(_T("check agent"));
      sendPollerMsg(_T("Checking NetXMS agent connectivity"));

      uint32_t error = ERR_INTERNAL_ERROR, socketError = 0;
      bool newConnection;
      uint32_t agentProxyId;
      agentLock();
      if (connectToAgent(&error, &socketError, &newConnection, true, &agentProxyId))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): connected to agent"), m_name);
         if (m_state & NSF_AGENT_UNREACHABLE)
         {
            m_pollCountAgent++;
            if (m_pollCountAgent >= requiredPolls)
            {
               m_state &= ~NSF_AGENT_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_AGENT_OK, m_id);
               sendPollerMsg(PollOutputLevel::INFO, _T("Connectivity with NetXMS agent restored"));
               m_pollCountAgent = 0;

               // Reset throttle on all proxy connections so they can be re-established immediately
               for(int i = 0; i < MAX_PROXY_TYPE; i++)
               {
                  m_proxyConnections[i].lock();
                  m_proxyConnections[i].resetReconnectThrottle();
                  m_proxyConnections[i].unlock();
               }
            }

            // Reset throttle on all proxy connections so they can be re-established immediately
            for(int i = 0; i < MAX_PROXY_TYPE; i++)
            {
               m_proxyConnections[i].lock();
               m_proxyConnections[i].resetReconnectThrottle();
               m_proxyConnections[i].unlock();
            }
         }
         else
         {
            m_pollCountAgent = 0;
         }
         agentConnected = true;
      }
      else
      {
         proxyEvidence.record(agentProxyId, error == ERR_PROXY_CONNECT_FAILED);
         wchar_t errorText[256];
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): agent unreachable, error=\"%u %s\", socketError=\"%s\". Poll count %d of %d"),
                  m_name, error, AgentErrorCodeToText(error), GetSocketErrorText(socketError, errorText, 256), m_pollCountAgent, requiredPolls);
         sendPollerMsg(PollOutputLevel::FAILURE, _T("Cannot connect to NetXMS agent (%s)"), AgentErrorCodeToText(error));
         if (m_state & NSF_AGENT_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_NATIVE_AGENT) && (now > m_failTimeAgent + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_NATIVE_AGENT;
               m_state &= ~NSF_AGENT_UNREACHABLE;
               m_platformName[0] = 0;
               m_agentPlatformName[0] = 0;
               m_agentVersion[0] = 0;
               sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isNetXMSAgent set to FALSE"));
            }
         }
         else
         {
            m_pollCountAgent++;
            if (m_pollCountAgent >= requiredPolls)
            {
               if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ON_FAILURE)
               {
                  InetAddress addr = ResolveHostName(m_zoneUIN, m_primaryHostName);
                  if (addr.isValidUnicast() && !m_ipAddress.equals(addr))
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): primary IP address changed, restarting poll"), m_name);
                     forceResolveHostName = true;
                     agentUnlock();
                     goto restart_status_poll;
                  }
               }

               m_state |= NSF_AGENT_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_AGENT_FAIL, m_id);
               m_failTimeAgent = now;
               m_pollCountAgent = 0;
            }
         }
      }
      agentUnlock();
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): agent check finished"), m_name);

      // If file update connection is active, send NOP command to prevent disconnection by idle timeout
      lockProperties();
      shared_ptr<AgentConnection> fileUpdateConnection = m_fileUpdateConnection;
      unlockProperties();
      if (fileUpdateConnection != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): sending keepalive command on file monitoring connection"), m_name);
         fileUpdateConnection->nop();
      }
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Check EtherNet/IP connectivity
   if ((m_capabilities & NC_IS_ETHERNET_IP) && (!(m_flags & NF_DISABLE_ETHERNET_IP)))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): checking EtherNet/IP"), m_name);
      poller->setStatus(_T("check EtherNet/IP"));
      sendPollerMsg(_T("Checking EtherNet/IP connectivity"));

      CIP_Identity *identity = nullptr;
      EIP_Status status;

      uint32_t eipProxy = getEffectiveEtherNetIPProxy();
      if (eipProxy != 0)
      {
         shared_ptr<Node> proxyNode = (eipProxy == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(eipProxy));
         if (proxyNode != nullptr)
         {
            shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(ETHERNET_IP_PROXY);
            if (conn != nullptr)
            {
               InetAddress targetAddr = (eipProxy == m_id) ? InetAddress::LOOPBACK : getEffectiveEtherNetIPAddress();
               identity = EIP_ListIdentityViaProxy(conn, targetAddr, m_eipPort, &status);
            }
            else
            {
               status = EIP_Status::callFailure(EIP_CALL_COMM_ERROR);
               proxyEvidence.record(eipProxy, true);
            }
         }
         else
         {
            status = EIP_Status::callFailure(EIP_CALL_COMM_ERROR);
            proxyEvidence.record(eipProxy, true);
         }
      }
      else
      {
         identity = EIP_ListIdentity(getEffectiveEtherNetIPAddress(), m_eipPort, 5000, &status);
      }

      if (identity != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): connected to device via EtherNet/IP"), m_name);
         if (m_state & NSF_ETHERNET_IP_UNREACHABLE)
         {
            m_pollCountEtherNetIP++;
            if (m_pollCountEtherNetIP >= requiredPolls)
            {
               m_state &= ~NSF_ETHERNET_IP_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_ETHERNET_IP_OK, m_id);
               sendPollerMsg(PollOutputLevel::INFO, _T("EtherNet/IP connectivity restored"));
               m_pollCountEtherNetIP = 0;
            }
         }
         else
         {
            m_pollCountEtherNetIP = 0;
         }

         m_cipState = identity->state;
         m_cipStatus = identity->status;

         MemFree(identity);
      }
      else
      {
         proxyEvidence.record(eipProxy, false);
         String reason = status.failureReason();
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): EtherNet/IP unreachable (%s), poll count %d of %d"),
                  m_name, reason.cstr(), m_pollCountEtherNetIP, requiredPolls);
         sendPollerMsg(PollOutputLevel::FAILURE, _T("Cannot connect to device via EtherNet/IP (%s)"), reason.cstr());
         if (m_state & NSF_ETHERNET_IP_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_ETHERNET_IP) && (now > m_failTimeEtherNetIP + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_ETHERNET_IP;
               m_state &= ~NSF_ETHERNET_IP_UNREACHABLE;
               sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isEtherNetIP set to FALSE"));
            }
         }
         else
         {
            m_pollCountEtherNetIP++;
            if (m_pollCountEtherNetIP >= requiredPolls)
            {
               if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ON_FAILURE)
               {
                  InetAddress addr = ResolveHostName(m_zoneUIN, m_primaryHostName);
                  if (addr.isValidUnicast() && !m_ipAddress.equals(addr))
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): primary IP address changed, restarting poll"), m_name);
                     forceResolveHostName = true;
                     goto restart_status_poll;
                  }
               }

               m_state |= NSF_ETHERNET_IP_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_ETHERNET_IP_UNREACHABLE, m_id);
               m_failTimeEtherNetIP = now;
               m_pollCountEtherNetIP = 0;
            }
         }
      }

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): EtherNet/IP check finished"), m_name);
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Check Modbus TCP connectivity
   if ((m_capabilities & NC_IS_MODBUS_TCP) && (!(m_flags & NF_DISABLE_MODBUS_TCP)))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): checking Modbus TCP"), m_name);
      poller->setStatus(_T("check Modbus TCP"));
      sendPollerMsg(_T("Checking Modbus TCP connectivity"));

      ModbusOperationStatus status = MODBUS_STATUS_COMM_FAILURE;
      uint32_t modbusProxyId;
      bool modbusProxyConnectionFailed;
      ModbusTransport *transport = createModbusTransport(m_modbusUnitId, &modbusProxyId, &modbusProxyConnectionFailed);
      if ((transport != nullptr) && ((status = transport->checkConnection()) == MODBUS_STATUS_SUCCESS))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): connected to device via Modbus TCP"), m_name);
         if (m_state & NSF_MODBUS_UNREACHABLE)
         {
            m_pollCountModbus++;
            if (m_pollCountModbus >= requiredPolls)
            {
               m_state &= ~NSF_MODBUS_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_MODBUS_OK, m_id);
               sendPollerMsg(PollOutputLevel::INFO, _T("Modbus TCP connectivity restored"));
               m_pollCountModbus = 0;
            }
         }
         else
         {
            m_pollCountModbus = 0;
         }
      }
      else
      {
         proxyEvidence.record(modbusProxyId, modbusProxyConnectionFailed);
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): Modbus TCP is unreachable (%s), poll count %d of %d"),
                  m_name, GetModbusStatusText(status), m_pollCountModbus, requiredPolls);
         sendPollerMsg(PollOutputLevel::FAILURE, _T("Cannot connect to device via Modbus TCP (%s)"), GetModbusStatusText(status));
         if (m_state & NSF_MODBUS_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_MODBUS_TCP) && (now > m_failTimeModbus + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_MODBUS_TCP;
               m_state &= ~NSF_MODBUS_UNREACHABLE;
               sendPollerMsg(PollOutputLevel::WARNING, _T("Attribute isModbusTCP set to FALSE"));
            }
         }
         else
         {
            m_pollCountModbus++;
            if (m_pollCountModbus >= requiredPolls)
            {
               if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ON_FAILURE)
               {
                  InetAddress addr = ResolveHostName(m_zoneUIN, m_primaryHostName);
                  if (addr.isValidUnicast() && !m_ipAddress.equals(addr))
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): primary IP address changed, restarting poll"), m_name);
                     forceResolveHostName = true;
                     goto restart_status_poll;
                  }
               }

               m_state |= NSF_MODBUS_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_MODBUS_UNREACHABLE, m_id);
               m_failTimeModbus = now;
               m_pollCountModbus = 0;
            }
         }
      }
      delete transport;

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): Modbus TCP check finished"), m_name);
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Check BACnet connectivity. Any response from device, including error, means that device is reachable.
   if ((m_capabilities & NC_IS_BACNET) && !(m_flags & NF_DISABLE_BACNET))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): checking BACnet", m_name);
      poller->setStatus(L"check BACnet");
      sendPollerMsg(L"Checking BACnet connectivity");

      wchar_t reference[64], systemStatus[MAX_RESULT_LENGTH];
      nx_swprintf(reference, 64, L"DEV:%u.system-status", m_bacnetDeviceInstance);
      uint32_t bacnetProxyId;
      bool bacnetProxyConnectionFailed;
      DataCollectionError rc = readBACnetProperty(reference, systemStatus, MAX_RESULT_LENGTH, &bacnetProxyId, &bacnetProxyConnectionFailed);
      if (rc != DCE_COMM_ERROR)
      {
         m_bacnetSystemStatus = (rc == DCE_SUCCESS) ? wcstol(systemStatus, nullptr, 10) : -1;
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"StatusPoll(%s): BACnet device responded (rc=%d), system status %d", m_name, rc, m_bacnetSystemStatus);
         if (m_state & NSF_BACNET_UNREACHABLE)
         {
            m_pollCountBACnet++;
            if (m_pollCountBACnet >= requiredPolls)
            {
               m_state &= ~NSF_BACNET_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_BACNET_OK, m_id);
               sendPollerMsg(PollOutputLevel::INFO, L"BACnet connectivity restored");
               m_pollCountBACnet = 0;
            }
         }
         else
         {
            m_pollCountBACnet = 0;
         }
      }
      else
      {
         m_bacnetSystemStatus = -1;
         proxyEvidence.record(bacnetProxyId, bacnetProxyConnectionFailed);
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): BACnet is unreachable, poll count %d of %d", m_name, m_pollCountBACnet, requiredPolls);
         sendPollerMsg(PollOutputLevel::FAILURE, L"Cannot communicate with device via BACnet");
         if (m_state & NSF_BACNET_UNREACHABLE)
         {
            if (!(m_expectedCapabilities & NC_IS_BACNET) && (now > m_failTimeBACnet + capabilityExpirationTime) &&
                !(m_state & DCSF_UNREACHABLE) && (now > m_recoveryTime + capabilityExpirationGracePeriod))
            {
               m_capabilities &= ~NC_IS_BACNET;
               m_state &= ~NSF_BACNET_UNREACHABLE;
               sendPollerMsg(PollOutputLevel::WARNING, L"Attribute isBACnet set to FALSE");
            }
         }
         else
         {
            m_pollCountBACnet++;
            if (m_pollCountBACnet >= requiredPolls)
            {
               if (g_primaryIpUpdateMode == PrimaryIPUpdateMode::ON_FAILURE)
               {
                  InetAddress addr = ResolveHostName(m_zoneUIN, m_primaryHostName);
                  if (addr.isValidUnicast() && !m_ipAddress.equals(addr))
                  {
                     nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): primary IP address changed, restarting poll", m_name);
                     forceResolveHostName = true;
                     goto restart_status_poll;
                  }
               }

               m_state |= NSF_BACNET_UNREACHABLE;
               PostSystemEventEx(eventQueue, EVENT_BACNET_UNREACHABLE, m_id);
               m_failTimeBACnet = now;
               m_pollCountBACnet = 0;
            }
         }
      }

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"StatusPoll(%s): BACnet check finished", m_name);
   }
   else
   {
      m_bacnetSystemStatus = -1;
   }

   poller->setStatus(_T("prepare polling list"));

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Find service poller node object
   shared_ptr<Node> pollerNode;
   lockProperties();
   if (m_pollerNode != 0)
   {
      uint32_t id = m_pollerNode;
      unlockProperties();
      pollerNode = static_pointer_cast<Node>(FindObjectById(id, OBJECT_NODE));
   }
   else
   {
      unlockProperties();
   }

   // If nothing found, use management server
   if (pollerNode == nullptr)
   {
      pollerNode = static_pointer_cast<Node>(FindObjectById(g_dwMgmtNode, OBJECT_NODE));
   }

   // Create polling list
   SharedObjectArray<NetObj> pollList(32, 32);
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      shared_ptr<NetObj> curr = getChildList().getShared(i);
      if (curr->getStatus() != STATUS_UNMANAGED)
         pollList.add(curr);
   }
   unlockChildList();

   // Poll interfaces and services
   poller->setStatus(_T("child poll"));
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): starting child object poll"), m_name);
   shared_ptr<Cluster> cluster = getCluster();
   SNMP_Transport *snmp = snmpReachable ? createSnmpTransport() : nullptr;
   for(int i = 0; i < pollList.size(); i++)
   {
      NetObj *curr = pollList.get(i);
      switch(curr->getObjectClass())
      {
         case OBJECT_INTERFACE:
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): polling interface %d [%s]"), m_name, curr->getId(), curr->getName());
            static_cast<Interface*>(curr)->statusPoll(output, eventQueue, cluster.get(), snmp, agentConnected);
            break;
         case OBJECT_NETWORKSERVICE:
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): polling network service %d [%s]"), m_name, curr->getId(), curr->getName());
            static_cast<NetworkService*>(curr)->statusPoll(output, pollerNode, eventQueue);
            break;
         default:
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): skipping object %d [%s] class %d"), m_name, curr->getId(), curr->getName(), curr->getObjectClass());
            break;
      }

      POLL_CANCELLATION_CHECKPOINT_EX({ delete eventQueue; delete snmp; });
   }
   delete snmp;
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("StatusPoll(%s): finished child object poll"), m_name);

   // Check if entire node is down
   // This check is disabled for nodes without IP address
   // The only exception is node without valid address connected via agent tunnel
   if (m_ipAddress.isValidUnicast() || agentConnected)
   {
      bool allDown = true;
      readLockChildList();
      for(int i = 0; i < getChildList().size(); i++)
      {
         NetObj *curr = getChildList().get(i);
         if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
             (static_cast<Interface*>(curr)->getAdminState() != IF_ADMIN_STATE_DOWN) &&
             (static_cast<Interface*>(curr)->getConfirmedOperState() == IF_OPER_STATE_UP) &&
             (curr->getStatus() != STATUS_UNMANAGED))
         {
            allDown = false;
            break;
         }
      }
      unlockChildList();
      if (allDown && (m_capabilities & NC_IS_NATIVE_AGENT) && !(m_flags & NF_DISABLE_NXCP))
      {
         if (m_state & NSF_AGENT_UNREACHABLE)
         {
            // Use TCP ping to check if node actually unreachable if possible
            if (m_ipAddress.isValidUnicast() && (getEffectiveAgentProxy() == 0) && !(m_flags & NF_AGENT_OVER_TUNNEL_ONLY))
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): using TCP ping on primary IP address"), m_name);
               sendPollerMsg(_T("Checking primary IP address with TCP ping on agent's port"));
               TcpPingResult r = TcpPing(m_ipAddress, m_agentPort, 1000);
               if ((r == TCP_PING_SUCCESS) || (r == TCP_PING_REJECT))
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): agent is unreachable but IP address is likely reachable (TCP ping returns %d)"), m_name, r);
                  sendPollerMsg(PollOutputLevel::INFO, _T("   Primary IP address is responding to TCP ping on port %d"), m_agentPort);
                  allDown = false;
               }
               else
               {
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   Primary IP address is not responding to TCP ping on port %d"), m_agentPort);
               }
            }
         }
         else
         {
            allDown = false;
         }
      }
      if (allDown && (m_capabilities & NC_IS_SNMP) &&
          !(m_flags & NF_DISABLE_SNMP) && !(m_state & NSF_SNMP_UNREACHABLE))
      {
         allDown = false;
      }
      if (allDown && (m_capabilities & NC_IS_SSH) &&
          !(m_flags & NF_DISABLE_SSH) && !(m_state & NSF_SSH_UNREACHABLE))
      {
         allDown = false;
      }
      if (allDown && (m_capabilities & NC_IS_ETHERNET_IP) && !(m_flags & NF_DISABLE_ETHERNET_IP))
      {
         if (m_state & NSF_ETHERNET_IP_UNREACHABLE)
         {
            // Use TCP ping to check if node actually unreachable if possible
            InetAddress eipAddress = getEffectiveEtherNetIPAddress();
            if (eipAddress.isValidUnicast() && (getEffectiveEtherNetIPProxy() == 0))
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): using TCP ping on EtherNet/IP address"), m_name);
               sendPollerMsg(_T("Checking EtherNet/IP address with TCP ping on port %d"), m_eipPort);
               TcpPingResult r = TcpPing(eipAddress, m_eipPort, 1000);
               if ((r == TCP_PING_SUCCESS) || (r == TCP_PING_REJECT))
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): EtherNet/IP is unreachable but IP address is likely reachable (TCP ping returns %d)"), m_name, r);
                  sendPollerMsg(PollOutputLevel::INFO, _T("   EtherNet/IP address is responding to TCP ping on port %d"), m_eipPort);
                  allDown = false;
               }
               else
               {
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   EtherNet/IP address is not responding to TCP ping on port %d"), m_eipPort);
               }
            }
         }
         else
         {
            allDown = false;
         }
      }
      if (allDown && (m_capabilities & NC_IS_MODBUS_TCP) && !(m_flags & NF_DISABLE_MODBUS_TCP))
      {
         if (m_state & NSF_MODBUS_UNREACHABLE)
         {
            // Use TCP ping to check if node actually unreachable if possible
            if (m_ipAddress.isValidUnicast() && (getEffectiveModbusProxy() == 0))
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): using TCP ping on primary IP address"), m_name);
               sendPollerMsg(_T("Checking primary IP address with TCP ping on Modbus TCP port"));
               TcpPingResult r = TcpPing(m_ipAddress, m_modbusTcpPort, 1000);
               if ((r == TCP_PING_SUCCESS) || (r == TCP_PING_REJECT))
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): Modbus TCP is unreachable but IP address is likely reachable (TCP ping returns %d)"), m_name, r);
                  sendPollerMsg(PollOutputLevel::INFO, _T("   Primary IP address is responding to TCP ping on port %d"), m_modbusTcpPort);
                  allDown = false;
               }
               else
               {
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   Primary IP address is not responding to TCP ping on port %d"), m_modbusTcpPort);
               }
            }
         }
         else
         {
            allDown = false;
         }
      }
      if (allDown && (m_capabilities & NC_IS_BACNET) &&
          !(m_flags & NF_DISABLE_BACNET) && !(m_state & NSF_BACNET_UNREACHABLE))
      {
         allDown = false;
      }
      if (allDown && !(m_flags & NF_DISABLE_ICMP) && m_ipAddress.isValidUnicast())
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): using ICMP ping on primary IP address", m_name);
         sendPollerMsg(L"Checking primary IP address with ICMP ping");
         uint32_t status = pingAddress(m_ipAddress, L"   ");
         if (status == ICMP_SUCCESS)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): primary IP address responds to ICMP ping, considering node as reachable", m_name);
            sendPollerMsg(PollOutputLevel::INFO, L"   Primary IP address is responding to ICMP ping");
            allDown = false;
         }
         else if ((status == ICMP_TIMEOUT) || (status == ICMP_UNREACHABLE))
         {
            sendPollerMsg(PollOutputLevel::FAILURE, L"   Primary IP address is not responding to ICMP ping");
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s): ICMP ping on primary IP address cannot be performed (status %u)", m_name, status);
         }
      }

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): allDown=%s, statFlags=0x%08X"), m_name, BooleanToString(allDown), m_state);
      if (allDown)
      {
         if (!(m_state & DCSF_UNREACHABLE))
         {
            m_state |= DCSF_UNREACHABLE;
            m_downSince = time(nullptr);
            poller->setStatus(_T("check network path"));
            NetworkPathCheckResult patchCheckResult = checkNetworkPath(proxyEvidence);
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s): network path check result: (rootCauseFound=%s, reason=%d, node=%u, iface=%u)"),
                     m_name, BooleanToString(patchCheckResult.rootCauseFound), static_cast<int>(patchCheckResult.reason),
                     patchCheckResult.rootCauseNodeId, patchCheckResult.rootCauseInterfaceId);
            if (patchCheckResult.rootCauseFound)
            {
               m_state |= DCSF_NETWORK_PATH_PROBLEM;

               // Set interfaces and network services to UNKNOWN state
               readLockChildList();
               for(int i = 0; i < getChildList().size(); i++)
               {
                  NetObj *curr = getChildList().get(i);
                  if ((curr->getObjectClass() == OBJECT_INTERFACE) || (curr->getObjectClass() == OBJECT_NETWORKSERVICE))
                  {
                     curr->resetStatus();
                  }
               }
               unlockChildList();

               // Clear delayed event queue
               delete_and_null(eventQueue);

               lockProperties();
               m_pathCheckResult = patchCheckResult;
               unlockProperties();

               static const wchar_t *reasonNames[] = {
                        _T("None"), _T("Router down"), _T("Switch down"), _T("Wireless AP down"),
                        _T("Proxy node down"), _T("Proxy agent unreachable"), _T("VPN tunnel down"),
                        _T("Routing loop"), _T("Interface disabled"), L"Agent tunnel disconnected"
               };
               String description = patchCheckResult.buildDescription();
               EventBuilder(EVENT_NODE_UNREACHABLE, m_id)
                  .param(_T("reasonCode"), static_cast<int32_t>(patchCheckResult.reason))
                  .param(_T("reason"), reasonNames[static_cast<int32_t>(patchCheckResult.reason)])
                  .param(_T("rootCauseNodeId"), patchCheckResult.rootCauseNodeId, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("rootCauseNodeName"), GetObjectName(patchCheckResult.rootCauseNodeId, _T("")))
                  .param(_T("rootCauseInterfaceId"), patchCheckResult.rootCauseInterfaceId, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("rootCauseInterfaceName"), GetObjectName(patchCheckResult.rootCauseInterfaceId, _T("")))
                  .param(_T("description"), description)
                  .post();

               sendPollerMsg(PollOutputLevel::WARNING, _T("Detected network path problem (%s)"), description.cstr());
            }
            else if ((m_flags & (NF_DISABLE_NXCP | NF_DISABLE_SNMP | NF_DISABLE_ICMP | NF_DISABLE_ETHERNET_IP)) == (NF_DISABLE_NXCP | NF_DISABLE_SNMP | NF_DISABLE_ICMP | NF_DISABLE_ETHERNET_IP))
            {
               sendPollerMsg(PollOutputLevel::WARNING, _T("All poller methods (NetXMS agent, SNMP, ICMP and EtherNet/IP) are currently disabled"));
            }
            else
            {
               PostSystemEvent(EVENT_NODE_DOWN, m_id);
            }

            RemoveFileMonitorsByNodeId(m_id);
            sendPollerMsg(PollOutputLevel::FAILURE, _T("Node is unreachable"));
            resyncDataCollectionConfiguration = true; // Will cause removal of all remotely collected DCIs from proxy
         }
         else
         {
            if ((m_state & DCSF_NETWORK_PATH_PROBLEM) && !checkNetworkPath(proxyEvidence).rootCauseFound)
            {
               if ((m_flags & (NF_DISABLE_NXCP | NF_DISABLE_SNMP | NF_DISABLE_ICMP | NF_DISABLE_ETHERNET_IP)) == (NF_DISABLE_NXCP | NF_DISABLE_SNMP | NF_DISABLE_ICMP | NF_DISABLE_ETHERNET_IP))
               {
                  sendPollerMsg(PollOutputLevel::WARNING, _T("All poller methods (NetXMS agent, SNMP, ICMP and EtherNet/IP) are currently disabled"));
               }
               else
               {
                  PostSystemEvent(EVENT_NODE_DOWN, m_id);
               }

               m_state &= ~DCSF_NETWORK_PATH_PROBLEM;
            }
            sendPollerMsg(PollOutputLevel::WARNING, _T("Node is still unreachable"));
         }
      }
      else
      {
         m_downSince = 0;
         if (m_state & DCSF_UNREACHABLE)
         {
            int reason = (m_state & DCSF_NETWORK_PATH_PROBLEM) ? 1 : 0;
            m_state &= ~(DCSF_UNREACHABLE | DCSF_NETWORK_PATH_PROBLEM);
            EventBuilder(EVENT_NODE_UP, m_id)
               .param(_T("reason"), reason)
               .post();
            sendPollerMsg(PollOutputLevel::INFO, L"Node recovered from unreachable state");
            resyncDataCollectionConfiguration = true; // Will cause addition of all remotely collected DCIs on proxy
            // Set recovery time to provide grace period for capability expiration
            m_recoveryTime = now;
            goto restart_status_poll;
         }
         else
         {
            sendPollerMsg(PollOutputLevel::INFO, L"Node is connected");
         }
      }
   }

   // Special case: node without IP address but with agent - which means tunnel-only connectivity.
   // Recovery from unreachable state is handled by the check above when the agent reconnects.
   if (!m_ipAddress.isValidUnicast() && (m_capabilities & NC_IS_NATIVE_AGENT) && !agentConnected)
   {
      // Agent is not connected - check if tunnel as such is still there
      if (GetTunnelForNode(m_id) == nullptr)
      {
         if (!(m_state & DCSF_UNREACHABLE))
         {
            m_state |= DCSF_UNREACHABLE;
            m_downSince = time(nullptr);
            EventBuilder(EVENT_NODE_UNREACHABLE, m_id)
               .param(L"reasonCode", static_cast<int32_t>(NetworkPathFailureReason::AGENT_TUNNEL_DOWN))
               .param(L"reason", L"Agent tunnel disconnected")
               .param(L"rootCauseNodeId", static_cast<uint32_t>(0), EventBuilder::OBJECT_ID_FORMAT)
               .param(L"rootCauseNodeName", L"")
               .param(L"rootCauseInterfaceId", static_cast<uint32_t>(0), EventBuilder::OBJECT_ID_FORMAT)
               .param(L"rootCauseInterfaceName", L"")
               .param(L"description", L"Agent tunnel disconnected")
               .post();
            sendPollerMsg(PollOutputLevel::WARNING, L"Node is unreachable (agent tunnel disconnected)");
         }
         else
         {
            sendPollerMsg(PollOutputLevel::WARNING, L"Node is still unreachable");
         }
      }
   }

   POLL_CANCELLATION_CHECKPOINT_EX(delete eventQueue);

   // Get uptime and update boot time
   if (!(m_state & DCSF_UNREACHABLE))
   {
      time_t prevSysUpTime = m_sysUpTime;
      wchar_t buffer[MAX_RESULT_LENGTH];
      if (getMetricFromAgent(L"System.Uptime", buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         m_sysUpTime = wcstol(buffer, nullptr, 0);
         m_bootTime = time(nullptr) - m_sysUpTime;
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): boot time set to %u from agent"), m_name, m_id, (UINT32)m_bootTime);
      }
      else if (getMetricFromSNMP(m_snmpPort, SNMP_VERSION_DEFAULT, _T(".1.3.6.1.2.1.1.3.0"), buffer, MAX_RESULT_LENGTH, SNMP_RAWTYPE_NONE) == DCE_SUCCESS)
      {
         m_sysUpTime = wcstol(buffer, nullptr, 0) / 100;   // sysUpTime is in hundredths of a second
         m_bootTime = time(nullptr) - m_sysUpTime;
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): boot time set to %u from SNMP"), m_name, m_id, (UINT32)m_bootTime);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): unable to get system uptime"), m_name, m_id);
      }
      // Detect restart by comparing reported uptime with previous value. Using the counter directly avoids
      // false positives from the boot time (time(nullptr) - uptime) jittering by a second between polls due to
      // whole-second rounding and network latency. prevSysUpTime == 0 means first poll or recovery from unreachable.
      if ((prevSysUpTime != 0) && (m_sysUpTime < prevSysUpTime))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"StatusPoll(%s [%d]): system restart detected (previous uptime = " INT64_FMT ", new uptime = " INT64_FMT ")",
            m_name, m_id, static_cast<int64_t>(prevSysUpTime), static_cast<int64_t>(m_sysUpTime));
         sendPollerMsg(L"System was restarted since last status poll");
         if (!(m_flags & DCF_DISABLE_CONF_POLL))
         {
            updateInterfaceConfiguration();
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"StatusPoll(%s [%d]): interface resync after restart skipped (configuration poll disabled)", m_name, m_id);
            sendPollerMsg(L"Interface resync skipped (configuration poll disabled)");
         }
      }
   }
   else
   {
      m_bootTime = 0;
      m_sysUpTime = 0;
   }

   // Get agent uptime to check if it was restarted
   if (!(m_state & DCSF_UNREACHABLE) && isNativeAgent())
   {
      wchar_t buffer[MAX_RESULT_LENGTH];
      if (getMetricFromAgent(L"Agent.Uptime", buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         time_t prevAgentUptime = m_agentUpTime;
         m_agentUpTime = wcstol(buffer, nullptr, 0);
         if (prevAgentUptime > m_agentUpTime)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"StatusPoll(%s [%d]): agent restart detected", m_name, m_id);
            sendPollerMsg(L"Agent was restarted since last status poll");
            // agent was restarted, cancel existing file monitors (on agent side they should have been cancelled by restart)
            RemoveFileMonitorsByNodeId(m_id);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"StatusPoll(%s [%d]): unable to get agent uptime", m_name, m_id);
         RemoveFileMonitorsByNodeId(m_id);
         m_agentUpTime = 0;
      }
   }
   else
   {
      m_agentUpTime = 0;
   }

   // Get geolocation (location set manually by user is never overwritten)
   if (getGeoLocation().isManual())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"StatusPoll(%s [%d]): location is set manually, automatic update skipped", m_name, m_id);
   }
   else if (!(m_state & DCSF_UNREACHABLE))
   {
      bool geoLocationRetrieved = false;
      if (isNativeAgent())
      {
         TCHAR buffer[MAX_RESULT_LENGTH];
         if (getMetricFromAgent(_T("GPS.LocationData"), buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
         {
            GeoLocation location = GeoLocation::parseAgentData(buffer);
            if (location.getType() != GL_UNSET)
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): location set to %s, %s from agent"), m_name, m_id, location.getLatitudeAsString(), location.getLongitudeAsString());
               setGeoLocation(location);
               geoLocationRetrieved = true;
            }
         }
      }
      if (!geoLocationRetrieved)
      {
         NodeDeviceContext context(self());
         auto driver = getUsableDriverWithData(&context);
         if (driver.first != nullptr)
         {
            GeoLocation location = driver.first->getGeoLocation(&context, this, driver.second.get());
            if (location.getType() != GL_UNSET)
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): location set to %s, %s from device driver"), m_name, m_id, location.getLatitudeAsString(), location.getLongitudeAsString());
               setGeoLocation(location);
               geoLocationRetrieved = true;
            }
         }
      }
      if (!geoLocationRetrieved)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): unable to get system location"), m_name, m_id);
      }
   }

   // Get agent log and agent local database status
   if (!(m_state & DCSF_UNREACHABLE) && isNativeAgent())
   {
      TCHAR buffer[MAX_RESULT_LENGTH];
      if (getMetricFromAgent(_T("Agent.LogFile.Status"), buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         uint32_t status = _tcstol(buffer, nullptr, 0);
         if (status != 0)
            EventBuilder(EVENT_AGENT_LOG_PROBLEM, m_id)
               .param(_T("status"), status)
               .param(_T("description"), _T("could not open"))
               .post();
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): unable to get agent log status"), m_name, m_id);
      }

      if (getMetricFromAgent(_T("Agent.LocalDatabase.Status"), buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         uint32_t status = _tcstol(buffer, nullptr, 0);
         const TCHAR *statusDescription[3]= {
                                       _T("normal"),
                                       _T("could not open database"),
                                       _T("could not update database"),
                                       };
         if (status != 0)
            EventBuilder(EVENT_AGENT_LOCAL_DATABASE_PROBLEM, m_id)
               .param(_T("statusCode"), status)
               .param(_T("description"), (status < 3) ? statusDescription[status] : _T("unknown problem"))
               .post();
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%u]): unable to get agent local database status"), m_name, m_id);
      }
   }

   // Get user agent capability
   if (!(m_state & DCSF_UNREACHABLE) && isNativeAgent())
   {
      TCHAR buffer[MAX_RESULT_LENGTH];
      if (getMetricFromAgent(_T("Agent.IsUserAgentInstalled"), buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         uint32_t status = _tcstol(buffer, nullptr, 0);
         if (status != 0)
            m_capabilities |= NC_HAS_USER_AGENT;
         else
            m_capabilities &= ~NC_HAS_USER_AGENT;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%u]): cannot get user agent information"), m_name, m_id);
      }
   }

   // Check if agent restart is pending
   if (!(m_state & DCSF_UNREACHABLE) && isNativeAgent())
   {
      TCHAR buffer[MAX_RESULT_LENGTH];
      if (getMetricFromAgent(L"Agent.IsRestartPending", buffer, MAX_RESULT_LENGTH) == DCE_SUCCESS)
      {
         if (_tcstol(buffer, nullptr, 0) != 0)
            m_state |= NSF_AGENT_RESTART_PENDING;
         else
            m_state &= ~NSF_AGENT_RESTART_PENDING;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"StatusPoll(%s [%u]): unable to get agent restart pending status", m_name, m_id);
      }
   }

   // Check time on remote system
   if (!(m_state & DCSF_UNREACHABLE) && isNativeAgent())
   {
      shared_ptr<AgentConnectionEx> conn = getAgentConnection();
      if (conn != nullptr)
      {
         int64_t remoteTime;
         int32_t offset;
         bool allowSync;
         uint32_t rcc = conn->getRemoteSystemTime(&remoteTime, &offset, nullptr, &allowSync);
         if (rcc == ERR_SUCCESS)
         {
            TCHAR timeText[64];
            FormatTimestamp(static_cast<time_t>(remoteTime / 1000), timeText);
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%u]): remote system time is %s, offset %d ms"), m_name, m_id, timeText, offset);
            sendPollerMsg(_T("Remote system time is %s, offset %d ms"), timeText, offset);
            if (abs(offset) > 5000)
            {
               sendPollerMsg(PollOutputLevel::WARNING, _T("   Time difference exceeds 5 seconds"));
               if (allowSync)
               {
                  sendPollerMsg(_T("   Performing coarse time synchronization"));
                  uint32_t rcc = conn->synchronizeTime();
                  if (rcc == ERR_SUCCESS)
                     sendPollerMsg(PollOutputLevel::INFO, _T("   Time is synchronized"));
                  else
                     sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot synchronize time (%s)"), AgentErrorCodeToText(rcc));
               }
            }
         }
      }
   }

   // Send delayed events and destroy delayed event queue
   if (eventQueue != nullptr)
   {
      ResendEvents(eventQueue);
      delete eventQueue;
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Call hooks in loaded modules
   ENUMERATE_MODULES(pfStatusPollHook)
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%d]): calling hook in module %s"), m_name, m_id, CURRENT_MODULE.name);
      CURRENT_MODULE.pfStatusPollHook(this, poller);
   }

   // Execute hook script
   poller->setStatus(_T("hook"));
   executeHookScript(_T("StatusPoll"));

   if (resyncDataCollectionConfiguration)
   {
      // call to onDataCollectionChange will force data collection
      // configuration upload to this node or relevant proxy nodes
      onDataCollectionChange();
   }

   poller->setStatus(_T("cleanup"));

   if (oldCapabilities != m_capabilities)
      EventBuilder(EVENT_NODE_CAPABILITIES_CHANGED, m_id)
         .param(_T("oldCapabilities"), oldCapabilities, EventBuilder::HEX_64BIT_FORMAT)
         .param(_T("newCapabilities"), m_capabilities, EventBuilder::HEX_64BIT_FORMAT)
         .post();

   if (oldState != m_state)
   {
      markAsModified(MODIFY_RUNTIME); // only notify clients
   }

   if ((oldCapabilities != m_capabilities) || !oldPathCheckResult.equals(m_pathCheckResult))
   {
      markAsModified(MODIFY_NODE_PROPERTIES);
   }

   calculateCompoundStatus();

   if (IsZoningEnabled())
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         zone->updateProxyStatus(self(), true);
      }
   }

   sendPollerMsg(_T("Finished status poll of node %s"), m_name);
   sendPollerMsg(_T("Node status after poll is %s"), GetStatusAsText(m_status, true));

   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Finished status poll of node %s (ID: %d)"), m_name, m_id);

   // Check if the node has to be deleted due to long downtime (only on polls without output receiver)
   if (output == nullptr)
   {
      time_t unreachableDeleteDays = (time_t)ConfigReadInt(_T("Objects.DeleteUnreachableNodesPeriod"), 0);
      if ((unreachableDeleteDays > 0) && (m_downSince > 0) &&
          (time(nullptr) - m_downSince > unreachableDeleteDays * 24 * 3600))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 2, _T("Delete node %s [%u] because it is unreachable for more than %d days"),
                  m_name, m_id, static_cast<int>(unreachableDeleteDays));
         ThreadPoolExecute(g_mainThreadPool, BackgroundDeleteNode, self());
      }
   }
}

/**
 * Check single element of network path
 */
NetworkPathCheckResult Node::checkNetworkPathElement(uint32_t nodeId, const TCHAR *nodeType, bool isProxy, bool isSwitch, bool secondPass)
{
   if (nodeId == m_id)
   {
      // Node cannot be its own network path element (can happen when interface peer resolves to the node itself)
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathElement(%s [%d]): %s is the node itself, skipping", m_name, m_id, nodeType);
      return NetworkPathCheckResult();
   }

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(nodeId, OBJECT_NODE));
   if (node == nullptr)
      return NetworkPathCheckResult();

   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPathElement(%s [%d]): found %s: %s [%d]"), m_name, m_id, nodeType, node->getName(), node->getId());

   if (secondPass && (node->m_statusPollState.getLastCompleted() < time(nullptr) - 1))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPathElement(%s [%d]): forced status poll on node %s [%d]"),
                m_name, m_id, node->getName(), node->getId());
      node->startForcedStatusPoll();
      PollerInfo *poller = RegisterPoller(PollerType::STATUS, node);
      poller->startExecution();
      node->statusPoll(poller, nullptr);
      delete poller;
   }

   if (node->isDown())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPathElement(%s [%d]): %s %s [%d] is down"),
                m_name, m_id, nodeType, node->getName(), node->getId());
      sendPollerMsg(PollOutputLevel::WARNING, _T("   %s %s is down"), nodeType, node->getName());
      return NetworkPathCheckResult(isProxy ? NetworkPathFailureReason::PROXY_NODE_DOWN : (isSwitch ? NetworkPathFailureReason::SWITCH_DOWN : NetworkPathFailureReason::ROUTER_DOWN), node->getId());
   }
   if (isProxy && node->isNativeAgent() && (node->getState() & NSF_AGENT_UNREACHABLE))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPathElement(%s [%d]): agent on %s %s [%d] is down"),
                m_name, m_id, nodeType, node->getName(), node->getId());
      sendPollerMsg(PollOutputLevel::WARNING, _T("   Agent on %s %s is down"), nodeType, node->getName());
      return NetworkPathCheckResult(NetworkPathFailureReason::PROXY_AGENT_UNREACHABLE, node->getId());
   }
   return NetworkPathCheckResult();
}

/**
 * Trace layer 2 path from last L3 hop through switches using FDB lookups.
 * Checks each intermediate switch for failures (down or interface disabled).
 */
NetworkPathCheckResult Node::checkNetworkPathLayer2Trace(const shared_ptr<Node>& lastL3Hop, uint32_t lastL3HopIfIndex, bool secondPass)
{
   MacAddress targetMac = getPrimaryMacAddress();
   if (!targetMac.isValid())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): target node has no known MAC address", m_name, m_id);
      return NetworkPathCheckResult();
   }

   shared_ptr<Interface> routerIface = lastL3Hop->findInterfaceByIndex(lastL3HopIfIndex);
   if (routerIface == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): cannot find interface with index %u on router %s [%d]",
               m_name, m_id, lastL3HopIfIndex, lastL3Hop->getName(), lastL3Hop->getId());
      return NetworkPathCheckResult();
   }

   uint32_t currentNodeId = routerIface->getPeerNodeId();
   if (currentNodeId == 0)
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): router interface %s has no peer information",
               m_name, m_id, routerIface->getName());
      return NetworkPathCheckResult();
   }

   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): starting L2 trace from router %s [%d], target MAC %s",
            m_name, m_id, lastL3Hop->getName(), lastL3Hop->getId(), targetMac.toString().cstr());

   HashSet<uint32_t> visitedNodes;
   for (int hop = 0; hop < 10; hop++)
   {
      if (currentNodeId == m_id)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): reached target node, no failures found", m_name, m_id);
         return NetworkPathCheckResult();
      }

      if (visitedNodes.contains(currentNodeId))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): loop detected at node [%u]", m_name, m_id, currentNodeId);
         break;
      }
      visitedNodes.put(currentNodeId);

      NetworkPathCheckResult result = checkNetworkPathElement(currentNodeId, L"upstream switch", false, true, secondPass);
      if (result.rootCauseFound)
         return result;

      shared_ptr<Node> switchNode = static_pointer_cast<Node>(FindObjectById(currentNodeId, OBJECT_NODE));
      if (switchNode == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): cannot find node object [%u]", m_name, m_id, currentNodeId);
         break;
      }

      shared_ptr<ForwardingDatabase> fdb = switchNode->getCachedSwitchForwardingDatabase();
      if (fdb == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): no FDB available on switch %s [%d]",
                  m_name, m_id, switchNode->getName(), switchNode->getId());
         break;
      }

      bool isStatic;
      uint32_t ifIndex = fdb->findMacAddress(targetMac, &isStatic);
      if (ifIndex == 0)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): target MAC not found in FDB of switch %s [%d]",
                  m_name, m_id, switchNode->getName(), switchNode->getId());
         break;
      }

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): target MAC found on ifIndex %u of switch %s [%d]",
               m_name, m_id, ifIndex, switchNode->getName(), switchNode->getId());

      shared_ptr<Interface> outIface = switchNode->findInterfaceByIndex(ifIndex);
      if (outIface != nullptr)
      {
         if ((outIface->getAdminState() == IF_ADMIN_STATE_DOWN) || (outIface->getAdminState() == IF_ADMIN_STATE_TESTING))
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"Node::checkNetworkPathLayer2Trace(%s [%d]): interface %s [%d] on switch %s [%d] is administratively down",
                     m_name, m_id, outIface->getName(), outIface->getId(), switchNode->getName(), switchNode->getId());
            sendPollerMsg(PollOutputLevel::WARNING, L"   Upstream interface %s on switch %s is administratively down", outIface->getName(), switchNode->getName());
            return NetworkPathCheckResult(NetworkPathFailureReason::INTERFACE_DISABLED, switchNode->getId(), outIface->getId());
         }

         uint32_t nextNodeId = outIface->getPeerNodeId();
         if (nextNodeId == 0)
         {
            if (fdb->isSingleMacOnPort(ifIndex))
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): single MAC on port, likely direct connection from switch %s [%d]",
                        m_name, m_id, switchNode->getName(), switchNode->getId());
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): no peer info on interface %s of switch %s [%d], stopping trace",
                        m_name, m_id, outIface->getName(), switchNode->getName(), switchNode->getId());
            }
            break;
         }
         currentNodeId = nextNodeId;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2Trace(%s [%d]): cannot find interface with index %u on switch %s [%d]",
                  m_name, m_id, ifIndex, switchNode->getName(), switchNode->getId());
         break;
      }
   }

   return NetworkPathCheckResult();
}

/**
 * Check network path between node and management server to detect possible intermediate node failure - layer 2
 *
 * @return true if network path problems found
 */
NetworkPathCheckResult Node::checkNetworkPathLayer2(bool secondPass, const StatusPollProxyEvidence& proxyEvidence)
{
   if (IsShutdownInProgress())
      return NetworkPathCheckResult();

   time_t now = time(nullptr);

   // Check proxy node(s). Evaluate proxies that were actually used by failed poll attempts,
   // not the proxy that would be selected now - during proxy flapping the current selection
   // may differ from the proxy that caused the poll failure.
   if (IsZoningEnabled() && (m_zoneUIN != 0))
   {
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if ((zone != nullptr) && !zone->isProxyNode(m_id))
      {
         if (proxyEvidence.count > 0)
         {
            for(int i = 0; i < proxyEvidence.count; i++)
            {
               if (proxyEvidence.entries[i].proxyNodeId == m_id)
                  continue;
               NetworkPathCheckResult result = checkNetworkPathElement(proxyEvidence.entries[i].proxyNodeId, _T("zone proxy"), true, false, secondPass);
               if (result.rootCauseFound)
                  return result;
            }

            // Even if proxy state does not reflect a failure yet, server-side observation of
            // failed communication with proxy agent during this poll is authoritative
            for(int i = 0; i < proxyEvidence.count; i++)
            {
               if ((proxyEvidence.entries[i].proxyNodeId == m_id) || !proxyEvidence.entries[i].proxyUnreachable)
                  continue;
               shared_ptr<NetObj> proxyNode = FindObjectById(proxyEvidence.entries[i].proxyNodeId, OBJECT_NODE);
               if (proxyNode != nullptr)
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"Node::checkNetworkPathLayer2(%s [%u]): communication with zone proxy %s [%u] failed during status poll",
                           m_name, m_id, proxyNode->getName(), proxyNode->getId());
                  sendPollerMsg(PollOutputLevel::WARNING, _T("   Communication with agent on zone proxy %s failed during status poll"), proxyNode->getName());
                  return NetworkPathCheckResult(NetworkPathFailureReason::PROXY_AGENT_UNREACHABLE, proxyNode->getId());
               }
            }
         }
         else
         {
            // No proxied poll attempts recorded - check proxies currently assigned to this node
            // (read directly to avoid proxy re-selection side effects)
            uint32_t primaryProxy = getAssignedZoneProxyId(false);
            if ((primaryProxy != 0) && (primaryProxy != m_id))
            {
               NetworkPathCheckResult result = checkNetworkPathElement(primaryProxy, _T("zone proxy"), true, false, secondPass);
               if (result.rootCauseFound)
                  return result;
            }
            uint32_t backupProxy = getAssignedZoneProxyId(true);
            if ((backupProxy != 0) && (backupProxy != m_id) && (backupProxy != primaryProxy))
            {
               NetworkPathCheckResult result = checkNetworkPathElement(backupProxy, _T("zone proxy"), true, false, secondPass);
               if (result.rootCauseFound)
                  return result;
            }
         }
      }
   }

   // Check directly connected switch
   sendPollerMsg(_T("Checking Ethernet connectivity..."));
   shared_ptr<Interface> iface = findInterfaceByIP(m_ipAddress);
   if (iface != nullptr)
   {
      if  (iface->getPeerNodeId() != 0)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPath(%s [%d]): found interface object for primary IP: %s [%d]"), m_name, m_id, iface->getName(), iface->getId());
         NetworkPathCheckResult result = checkNetworkPathElement(iface->getPeerNodeId(), _T("upstream switch"), false, true, secondPass);
         if (result.rootCauseFound)
            return result;

         shared_ptr<NetObj> switchNode = FindObjectById(iface->getPeerNodeId(), OBJECT_NODE);
         shared_ptr<Interface> switchIface = static_pointer_cast<Interface>(FindObjectById(iface->getPeerInterfaceId(), OBJECT_INTERFACE));
         if ((switchNode != nullptr) && (switchIface != nullptr) &&
             ((switchIface->getAdminState() == IF_ADMIN_STATE_DOWN) || (switchIface->getAdminState() == IF_ADMIN_STATE_TESTING)))
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): upstream interface %s [%d] on switch %s [%d] is administratively down"),
                        m_name, m_id, switchIface->getName(), switchIface->getId(), switchNode->getName(), switchNode->getId());
            sendPollerMsg(PollOutputLevel::WARNING, _T("   Upstream interface %s on node %s is administratively down"), switchIface->getName(), switchNode->getName());
            result.rootCauseFound = true;
            result.reason = NetworkPathFailureReason::INTERFACE_DISABLED;
            result.rootCauseNodeId = switchNode->getId();
            result.rootCauseInterfaceId = switchIface->getId();
            return result;
         }
      }
      else
      {
         int type = 0;
         shared_ptr<NetObj> cp = FindInterfaceConnectionPoint(iface->getMacAddress(), &type);
         if (cp != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPath(%s [%d]): found connection point: %s [%u]"), m_name, m_id, cp->getName(), cp->getId());
            if (secondPass)
            {
               shared_ptr<Node> node = (cp->getObjectClass() == OBJECT_INTERFACE) ? static_cast<Interface*>(cp.get())->getParentNode() : static_cast<AccessPoint*>(cp.get())->getController();
               if ((node != nullptr) && !node->isDown() && (node->m_statusPollState.getLastCompleted() < now - 1))
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPath(%s [%d]): forced status poll on node %s [%d]"),
                              m_name, m_id, node->getName(), node->getId());
                  static_cast<Pollable&>(*node).doForcedStatusPoll(RegisterPoller(PollerType::STATUS, node));
               }
            }

            if (cp->getObjectClass() == OBJECT_INTERFACE)
            {
               Interface *iface = static_cast<Interface*>(cp.get());
               if ((iface->getAdminState() == IF_ADMIN_STATE_DOWN) || (iface->getAdminState() == IF_ADMIN_STATE_TESTING))
               {
                  String parentNodeName = iface->getParentNodeName();
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%u]): upstream interface %s [%u] on switch %s [%u] is administratively down"),
                              m_name, m_id, iface->getName(), iface->getId(), parentNodeName.cstr(), iface->getParentNodeId());
                  sendPollerMsg(PollOutputLevel::WARNING, _T("   Upstream interface %s on node %s is administratively down"),
                                iface->getName(), parentNodeName.cstr());
                  return NetworkPathCheckResult(NetworkPathFailureReason::INTERFACE_DISABLED, iface->getParentNodeId(), iface->getId());
               }
            }
            else if (cp->getObjectClass() == OBJECT_ACCESSPOINT)
            {
               AccessPoint *ap = static_cast<AccessPoint*>(cp.get());
               if ((ap->getState() == AP_DOWN) || (ap->getState() == AP_UNPROVISIONED))
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): wireless access point %s [%u] is down"),
                              m_name, m_id, ap->getName(), ap->getId());
                  sendPollerMsg(PollOutputLevel::WARNING, _T("   Wireless access point %s is down"), ap->getName());
                  return NetworkPathCheckResult(NetworkPathFailureReason::WIRELESS_AP_DOWN, ap->getId());
               }
            }
         }
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): cannot find interface object for primary IP"), m_name, m_id);
   }

   // If management server is on the same subnet as target node, do full L2 trace
   shared_ptr<Node> mgmtNode = static_pointer_cast<Node>(FindObjectById(g_dwMgmtNode, OBJECT_NODE));
   if (mgmtNode != nullptr)
   {
      shared_ptr<Interface> mgmtIface = mgmtNode->findInterfaceInSameSubnet(m_ipAddress);
      if ((mgmtIface != nullptr) && (mgmtIface->getIfIndex() != 0))
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, L"Node::checkNetworkPathLayer2(%s [%u]): management node is on the same subnet, starting full L2 trace from %s [%u] ifIndex=%u",
                  m_name, m_id, mgmtNode->getName(), mgmtNode->getId(), mgmtIface->getIfIndex());
         sendPollerMsg(L"Checking L2 path from management node %s...", mgmtNode->getName());
         NetworkPathCheckResult result = checkNetworkPathLayer2Trace(mgmtNode, mgmtIface->getIfIndex(), secondPass);
         if (result.rootCauseFound)
            return result;
      }
   }

   return NetworkPathCheckResult();
}

/**
 * Check network path between node and management server to detect possible intermediate node failure - layer 3
 *
 * @return true if network path problems found
 */
NetworkPathCheckResult Node::checkNetworkPathLayer3(bool secondPass)
{
   if (IsShutdownInProgress())
      return NetworkPathCheckResult();

   shared_ptr<Node> mgmtNode = static_pointer_cast<Node>(FindObjectById(g_dwMgmtNode, OBJECT_NODE));
   if (mgmtNode == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): cannot find management node"), m_name, m_id);
      return NetworkPathCheckResult();
   }

   shared_ptr<NetworkPath> trace = TraceRoute(mgmtNode, self());
   if ((trace == nullptr) && (m_lastKnownNetworkPath == nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): trace not available"), m_name, m_id);
      return NetworkPathCheckResult();
   }
   if ((trace == nullptr) || !trace->isComplete())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): current trace is %s, using cached trace"),
               m_name, m_id, (trace == nullptr) ? _T("not available") : _T("incomplete"));
      lockProperties();
      if (m_lastKnownNetworkPath != nullptr)
         trace = m_lastKnownNetworkPath;
      unlockProperties();
   }
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): trace available, %d hops, %s"),
             m_name, m_id, trace->getHopCount(), trace->isComplete() ? _T("complete") : _T("incomplete"));

   // We will do path check in two passes
   // If unreachable intermediate node will be found on first pass,
   // then method will just return true. Otherwise, we will do
   // second pass, this time forcing status poll on each node in the path.
   sendPollerMsg(_T("Checking network path (%s pass)..."), secondPass ? _T("second") : _T("first"));
   NetworkPathCheckResult result;
   for(int i = 0; i < trace->getHopCount(); i++)
   {
      NetworkPathElement *hop = trace->getHopInfo(i);
      if ((hop->object == nullptr) || (hop->object->getId() == m_id) || (hop->object->getObjectClass() != OBJECT_NODE))
         continue;

      // Check for loops
      if (i > 0)
      {
         for(int j = i - 1; j >= 0; j--)
         {
            NetworkPathElement *prevHop = trace->getHopInfo(j);
            if (prevHop->object == hop->object)
            {
               prevHop = trace->getHopInfo(i - 1);
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): routing loop detected on upstream node %s [%d]"),
                           m_name, m_id, prevHop->object->getName(), prevHop->object->getId());
               sendPollerMsg(PollOutputLevel::WARNING, _T("   Routing loop detected on upstream node %s"), prevHop->object->getName());

               EventBuilder(EVENT_ROUTING_LOOP_DETECTED, prevHop->object->getId())
                  .param(_T("protocol"), (trace->getSourceAddress().getFamily() == AF_INET6) ? _T("IPv6") : _T("IPv4"))
                  .param(_T("destNodeId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("destAddress"), m_ipAddress)
                  .param(_T("sourceNodeId"), g_dwMgmtNode, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("sourceAddress"), (trace->getSourceAddress()))
                  .param(_T("prefix"), prevHop->route)
                  .param(_T("prefixLength"), prevHop->route.getMaskBits())
                  .param(_T("nextHopNodeId"), hop->object->getId(), EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("nextHopAddress"), prevHop->nextHop)
                  .post();

               result.rootCauseFound = true;
               result.reason = NetworkPathFailureReason::ROUTING_LOOP;
               result.rootCauseNodeId = hop->object->getId();
               break;
            }
         }
         if (result.rootCauseFound)
            break;
      }

      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Node::checkNetworkPath(%s [%d]): checking upstream router %s [%d]"),
                  m_name, m_id, hop->object->getName(), hop->object->getId());
      result = checkNetworkPathElement(hop->object->getId(), _T("upstream router"), false, false, secondPass);
      if (result.rootCauseFound)
         break;

      if (hop->type == NetworkPathElementType::ROUTE)
      {
         shared_ptr<Interface> iface = static_cast<Node&>(*hop->object).findInterfaceByIndex(hop->ifIndex);
         if ((iface != nullptr) && ((iface->getAdminState() == IF_ADMIN_STATE_DOWN) || (iface->getAdminState() == IF_ADMIN_STATE_TESTING)))
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetworkPath(%s [%d]): upstream interface %s [%d] on node %s [%d] is administratively down"),
                        m_name, m_id, iface->getName(), iface->getId(), hop->object->getName(), hop->object->getId());
            sendPollerMsg(PollOutputLevel::WARNING, _T("   Upstream interface %s on node %s is administratively down"), iface->getName(), hop->object->getName());
            result.rootCauseFound = true;
            result.reason = NetworkPathFailureReason::INTERFACE_DISABLED;
            result.rootCauseNodeId = hop->object->getId();
            result.rootCauseInterfaceId = iface->getId();
            break;
         }
      }
      else if (hop->type == NetworkPathElementType::VPN)
      {
         // Next hop is behind VPN tunnel
         shared_ptr<VPNConnector> vpnConn = static_pointer_cast<VPNConnector>(FindObjectById(hop->ifIndex, OBJECT_VPNCONNECTOR));
         if ((vpnConn != nullptr) && (vpnConn->getStatus() == STATUS_CRITICAL))
         {
            result.rootCauseFound = true;
            result.reason = NetworkPathFailureReason::VPN_TUNNEL_DOWN;
            result.rootCauseNodeId = hop->object->getId();
            result.rootCauseInterfaceId = vpnConn->getId();
            break;
         }
      }
   }

   if (!result.rootCauseFound && trace->isComplete())
   {
      // Find last ROUTE hop (the router with direct connection to target subnet)
      NetworkPathElement *lastRouteHop = nullptr;
      for (int i = trace->getHopCount() - 1; i >= 0; i--)
      {
         NetworkPathElement *hop = trace->getHopInfo(i);
         if ((hop->type == NetworkPathElementType::ROUTE) && (hop->object != nullptr) && (hop->object->getId() != m_id))
         {
            lastRouteHop = hop;
            break;
         }
      }

      if ((lastRouteHop != nullptr) && (lastRouteHop->ifIndex != 0))
      {
         shared_ptr<Node> lastRouter = static_pointer_cast<Node>(lastRouteHop->object);
         sendPollerMsg(L"Checking L2 path from last router %s...", lastRouter->getName());
         result = checkNetworkPathLayer2Trace(lastRouter, lastRouteHop->ifIndex, secondPass);
      }
   }

   lockProperties();
   if ((trace != m_lastKnownNetworkPath) && trace->isComplete())
   {
      m_lastKnownNetworkPath = trace;
   }
   unlockProperties();
   return result;
}

/**
 * Check network path between node and management server to detect possible intermediate node failure
 *
 * @return true if network path problems found
 */
NetworkPathCheckResult Node::checkNetworkPath(const StatusPollProxyEvidence& proxyEvidence)
{
   NetworkPathCheckResult result = checkNetworkPathLayer2(false, proxyEvidence);
   if (result.rootCauseFound)
      return result;

   result = checkNetworkPathLayer3(false);
   if (result.rootCauseFound)
      return result;

   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, L"Node::checkNetworkPath(%s [%u]): will do second pass", m_name, m_id);

   result = checkNetworkPathLayer2(true, proxyEvidence);
   if (result.rootCauseFound)
      return result;

   return checkNetworkPathLayer3(true);
}

/**
 * Check agent policy binding
 * Intended to be called only from configuration poller
 */
void Node::checkAgentPolicyBinding(const shared_ptr<AgentConnectionEx>& conn)
{
   sendPollerMsg(L"   Checking agent policy deployment");

   AgentPolicyInfo *ap;
   uint32_t rcc = conn->getPolicyInventory(&ap);
   if (rcc == ERR_SUCCESS)
   {
      // Templates are called without relation locks held: they may take this node's locks (agent connection, properties)
      SharedObjectArray<Template> templates;
      unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
      for(const shared_ptr<NetObj>& parent : *parents)
      {
         if (parent->getObjectClass() == OBJECT_TEMPLATE)
         {
            templates.add(static_pointer_cast<Template>(parent));
         }
         else if (parent->getObjectClass() == OBJECT_CLUSTER)
         {
            unique_ptr<SharedObjectArray<NetObj>> clusterTemplates = parent->getParents(OBJECT_TEMPLATE);
            for(const shared_ptr<NetObj>& t : *clusterTemplates)
               templates.add(static_pointer_cast<Template>(t));
         }
      }

      // Check for unbound but installed policies
      for(int i = 0; i < ap->size(); i++)
      {
         uuid guid = ap->getGuid(i);
         bool found = false;
         for(const shared_ptr<Template>& t : templates)
         {
            if (t->hasPolicy(guid))
            {
               found = true;
               break;
            }
         }

         if (!found)
         {
            sendPollerMsg(L"      Removing policy %s from agent", guid.toString().cstr());
            auto data = make_shared<AgentPolicyRemovalData>(self(), guid, ap->getType(i), isNewPolicyTypeFormatSupported());
            nx_swprintf(data->debugId, 256, L"%s [%u] from %s/%s", getName(), getId(), L"unknown", guid.toString().cstr());

            wchar_t key[64];
            nx_swprintf(key, 64, L"AgentPolicyDeployment_%u", m_id);
            ThreadPoolExecuteSerialized(g_mainThreadPool, key, RemoveAgentPolicy, data);
         }
      }

      // Check for bound but not installed policies and schedule it's installation again
      shared_ptr<Node> node = self();
      for(const shared_ptr<Template>& t : templates)
         t->checkPolicyDeployment(node, ap);

      m_capabilities |= ap->isNewTypeFormat() ? NC_IS_NEW_POLICY_TYPES : 0;
      delete ap;
   }
   else
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("      Cannot get policy inventory from agent (%s)"), AgentErrorCodeToText(rcc));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): AgentConnection::getPolicyInventory() failed: rcc=%d"), m_name, rcc);
   }
}

/**
 * Update primary IP address from primary name
 */
void Node::updatePrimaryIpAddr()
{
   if (m_primaryHostName.isNull() || m_primaryHostName.isEmpty() || IsShutdownInProgress())
      return;

   InetAddress ipAddr = ResolveHostName(m_zoneUIN, m_primaryHostName);
   if (ipAddr.equals(getIpAddress()))
      return;

   if (ipAddr.isValidUnicast() || !wcscmp(m_primaryHostName, L"0.0.0.0") || ((m_capabilities & NC_IS_LOCAL_MGMT) && ipAddr.isLoopback()))
   {
      if (ConfigReadBoolean(L"Objects.Nodes.CheckIPConflictOnDNSResolve", false) && ipAddr.isValidUnicast())
      {
         shared_ptr<NetObj> conflictNode = FindNodeByIP(m_zoneUIN, ipAddr);
         if (conflictNode == nullptr)
            conflictNode = FindAccessPointByIP(m_zoneUIN, ipAddr);
         if ((conflictNode != nullptr) && (conflictNode->getId() != m_id))
         {
            wchar_t buffer[64];
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"DNS resolved %s to %s for node %s [%u], but this IP is already assigned to %s %s [%u]",
               m_primaryHostName.cstr(), ipAddr.toString(buffer), m_name, m_id, conflictNode->getObjectClassName(), conflictNode->getName(), conflictNode->getId());
            EventBuilder(EVENT_DNS_RESOLVE_CONFLICT, m_id)
               .param(L"primaryHostName", m_primaryHostName)
               .param(L"newIpAddress", ipAddr)
               .param(L"conflictingNodeName", conflictNode->getName())
               .param(L"conflictingNodeId", conflictNode->getId())
               .post();
            return;
         }
      }

      wchar_t buffer1[64], buffer2[64];
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"IP address for node %s [%u] changed from %s to %s", m_name, m_id, m_ipAddress.toString(buffer1), ipAddr.toString(buffer2));
      EventBuilder(EVENT_IP_ADDRESS_CHANGED, m_id)
         .param(L"newIpAddress", ipAddr)
         .param(L"oldIpAddress", m_ipAddress)
         .post();

      lockProperties();

      // If node name is the old IP address, update it to the new one
      wchar_t oldIpText[64];
      m_ipAddress.toString(oldIpText);
      if (!wcscmp(oldIpText, m_name))
      {
         ipAddr.toString(m_name);
         setModified(MODIFY_COMMON_PROPERTIES);
      }

      setPrimaryIPAddress(ipAddr);
      unlockProperties();

      agentLock();
      deleteAgentConnection();
      agentUnlock();
   }
   else if (ConfigReadBoolean(L"Objects.Nodes.ClearIPAddressOnDNSFailure", false) && m_ipAddress.isValidUnicast() && !ipAddr.isValid())
   {
      wchar_t buffer[64];
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"DNS resolution failed for node %s [%u] hostname %s, clearing IP address %s",
         m_name, m_id, m_primaryHostName.cstr(), m_ipAddress.toString(buffer));
      EventBuilder(EVENT_DNS_RESOLUTION_FAILED, m_id)
         .param(L"primaryHostName", m_primaryHostName)
         .param(L"oldIpAddress", m_ipAddress)
         .post();

      lockProperties();
      setPrimaryIPAddress(InetAddress());
      unlockProperties();

      agentLock();
      deleteAgentConnection();
      agentUnlock();
   }
}

/**
 * Read baseboard information from agent
 */
static int ReadBaseboardInformation(Node *node, ObjectArray<HardwareComponent> *components)
{
   TCHAR buffer[256 * 4];
   memset(buffer, 0, sizeof(buffer));

   static const TCHAR *metrics[4] =
   {
      _T("Hardware.Baseboard.Manufacturer"),
      _T("Hardware.Baseboard.Product"),
      _T("Hardware.Baseboard.SerialNumber"),
      _T("Hardware.Baseboard.Type")
   };

   int readCount = 0;
   for(int i = 0; i < 4; i++)
   {
      if (node->getMetricFromAgent(metrics[i], &buffer[i * 256], 256) == ERR_SUCCESS)
         readCount++;
   }

   if (readCount > 0)
   {
      components->add(new HardwareComponent(HWC_BASEBOARD, 0, &buffer[256 * 3], buffer, &buffer[256], nullptr, &buffer[512]));
   }
   return readCount;
}

/**
 * Read hardware component information using given table
 */
static int ReadHardwareInformation(Node *node, ObjectArray<HardwareComponent> *components, HardwareComponentCategory category, const TCHAR *tableName)
{
   shared_ptr<Table> table;
   if (node->getTableFromAgent(tableName, &table) != DCE_SUCCESS)
      return 0;

   bool resequence = false;
   int base = components->size();
   for(int i = 0; i < table->getNumRows(); i++)
   {
      HardwareComponent *c = new HardwareComponent(category, *table, i);
      if (!resequence)
      {
         // Check for duplicate indexes - older agent versions that use BIOS handles may return duplicate handles
         for(int j = base; j < components->size(); j++)
         {
            if (components->get(j)->getIndex() == c->getIndex())
            {
               resequence = true;
               break;
            }
         }
      }
      components->add(c);
   }

   if (resequence)
   {
      for(int i = base, index = 0; i < components->size(); i++, index++)
         components->get(i)->setIndex(index);
   }

   return 1;
}

/**
 * Update hardware property
 */
bool Node::updateSystemHardwareProperty(SharedString &property, const TCHAR *value, const TCHAR *displayName)
{
   bool modified = false;
   if (_tcscmp(property, value))
   {
      if (*value != 0)
         sendPollerMsg(_T("   System hardware %s set to %s"), displayName, value);
      property = value;
      modified = true;
   }
   return modified;
}

/**
 * Update general system hardware information
 */
bool Node::updateSystemHardwareInformation(PollerInfo *poller)
{
   // Skip for EtherNet/IP devices because hardware information is updated
   // from identity message and if SNMP is present on device it may override
   // it with incorrect values
   if (m_capabilities & NC_IS_ETHERNET_IP)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): skipping Node::updateSystemHardwareInformation for EtherNet/IP device"), m_name);
      return false;
   }

   poller->setStatus(_T("hardware check"));
   sendPollerMsg(_T("Updating general system hardware information"));

   DeviceHardwareInfo hwInfo;
   memset(&hwInfo, 0, sizeof(hwInfo));

   bool success = false;
   if (m_capabilities & NC_IS_NATIVE_AGENT)
   {
      if (getMetricFromAgent(_T("Hardware.System.Manufacturer"), hwInfo.vendor, sizeof(hwInfo.vendor) / sizeof(TCHAR)) == DCE_SUCCESS)
         success = true;
      if (getMetricFromAgent(_T("Hardware.System.Product"), hwInfo.productName, sizeof(hwInfo.productName) / sizeof(TCHAR)) == DCE_SUCCESS)
         success = true;
      if (getMetricFromAgent(_T("Hardware.System.ProductCode"), hwInfo.productCode, sizeof(hwInfo.productCode) / sizeof(TCHAR)) == DCE_SUCCESS)
         success = true;
      if (getMetricFromAgent(_T("Hardware.System.Version"), hwInfo.productVersion, sizeof(hwInfo.productVersion) / sizeof(TCHAR)) == DCE_SUCCESS)
         success = true;
      if (getMetricFromAgent(_T("Hardware.System.SerialNumber"), hwInfo.serialNumber, sizeof(hwInfo.serialNumber) / sizeof(TCHAR)) == DCE_SUCCESS)
         success = true;
   }

   if (!success)
   {
      NodeDeviceContext context(self());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         success = driver.first->getHardwareInformation(&context, this, driver.second.get(), &hwInfo);
      }
      if ((!success || (hwInfo.vendor[0] == 0) || (hwInfo.productName[0] == 0) || (hwInfo.productVersion[0] == 0) || (hwInfo.serialNumber[0] == 0)) &&
          ((m_capabilities & (NC_IS_SNMP | NC_HAS_ENTITY_MIB)) == (NC_IS_SNMP | NC_HAS_ENTITY_MIB)))
      {
         // Try to get hardware information from ENTITY MIB
         uint32_t rootIndex = 0;
         bool hasRoot = false;
         lockProperties();
         if (m_components != nullptr)
         {
            const Component *root = m_components->getRoot();
            if (root != nullptr)
            {
               hasRoot = true;
               // Device could be reported as stack but consist from single chassis only
               if ((root->getClass() == COMPONENT_CLASS_STACK) && (root->getChildren().size() == 1) && (root->getChildren().get(0)->getClass() == COMPONENT_CLASS_CHASSIS))
               {
                  root = root->getChildren().get(0);
               }
               if ((root->getClass() == COMPONENT_CLASS_CHASSIS) || (root->getClass() == COMPONENT_CLASS_STACK))
               {
                  if (hwInfo.vendor[0] == 0)
                     _tcslcpy(hwInfo.vendor, root->getVendor(), 128);
                  if (hwInfo.productName[0] == 0)
                     _tcslcpy(hwInfo.productName, (*root->getModel() != 0) ? root->getModel() : root->getDescription(), 128);
                  if (hwInfo.serialNumber[0] == 0)
                     _tcslcpy(hwInfo.serialNumber, root->getSerial(), 32);
                  rootIndex = root->getIndex();
               }
            }
         }
         unlockProperties();

         // Product version is hardware revision. Component tree does not have it, so it is read from device;
         // current value is kept if device cannot be read.
         if ((hwInfo.productVersion[0] == 0) && (rootIndex != 0))
         {
            bool revisionRead = false;
            SNMP_Transport *snmp = createSnmpTransport();
            if (snmp != nullptr)
            {
               uint32_t oid[] = { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 8, rootIndex };   // entPhysicalHardwareRev
               wchar_t revision[256];
               uint32_t rc = SnmpGetEx(snmp, nullptr, oid, sizeof(oid) / sizeof(uint32_t), revision, sizeof(revision), SG_STRING_RESULT);
               if (rc == SNMP_ERR_SUCCESS)
               {
                  TrimW(revision);
                  wcslcpy(hwInfo.productVersion, revision, 16);
                  revisionRead = true;
               }
               else if (rc == SNMP_ERR_NO_OBJECT)
               {
                  revisionRead = true;   // Device does not report hardware revision
               }
               delete snmp;
            }
            if (!revisionRead)
               wcslcpy(hwInfo.productVersion, getProductVersion(), 16);
         }

         if (hasRoot)
            success = (hwInfo.vendor[0] != 0) || (hwInfo.productName[0] != 0) || (hwInfo.productVersion[0] != 0) || (hwInfo.serialNumber[0] != 0);
      }
   }

   bool modified = false;
   if (success)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): system hardware information: vendor=%s product=%s pcode=%s version=%s serial=%s"),
               m_name, hwInfo.vendor, hwInfo.productName, hwInfo.productCode, hwInfo.productVersion, hwInfo.serialNumber);

      lockProperties();
      if (updateSystemHardwareProperty(m_vendor, hwInfo.vendor, _T("vendor")))
         modified = true;
      if (updateSystemHardwareProperty(m_productName, hwInfo.productName, _T("product name")))
         modified = true;
      if (updateSystemHardwareProperty(m_productCode, hwInfo.productCode, _T("product code")))
         modified = true;
      if (updateSystemHardwareProperty(m_productVersion, hwInfo.productVersion, _T("product version")))
         modified = true;
      if (updateSystemHardwareProperty(m_serialNumber, hwInfo.serialNumber, _T("serial number")))
         modified = true;
      unlockProperties();

      if (modified)
         markAsModified(MODIFY_NODE_PROPERTIES);
   }

   return modified;
}

/**
 * Read firmware information from device. Firmware reported by device identity protocols during this poll is
 * passed by the caller. Stored information is not changed if nothing could be read.
 */
void Node::readFirmwareInformation(PollerInfo *poller, const StructArray<FirmwareInfo>& identityFirmware)
{
   poller->setStatus(L"firmware check");
   sendPollerMsg(L"Updating firmware information");

   StructArray<FirmwareInfo> firmware;
   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   bool driverSuccess = (driver.first != nullptr) && driver.first->getFirmwareInformation(&context, this, driver.second.get(), &firmware);

   if (driverSuccess && !firmware.isEmpty())
   {
      // Driver knows the device better than identity protocols: revision in EtherNet/IP identity of a switch,
      // for example, is revision of its EtherNet/IP implementation and not version of switch software
      updateFirmwareInformation(firmware);
   }
   else if (!identityFirmware.isEmpty() && (driverSuccess || !(m_capabilities & NC_IS_SNMP)))
   {
      // Identity protocol is used when driver has nothing to report. If driver failed on SNMP capable device,
      // stored information is kept, so that temporary SNMP failure does not replace firmware reported by driver
      // with less detailed one.
      updateFirmwareInformation(identityFirmware);
   }
   else if (driverSuccess && !(m_capabilities & (NC_IS_ETHERNET_IP | NC_IS_MODBUS_TCP | NC_IS_BACNET)))
   {
      // Device does not report any firmware. Not applied to devices with identity protocols, because identity
      // could be unavailable only during this poll.
      updateFirmwareInformation(firmware);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"ConfPoll(%s [%u]): firmware information is not available", m_name, m_id);
   }
}

/**
 * Firmware platforms reported by drivers that are not in the platform registry and were already written to the log
 */
static StringSet s_unknownFirmwarePlatforms;
static Mutex s_unknownFirmwarePlatformsLock(MutexType::FAST);

/**
 * Report firmware entries with platform that is not in the platform registry: such firmware is stored and shown,
 * but its version cannot be compared. Every such platform is written to the log once.
 */
void Node::checkFirmwarePlatforms(const StructArray<FirmwareInfo>& firmware)
{
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      if ((fw->platform[0] == 0) || (FindFirmwarePlatform(fw->platform) != nullptr))
         continue;

      sendPollerMsg(PollOutputLevel::WARNING, L"   Firmware platform \"%s\" is not known to the server, firmware version cannot be compared", fw->platform);

      s_unknownFirmwarePlatformsLock.lock();
      bool reported = s_unknownFirmwarePlatforms.contains(fw->platform);
      if (!reported)
         s_unknownFirmwarePlatforms.add(fw->platform);
      s_unknownFirmwarePlatformsLock.unlock();
      if (!reported)
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_CONF_POLL, L"Firmware platform \"%s\" reported for node %s [%u] is not known to the server, firmware versions on this platform cannot be compared",
            fw->platform, m_name, m_id);
      }
   }
}

/**
 * Check if two firmware entries describe the same firmware (possibly in different versions)
 */
static inline bool IsSameFirmware(const FirmwareInfo *f1, const FirmwareInfo *f2)
{
   return (f1->componentIndex == f2->componentIndex) && (f1->role == f2->role) && !wcscmp(f1->platform, f2->platform) &&
          ((f1->platform[0] != 0) || !wcscmp(f1->name, f2->name));
}

/**
 * Update firmware information. Single entry point for all sources of firmware information (network device
 * drivers, EtherNet/IP, Modbus). Generates firmware change events, except when information is set for
 * the first time. Returns true if stored information was changed.
 */
bool Node::updateFirmwareInformation(const StructArray<FirmwareInfo>& firmware)
{
   checkFirmwarePlatforms(firmware);

   lockProperties();

   bool changed = (firmware.size() != m_firmware.size());
   for(int i = 0; !changed && (i < firmware.size()); i++)
   {
      const FirmwareInfo *f1 = firmware.get(i), *f2 = m_firmware.get(i);
      changed = (f1->role != f2->role) || (f1->componentIndex != f2->componentIndex) || wcscmp(f1->name, f2->name) ||
                wcscmp(f1->platform, f2->platform) || wcscmp(f1->version, f2->version) || wcscmp(f1->raw, f2->raw);
   }
   if (!changed)
   {
      unlockProperties();
      return false;
   }

   StructArray<FirmwareInfo> oldFirmware(firmware);
   m_firmware.swap(oldFirmware);   // oldFirmware now holds previous content
   setModified(MODIFY_FIRMWARE);
   unlockProperties();

   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s [%u]): firmware \"%s\" role=%s component=%d platform=\"%s\" version=\"%s\" raw=\"%s\"",
         m_name, m_id, fw->name, FirmwareRoleName(fw->role), fw->componentIndex, fw->platform, fw->version, fw->raw);

      // Version that is not in canonical form of platform's version scheme is stored and shown but cannot be compared
      const FirmwarePlatform *platform = (fw->platform[0] != 0) ? FindFirmwarePlatform(fw->platform) : nullptr;
      if ((platform != nullptr) && !IsValidFirmwareVersion(platform->scheme, fw->version))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"ConfPoll(%s [%u]): version \"%s\" of firmware with role \"%s\" is not valid for platform %s",
            m_name, m_id, fw->version, FirmwareRoleName(fw->role), fw->platform);
         sendPollerMsg(PollOutputLevel::WARNING, L"   Version \"%s\" of firmware with role \"%s\" is not valid for platform %s", fw->version, FirmwareRoleName(fw->role), fw->platform);
      }
   }

   // Firmware set for the first time is not a change
   if (oldFirmware.isEmpty())
      return true;

   // Pair old and new entries: first those with same version (not changed), then remaining ones that describe same firmware
   // (version changed). Entries left without pair are added or removed firmware.
   int oldCount = oldFirmware.size(), newCount = firmware.size();
   Buffer<int, 256> oldMatch(oldCount), newMatch(newCount);
   for(int i = 0; i < oldCount; i++)
      oldMatch[i] = -1;
   for(int i = 0; i < newCount; i++)
      newMatch[i] = -1;
   for(int pass = 0; pass < 2; pass++)
   {
      for(int i = 0; i < newCount; i++)
      {
         if (newMatch[i] != -1)
            continue;
         const FirmwareInfo *fw = firmware.get(i);
         for(int j = 0; j < oldCount; j++)
         {
            if (oldMatch[j] != -1)
               continue;
            const FirmwareInfo *old = oldFirmware.get(j);
            if (IsSameFirmware(fw, old) && ((pass == 1) || !wcscmp(fw->version, old->version)))
            {
               newMatch[i] = j;
               oldMatch[j] = i;
               break;
            }
         }
      }
   }

   static const FirmwareInfo none = { FirmwareRole::OTHER, -1, L"", L"", L"", L"" };
   for(int i = 0; i < newCount + oldCount; i++)
   {
      const FirmwareInfo *fw, *old;
      if (i < newCount)
      {
         fw = firmware.get(i);
         old = (newMatch[i] != -1) ? oldFirmware.get(newMatch[i]) : &none;
         if (!wcscmp(fw->version, old->version))
            continue;   // Not changed
      }
      else
      {
         if (oldMatch[i - newCount] != -1)
            continue;   // Already processed as pair of new entry
         fw = &none;
         old = oldFirmware.get(i - newCount);
      }

      const FirmwareInfo *id = (fw != &none) ? fw : old;
      if (fw == &none)
         sendPollerMsg(PollOutputLevel::INFO, L"   Firmware with role \"%s\" removed (version %s)", FirmwareRoleName(id->role), old->version);
      else if (old == &none)
         sendPollerMsg(PollOutputLevel::INFO, L"   Firmware with role \"%s\" added (version %s)", FirmwareRoleName(id->role), fw->version);
      else
         sendPollerMsg(PollOutputLevel::INFO, L"   Firmware with role \"%s\" changed from version %s to %s", FirmwareRoleName(id->role), old->version, fw->version);

      EventBuilder(EVENT_FIRMWARE_CHANGED, m_id)
         .param(L"name", id->name)
         .param(L"platform", id->platform)
         .param(L"role", FirmwareRoleName(id->role))
         .param(L"componentIndex", id->componentIndex)
         .param(L"oldVersion", old->version)
         .param(L"newVersion", fw->version)
         .param(L"oldRawVersion", old->raw)
         .param(L"newRawVersion", fw->raw)
         .post();
   }
   return true;
}

/**
 * Get main firmware of the node itself (not of its components). Returns false if node does not have one.
 */
bool Node::getMainFirmware(FirmwareInfo *firmware) const
{
   LockGuard lockGuard(m_mutexProperties);
   for(int i = 0; i < m_firmware.size(); i++)
   {
      const FirmwareInfo *fw = m_firmware.get(i);
      if ((fw->role == FirmwareRole::MAIN) && (fw->componentIndex == -1))
      {
         memcpy(firmware, fw, sizeof(FirmwareInfo));
         return true;
      }
   }
   return false;
}

/**
 * Update list of hardware components for node
 */
bool Node::updateHardwareComponents(PollerInfo *poller)
{
   if (!(m_capabilities & NC_IS_NATIVE_AGENT))
      return false;

   poller->setStatus(_T("hardware check"));
   sendPollerMsg(_T("Reading list of installed hardware components"));

   ObjectArray<HardwareComponent> *components = new ObjectArray<HardwareComponent>(16, 16, Ownership::True);
   int readCount = ReadBaseboardInformation(this, components);
   readCount += ReadHardwareInformation(this, components, HWC_PROCESSOR, _T("Hardware.Processors"));
   readCount += ReadHardwareInformation(this, components, HWC_MEMORY, _T("Hardware.MemoryDevices"));
   readCount += ReadHardwareInformation(this, components, HWC_STORAGE, _T("Hardware.StorageDevices"));
   readCount += ReadHardwareInformation(this, components, HWC_BATTERY, _T("Hardware.Batteries"));
   readCount += ReadHardwareInformation(this, components, HWC_NETWORK_ADAPTER, _T("Hardware.NetworkAdapters"));

   if (readCount == 0)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Cannot read hardware component information"));
      delete components;
      return false;
   }
   sendPollerMsg(PollOutputLevel::INFO, _T("Received information on %d hardware components"), components->size());
   components->sort(HardwareComponentComparator);  // required by CalculateHardwareChanges

   static const TCHAR *categoryNames[] = { _T("Other"), _T("Baseboard"), _T("Processor"), _T("Memory device"), _T("Storage device"), _T("Battery"), _T("Network adapter") };

   lockProperties();
   if (m_hardwareComponents != nullptr)
   {
      ObjectArray<HardwareComponent> *changes = CalculateHardwareChanges(m_hardwareComponents, components);
      for(int i = 0; i < changes->size(); i++)
      {
         HardwareComponent *c = changes->get(i);
         switch(c->getChangeCode())
         {
            case CHANGE_NONE:
            case CHANGE_UPDATED: // should not be set for hardware component
               break;
            case CHANGE_ADDED:
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): new hardware component \"%s %s (%s)\" serial number %s added"),
                        m_name, categoryNames[c->getCategory()], c->getModel(), c->getType(), c->getSerialNumber());
               sendPollerMsg(_T("   %s %s (%s) added, serial number %s"),
                        categoryNames[c->getCategory()], c->getModel(), c->getType(), c->getSerialNumber());
               EventBuilder(EVENT_HARDWARE_COMPONENT_ADDED, m_id)
                  .param(_T("category"), categoryNames[c->getCategory()])
                  .param(_T("type"), c->getType())
                  .param(_T("vendor"), c->getVendor())
                  .param(_T("model"), c->getModel())
                  .param(_T("location"), c->getLocation())
                  .param(_T("partNumber"), c->getPartNumber())
                  .param(_T("serialNumber"), c->getSerialNumber())
                  .param(_T("capacity"), c->getCapacity())
                  .param(_T("description"), c->getDescription())
                  .post();
               break;
            case CHANGE_REMOVED:
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): hardware component \"%s %s (%s)\" serial number %s removed"),
                        m_name, categoryNames[c->getCategory()], c->getModel(), c->getType(), c->getSerialNumber());
               sendPollerMsg(_T("   %s %s (%s) removed, serial number %s"),
                        categoryNames[c->getCategory()], c->getModel(), c->getType(), c->getSerialNumber());
               EventBuilder(EVENT_HARDWARE_COMPONENT_REMOVED, m_id)
                  .param(_T("category"), categoryNames[c->getCategory()])
                  .param(_T("type"), c->getType())
                  .param(_T("vendor"), c->getVendor())
                  .param(_T("model"), c->getModel())
                  .param(_T("location"), c->getLocation())
                  .param(_T("partNumber"), c->getPartNumber())
                  .param(_T("serialNumber"), c->getSerialNumber())
                  .param(_T("capacity"), c->getCapacity())
                  .param(_T("description"), c->getDescription())
                  .post();
               break;
         }
      }
      delete changes;
      delete m_hardwareComponents;
      setModified(MODIFY_HARDWARE_INVENTORY);
   }
   else if (components != nullptr)
   {
      setModified(MODIFY_HARDWARE_INVENTORY);
   }

   m_hardwareComponents = components;
   unlockProperties();
   return true;
}

/**
 * Update list of software packages for node
 */
bool Node::updateSoftwarePackages(PollerInfo *poller)
{
   if (!(m_capabilities & NC_IS_NATIVE_AGENT))
      return false;

   poller->setStatus(_T("software check"));
   sendPollerMsg(_T("Reading list of installed software packages"));

   shared_ptr<Table> table;
   if (getTableFromAgent(_T("System.InstalledProducts"), &table) != DCE_SUCCESS)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Unable to get information about installed software packages"));
      return false;
   }

   ObjectArray<SoftwarePackage> *packages = new ObjectArray<SoftwarePackage>(table->getNumRows(), 16, Ownership::True);
   for(int i = 0; i < table->getNumRows(); i++)
   {
      SoftwarePackage *pkg = SoftwarePackage::createFromTableRow(*table, i);
      if (pkg != nullptr)
         packages->add(pkg);
   }
   packages->sort(PackageNameVersionComparator);
   for(int i = 0; i < packages->size(); i++)
   {
      SoftwarePackage *curr = packages->get(i);
      for(int j = i + 1; j < packages->size(); j++)
      {
         SoftwarePackage *next = packages->get(j);
         if (_tcscmp(curr->getName(), next->getName()) || wcscmp(CHECK_NULL_EX(curr->getUser()), CHECK_NULL_EX(next->getUser())))
            break;
         if (!_tcscmp(curr->getVersion(), next->getVersion()))
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_CONF_POLL, _T("Inconsistent software package data received from node %s [%u]: duplicate entry for package %s version %s"),
                     m_name, m_id, curr->getName(), curr->getVersion());
            packages->remove(j);
            j--;
         }
      }
   }
   sendPollerMsg(PollOutputLevel::INFO, _T("Got information about %d installed software packages"), packages->size());

   lockProperties();
   if (m_softwarePackages != nullptr)
   {
      ObjectArray<SoftwarePackage> *changes = CalculatePackageChanges(m_softwarePackages, packages);
      for(int i = 0; i < changes->size(); i++)
      {
         SoftwarePackage *p = changes->get(i);
         switch(p->getChangeCode())
         {
            case CHANGE_NONE:
               break;
            case CHANGE_ADDED:
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): new package %s version %s%s%s"), m_name, p->getName(), p->getVersion(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()));
               sendPollerMsg(_T("   New package %s version %s%s%s"), p->getName(), p->getVersion(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()));
               EventBuilder(EVENT_PACKAGE_INSTALLED, m_id)
                  .param(_T("name"), p->getName())
                  .param(_T("version"), p->getVersion())
                  .param(_T("user"), CHECK_NULL_EX(p->getUser()))
                  .post();

               break;
            case CHANGE_REMOVED:
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): package %s version %s%s%s removed"), m_name, p->getName(), p->getVersion(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()));
               sendPollerMsg(_T("   Package %s version %s%s%s removed"), p->getName(), p->getVersion(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()));
               EventBuilder(EVENT_PACKAGE_REMOVED, m_id)
                  .param(_T("name"), p->getName())
                  .param(_T("version"), p->getVersion())
                  .param(_T("user"), CHECK_NULL_EX(p->getUser()))
                  .post();
               break;
            case CHANGE_UPDATED:
               SoftwarePackage *prev = changes->get(++i);   // next entry contains previous package version
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): package %s%s%s updated (%s -> %s)"), m_name, p->getName(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()), prev->getVersion(), p->getVersion());
               sendPollerMsg(_T("   Package %s%s%s updated (%s -> %s)"), p->getName(),
                  (p->getUser() != nullptr) ? L" for user " : L"", CHECK_NULL_EX(p->getUser()), prev->getVersion(), p->getVersion());
               EventBuilder(EVENT_PACKAGE_UPDATED, m_id)
                  .param(_T("name"), p->getName())
                  .param(_T("version"), p->getVersion())
                  .param(_T("previousVersion"), prev->getVersion())
                  .param(_T("user"), CHECK_NULL_EX(p->getUser()))
                  .post();
               break;
         }
      }
      delete changes;
      delete m_softwarePackages;
      setModified(MODIFY_SOFTWARE_INVENTORY);
   }
   else if (packages != nullptr)
   {
      setModified(MODIFY_SOFTWARE_INVENTORY);
   }

   m_softwarePackages = packages;
   unlockProperties();
   return true;
}

/**
 * Data for DeleteDuplicateNode
 */
struct DeleteDuplicateNodeData
{
   shared_ptr<Node> originalNode;
   shared_ptr<Node> duplicateNode;
   TCHAR *reason;

   DeleteDuplicateNodeData(shared_ptr<Node> original, shared_ptr<Node> duplicate, const TCHAR *_reason) : originalNode(original), duplicateNode(duplicate)
   {
      reason = MemCopyString(_reason);
   }

   ~DeleteDuplicateNodeData()
   {
      MemFree(reason);
   }
};

/**
 * Background worker for duplicate node delete
 */
static void DeleteDuplicateNode(DeleteDuplicateNodeData *data)
{
   EventBuilder(EVENT_DUPLICATE_NODE_DELETED, GetServerEventSourceId())
      .param(_T("originalNodeObjectId"), data->originalNode->getId())
      .param(_T("originalNodeName"), data->originalNode->getName())
      .param(_T("originalNodePrimaryHostName"), data->originalNode->getPrimaryHostName().cstr())
      .param(_T("duplicateNodeObjectId"), data->duplicateNode->getId())
      .param(_T("duplicateNodeName"), data->duplicateNode->getName())
      .param(_T("duplicateNodePrimaryHostName"), data->duplicateNode->getName())
      .param(_T("reason"), data->reason)
      .post();

   data->duplicateNode->deleteObject();
   // Calling updateObjectIndexes will update all indexes that could be broken
   // by deleting duplicate IP address entries
   data->originalNode->updateObjectIndexes();
   delete data;
}

/**
 * Exit from "unreachable" state if full configuration poll was successful on any communication method (agent, SNMP, etc.)
 */
#define ExitFromUnreachableState() do { \
   if ((m_runtimeFlags & NDF_RECHECK_CAPABILITIES) && (m_state & DCSF_UNREACHABLE)) \
   { \
      int reason = (m_state & DCSF_NETWORK_PATH_PROBLEM) ? 1 : 0; \
      m_state &= ~(DCSF_UNREACHABLE | DCSF_NETWORK_PATH_PROBLEM); \
      EventBuilder(EVENT_NODE_UP, m_id) \
         .param(_T("reason"), reason) \
         .post(); \
      sendPollerMsg(PollOutputLevel::INFO, _T("Node recovered from unreachable state")); \
      m_recoveryTime = time(nullptr); \
   } \
} while(0)

/**
 * Perform configuration poll on node
 */
void Node::configurationPoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_configurationPollState.complete(0);
      unlockProperties();
      return;
   }
   unlockProperties();

   poller->setStatus(_T("wait for lock"));
   pollerLock(configuration, output);

   POLL_CANCELLATION_CHECKPOINT();

   if (m_status == STATUS_UNMANAGED)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Node %s is unmanaged, configuration poll aborted"), m_name);
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node %s [%u] is unmanaged, configuration poll aborted"), m_name, m_id);
      pollerUnlock();
      return;
   }

   uint64_t oldCapabilities = m_capabilities;
   uint32_t modified = 0;

   sendPollerMsg(_T("Starting configuration of for node %s"), m_name);
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Starting configuration poll of node %s (ID: %d)"), m_name, m_id);

   // Check for forced capabilities recheck
   if (m_runtimeFlags & NDF_RECHECK_CAPABILITIES)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Capability reset"));
      lockProperties();
      m_capabilities &= (NC_IS_LOCAL_MGMT | m_expectedCapabilities); // reset all except "local management" flag and expected
      m_runtimeFlags &= ~ODF_CONFIGURATION_POLL_PASSED;
      m_snmpObjectId = SNMP_ObjectId();
      m_platformName[0] = 0;
      m_agentPlatformName[0] = 0;
      m_agentVersion[0] = 0;
      MemFreeAndNull(m_sysDescription);
      MemFreeAndNull(m_sysName);
      MemFreeAndNull(m_sysContact);
      MemFreeAndNull(m_sysLocation);
      MemFreeAndNull(m_lldpNodeId);
      m_hypervisorType[0] = 0;
      m_hypervisorInfo = nullptr;
      m_vendor = nullptr;
      m_productCode = nullptr;
      m_productName = nullptr;
      m_productVersion = nullptr;
      m_serialNumber = nullptr;
      unlockProperties();
   }

   // Snapshot identity properties for device replacement detection
   bool checkDeviceReplacement = !(m_runtimeFlags & NDF_RECHECK_CAPABILITIES);
   SharedString oldSerialNumber;
   NodeHardwareId oldHardwareId;
   SNMP_ObjectId oldSnmpObjectId;
   if (checkDeviceReplacement)
   {
      lockProperties();
      oldSerialNumber = m_serialNumber;
      oldHardwareId = m_hardwareId;
      oldSnmpObjectId = m_snmpObjectId;
      unlockProperties();
   }

   updatePrimaryIpAddr();

   poller->setStatus(_T("capability check"));
   sendPollerMsg(_T("Checking node's capabilities..."));

   if (confPollAgent())
      modified |= MODIFY_NODE_PROPERTIES;

   if ((oldCapabilities & NC_IS_NATIVE_AGENT) && !(m_capabilities & NC_IS_NATIVE_AGENT))
      m_lastAgentCommTime = TIMESTAMP_NEVER;

   POLL_CANCELLATION_CHECKPOINT();

   // Setup permanent connection to agent if not present (needed for proper configuration re-sync)
   if (m_capabilities & NC_IS_NATIVE_AGENT)
   {
      uint32_t error, socketError;
      agentLock();
      bool connected = connectToAgent(&error, &socketError, nullptr, true);
      agentUnlock();

      if (connected)
      {
         // Check if agent was marked as unreachable before full poll
         if ((m_state & NSF_AGENT_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
         {
            m_state &= ~NSF_AGENT_UNREACHABLE;
            PostSystemEvent(EVENT_AGENT_OK, m_id);
            sendPollerMsg(PollOutputLevel::INFO, _T("   Connectivity with NetXMS agent restored"));
            m_pollCountAgent = 0;

            // Reset throttle on all proxy connections so they can be re-established immediately
            for(int i = 0; i < MAX_PROXY_TYPE; i++)
            {
               m_proxyConnections[i].lock();
               m_proxyConnections[i].resetReconnectThrottle();
               m_proxyConnections[i].unlock();
            }
         }

         ExitFromUnreachableState();
      }
      else
      {
         wchar_t errorText[256];
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): agent unreachable, error=\"%u %s\", socketError=\"%s\""),
                  m_name, error, AgentErrorCodeToText(error), GetSocketErrorText(socketError, errorText, 256));
      }
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Transports confirmed during this poll
   uint32_t transports = 0;

   bool snmpModified = false;
   unique_ptr<SNMP_Transport> snmpTransport(confPollSnmp(&snmpModified));
   if (snmpModified)
      modified |= MODIFY_NODE_PROPERTIES;
   if (snmpTransport != nullptr)
      transports |= NDD_TRANSPORT_SNMP;

   // Check if SNMP was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_SNMP) && !(m_expectedCapabilities & NC_IS_SNMP) && (m_state & NSF_SNMP_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_SNMP_UNREACHABLE;
      PostSystemEvent(EVENT_SNMP_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   Connectivity with SNMP agent restored"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): Connectivity with SNMP agent restored"), m_name);
      m_pollCountSNMP = 0;
   }

   POLL_CANCELLATION_CHECKPOINT();

   if (confPollSsh(&transports))
      modified |= MODIFY_NODE_PROPERTIES;

   POLL_CANCELLATION_CHECKPOINT();

   if (confPollNetconf(&transports))
      modified |= MODIFY_NODE_PROPERTIES;

   // Check if NETCONF was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_NETCONF) && !(m_expectedCapabilities & NC_IS_NETCONF) && (m_state & NSF_NETCONF_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_NETCONF_UNREACHABLE;
      PostSystemEvent(EVENT_NETCONF_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   NETCONF connectivity restored"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): NETCONF connectivity restored"), m_name);
      m_pollCountNetconf = 0;
   }

   // Check if SSH was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_SSH) && !(m_expectedCapabilities & NC_IS_SSH) && (m_state & NSF_SSH_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_SSH_UNREACHABLE;
      PostSystemEvent(EVENT_SSH_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   SSH connectivity restored"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SSH connectivity restored"), m_name);
      m_pollCountSSH = 0;
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Select network device driver using all transports confirmed so far, then run SNMP checks that depend on it
   {
      NodeDeviceContext deviceContext(self(), snmpTransport.get(), transports);
      if (confPollDeviceDriver(&deviceContext))
         modified |= MODIFY_NODE_PROPERTIES;
      if ((snmpTransport != nullptr) && confPollSnmpCapabilities(snmpTransport.get(), &deviceContext))
         modified |= MODIFY_NODE_PROPERTIES;
      if (confPollDhcpServer(&deviceContext))
         modified |= MODIFY_NODE_PROPERTIES;
   }
   snmpTransport.reset();

   POLL_CANCELLATION_CHECKPOINT();

   if (confPollVnc())
      modified |= MODIFY_NODE_PROPERTIES;

   POLL_CANCELLATION_CHECKPOINT();

   StructArray<FirmwareInfo> identityFirmware;  // firmware reported by device identity protocols (EtherNet/IP, Modbus, BACnet)
   if (confPollEthernetIP(&identityFirmware))
      modified |= MODIFY_NODE_PROPERTIES;

   // Check if Ethernet/IP was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_ETHERNET_IP) && !(m_expectedCapabilities & NC_IS_ETHERNET_IP) && (m_state & NSF_ETHERNET_IP_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_ETHERNET_IP_UNREACHABLE;
      PostSystemEvent(EVENT_ETHERNET_IP_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   EtherNet/IP connectivity restored"));
      m_pollCountEtherNetIP = 0;
   }

   POLL_CANCELLATION_CHECKPOINT();

   if (confPollModbus(&identityFirmware))
      modified |= MODIFY_NODE_PROPERTIES;

   // Check if MODBUS was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_MODBUS_TCP) && !(m_expectedCapabilities & NC_IS_MODBUS_TCP) && (m_state & NSF_MODBUS_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_MODBUS_UNREACHABLE;
      PostSystemEvent(EVENT_MODBUS_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   Modbus connectivity restored"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): Modbus connectivity restored"), m_name);
      m_pollCountModbus = 0;
   }

   POLL_CANCELLATION_CHECKPOINT();

   if (confPollBACnet(&identityFirmware))
      modified |= MODIFY_NODE_PROPERTIES;

   // Check if BACnet was marked as unreachable before full poll
   if ((m_capabilities & NC_IS_BACNET) && !(m_expectedCapabilities & NC_IS_BACNET) && (m_state & NSF_BACNET_UNREACHABLE) && (m_runtimeFlags & NDF_RECHECK_CAPABILITIES))
   {
      m_state &= ~NSF_BACNET_UNREACHABLE;
      PostSystemEvent(EVENT_BACNET_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, L"   BACnet connectivity restored");
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"ConfPoll(%s): BACnet connectivity restored", m_name);
      m_pollCountBACnet = 0;
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Generate event if node flags has been changed
   if (oldCapabilities != m_capabilities)
   {
      EventBuilder(EVENT_NODE_CAPABILITIES_CHANGED, m_id)
         .param(_T("oldCapabilities"), oldCapabilities, EventBuilder::HEX_64BIT_FORMAT)
         .param(_T("newCapabilities"), m_capabilities, EventBuilder::HEX_64BIT_FORMAT)
         .post();
      modified |= MODIFY_NODE_PROPERTIES;
   }

   // Update system description
   wchar_t buffer[MAX_RESULT_LENGTH] = { 0 };
   if ((m_capabilities & NC_IS_NATIVE_AGENT) && !(m_flags & NF_DISABLE_NXCP))
   {
      getMetricFromAgent(L"System.Uname", buffer, MAX_RESULT_LENGTH);
   }
   else if ((m_capabilities & NC_IS_SNMP) && !(m_flags & NF_DISABLE_SNMP))
   {
      getMetricFromSNMP(m_snmpPort, SNMP_VERSION_DEFAULT, L"1.3.6.1.2.1.1.1.0", buffer, MAX_RESULT_LENGTH, SNMP_RAWTYPE_NONE);
   }

   if (buffer[0] != _T('\0'))
   {
      TranslateStr(buffer, _T("\r\n"), _T(" "));
      TranslateStr(buffer, _T("\n"), _T(" "));
      TranslateStr(buffer, _T("\r"), _T(" "));

      lockProperties();

      if ((m_sysDescription == nullptr) || _tcscmp(m_sysDescription, buffer))
      {
         MemFree(m_sysDescription);
         m_sysDescription = MemCopyString(buffer);
         modified |= MODIFY_NODE_PROPERTIES;
         sendPollerMsg(_T("   System description changed to %s"), m_sysDescription);
      }

      unlockProperties();
   }

   // Retrieve interface list
   poller->setStatus(_T("interface check"));
   sendPollerMsg(_T("Capability check finished"));

   if (updateInterfaceConfiguration())
      modified |= MODIFY_NODE_PROPERTIES;

   // Update interface physical port flag and location from ENTITY MIB
   if (m_components != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s [%u]): updating interface information from ENTITY MIB"), m_name, m_id);
      updateInterfacesFromEntityMib(m_components->getRoot());
   }

   POLL_CANCELLATION_CHECKPOINT();

   if (g_flags & AF_MERGE_DUPLICATE_NODES)
   {
      shared_ptr<Node> duplicateNode;
      TCHAR reason[1024];
      DuplicateCheckResult dcr = checkForDuplicates(&duplicateNode, reason, 1024);
      if (dcr == REMOVE_THIS)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 3, _T("Removing node %s [%u] as duplicate"), m_name, m_id);

         poller->setStatus(_T("cleanup"));
         lockProperties();
         m_runtimeFlags &= ~(ODF_CONFIGURATION_POLL_PENDING | NDF_RECHECK_CAPABILITIES);
         unlockProperties();
         pollerUnlock();

         duplicateNode->reconcileWithDuplicateNode(this);
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Aborted configuration poll of node %s (ID: %d)"), m_name, m_id);
         ThreadPoolExecute(g_pollerThreadPool, DeleteDuplicateNode, new DeleteDuplicateNodeData(duplicateNode, self(), reason));
         return;
      }
      else if (dcr == REMOVE_OTHER)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 3, _T("Removing node %s [%u] as duplicate"), duplicateNode->getName(), duplicateNode->getId());
         reconcileWithDuplicateNode(duplicateNode.get());
         ThreadPoolExecute(g_pollerThreadPool, DeleteDuplicateNode, new DeleteDuplicateNodeData(self(), duplicateNode, reason));
      }
   }

   // Check node name
   sendPollerMsg(_T("Checking node name"));
   bool resolved = false;
   if (g_flags & AF_SYNC_NODE_NAMES_WITH_DNS)
   {
      sendPollerMsg(_T("Synchronizing node name with DNS"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s [%u]): synchronizing node name with DNS"), m_name, m_id);
      poller->setStatus(_T("resolving name"));
      wchar_t name[MAX_OBJECT_NAME];
      const wchar_t *facility;
      resolved = resolveName(true, name, &facility);
      if (resolved)
      {
         lockProperties();
         bool changed = (wcscmp(name, m_name) != 0);
         if (changed)
            wcscpy(m_name, name);
         unlockProperties();
         if (changed)
         {
            modified |= MODIFY_COMMON_PROPERTIES;
            sendPollerMsg(PollOutputLevel::INFO, L"Node name changed to %s", name);
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"ConfPoll(%s [%u]): node name synchronized with DNS", name, m_id);
         }
      }
      else
      {
         sendPollerMsg(PollOutputLevel::WARNING, _T("Cannot synchronize node name with DNS (unable to resolve IP address to host name)"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ConfPoll(%s [%u]): cannot resolve node IP address to host name"), m_name, m_id);
      }
   }
   if (!resolved && (g_flags & AF_SYNC_NODE_NAMES_WITH_SNMP_SYSNAME))
   {
      sendPollerMsg(_T("Synchronizing node name with SNMP system name"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s [%u]): synchronizing node name with SNMP system name"), m_name, m_id);
      poller->setStatus(_T("resolving name"));

      TCHAR sysName[MAX_OBJECT_NAME];
      lockProperties();
      _tcslcpy(sysName, CHECK_NULL_EX(m_sysName), MAX_OBJECT_NAME);
      unlockProperties();
      Trim(sysName);

      if (!(g_flags & AF_USE_FQDN_FOR_NODE_NAMES))
      {
         TCHAR *p = _tcschr(sysName, _T('.'));
         if (p != nullptr)
            *p = 0;
      }

      if ((sysName[0] != 0) && IsValidObjectName(sysName, TRUE))
      {
         if (_tcscmp(sysName, m_name))
         {
            lockProperties();
            _tcscpy(m_name, sysName);
            unlockProperties();
            modified |= MODIFY_COMMON_PROPERTIES;
            sendPollerMsg(PollOutputLevel::INFO, _T("Node name changed to %s"), sysName);
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ConfPoll(%s [%u]): node name synchronized with SNMP system name"), m_name, m_id);
         }
         resolved = true;
      }
      else
      {
         sendPollerMsg(PollOutputLevel::WARNING, _T("SNMP system name is not available or cannot be used as object name"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ConfPoll(%s [%u]): SNMP system name is not available or cannot be used as object name"), m_name, m_id);
      }
   }
   if (!resolved && (g_flags & AF_RESOLVE_NODE_NAMES))
   {
      InetAddress addr = InetAddress::parse(m_name);
      if (addr.isValidUnicast())
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s [%u]): node name is an IP address and need to be resolved"), m_name, m_id);
         sendPollerMsg(_T("Node name is an IP address and need to be resolved"));
         poller->setStatus(_T("resolving name"));
         wchar_t name[MAX_OBJECT_NAME];
         const wchar_t *facility;
         if (resolveName(false, name, &facility))
         {
            lockProperties();
            bool changed = (wcscmp(name, m_name) != 0);
            if (changed)
               wcscpy(m_name, name);
            unlockProperties();
            if (changed)
            {
               modified |= MODIFY_COMMON_PROPERTIES;
               sendPollerMsg(PollOutputLevel::INFO, L"Node name resolved to %s using %s", name, facility);
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"ConfPoll(%s [%u]): node name resolved using %s", name, m_id, facility);
            }
         }
         else
         {
            sendPollerMsg(PollOutputLevel::WARNING, _T("Node name cannot be resolved"));
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ConfPoll(%s [%u]): node name cannot be resolved"), m_name, m_id);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s [%u]): node name cannot be interpreted as valid IP address"), m_name, m_id);
         sendPollerMsg(_T("Node name cannot be interpreted as valid IP address, no need to resolve to host name"));
      }
   }
   else if (!resolved && !(g_flags & (AF_SYNC_NODE_NAMES_WITH_DNS | AF_SYNC_NODE_NAMES_WITH_SNMP_SYSNAME)))
   {
      sendPollerMsg(_T("Node name is OK"));
   }

   POLL_CANCELLATION_CHECKPOINT();

   updateSystemHardwareInformation(poller);
   readFirmwareInformation(poller, identityFirmware);
   updateHardwareComponents(poller);
   updateSoftwarePackages(poller);

   // Check for device replacement
   if (checkDeviceReplacement)
   {
      bool serialChanged = !oldSerialNumber.isEmpty() && !m_serialNumber.isEmpty() && _tcscmp(oldSerialNumber.cstr(), m_serialNumber.cstr()) != 0;
      bool hardwareIdChanged = !oldHardwareId.isNull() && !m_hardwareId.isNull() && !oldHardwareId.equals(m_hardwareId);
      bool snmpOidChanged = oldSnmpObjectId.isValid() && !oldSnmpObjectId.isZeroDotZero() && m_snmpObjectId.isValid() && !m_snmpObjectId.isZeroDotZero() && !oldSnmpObjectId.equals(m_snmpObjectId);
      if (serialChanged || hardwareIdChanged || snmpOidChanged)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 3, _T("ConfPoll(%s [%u]): device replacement detected (serial: %s -> %s, hwid: %s -> %s, oid: %s -> %s)"),
            m_name, m_id, oldSerialNumber.cstr(), m_serialNumber.cstr(),
            oldHardwareId.toString().cstr(), m_hardwareId.toString().cstr(),
            oldSnmpObjectId.toString().cstr(), m_snmpObjectId.toString().cstr());
         sendPollerMsg(PollOutputLevel::WARNING, _T("Device replacement detected"));
         EventBuilder(EVENT_DEVICE_REPLACED, m_id)
            .param(_T("oldSerialNumber"), oldSerialNumber)
            .param(_T("newSerialNumber"), m_serialNumber)
            .param(_T("oldHardwareId"), oldHardwareId.toString())
            .param(_T("newHardwareId"), m_hardwareId.toString())
            .param(_T("oldSnmpObjectId"), oldSnmpObjectId.toString())
            .param(_T("newSnmpObjectId"), m_snmpObjectId.toString())
            .post();
         m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL | NDF_RECHECK_CAPABILITIES;
      }
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Update node type
   TCHAR hypervisorType[MAX_HYPERVISOR_TYPE_LENGTH], hypervisorInfo[MAX_HYPERVISOR_INFO_LENGTH];
   NodeType type = detectNodeType(hypervisorType, hypervisorInfo);
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): detected node type: %d (%s)"), m_name, type, typeName(type));
   if ((type == NODE_TYPE_VIRTUAL) || (type == NODE_TYPE_CONTAINER))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): hypervisor: %s (%s)"), m_name, hypervisorType, hypervisorInfo);
   }
   lockProperties();
   if ((type != NODE_TYPE_UNKNOWN) &&
            ((type != m_type) || _tcscmp(hypervisorType, m_hypervisorType) || _tcscmp(hypervisorInfo, CHECK_NULL_EX(m_hypervisorInfo))))
   {
      m_type = type;
      modified |= MODIFY_NODE_PROPERTIES;
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): node type set to %d (%s)"), m_name, type, typeName(type));
      sendPollerMsg(_T("   Node type changed to %s"), typeName(type));

      if (*hypervisorType != 0)
         sendPollerMsg(_T("   Hypervisor type set to %s"), hypervisorType);
      _tcslcpy(m_hypervisorType, hypervisorType, MAX_HYPERVISOR_TYPE_LENGTH);

      if (*hypervisorInfo != 0)
         sendPollerMsg(_T("   Hypervisor information set to %s"), hypervisorInfo);
      m_hypervisorInfo = hypervisorInfo;
   }
   unlockProperties();

   POLL_CANCELLATION_CHECKPOINT();

   // Network device configuration backup integration
   if (g_flags & AF_DEVICE_BACKUP_API_ENABLED)
   {
      poller->setStatus(_T("backup"));
      if (DevBackupIsDeviceRegistered(*this))
      {
         // Re-evaluate hook script - if it now rejects the node, unregister it
         bool hookPass = true;
         ScriptVMHandle hookVm = CreateServerScriptVM(L"Hook::RegisterForConfigurationBackup", self());
         if (hookVm.isValid())
         {
            hookVm->setUserData(this);
            if (hookVm->run())
            {
               hookPass = hookVm->getResult()->getValueAsBoolean();
            }
            else
            {
               // Keep existing registration on hook runtime error
               ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, hookVm->getErrorText(), L"Hook::RegisterForConfigurationBackup");
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfigurationPoll(%s [%u]): hook script Hook::RegisterForConfigurationBackup execution error: %s", m_name, m_id, hookVm->getErrorText());
               sendPollerMsg(PollOutputLevel::FAILURE, L"Runtime error in configuration backup registration hook script (%s)", hookVm->getErrorText());
            }
            hookVm.destroy();
         }

         if (!hookPass)
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfigurationPoll(%s [%u]): hook script rejected previously registered node, unregistering"), m_name, m_id);
            DeviceBackupApiStatus status = DevBackupDeleteDevice(this);
            if (status == DeviceBackupApiStatus::SUCCESS)
            {
               sendPollerMsg(PollOutputLevel::WARNING, L"Registration for device configuration backup removed because node was rejected by hook script");
            }
            else
            {
               sendPollerMsg(PollOutputLevel::FAILURE, L"Node was rejected by hook script but registration for device configuration backup cannot be removed (%s)", GetDeviceBackupApiErrorMessage(status));
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfigurationPoll(%s [%u]): cannot remove registration for device configuration backup (%s)", m_name, m_id, GetDeviceBackupApiErrorMessage(status));
            }
            lockProperties();
            m_capabilities &= ~NC_REGISTERED_FOR_BACKUP;
            modified |= MODIFY_NODE_PROPERTIES;
            unlockProperties();
         }
         else
         {
            DeviceBackupApiStatus status = DevBackupValidateDeviceRegistration(this);
            if (status == DeviceBackupApiStatus::SUCCESS)
            {
               lockProperties();
               if (!(m_capabilities & NC_REGISTERED_FOR_BACKUP))
               {
                  m_capabilities |= NC_REGISTERED_FOR_BACKUP;
                  modified |= MODIFY_NODE_PROPERTIES;
               }
               unlockProperties();
               updateConfigBackupStatus();
            }
            else
            {
               sendPollerMsg(PollOutputLevel::FAILURE, _T("Cannot validate registration for device configuration backup (%s)"), GetDeviceBackupApiErrorMessage(status));
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfigurationPoll(%s [%u]): registration for device configuration backup failed (%s)"), m_name, m_id, GetDeviceBackupApiErrorMessage(status));
               lockProperties();
               if ((status == DeviceBackupApiStatus::DEVICE_NOT_REGISTERED) || (status == DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED))
               {
                  m_capabilities &= ~NC_REGISTERED_FOR_BACKUP;
                  modified |= MODIFY_NODE_PROPERTIES;
               }
               unlockProperties();
            }
         }
      }
      else
      {
         bool pass;
         ScriptVMHandle vm = CreateServerScriptVM(L"Hook::RegisterForConfigurationBackup", self());
         if (vm.isValid())
         {
            vm->setUserData(this);
            if (vm->run())
            {
               pass = vm->getResult()->getValueAsBoolean();
            }
            else
            {
               pass = false;  // Consider hook runtime error as blocking
               ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, vm->getErrorText(), _T("Hook::RegisterForConfigurationBackup"));
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfigurationPoll(%s [%u]): hook script Hook::RegisterForConfigurationBackup execution error: %s"), m_name, m_id, vm->getErrorText());
               sendPollerMsg(PollOutputLevel::FAILURE, _T("Runtime error in configuration backup registration hook script (%s)"), vm->getErrorText());
            }
            vm.destroy();
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfigurationPoll(%s [%u]): hook script \"Hook::RegisterForConfigurationBackup\" %s"), m_name, m_id, HookScriptLoadErrorToText(vm.failureReason()));
            pass = (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY) || (vm.failureReason() == ScriptVMFailureReason::SCRIPT_NOT_FOUND);
         }

         if (pass)
         {
            DeviceBackupApiStatus status = DevBackupRegisterDevice(this);
            if (status == DeviceBackupApiStatus::SUCCESS)
            {
               lockProperties();
               if (!(m_capabilities & NC_REGISTERED_FOR_BACKUP))
               {
                  m_capabilities |= NC_REGISTERED_FOR_BACKUP;
                  modified |= MODIFY_NODE_PROPERTIES;
               }
               unlockProperties();
               sendPollerMsg(PollOutputLevel::INFO, _T("Successfully registered for device configuration backup"));
               updateConfigBackupStatus();
            }
            else
            {
               lockProperties();
               if (m_capabilities & NC_REGISTERED_FOR_BACKUP)
               {
                  m_capabilities &= ~NC_REGISTERED_FOR_BACKUP;
                  modified |= MODIFY_NODE_PROPERTIES;
               }
               unlockProperties();
               if (status == DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED)
               {
                  sendPollerMsg(L"Device does not support configuration backup");
               }
               else
               {
                  sendPollerMsg(L"Registration for device configuration backup failed (%s)", GetDeviceBackupApiErrorMessage(status));
                  nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfigurationPoll(%s [%u]): registration for device configuration backup failed (%s)", m_name, m_id, GetDeviceBackupApiErrorMessage(status));
               }
            }
         }
         else
         {
            lockProperties();
            if (m_capabilities & NC_REGISTERED_FOR_BACKUP)
            {
               m_capabilities &= ~NC_REGISTERED_FOR_BACKUP;
               modified |= MODIFY_NODE_PROPERTIES;
            }
            unlockProperties();
            sendPollerMsg(L"Registration for device configuration backup blocked by hook script");
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfigurationPoll(%s [%u]): registration for device configuration backup blocked by hook script", m_name, m_id);
         }
      }
   }

   // Call hooks in loaded modules
   ENUMERATE_MODULES(pfConfPollHook)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfigurationPoll(%s [%d]): calling hook in module %s"), m_name, m_id, CURRENT_MODULE.name);
      if (CURRENT_MODULE.pfConfPollHook(this, poller))
         modified |= MODIFY_ALL;   // FIXME: change module call to get exact modifications
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Execute hook script
   poller->setStatus(L"hook");
   executeHookScript(L"ConfigurationPoll");

   POLL_CANCELLATION_CHECKPOINT();

   poller->setStatus(L"autobind");
   applyTemplates();
   updateContainerMembership();
   updateClusterMembership();

   sendPollerMsg(L"Finished configuration poll of node %s", m_name);
   sendPollerMsg(L"Node configuration was%schanged after poll", (modified != 0) ? L" " : L" not ");

   m_runtimeFlags &= ~ODF_CONFIGURATION_POLL_PENDING;
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;

   UpdateAssetLinkage(this);
   UpdateComponentAssetLinkage(this);
   autoFillAssetProperties();

   // Finish configuration poll
   poller->setStatus(_T("cleanup"));
   lockProperties();
   m_runtimeFlags &= ~NDF_RECHECK_CAPABILITIES;
   unlockProperties();
   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Finished configuration poll of node %s (ID: %d)"), m_name, m_id);

   if (modified != 0)
   {
      markAsModified(modified);
   }
}

/**
 * Check if agent on given node is restarting
 */
static inline bool IsProxyAgentRestarting(uint32_t proxyId, time_t now)
{
   if (proxyId == 0)
      return false;
   shared_ptr<NetObj> proxyNode = FindObjectById(proxyId, OBJECT_NODE);
   return (proxyNode != nullptr) && (static_cast<Node&>(*proxyNode).getAgentRestartTime() + g_agentRestartWaitTime >= now);
}

/**
 * Check if any of the agent's proxies can still be in process of restarting
 */
bool Node::isProxyAgentRestarting()
{
   time_t now = time(nullptr);
   return IsProxyAgentRestarting(getEffectiveAgentProxy(), now) ||
          IsProxyAgentRestarting(getEffectiveSnmpProxy(), now) ||
          IsProxyAgentRestarting(getEffectiveEtherNetIPProxy(), now) ||
          IsProxyAgentRestarting(getEffectiveIcmpProxy(), now);
}

/**
 * Filter node index by zone UIN
 */
static bool FilterByZone(NetObj *object, void *zoneUIN)
{
   return static_cast<Node*>(object)->getZoneUIN() == CAST_FROM_POINTER(zoneUIN, int32_t);
}

/**
 * Check for duplicate nodes
 */
DuplicateCheckResult Node::checkForDuplicates(shared_ptr<Node> *duplicate, TCHAR *reason, size_t size)
{
   DuplicateCheckResult result = NO_DUPLICATES;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects(FilterByZone, CAST_TO_POINTER(m_zoneUIN, void*));
   int i;
   for(i = 0; i < nodes->size(); i++)
   {
      Node *node = static_cast<Node*>(nodes->get(i));
      if (node->m_id == m_id)
         continue;

      if (isDuplicateOf(node, reason, 1024))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 3, _T("Node %s [%u] is a duplicate of node %s [%u]"),
                  m_name, m_id, node->getName(), node->getId());

         if ((node->m_status == STATUS_UNMANAGED) || (node->m_state & DCSF_UNREACHABLE))
         {
            result = REMOVE_OTHER;
         }
         else if (node->isNativeAgent() && !isNativeAgent())
         {
            result = REMOVE_THIS;
         }
         else if (!node->isNativeAgent() && isNativeAgent())
         {
            result = REMOVE_OTHER;
         }
         else if (node->isSNMPSupported() && !isSNMPSupported())
         {
            result = REMOVE_THIS;
         }
         else if (!node->isSNMPSupported() && isSNMPSupported())
         {
            result = REMOVE_OTHER;
         }
         else if (node->m_id > m_id)
         {
            result = REMOVE_OTHER;
         }
         else
         {
            result = REMOVE_THIS;
         }
         *duplicate = node->self();
         break;
      }
   }
   return result;
}

/**
 * Check if this node is a duplicate of given node
 */
bool Node::isDuplicateOf(Node *node, TCHAR *reason, size_t size)
{
   // Check if primary IP is on one of other node's interfaces
   if (!(m_flags & NF_EXTERNAL_GATEWAY) && m_ipAddress.isValidUnicast() &&
       !(node->getFlags() & NF_EXTERNAL_GATEWAY) && node->getIpAddress().isValidUnicast())
   {
      shared_ptr<Interface> iface = node->findInterfaceByIP(m_ipAddress);
      if (iface != nullptr)
      {
         // IP match found - verify with live SNMP identity checks if both nodes support SNMP
         if (isSNMPSupported() && node->isSNMPSupported())
         {
            SNMP_Transport *snmp = node->createSnmpTransport();
            if (snmp != nullptr)
            {
               bool rejected = false;

               // Read sysName live from candidate and compare with this node's fresh value
               TCHAR candidateSysName[256] = L"";
               if (SnmpGet(node->getSNMPVersion(), snmp, _T(".1.3.6.1.2.1.1.5.0"), nullptr, 0,
                           candidateSysName, sizeof(candidateSysName), SG_STRING_RESULT) == SNMP_ERR_SUCCESS)
               {
                  lockProperties();
                  bool thisHasSysName = (m_sysName != nullptr) && (m_sysName[0] != 0);
                  TCHAR thisSysName[256] = L"";
                  if (thisHasSysName)
                     _tcslcpy(thisSysName, m_sysName, 256);
                  unlockProperties();

                  if (thisHasSysName && (candidateSysName[0] != 0) && _tcscmp(thisSysName, candidateSysName) != 0)
                  {
                     nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4,
                        _T("DuplicateCheck(%s [%u] vs %s [%u]): sysName mismatch (this=\"%s\", candidate=\"%s\"), not a duplicate"),
                        m_name, m_id, node->getName(), node->getId(), thisSysName, candidateSysName);
                     rejected = true;
                  }
               }

               // Read sysObjectID live from candidate and compare
               if (!rejected)
               {
                  SNMP_ObjectId candidateObjectId({ 0, 0 });
                  if (SnmpGet(node->getSNMPVersion(), snmp, { 1, 3, 6, 1, 2, 1, 1, 2, 0 },
                              &candidateObjectId, 0, SG_OBJECT_ID_RESULT) == SNMP_ERR_SUCCESS)
                  {
                     lockProperties();
                     bool thisHasOid = m_snmpObjectId.isValid() && !m_snmpObjectId.isZeroDotZero();
                     SNMP_ObjectId thisOid(m_snmpObjectId);
                     unlockProperties();

                     bool candidateHasOid = candidateObjectId.isValid() && !candidateObjectId.isZeroDotZero();
                     if (thisHasOid && candidateHasOid && !thisOid.equals(candidateObjectId))
                     {
                        nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4,
                           _T("DuplicateCheck(%s [%u] vs %s [%u]): sysObjectID mismatch (this=\"%s\", candidate=\"%s\"), not a duplicate"),
                           m_name, m_id, node->getName(), node->getId(), thisOid.toString().cstr(), candidateObjectId.toString().cstr());
                        rejected = true;
                     }
                  }
               }

               // Read bridge base MAC live from candidate and compare
               if (!rejected)
               {
                  MacAddress candidateBridgeAddr;
                  if (IsBridgeMibSupported(snmp, &candidateBridgeAddr))
                  {
                     lockProperties();
                     bool thisHasBridge = m_baseBridgeAddress.isValid();
                     MacAddress thisBridge = m_baseBridgeAddress;
                     unlockProperties();

                     if (thisHasBridge && candidateBridgeAddr.isValid() && !thisBridge.equals(candidateBridgeAddr))
                     {
                        nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4,
                           _T("DuplicateCheck(%s [%u] vs %s [%u]): bridge base MAC mismatch, not a duplicate"),
                           m_name, m_id, node->getName(), node->getId());
                        rejected = true;
                     }
                  }
               }

               delete snmp;

               if (rejected)
                  return false;

               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4,
                  _T("DuplicateCheck(%s [%u] vs %s [%u]): SNMP identity checks confirmed duplicate match"),
                  m_name, m_id, node->getName(), node->getId());
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5,
                  _T("DuplicateCheck(%s [%u] vs %s [%u]): cannot create SNMP transport to candidate, using IP-only match"),
                  m_name, m_id, node->getName(), node->getId());
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5,
               _T("DuplicateCheck(%s [%u] vs %s [%u]): SNMP not supported on one or both nodes, using IP-only match"),
               m_name, m_id, node->getName(), node->getId());
         }

         _sntprintf(reason, size, _T("Primary IP address %s of node %s [%u] found on interface %s of node %s [%u]"),
                  (const TCHAR *)m_ipAddress.toString(), m_name, m_id, iface->getName(), node->getName(), node->getId());
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 3, _T("%s"), reason);
         return true;
      }
   }

   return false;
}

/**
 * Reconcile with duplicate node.
 *
 * @param node Pointer to duplicate node about to be deleted.
 */
void Node::reconcileWithDuplicateNode(Node *node)
{
   // Copy all non-template DCIs
   node->readLockDciAccess();
   writeLockDciAccess();

   for(int i = 0; i < node->m_dcObjects.size(); i++)
   {
      DCObject *dci = node->m_dcObjects.get(i);
      if (dci->getTemplateId() != 0)
         continue;

      // Check if this node already have same DCI
      bool found = false;
      for(int j = 0; j < m_dcObjects.size(); j++)
      {
         DCObject *curr = m_dcObjects.get(j);
         if ((curr->getDataSource() == dci->getDataSource()) &&
             (curr->getSourceNode() == dci->getSourceNode()) &&
             !_tcsicmp(curr->getName(), dci->getName()))
         {
            found = true;
            break;
         }
      }

      if (!found)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Creating copy of DCI \"%s\" [%u] from node %s [%u] on node %s [%u]"),
                  dci->getName().cstr(), dci->getId(), node->m_name, node->m_id, m_name, m_id);

         DCObject *dciCopy = dci->clone();
         dciCopy->changeBinding(CreateUniqueId(IDG_ITEM), self(), false);
         addDCObject(dciCopy, true);
      }
   }

   unlockDciAccess();
   node->unlockDciAccess();

   // Apply all manual templates from duplicate node
   unique_ptr<SharedObjectArray<NetObj>> templates = node->getParents(OBJECT_TEMPLATE);
   for(const shared_ptr<NetObj>& object : *templates)
   {
      if (static_cast<Template&>(*object).isAutoBindEnabled())
         continue;

      if (!object->isDirectChild(m_id))
      {
         g_templateUpdateQueue.put(new TemplateUpdateTask(static_pointer_cast<DataCollectionOwner>(object), m_id, APPLY_TEMPLATE, false));
      }
   }
}

/**
 * Detect node type
 */
NodeType Node::detectNodeType(TCHAR *hypervisorType, TCHAR *hypervisorInfo)
{
   NodeType type = NODE_TYPE_UNKNOWN;
   *hypervisorType = 0;
   *hypervisorInfo = 0;

   bool vtypeReportedByDevice = false;
   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::detectNodeType(%s [%d]): driver name is %s"), m_name, m_id, driver.first->getName());
      VirtualizationType vt;
      vtypeReportedByDevice = driver.first->getVirtualizationType(&context, this, driver.second.get(), &vt);
      if (vtypeReportedByDevice)
      {
         if (vt != VTYPE_NONE)
            type = (vt == VTYPE_FULL) ? NODE_TYPE_VIRTUAL : NODE_TYPE_CONTAINER;
         else
           type = NODE_TYPE_PHYSICAL;
      }
   }

   if ((m_capabilities & NC_IS_SNMP) && !vtypeReportedByDevice)
   {
      // Assume physical device if it supports SNMP and driver is not "GENERIC" nor "NET-SNMP"
      if (_tcscmp(m_driver->getName(), _T("GENERIC")) && _tcscmp(m_driver->getName(), _T("NET-SNMP")))
      {
         type = NODE_TYPE_PHYSICAL;
      }
      else
      {
         if (m_capabilities & NC_IS_PRINTER)
         {
            // Assume that printers are physical devices
            type = NODE_TYPE_PHYSICAL;
         }
      }
   }
   if (m_capabilities & NC_IS_NATIVE_AGENT)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::detectNodeType(%s [%d]): NetXMS agent node"), m_name, m_id);

      shared_ptr<AgentConnectionEx> conn = getAgentConnection();
      if (conn != nullptr)
      {
         TCHAR buffer[MAX_RESULT_LENGTH];
         if (conn->getParameter(_T("System.IsVirtual"), buffer, MAX_RESULT_LENGTH) == ERR_SUCCESS)
         {
            VirtualizationType vt = static_cast<VirtualizationType>(_tcstol(buffer, nullptr, 10));
            if (vt != VTYPE_NONE)
            {
               type = (vt == VTYPE_FULL) ? NODE_TYPE_VIRTUAL : NODE_TYPE_CONTAINER;
               if (conn->getParameter(_T("Hypervisor.Type"), buffer, MAX_RESULT_LENGTH) == ERR_SUCCESS)
               {
                  _tcslcpy(hypervisorType, buffer, MAX_HYPERVISOR_TYPE_LENGTH);
                  if (conn->getParameter(_T("Hypervisor.Version"), buffer, MAX_RESULT_LENGTH) == ERR_SUCCESS)
                  {
                     _tcslcpy(hypervisorInfo, buffer, MAX_HYPERVISOR_INFO_LENGTH);
                  }
               }
            }
            else
            {
               type = NODE_TYPE_PHYSICAL;
            }
         }
      }
   }
   return type;
}

/**
 * Configuration poll: check for NetXMS agent
 */
bool Node::confPollAgent()
{
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent Flags={%08X} StateFlags={%08X} RuntimeFlags={%08X}"), m_name, m_flags, m_state, m_runtimeFlags);
   if (((m_capabilities & NC_IS_NATIVE_AGENT) && (m_state & NSF_AGENT_UNREACHABLE)) || (m_flags & NF_DISABLE_NXCP))
   {
      sendPollerMsg(_T("   NetXMS agent polling is %s"), (m_flags & NF_DISABLE_NXCP) ? _T("disabled") : _T("not possible"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): agent polling is %s"), m_name, (m_flags & NF_DISABLE_NXCP) ? _T("disabled") : _T("not possible"));
      return false;
   }
   bool hasChanges = false;
   sendPollerMsg(_T("   Checking NetXMS agent..."));
   shared_ptr<AgentConnectionEx> pAgentConn;
   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(m_id);
   bool legacyAllowed = true;
   if (tunnel == nullptr)
      tunnel = establishReverseAgentTunnel(&legacyAllowed);
   if (tunnel != nullptr)
   {
      pAgentConn = make_shared<AgentConnectionEx>(m_id, tunnel, m_agentSecret, isAgentCompressionAllowed());
   }
   else if (!legacyAllowed)
   {
      sendPollerMsg(PollOutputLevel::FAILURE, L"   TLS connection to agent is required but TLS tunnel cannot be established");
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): TLS connection to agent is required but TLS tunnel cannot be established", m_name);
      return false;
   }
   else
   {
      if (m_flags & NF_AGENT_OVER_TUNNEL_ONLY)
      {
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Direct agent connection is disabled and there are no active tunnels"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): direct agent connection is disabled and there are no active tunnels"), m_name);
         return false;
      }
      InetAddress addr = m_ipAddress;
      if ((m_capabilities & NC_IS_LOCAL_MGMT) && (g_mgmtAgentAddress[0] != 0))
      {
         // If node is local management node and external agent address is set, use it instead of node's primary IP address
         addr = InetAddress::resolveHostName(g_mgmtAgentAddress);
         if (addr.isValid())
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s [%u]): using external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s [%u]): cannot resolve external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
         }
      }
      if (!addr.isValidUnicast() && !((m_capabilities & NC_IS_LOCAL_MGMT) && addr.isLoopback()))
      {
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Node primary IP is invalid and there are no active tunnels"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): node primary IP is invalid and there are no active tunnels"), m_name);
         return false;
      }
      pAgentConn = make_shared<AgentConnectionEx>(m_id, addr, m_agentPort, m_agentSecret, isAgentCompressionAllowed());
      setAgentProxy(pAgentConn.get());
   }
   pAgentConn->setCommandTimeout(g_agentCommandTimeout);
   pAgentConn->setConnectionTimeout(g_agentConnectionTimeout);
   pAgentConn->setConnectionRetries(g_agentConnectionRetries);
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent - connecting"), m_name);

   // Try to connect to agent
   uint32_t rcc;
   if (!pAgentConn->connect(g_serverKey, &rcc))
   {
      if ((rcc == ERR_TLS_REQUIRED) && (tunnel == nullptr) && (m_agentTlsMode != AGENT_TLS_MODE_DISABLED))
      {
         // Agent enforces TLS connections; record capability and retry through TLS tunnel
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): agent requires TLS connection, retrying through TLS tunnel", m_name);
         updateTlsTunnelCapability(true);
         m_agentEnforcesTls = true;
         tunnel = establishReverseAgentTunnel(&legacyAllowed);
         if (tunnel != nullptr)
         {
            pAgentConn = make_shared<AgentConnectionEx>(m_id, tunnel, m_agentSecret, isAgentCompressionAllowed());
            pAgentConn->setCommandTimeout(g_agentCommandTimeout);
            pAgentConn->setConnectionTimeout(g_agentConnectionTimeout);
            pAgentConn->setConnectionRetries(g_agentConnectionRetries);
            pAgentConn->connect(g_serverKey, &rcc);
         }
      }

      //if given port is wrong, try to check all port list (direct connection only)
      if ((tunnel == nullptr) && ((rcc == ERR_CONNECT_FAILED) || (rcc == ERR_REMOTE_CONNECT_FAILED)))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPollAgent(%s): NetXMS agent not connected on port %i"), m_name, m_agentPort);
         IntegerArray<uint16_t> knownPorts = GetWellKnownPorts(_T("agent"), m_zoneUIN);
         for (int i = 0; i < knownPorts.size(); i++)
         {
            uint16_t port = knownPorts.get(i);
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPollAgent(%s): re-checking connection on port %d"), m_name, port);
            pAgentConn->setPort(port);
            bool portSuccess = pAgentConn->connect(g_serverKey, &rcc);
            if (portSuccess || (rcc == ERR_AUTH_REQUIRED) || (rcc == ERR_AUTH_FAILED))
            {
               m_agentPort = port;
               hasChanges = true;
               sendPollerMsg(_T("   NetXMS agent detected on port %d"), port);
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPollAgent(%s): NetXMS agent connected on port %d"), m_name, m_agentPort);
               break;
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPollAgent(%s): NetXMS agent couldn't connect on port %d"), m_name, port);
            }
         }
      }

      // If there are authentication problem, try default shared secret
      if ((rcc == ERR_AUTH_REQUIRED) || (rcc == ERR_AUTH_FAILED))
      {
         StringList secrets;
         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT secret FROM shared_secrets WHERE zone=? OR zone=-1 ORDER BY zone DESC, id ASC"));
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_zoneUIN);

            DB_RESULT hResult = DBSelectPrepared(hStmt);
            if (hResult != NULL)
            {
               int count = DBGetNumRows(hResult);
               wchar_t secret[128];
               for(int i = 0; i < count; i++)
                  secrets.add(DBGetField(hResult, i, 0, secret, 128));
               DBFreeResult(hResult);
            }
            DBFreeStatement(hStmt);
         }
         DBConnectionPoolReleaseConnection(hdb);

         for(int i = 0; (i < secrets.size()) && !IsShutdownInProgress(); i++)
         {
            pAgentConn->setSharedSecret(secrets.get(i));
            if (pAgentConn->connect(g_serverKey, &rcc))
            {
               lockProperties();
               _tcslcpy(m_agentSecret, secrets.get(i), MAX_SECRET_LENGTH);
               unlockProperties();
               hasChanges = true;   // otherwise new secret is saved only if this poll changes something else
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent - shared secret changed to one from network credentials"), m_name);
               break;
            }

            // Try next secret only if this one was rejected by agent
            if ((rcc != ERR_AUTH_REQUIRED) && (rcc != ERR_AUTH_FAILED))
               break;
         }
      }
   }

   if (rcc == ERR_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent - connected"), m_name);
      lockProperties();
      m_capabilities |= NC_IS_NATIVE_AGENT;
      if (m_state & NSF_AGENT_UNREACHABLE)
      {
         m_state &= ~NSF_AGENT_UNREACHABLE;
         PostSystemEvent(EVENT_AGENT_OK, m_id);
         sendPollerMsg(PollOutputLevel::INFO, _T("   Connectivity with NetXMS agent restored"));
      }
      else
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   NetXMS agent is active"));
      }
      unlockProperties();

      TCHAR buffer[MAX_RESULT_LENGTH];
      if (pAgentConn->getParameter(_T("Agent.Version"), buffer, MAX_AGENT_VERSION_LEN) == ERR_SUCCESS)
      {
         lockProperties();
         if (_tcscmp(m_agentVersion, buffer))
         {
            _tcscpy(m_agentVersion, buffer);
            hasChanges = true;
            sendPollerMsg(_T("   NetXMS agent version changed to %s"), m_agentVersion);
         }
         unlockProperties();
      }

      if (pAgentConn->getParameter(_T("Agent.ID"), buffer, MAX_RESULT_LENGTH) == ERR_SUCCESS)
      {
         uuid agentId = uuid::parse(buffer);
         lockProperties();
         if (!m_agentId.equals(agentId))
         {
            EventBuilder(EVENT_AGENT_ID_CHANGED, m_id)
               .param(_T("oldAgentId"), m_agentId)
               .param(_T("newAgentId"), agentId)
               .post();

            m_agentId = agentId;
            hasChanges = true;
            sendPollerMsg(_T("   NetXMS agent ID changed to %s"), m_agentId.toString(buffer));
         }
         unlockProperties();
      }

      // Agent binary architecture (used for agent upgrade matching). Updated silently.
      TCHAR agentPlatformBuffer[MAX_PLATFORM_NAME_LEN];
      bool hasAgentPlatform = (pAgentConn->getParameter(L"System.PlatformName", agentPlatformBuffer, MAX_PLATFORM_NAME_LEN) == ERR_SUCCESS);
      if (hasAgentPlatform)
      {
         lockProperties();
         if (wcscmp(m_agentPlatformName, agentPlatformBuffer))
         {
            wcslcpy(m_agentPlatformName, agentPlatformBuffer, MAX_PLATFORM_NAME_LEN);
            hasChanges = true;
         }
         unlockProperties();
      }

      // Operating system architecture (used for general package matching).
      // Falls back to agent architecture when the new metric is not exposed by an older agent.
      TCHAR osPlatformBuffer[MAX_PLATFORM_NAME_LEN];
      const TCHAR *platformValue = nullptr;
      if (pAgentConn->getParameter(L"System.OSPlatformName", osPlatformBuffer, MAX_PLATFORM_NAME_LEN) == ERR_SUCCESS)
         platformValue = osPlatformBuffer;
      else if (hasAgentPlatform)
         platformValue = agentPlatformBuffer;

      if (platformValue != nullptr)
      {
         lockProperties();
         if (wcscmp(m_platformName, platformValue))
         {
            wcslcpy(m_platformName, platformValue, MAX_PLATFORM_NAME_LEN);
            hasChanges = true;
            sendPollerMsg(L"   Platform name changed to %s", m_platformName);
         }
         unlockProperties();
      }

      if (pAgentConn->getParameter(_T("System.HardwareId"), buffer, MAX_RESULT_LENGTH) == ERR_SUCCESS)
      {
         BYTE hardwareId[HARDWARE_ID_LENGTH];
         StrToBin(buffer, hardwareId, sizeof(hardwareId));
         lockProperties();
         if (!m_hardwareId.equals(hardwareId))
         {
            m_hardwareId = NodeHardwareId(hardwareId);
            hasChanges = true;
            sendPollerMsg(_T("   Hardware ID changed to %s"), buffer);
         }
         unlockProperties();
      }

      // Refresh cached agent configuration (served to clients when agent is unreachable)
      char *configText;
      if (pAgentConn->readConfigFile(&configText) == ERR_SUCCESS)
      {
         updateAgentConfigCache(AgentConfigType::MASTER_FILE, configText);
         MemFree(configText);
      }
      if (pAgentConn->readEffectiveConfig(&configText) == ERR_SUCCESS)
      {
         updateAgentConfigCache(AgentConfigType::EFFECTIVE, configText);
         MemFree(configText);
      }

      // Check IP forwarding status
      if (pAgentConn->getParameter(_T("Net.IP.Forwarding"), buffer, 16) == ERR_SUCCESS)
      {
         if (_tcstoul(buffer, nullptr, 10) != 0)
            m_capabilities |= NC_IS_ROUTER;
         else
            m_capabilities &= ~NC_IS_ROUTER;
      }

      // Check for 64 bit counter support.
      // if Net.Interface.64BitCounters not supported by agent then use
      // only presence of 64 bit parameters as indicator
      bool netIf64bitCounters = true;
      if (pAgentConn->getParameter(L"Net.Interface.64BitCounters", buffer, MAX_DB_STRING) == ERR_SUCCESS)
      {
         netIf64bitCounters = wcstol(buffer, nullptr, 10) ? true : false;
      }

      ObjectArray<AgentParameterDefinition> *plist;
      ObjectArray<AgentListDefinition> *llist;
      ObjectArray<AgentTableDefinition> *tlist;
      uint32_t rcc = pAgentConn->getSupportedParameters(&plist, &llist, &tlist);
      if (rcc == ERR_SUCCESS)
      {
         lockProperties();
         delete m_agentParameters;
         delete m_agentLists;
         delete m_agentTables;
         m_agentParameters = plist;
         m_agentLists = llist;
         m_agentTables = tlist;

         // Check for 64-bit interface counters
         m_capabilities &= ~NC_HAS_AGENT_IFXCOUNTERS;
         if (netIf64bitCounters)
         {
            for(int i = 0; i < plist->size(); i++)
            {
               if (!wcsicmp(plist->get(i)->getName(), L"Net.Interface.BytesIn64(*)"))
               {
                  m_capabilities |= NC_HAS_AGENT_IFXCOUNTERS;
                  break;
               }
            }
         }

         unlockProperties();
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): AgentConnection::getSupportedParameters() failed: rcc=%u", m_name, rcc);
      }

      // Get AI tools schema from agent
      char *aiToolsSchema = nullptr;
      rcc = pAgentConn->getAITools(&aiToolsSchema);
      if (rcc == ERR_SUCCESS && aiToolsSchema != nullptr)
      {
         lockProperties();
         MemFree(m_agentAIToolsSchema);
         m_agentAIToolsSchema = aiToolsSchema;
         unlockProperties();
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): retrieved AI tools schema"), m_name);
      }
      else if (rcc == ERR_UNKNOWN_COMMAND)
      {
         // Agent doesn't support AI tools - clear cached schema
         lockProperties();
         MemFreeAndNull(m_agentAIToolsSchema);
         unlockProperties();
      }

      // Check for service manager support
      StringList *services;
      rcc = pAgentConn->getList(L"System.Services", &services);
      if (rcc == ERR_SUCCESS)
      {
         delete services;

         lockProperties();
         if (!(m_capabilities & NC_HAS_SERVICE_MANAGER))
         {
            m_capabilities |= NC_HAS_SERVICE_MANAGER;
            hasChanges = true;
         }
         unlockProperties();

         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): service manager interface is supported by agent"), m_name);
      }
      else if (rcc == ERR_UNKNOWN_METRIC)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): service manager interface is not supported by agent"), m_name);

         lockProperties();
         if (m_capabilities & NC_HAS_SERVICE_MANAGER)
         {
            m_capabilities &= ~NC_HAS_SERVICE_MANAGER;
            hasChanges = true;
         }
         unlockProperties();
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): AgentConnection::getList(\"System.Services\") failed: rcc=%u"), m_name, rcc);
      }

      // Get supported Windows Performance Counters
      if (!_tcsncmp(m_platformName, _T("windows-"), 8) && (!(m_flags & NF_DISABLE_PERF_COUNT)) &&
          !ConfigReadBoolean(_T("Objects.Nodes.ReadWinPerfCountersOnDemand"), true))
      {
         sendPollerMsg(_T("   Reading list of available Windows Performance Counters..."));
         ObjectArray<WinPerfObject> *perfObjects = WinPerfObject::getWinPerfObjectsFromNode(this, pAgentConn.get());
         lockProperties();
         delete m_winPerfObjects;
         m_winPerfObjects = perfObjects;
         if (m_winPerfObjects != nullptr)
         {
            sendPollerMsg(PollOutputLevel::INFO, _T("   %d counters read"), m_winPerfObjects->size());
            if (!(m_capabilities & NC_HAS_WINPDH))
            {
               m_capabilities |= NC_HAS_WINPDH;
               hasChanges = true;
            }
         }
         else
         {
            sendPollerMsg(PollOutputLevel::FAILURE, _T("   Unable to get Windows Performance Counters list"));
            if (m_capabilities & NC_HAS_WINPDH)
            {
               m_capabilities &= ~NC_HAS_WINPDH;
               hasChanges = true;
            }
         }
         m_winPerfObjectsTimestamp = time(nullptr);
         unlockProperties();
      }

      // Check if file manager is supported
      bool fileManagerPresent = false;
      NXCPMessage request(CMD_GET_FOLDER_CONTENT, pAgentConn->generateRequestId(), pAgentConn->getProtocolVersion());
      request.setField(VID_ROOT, true);
      request.setField(VID_FILE_NAME, _T("/"));
      NXCPMessage *response = pAgentConn->customRequest(&request);
      if (response != nullptr)
      {
         if (response->getFieldAsUInt32(VID_RCC) == ERR_SUCCESS)
            fileManagerPresent = true;
         delete response;
      }
      lockProperties();
      if (fileManagerPresent)
      {
         m_capabilities |= NC_HAS_FILE_MANAGER;
         sendPollerMsg(_T("   File manager is available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): file manager is available"), m_name);
      }
      else
      {
         m_capabilities &= ~NC_HAS_FILE_MANAGER;
         sendPollerMsg(_T("   File manager is not available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): file manager is not available"), m_name);
      }
      unlockProperties();

      // Check if agent exposes LLDP.Neighbors table (from lldpd subagent)
      shared_ptr<Table> lldpTable;
      bool agentLLDPPresent = (getTableFromAgent(L"LLDP.Neighbors", &lldpTable) == DCE_SUCCESS);
      lockProperties();
      if (agentLLDPPresent)
      {
         if (!(m_capabilities & NC_HAS_AGENT_LLDP))
            hasChanges = true;
         m_capabilities |= NC_HAS_AGENT_LLDP;
         sendPollerMsg(L"   LLDP information is available from agent");
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): LLDP information is available from agent", m_name);
      }
      else
      {
         if (m_capabilities & NC_HAS_AGENT_LLDP)
            hasChanges = true;
         m_capabilities &= ~NC_HAS_AGENT_LLDP;
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): LLDP information is not available from agent", m_name);
      }
      unlockProperties();

      // Server ID should be set on this connection before updating configuration elements on agent side
      if (pAgentConn->setServerId(g_serverId) == ERR_SUCCESS)
      {
         checkAgentPolicyBinding(pAgentConn);

         // Update user support application notification list
         if (m_capabilities & NC_HAS_USER_AGENT)
         {
            NXCPMessage msg(pAgentConn->getProtocolVersion());
            msg.setCode(CMD_UPDATE_UA_NOTIFICATIONS);
            FillUserAgentNotificationsAll(&msg, this);
            NXCPMessage *response = pAgentConn->customRequest(&msg);
            if (response != nullptr)
            {
               rcc = response->getFieldAsUInt32(VID_RCC);
               delete response;
            }
            else
            {
               rcc = ERR_REQUEST_TIMEOUT;
            }
            if (rcc == ERR_SUCCESS)
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): user support application notifications synchronized"), m_name);
            else
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): cannot synchronize user support application notifications (%s)"), m_name, AgentErrorCodeToText(rcc));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): cannot set server ID (%s)"), m_name, AgentErrorCodeToText(rcc));
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent - failed to connect (%s)"), m_name, AgentErrorCodeToText(rcc));
      sendPollerMsg(_T("   Cannot connect to NetXMS agent (%s)"), AgentErrorCodeToText(rcc));
   }
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for NetXMS agent - finished"), m_name);
   return hasChanges;
}

/**
 * Configuration poll: check for Ethernet/IP
 */
bool Node::confPollEthernetIP(StructArray<FirmwareInfo> *firmware)
{
   if (((m_capabilities & NC_IS_ETHERNET_IP) && (m_state & NSF_ETHERNET_IP_UNREACHABLE)) ||
       !m_ipAddress.isValidUnicast() || (m_flags & NF_DISABLE_ETHERNET_IP))
   {
      sendPollerMsg(_T("   EtherNet/IP polling is %s"), (m_flags & NF_DISABLE_ETHERNET_IP) ? _T("disabled") : _T("not possible"));
      return false;
   }

   if (isPortBlocked(m_eipPort, true))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::confPollEthernetIP(%s [%u]): port %u blocked by port stop list"), m_name, m_id, m_eipPort);
      sendPollerMsg(L"   EtherNet/IP polling skipped because port %u is blocked by port stop list", m_eipPort);
      return false;
   }

   bool hasChanges = false;

   sendPollerMsg(L"   Checking EtherNet/IP...");
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking EtherNet/IP"), m_name);

   CIP_Identity *identity = nullptr;
   EIP_Status status;

   uint32_t eipProxy = getEffectiveEtherNetIPProxy();
   if (eipProxy != 0)
   {
      shared_ptr<Node> proxyNode = (eipProxy == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(eipProxy));
      if (proxyNode != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(ETHERNET_IP_PROXY);
         if (conn != nullptr)
         {
            InetAddress targetAddr = (eipProxy == m_id) ? InetAddress::LOOPBACK : getEffectiveEtherNetIPAddress();
            identity = EIP_ListIdentityViaProxy(conn, targetAddr, m_eipPort, &status);
         }
         else
         {
            status = EIP_Status::callFailure(EIP_CALL_COMM_ERROR);
         }
      }
      else
      {
         status = EIP_Status::callFailure(EIP_CALL_COMM_ERROR);
      }
   }
   else
   {
      InetAddress effectiveAddress = getEffectiveEtherNetIPAddress();
      identity = EIP_ListIdentity(effectiveAddress, m_eipPort, 5000, &status);

      // If connection failed and no specific EtherNet/IP address is configured, scan all interface addresses
      if ((identity == nullptr) && !m_eipAddress.isValidUnicast())
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): EtherNet/IP not responding on primary address, scanning interface addresses"), m_name);
         unique_ptr<SharedObjectArray<NetObj>> interfaces = getChildren(OBJECT_INTERFACE);
         for (int i = 0; (i < interfaces->size()) && (identity == nullptr); i++)
         {
            InetAddressList addrList = static_cast<Interface*>(interfaces->get(i))->getIpAddressList();
            for (int j = 0; j < addrList.size(); j++)
            {
               InetAddress addr = addrList.get(j);
               if (!addr.isValidUnicast() || addr.equals(m_ipAddress))
                  continue;

               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): trying EtherNet/IP on %s"), m_name, addr.toString().cstr());
               identity = EIP_ListIdentity(addr, m_eipPort, 3000, &status);
               if (identity != nullptr)
               {
                  TCHAR addrText[64];
                  nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): EtherNet/IP device found on address %s"), m_name, addr.toString(addrText));
                  sendPollerMsg(L"   EtherNet/IP device found on address %s", addrText);
                  lockProperties();
                  m_eipAddress = addr;
                  hasChanges = true;
                  unlockProperties();
                  break;
               }
            }
         }
      }
   }

   if (identity != nullptr)
   {
      const TCHAR *vendorName = CIP_VendorNameFromCode(identity->vendor);

      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): EtherNet/IP device - %s by %s"), m_name,
               CIP_DeviceTypeNameFromCode(identity->deviceType), vendorName);
      sendPollerMsg(_T("   EtherNet/IP connection established"));
      sendPollerMsg(_T("      Device type: %s"), CIP_DeviceTypeNameFromCode(identity->deviceType));
      sendPollerMsg(_T("      Vendor: %s"), vendorName);
      sendPollerMsg(_T("      Product: %s"), identity->productName);

      lockProperties();
      m_capabilities |= NC_IS_ETHERNET_IP;
      if (m_state & NSF_ETHERNET_IP_UNREACHABLE)
      {
         m_state &= ~NSF_ETHERNET_IP_UNREACHABLE;
         PostSystemEvent(EVENT_ETHERNET_IP_OK, m_id);
         sendPollerMsg(PollOutputLevel::INFO, _T("   EtherNet/IP connectivity restored"));
      }

      if (m_cipVendorCode != identity->vendor)
      {
         m_cipVendorCode = identity->vendor;
         hasChanges = true;
      }

      if (_tcscmp(m_vendor, vendorName))
      {
         m_vendor = vendorName;
         hasChanges = true;
      }

      if (_tcscmp(m_productName, identity->productName))
      {
         m_productName = identity->productName;
         hasChanges = true;
      }

      TCHAR buffer[64];
      _sntprintf(buffer, 64, _T("%u.%03u"), identity->productRevisionMajor, identity->productRevisionMinor);
      if (_tcscmp(m_productVersion, buffer))
      {
         m_productVersion = buffer;
         hasChanges = true;
      }

      FirmwareInfo *fw = firmware->addPlaceholder();
      memset(fw, 0, sizeof(FirmwareInfo));
      fw->role = FirmwareRole::MAIN;
      fw->componentIndex = -1;
      wcscpy(fw->platform, L"cip-device");
      nx_swprintf(fw->version, 64, L"%u.%u", identity->productRevisionMajor, identity->productRevisionMinor);
      wcslcpy(fw->raw, buffer, 256);

      _sntprintf(buffer, 64, _T("%04X"), identity->productCode);
      if (_tcscmp(m_productCode, buffer))
      {
         m_productCode = buffer;
         hasChanges = true;
      }

      _sntprintf(buffer, 64, _T("%08X"), identity->serialNumber);
      if (_tcscmp(m_serialNumber, buffer))
      {
         m_serialNumber = buffer;
         hasChanges = true;
      }

      if (m_cipDeviceType != identity->deviceType)
      {
         m_cipDeviceType = identity->deviceType;
         hasChanges = true;
      }

      if (m_cipStatus != identity->status)
      {
         m_cipStatus = identity->status;
         hasChanges = true;
      }

      if (m_cipState != identity->state)
      {
         m_cipState = identity->state;
         hasChanges = true;
      }

      unlockProperties();
      MemFree(identity);

      ExitFromUnreachableState();
   }
   else
   {
      String reason = status.failureReason();
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking for EtherNet/IP - failed to get device identity (%s)"), m_name, reason.cstr());
      sendPollerMsg(_T("   Cannot establish EtherNet/IP connection or get device identity (%s)"), reason.cstr());
   }

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): check for EtherNet/IP completed"), m_name);
   return hasChanges;
}

/**
 * Configuration poll: check for MODBUS
 */
bool Node::confPollModbus(StructArray<FirmwareInfo> *firmware)
{
   if (((m_capabilities & NC_IS_MODBUS_TCP) && (m_state & NSF_MODBUS_UNREACHABLE)) ||
       !m_ipAddress.isValidUnicast() || (m_flags & NF_DISABLE_MODBUS_TCP))
   {
      sendPollerMsg(_T("   Modbus TCP polling is %s"), (m_flags & NF_DISABLE_MODBUS_TCP) ? _T("disabled") : _T("not possible"));
      return false;
   }

   bool hasChanges = false;

   sendPollerMsg(_T("   Checking Modbus TCP..."));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): checking Modbus TCP"), m_name);

   ModbusTransport *transport = createModbusTransport(m_modbusUnitId);
   if (transport != nullptr)
   {
      ModbusOperationStatus status = transport->checkConnection();
      if (status == MODBUS_STATUS_SUCCESS)
      {
         sendPollerMsg(_T("   Device is Modbus capable"));

         lockProperties();
         m_capabilities |= NC_IS_MODBUS_TCP;
         if (m_state & NSF_MODBUS_UNREACHABLE)
         {
            m_state &= ~NSF_MODBUS_UNREACHABLE;
            PostSystemEvent(EVENT_MODBUS_OK, m_id);
            sendPollerMsg(PollOutputLevel::INFO, _T("   Modbus connectivity restored"));
         }
         unlockProperties();

         ExitFromUnreachableState();

         ModbusDeviceIdentification deviceIdentification;
         status = transport->readDeviceIdentification(&deviceIdentification);
         if (status == MODBUS_STATUS_SUCCESS)
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): Modbus device identification successfully completed (vendor=\"%s\", product-code=\"%s\", product-name=\"%s\""),
               m_name, deviceIdentification.vendorName, deviceIdentification.productCode, deviceIdentification.productName);
            sendPollerMsg(_T("   Modbus device identification successfully completed"));
            sendPollerMsg(_T("      Vendor: %s"), deviceIdentification.vendorName);
            sendPollerMsg(_T("      Product code: %s"), deviceIdentification.productCode);
            sendPollerMsg(_T("      Product name: %s"), deviceIdentification.productName);
            sendPollerMsg(_T("      Revision: %s"), deviceIdentification.revision);

            lockProperties();

            if (_tcscmp(m_vendor, deviceIdentification.vendorName))
            {
               m_vendor = deviceIdentification.vendorName;
               hasChanges = true;
            }

            if (_tcscmp(m_productName, deviceIdentification.productName))
            {
               m_productName = deviceIdentification.productName;
               hasChanges = true;
            }

            if (_tcscmp(m_productCode, deviceIdentification.productCode))
            {
               m_productCode = deviceIdentification.productCode;
               hasChanges = true;
            }

            if (_tcscmp(m_productVersion, deviceIdentification.revision))
            {
               m_productVersion = deviceIdentification.revision;
               hasChanges = true;
            }

            unlockProperties();

            // Revision from device identification is used only if firmware is not reported by EtherNet/IP identity
            if (firmware->isEmpty() && (deviceIdentification.revision[0] != 0))
            {
               FirmwareInfo *fw = firmware->addPlaceholder();
               memset(fw, 0, sizeof(FirmwareInfo));
               fw->role = FirmwareRole::MAIN;
               fw->componentIndex = -1;
               wcslcpy(fw->version, deviceIdentification.revision, 64);
               wcslcpy(fw->raw, deviceIdentification.revision, 256);
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): cannot get device identification data via Modbus (%s)"), m_name, GetModbusStatusText(status));
            sendPollerMsg(_T("   Cannot get device identification data via Modbus (%s)"), GetModbusStatusText(status));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): device does not respond to Modbus TCP request (%s)"), m_name, GetModbusStatusText(status));
         sendPollerMsg(_T("   Device does not respond to Modbus TCP request (%s)"), GetModbusStatusText(status));
      }
      delete transport;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): cannot create transport for Modbus TCP"), m_name);
      sendPollerMsg(_T("   Modbus TCP connection is not possible"));
   }

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): check for Modbus TCP completed"), m_name);
   return hasChanges;
}

/**
 * Timeout for checking BACnet on node that is not known as BACnet device. Single attempt is made, so silent nodes
 * add only this time to configuration poll.
 */
#define BACNET_PROBE_TIMEOUT  2000

/**
 * Update node string property from BACnet device information if new value is not empty
 */
static void UpdatePropertyFromBACnet(SharedString *property, const MutableString& value, bool *hasChanges)
{
   if (!value.isEmpty() && wcscmp(*property, value))
   {
      *property = value;
      *hasChanges = true;
   }
}

/**
 * Acquire agent connection to BACnet proxy node. Sets connectionFailed to true if proxy node exists but
 * connection to it cannot be established.
 */
shared_ptr<AgentConnectionEx> Node::acquireBACnetProxyConnection(uint32_t proxyId, bool *connectionFailed)
{
   *connectionFailed = false;
   shared_ptr<Node> proxyNode = (proxyId == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(proxyId));
   if (proxyNode == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 5, L"Node::acquireBACnetProxyConnection(%s [%u]): proxy node [%u] not found", m_name, m_id, proxyId);
      return shared_ptr<AgentConnectionEx>();
   }
   shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(BACNET_PROXY);
   if (conn == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 5, L"Node::acquireBACnetProxyConnection(%s [%u]): cannot connect to proxy node %s [%u]", m_name, m_id, proxyNode->getName(), proxyId);
      *connectionFailed = true;
   }
   return conn;
}

/**
 * Get IP address of this node as seen by BACnet proxy (loopback if node is proxy for itself)
 */
static inline String BACnetProxyTargetAddress(const Node *node, uint32_t proxyId)
{
   return ((proxyId == node->getId()) ? InetAddress::LOOPBACK : node->getIpAddress()).toString();
}

/**
 * Identify BACnet device on this node (directly or through proxy). Probe mode is used for nodes not yet known as
 * BACnet devices: single attempt with short timeout, so that silent nodes do not delay configuration poll.
 */
bool Node::identifyBACnetDevice(uint32_t *instance, bool probe, StringBuffer *errorText)
{
   if (isPortBlocked(m_bacnetPort, false))
   {
      errorText->append(L"port is blocked by port stop list");
      return false;
   }

   uint32_t proxyId = getEffectiveBACnetProxy();
   if (proxyId == 0)
   {
      BACnetAddress address(m_ipAddress, m_bacnetPort);
      BACnetResult result = probe ?
            g_bacnetClient.identifyDevice(address, instance, BACNET_PROBE_TIMEOUT, 0) :
            g_bacnetClient.identifyDevice(address, instance);
      if (!result.isSuccess())
         errorText->append(result.toString());
      return result.isSuccess();
   }

   bool connectionFailed;
   shared_ptr<AgentConnectionEx> conn = acquireBACnetProxyConnection(proxyId, &connectionFailed);
   if (conn == nullptr)
   {
      errorText->append(L"BACnet proxy is not available");
      return false;
   }

   wchar_t metric[256], value[MAX_RESULT_LENGTH];
   if (probe)
      nx_swprintf(metric, 256, L"BACnet.DeviceInstance(%s,%u,%u)", BACnetProxyTargetAddress(this, proxyId).cstr(), m_bacnetPort, BACNET_PROBE_TIMEOUT);
   else
      nx_swprintf(metric, 256, L"BACnet.DeviceInstance(%s,%u)", BACnetProxyTargetAddress(this, proxyId).cstr(), m_bacnetPort);
   uint32_t rcc = conn->getParameter(metric, value, MAX_RESULT_LENGTH);
   if (rcc != ERR_SUCCESS)
   {
      errorText->append(L"proxy error: ");
      errorText->append(AgentErrorCodeToText(rcc));
      return false;
   }
   *instance = wcstoul(value, nullptr, 10);
   return true;
}

/**
 * Read information of BACnet device with given instance (directly or through proxy). Device can be either device of
 * this node or device behind it (when node is BACnet router, for example gateway of a sensor).
 */
bool Node::readBACnetDeviceInfo(uint32_t instance, BACnetDeviceInfo *info, StringBuffer *errorText)
{
   if (isPortBlocked(m_bacnetPort, false))
   {
      errorText->append(L"port is blocked by port stop list");
      return false;
   }

   uint32_t proxyId = getEffectiveBACnetProxy();
   if (proxyId == 0)
   {
      BACnetResult result = g_bacnetClient.readDeviceInfo(BACnetAddress(m_ipAddress, m_bacnetPort), m_bacnetDeviceInstance, instance, info);
      if (!result.isSuccess())
         errorText->append(result.toString());
      return result.isSuccess();
   }

   bool connectionFailed;
   shared_ptr<AgentConnectionEx> conn = acquireBACnetProxyConnection(proxyId, &connectionFailed);
   if (conn == nullptr)
   {
      errorText->append(L"BACnet proxy is not available");
      return false;
   }

   wchar_t metric[256];
   nx_swprintf(metric, 256, L"BACnet.DeviceInfo(%s,%u,%u,%u)", BACnetProxyTargetAddress(this, proxyId).cstr(), m_bacnetPort, m_bacnetDeviceInstance, instance);
   StringList *list;
   uint32_t rcc = conn->getList(metric, &list);
   if (rcc != ERR_SUCCESS)
   {
      errorText->append(L"proxy error: ");
      errorText->append(AgentErrorCodeToText(rcc));
      return false;
   }

   info->instance = instance;
   for(int i = 0; i < list->size(); i++)
   {
      const wchar_t *line = list->get(i);
      const wchar_t *value = wcschr(line, L'=');
      if (value == nullptr)
         continue;
      String name(line, value - line);
      value++;
      if (!wcscmp(name, L"objectName"))
         info->objectName = value;
      else if (!wcscmp(name, L"vendorName"))
         info->vendorName = value;
      else if (!wcscmp(name, L"vendorId"))
         info->vendorId = wcstoul(value, nullptr, 10);
      else if (!wcscmp(name, L"modelName"))
         info->modelName = value;
      else if (!wcscmp(name, L"firmwareRevision"))
         info->firmwareRevision = value;
      else if (!wcscmp(name, L"applicationSoftwareVersion"))
         info->applicationSoftwareVersion = value;
      else if (!wcscmp(name, L"serialNumber"))
         info->serialNumber = value;
      else if (!wcscmp(name, L"location"))
         info->location = value;
      else if (!wcscmp(name, L"description"))
         info->description = value;
      else if (!wcscmp(name, L"systemStatus"))
         info->systemStatus = wcstol(value, nullptr, 10);
   }
   delete list;
   return true;
}

/**
 * Command timeout for reading object list of BACnet device through proxy (milliseconds). Agent reads all objects from the
 * device within one command, which takes long time for large devices on slow networks (MS/TP). Should be less than time
 * the client waits for server response (120 seconds).
 */
#define BACNET_OBJECT_LIST_TIMEOUT  110000

/**
 * Read list of objects of BACnet device with given instance (directly or through proxy). Device can be either device
 * of this node or device behind it (see readBACnetDeviceInfo). Separate agent connection is used for reading through
 * proxy because command timeout is much longer than for data collection requests sent through shared proxy connection.
 */
bool Node::readBACnetDeviceObjects(uint32_t instance, ObjectArray<BACnetObjectInfo> *objects, StringBuffer *errorText)
{
   if (m_flags & NF_DISABLE_BACNET)
   {
      errorText->append(L"BACnet polling is disabled");
      return false;
   }

   if (isPortBlocked(m_bacnetPort, false))
   {
      errorText->append(L"port is blocked by port stop list");
      return false;
   }

   uint32_t proxyId = getEffectiveBACnetProxy();
   if (proxyId == 0)
   {
      BACnetResult result = g_bacnetClient.readDeviceObjects(BACnetAddress(m_ipAddress, m_bacnetPort), m_bacnetDeviceInstance, instance, objects);
      if (!result.isSuccess())
         errorText->append(result.toString());
      return result.isSuccess();
   }

   shared_ptr<Node> proxyNode = (proxyId == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(proxyId));
   shared_ptr<AgentConnectionEx> conn = (proxyNode != nullptr) ? proxyNode->createAgentConnection() : shared_ptr<AgentConnectionEx>();
   if (conn == nullptr)
   {
      errorText->append(L"BACnet proxy is not available");
      return false;
   }
   conn->setCommandTimeout(BACNET_OBJECT_LIST_TIMEOUT);

   wchar_t metric[256];
   nx_swprintf(metric, 256, L"BACnet.Objects(%s,%u,%u,%u)", BACnetProxyTargetAddress(this, proxyId).cstr(), m_bacnetPort, m_bacnetDeviceInstance, instance);
   Table *table;
   uint32_t rcc = conn->getTable(metric, &table);
   if (rcc != ERR_SUCCESS)
   {
      errorText->append(L"proxy error: ");
      errorText->append(AgentErrorCodeToText(rcc));
      return false;
   }

   int cObject = table->getColumnIndex(L"OBJECT");
   int cName = table->getColumnIndex(L"NAME");
   int cDescription = table->getColumnIndex(L"DESCRIPTION");
   int cUnits = table->getColumnIndex(L"UNITS");
   int cValue = table->getColumnIndex(L"VALUE");
   for(int i = 0; i < table->getNumRows(); i++)
   {
      uint32_t property, index;
      BACnetObjectId id;
      if ((cObject == -1) || !BACnetParsePropertyReference(table->getAsString(i, cObject, L""), nullptr, &id, &property, &index))
         continue;
      auto object = new BACnetObjectInfo(id);
      object->name = table->getAsString(i, cName, L"");
      object->description = table->getAsString(i, cDescription, L"");
      object->units = (cUnits != -1) ? table->getAsInt(i, cUnits) : -1;
      object->presentValue = table->getAsString(i, cValue, L"");
      objects->add(object);
   }
   delete table;
   return true;
}

/**
 * Read list of objects of BACnet device represented by given node (node's own device) or sensor (device behind
 * sensor's gateway node). Returns RCC_SUCCESS, RCC_INCOMPATIBLE_OPERATION if object does not represent BACnet
 * device, or RCC_COMM_FAILURE if device cannot be read (including when BACnet polling is disabled on the node or
 * gateway, or BACnet port is blocked by port stop list).
 */
uint32_t NXCORE_EXPORTABLE ReadBACnetDeviceObjects(NetObj& object, ObjectArray<BACnetObjectInfo> *objects)
{
   shared_ptr<NetObj> gateway;
   Node *node = nullptr;
   uint32_t instance = BACNET_WILDCARD_INSTANCE;
   if (object.getObjectClass() == OBJECT_NODE)
   {
      node = static_cast<Node*>(&object);
      if (node->isBACnetSupported())
         instance = node->getBACnetDeviceInstance();
   }
   else if (object.getObjectClass() == OBJECT_SENSOR)
   {
      gateway = FindObjectById(static_cast<Sensor&>(object).getGatewayNodeId(), OBJECT_NODE);
      node = static_cast<Node*>(gateway.get());
      instance = static_cast<Sensor&>(object).getBACnetDeviceInstance();
   }

   if ((node == nullptr) || (instance == BACNET_WILDCARD_INSTANCE))
      return RCC_INCOMPATIBLE_OPERATION;

   StringBuffer errorText;
   if (!node->readBACnetDeviceObjects(instance, objects, &errorText))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 5, L"Cannot read objects of BACnet device %u for %s [%u] (%s)", instance, object.getName(), object.getId(), errorText.cstr());
      return RCC_COMM_FAILURE;
   }
   return RCC_SUCCESS;
}

/**
 * Get DCI data type suggested for present value of BACnet object of given type
 */
int NXCORE_EXPORTABLE GetBACnetObjectDataType(uint32_t objectType)
{
   switch(objectType)
   {
      case BACNET_OBJECT_ANALOG_INPUT:
      case BACNET_OBJECT_ANALOG_OUTPUT:
      case BACNET_OBJECT_ANALOG_VALUE:
      case BACNET_OBJECT_LARGE_ANALOG_VALUE:
         return DCI_DT_FLOAT;
      case BACNET_OBJECT_BINARY_INPUT:
      case BACNET_OBJECT_BINARY_OUTPUT:
      case BACNET_OBJECT_BINARY_VALUE:
      case BACNET_OBJECT_MULTI_STATE_INPUT:
      case BACNET_OBJECT_MULTI_STATE_OUTPUT:
      case BACNET_OBJECT_MULTI_STATE_VALUE:
      case BACNET_OBJECT_ACCUMULATOR:
      case BACNET_OBJECT_POSITIVE_INTEGER_VALUE:
         return DCI_DT_UINT;
      case BACNET_OBJECT_INTEGER_VALUE:
         return DCI_DT_INT;
      default:
         return DCI_DT_STRING;
   }
}

/**
 * Read BACnet property given by reference (see BACnetParsePropertyReference) directly or through proxy.
 * Returns DCE_COMM_ERROR only if device or proxy did not respond.
 */
DataCollectionError Node::readBACnetProperty(const wchar_t *reference, wchar_t *buffer, size_t size, uint32_t *proxyNodeId, bool *proxyConnectionFailed)
{
   uint32_t proxyId = getEffectiveBACnetProxy();
   if (proxyNodeId != nullptr)
      *proxyNodeId = proxyId;
   if (proxyConnectionFailed != nullptr)
      *proxyConnectionFailed = false;

   if (isPortBlocked(m_bacnetPort, false))
      return DCE_COMM_ERROR;

   if (proxyId == 0)
   {
      BACnetAddress address(m_ipAddress, m_bacnetPort);
      BACnetValue *value;
      BACnetResult result = g_bacnetClient.readPropertyReference(address, m_bacnetDeviceInstance, reference, &value);
      if (!result.isSuccess())
      {
         nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 6, L"Node(%s)->readBACnetProperty(%s): request to %s failed (%s)", m_name, reference, address.toString().cstr(), result.toString().cstr());
         return (result.deviceResponded() || (result.status == BACnetStatus::INVALID_ARGUMENT)) ? DCE_NOT_SUPPORTED : DCE_COMM_ERROR;
      }
      DataCollectionError rc;
      if (value->isNull())
      {
         rc = DCE_NO_SUCH_INSTANCE;
      }
      else
      {
         wcslcpy(buffer, value->toString(), size);
         rc = DCE_SUCCESS;
      }
      delete value;
      return rc;
   }

   bool connectionFailed;
   shared_ptr<AgentConnectionEx> conn = acquireBACnetProxyConnection(proxyId, &connectionFailed);
   if (conn == nullptr)
   {
      if (proxyConnectionFailed != nullptr)
         *proxyConnectionFailed = connectionFailed;
      return DCE_COMM_ERROR;
   }

   wchar_t metric[MAX_PARAM_NAME];
   nx_swprintf(metric, MAX_PARAM_NAME, L"BACnet.Property(%s,%u,%u,\"%s\")", BACnetProxyTargetAddress(this, proxyId).cstr(), m_bacnetPort, m_bacnetDeviceInstance, reference);
   uint32_t rcc = conn->getParameter(metric, buffer, size);
   nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 7, L"Node(%s)->readBACnetProperty(%s): proxy request %s returned %u", m_name, reference, metric, rcc);
   switch(rcc)
   {
      case ERR_SUCCESS:
         return DCE_SUCCESS;
      case ERR_UNKNOWN_METRIC:
      case ERR_UNSUPPORTED_METRIC:
         return DCE_NOT_SUPPORTED;
      case ERR_NO_SUCH_INSTANCE:
         return DCE_NO_SUCH_INSTANCE;
      default:
         return DCE_COMM_ERROR;
   }
}

/**
 * Configuration poll: check for BACnet
 */
bool Node::confPollBACnet(StructArray<FirmwareInfo> *firmware)
{
   if (((m_capabilities & NC_IS_BACNET) && (m_state & NSF_BACNET_UNREACHABLE)) ||
       !m_ipAddress.isValidUnicast() || (m_flags & NF_DISABLE_BACNET))
   {
      sendPollerMsg(L"   BACnet polling is %s", (m_flags & NF_DISABLE_BACNET) ? L"disabled" : L"not possible");
      return false;
   }

   if (isPortBlocked(m_bacnetPort, false))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s [%u]): BACnet port %u blocked by port stop list", m_name, m_id, m_bacnetPort);
      sendPollerMsg(L"   BACnet port %u is blocked by port stop list", m_bacnetPort);
      return false;
   }

   sendPollerMsg(L"   Checking BACnet...");
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): checking BACnet", m_name);

   uint32_t instance;
   StringBuffer errorText;
   if (!identifyBACnetDevice(&instance, !(m_capabilities & NC_IS_BACNET), &errorText))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): device does not respond to BACnet requests (%s)", m_name, errorText.cstr());
      sendPollerMsg(L"   Device does not respond to BACnet requests (%s)", errorText.cstr());
      return false;
   }

   bool hasChanges = false;
   sendPollerMsg(L"   Device is BACnet capable (device instance %u)", instance);

   lockProperties();
   m_capabilities |= NC_IS_BACNET;
   if (m_state & NSF_BACNET_UNREACHABLE)
   {
      m_state &= ~NSF_BACNET_UNREACHABLE;
      PostSystemEvent(EVENT_BACNET_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, L"   BACnet connectivity restored");
   }
   if (m_bacnetDeviceInstance != instance)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): BACnet device instance changed from %u to %u", m_name, m_bacnetDeviceInstance, instance);
      m_bacnetDeviceInstance = instance;
      hasChanges = true;
   }
   unlockProperties();

   ExitFromUnreachableState();

   BACnetDeviceInfo info;
   errorText.clear();
   if (readBACnetDeviceInfo(instance, &info, &errorText))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): BACnet device information: vendor=\"%s\" model=\"%s\" firmware=\"%s\" software=\"%s\"",
         m_name, info.vendorName.cstr(), info.modelName.cstr(), info.firmwareRevision.cstr(), info.applicationSoftwareVersion.cstr());
      sendPollerMsg(L"   BACnet device information successfully retrieved");
      sendPollerMsg(L"      Name: %s", info.objectName.cstr());
      sendPollerMsg(L"      Vendor: %s", info.vendorName.cstr());
      sendPollerMsg(L"      Model: %s", info.modelName.cstr());
      sendPollerMsg(L"      Firmware revision: %s", info.firmwareRevision.cstr());
      sendPollerMsg(L"      Application software version: %s", info.applicationSoftwareVersion.cstr());

      // Hardware information from agent or SNMP is more detailed and is updated separately, so BACnet
      // identity is used only for devices without them to avoid values flapping between sources
      if (!(m_capabilities & (NC_IS_NATIVE_AGENT | NC_IS_SNMP)))
      {
         lockProperties();
         UpdatePropertyFromBACnet(&m_vendor, info.vendorName, &hasChanges);
         UpdatePropertyFromBACnet(&m_productName, info.modelName, &hasChanges);
         UpdatePropertyFromBACnet(&m_productVersion, info.applicationSoftwareVersion, &hasChanges);
         UpdatePropertyFromBACnet(&m_serialNumber, info.serialNumber, &hasChanges);
         unlockProperties();
      }

      if (firmware->isEmpty() && !info.firmwareRevision.isEmpty())
      {
         FirmwareInfo *fw = firmware->addPlaceholder();
         memset(fw, 0, sizeof(FirmwareInfo));
         fw->role = FirmwareRole::MAIN;
         fw->componentIndex = -1;
         wcslcpy(fw->version, info.firmwareRevision, 64);
         wcslcpy(fw->raw, info.firmwareRevision, 256);
      }

      // Device texts are configured by integrator and kept separately from node name and location
      if (!info.objectName.isEmpty())
         setCustomAttribute(L"bacnet.objectName", info.objectName);
      if (!info.location.isEmpty())
         setCustomAttribute(L"bacnet.location", info.location);
      if (!info.description.isEmpty())
         setCustomAttribute(L"bacnet.description", info.description);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): cannot read BACnet device information (%s)", m_name, errorText.cstr());
      sendPollerMsg(L"   Cannot read BACnet device information (%s)", errorText.cstr());
   }

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"ConfPoll(%s): check for BACnet completed", m_name);
   return hasChanges;
}

/**
 * Configuration poll: check for SNMP and read SNMP object ID. Returns SNMP transport (to be destroyed
 * by caller) if SNMP agent responds, nullptr otherwise. Sets modified to true if node properties were changed.
 */
SNMP_Transport *Node::confPollSnmp(bool *modified)
{
   if (((m_capabilities & NC_IS_SNMP) && (m_state & NSF_SNMP_UNREACHABLE) && !ConfigReadBoolean(_T("Objects.Nodes.ConfigurationPoll.AlwaysCheckSNMP"), true)) ||
       !m_ipAddress.isValidUnicast() || (m_flags & NF_DISABLE_SNMP))
   {
      sendPollerMsg(_T("   SNMP polling is %s"), (m_flags & NF_DISABLE_SNMP) ? _T("disabled") : _T("not possible"));
      return nullptr;
   }

   sendPollerMsg(_T("   Checking SNMP..."));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): calling SnmpCheckCommSettings()"), m_name);
   StringList oids;
   SharedString customOid = getCustomAttribute(_T("snmp.testoid"));
   if (!customOid.isEmpty())
      oids.add(customOid);
   oids.add(_T(".1.3.6.1.2.1.1.2.0"));
   oids.add(_T(".1.3.6.1.2.1.1.1.0"));
   AddDriverSpecificOids(&oids);

   // Check current SNMP settings first
   SNMP_Transport *pTransport = createSnmpTransportForPoller();
   if ((pTransport != nullptr) && !SnmpTestRequest(pTransport, oids, ConfigReadBoolean(_T("SNMP.Discovery.SeparateProbeRequests"), false)))
   {
      delete_and_null(pTransport);
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): node is not responding to SNMP using current settings"), m_name);
      if (m_flags & NF_SNMP_SETTINGS_LOCKED)
      {
         sendPollerMsg(_T("   Node is not responding to SNMP using current settings and SNMP settings are locked"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): SNMP settings are locked, skip SnmpCheckCommSettings()"), m_name);
         return nullptr;
      }
   }
   if (pTransport == nullptr)
   {
      SNMP_Version minVersion = SNMP_VersionFromInt(
         getCustomAttributeAsUInt32(L"SysConfig:SNMP.MinVersion", static_cast<uint32_t>(g_snmpMinVersion)));
      pTransport = SnmpCheckCommSettings(getEffectiveSnmpProxy(), (getEffectiveSnmpProxy() == m_id) ? InetAddress::LOOPBACK : m_ipAddress,
               &m_snmpVersion, m_snmpPort, &m_snmpSecurity, oids, m_zoneUIN, false, minVersion);
   }
   if (pTransport == nullptr)
   {
      sendPollerMsg(_T("   No response from SNMP agent"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): unable to create SNMP transport"), m_name);
      return nullptr;
   }

   lockProperties();
   m_snmpPort = pTransport->getPort();
   m_snmpSecurity = pTransport->getSecurityContext();
   if (m_snmpVersion == SNMP_VERSION_3)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): SNMPv3 authoritative engine ID: %s"), m_name, m_snmpSecurity.getAuthoritativeEngine().toString().cstr());
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): SNMPv3 context engine ID: %s"), m_name, m_snmpSecurity.getContextEngine().toString().cstr());
   }
   m_capabilities |= NC_IS_SNMP;
   if (m_state & NSF_SNMP_UNREACHABLE)
   {
      m_state &= ~NSF_SNMP_UNREACHABLE;
      PostSystemEvent(EVENT_SNMP_OK, m_id);
      sendPollerMsg(PollOutputLevel::INFO, _T("   Connectivity with SNMP agent restored"));
   }
   unlockProperties();
   sendPollerMsg(_T("   SNMP agent is active (version %s)"),
            (m_snmpVersion == SNMP_VERSION_3) ? _T("3") : ((m_snmpVersion == SNMP_VERSION_2C) ? _T("2c") : _T("1")));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): SNMP agent detected (version %s)"), m_name,
            (m_snmpVersion == SNMP_VERSION_3) ? _T("3") : ((m_snmpVersion == SNMP_VERSION_2C) ? _T("2c") : _T("1")));

   ExitFromUnreachableState();

   SNMP_ObjectId snmpObjectId({ 0, 0 }); // Set snmp object ID to 0.0 if it cannot be read
   SnmpGet(m_snmpVersion, pTransport, { 1, 3, 6, 1, 2, 1, 1, 2, 0 }, &snmpObjectId, 0, SG_OBJECT_ID_RESULT);
   lockProperties();
   if (!m_snmpObjectId.equals(snmpObjectId))
   {
      m_snmpObjectId = snmpObjectId;
      *modified = true;
   }
   unlockProperties();

   return pTransport;
}

/**
 * Configuration poll: select network device driver using transports confirmed during this poll (as
 * reported by given device context) and let selected driver analyze device. Driver selection is skipped
 * if transports required by current driver did not respond but are still in node's capabilities (device
 * is probably only temporarily unreachable), so binding is not changed because of short outage.
 */
bool Node::confPollDeviceDriver(NodeDeviceContext *deviceContext)
{
   uint32_t transports = deviceContext->getAvailableTransports();
   if (transports == 0)
      return false;

   if (!IsDriverUsable(m_driver, transports))
   {
      NodeDeviceContext capabilityContext(self());
      if (IsDriverUsable(m_driver, capabilityContext.getAvailableTransports()))
      {
         sendPollerMsg(_T("   Device does not respond via transports required by network device driver %s, driver check skipped"), m_driver->getName());
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): transports required by device driver %s did not respond (available 0x%04X), driver selection skipped"),
                  m_name, m_driver->getName(), transports);
         return false;
      }
   }

   // Candidates use separate device context, so SSH session that candidate may open is not reused by selected driver
   NetworkDeviceDriver *driver;
   {
      NodeDeviceContext selectionContext(self(), deviceContext->getSNMPTransport(), transports);
      driver = FindDriverForNode(this, &selectionContext);
   }
   bool usable = IsDriverUsable(driver, transports);
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): selected device driver %s%s"), m_name, driver->getName(), usable ? _T("") : _T(" (not usable with available transports)"));

   bool driverChanged = (driver != m_driver);
   if (driverChanged)
   {
      // Data created by previous driver is of driver-specific type and cannot be passed to new driver
      lockProperties();
      m_driver = driver;
      m_driverData.reset();
      unlockProperties();

      // Availability of SSH interactive channel was checked with SSH hints of previous driver
      if ((m_capabilities & NC_IS_SSH) && !(m_flags & NF_DISABLE_SSH))
      {
         SSHDriverHints hints;
         m_driver->getSSHDriverHints(&hints);
         bool available = checkSshInteractiveChannel(hints);
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SSH interactive channel %s with hints from driver %s"), m_name, available ? _T("available") : _T("not available"), m_driver->getName());
         lockProperties();
         if (available)
            m_capabilities |= NC_SSH_INTERACTIVE_CHANNEL;
         else
            m_capabilities &= ~NC_SSH_INTERACTIVE_CHANNEL;
         unlockProperties();
      }
   }

   if (!usable)
   {
      sendPollerMsg(_T("   No network device driver available for this device"));
      return driverChanged;
   }

   if (driverChanged)
      sendPollerMsg(_T("   New network device driver selected: %s"), m_driver->getName());
   else
      sendPollerMsg(_T("   Use previously selected network device driver %s"), m_driver->getName());

   // Allow driver to gather additional info
   DriverData *driverData = m_driverData.get();
   m_driver->analyzeDevice(deviceContext, m_snmpObjectId, this, &driverData);
   if (driverData != m_driverData.get())
   {
      lockProperties();
      m_driverData.reset(driverData);
      unlockProperties();
   }
   if (driverData != nullptr)
   {
      driverData->attachToNode(m_id, m_guid, m_name);
   }

   NDD_MODULE_LAYOUT layout;
   m_driver->getModuleLayout(deviceContext, this, m_driverData.get(), 1, &layout); // TODO module set to 1
   if (layout.numberingScheme == NDD_PN_UNKNOWN)
   {
      // Try to find port numbering information in database
      LookupDevicePortLayout(m_snmpObjectId, &layout);
   }
   m_portRowCount = layout.rows;
   m_portNumberingScheme = layout.numberingScheme;

   if (m_driver->hasMetrics())
   {
      ObjectArray<AgentParameterDefinition> *metrics = m_driver->getAvailableMetrics(deviceContext, this, m_driverData.get());
      if (metrics != nullptr)
      {
         sendPollerMsg(_T("   %d metrics provided by network device driver"), metrics->size());
         lockProperties();
         delete m_driverParameters;
         m_driverParameters = metrics;
         unlockProperties();
      }
   }

   return driverChanged;
}

/**
 * Configuration poll: collect system information and check capabilities available via SNMP.
 * Called after device driver selection.
 */
bool Node::confPollSnmpCapabilities(SNMP_Transport *pTransport, NodeDeviceContext *deviceContext)
{
   bool hasChanges = false;

   // Driver is not called if transports it requires did not respond during this poll;
   // capabilities and data reported by driver are kept in that case
   bool driverUsable = IsDriverUsable(m_driver, deviceContext->getAvailableTransports());
   if (!driverUsable)
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): device driver %s cannot be used with available transports, driver checks skipped"), m_name, m_driver->getName());

   sendPollerMsg(_T("   Collecting system information from SNMP agent..."));

   // Get sysName, sysContact, sysLocation
   if (querySnmpSysProperty(pTransport, _T(".1.3.6.1.2.1.1.5.0"), _T("name"), &m_sysName))
      hasChanges = true;
   if (querySnmpSysProperty(pTransport, _T(".1.3.6.1.2.1.1.4.0"), _T("contact"), &m_sysContact))
      hasChanges = true;
   if (querySnmpSysProperty(pTransport, _T(".1.3.6.1.2.1.1.6.0"), _T("location"), &m_sysLocation))
      hasChanges = true;

   // Check IP forwarding
   if (CheckSNMPIntegerValue(pTransport, { 1, 3, 6, 1, 2, 1, 4, 1, 0 }, 1))
   {
      lockProperties();
      m_capabilities |= NC_IS_ROUTER;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_ROUTER;
      unlockProperties();
   }

   checkSnmpGetBulk(pTransport);
   checkIfXTable(pTransport);
   checkBridgeMib(pTransport, deviceContext);

   // Check for ENTITY-MIB support
   // Some Cisco devices do not support entLastChangeTime but do support necessary tables
   // Such devices can be checked with GET NEXT on entPhysicalClass
   BYTE buffer[256];
   if ((SnmpGet(m_snmpVersion, pTransport, { 1, 3, 6, 1, 2, 1, 47, 1, 4, 1, 0 }, buffer, sizeof(buffer), SG_RAW_RESULT) == SNMP_ERR_SUCCESS) ||
       (SnmpGet(m_snmpVersion, pTransport, { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 5 }, buffer, sizeof(buffer), SG_GET_NEXT_REQUEST | SG_RAW_RESULT) == SNMP_ERR_SUCCESS))
   {
      lockProperties();
      m_capabilities |= NC_HAS_ENTITY_MIB;
      m_capabilities &= ~NC_EMULATED_ENTITY_MIB;
      unlockProperties();
   }
   else
   {
      bool emulationSupported = driverUsable ? m_driver->isEntityMibEmulationSupported(deviceContext, this, m_driverData.get()) : ((m_capabilities & NC_EMULATED_ENTITY_MIB) != 0);
      lockProperties();
      m_capabilities &= ~NC_HAS_ENTITY_MIB;
      if (emulationSupported)
         m_capabilities |= NC_EMULATED_ENTITY_MIB;
      else
         m_capabilities &= ~NC_EMULATED_ENTITY_MIB;
      unlockProperties();
   }

   shared_ptr<ComponentTree> components;
   if (m_capabilities & NC_HAS_ENTITY_MIB)
   {
      TCHAR debugInfo[256];
      _sntprintf(debugInfo, 256, _T("%s [%u]"), m_name, m_id);
      components = BuildComponentTree(pTransport, debugInfo);
   }
   else if ((m_capabilities & NC_EMULATED_ENTITY_MIB) && driverUsable)
   {
      components = m_driver->buildComponentTree(deviceContext, this, m_driverData.get());
   }
   shared_ptr<DeviceView> deviceView = driverUsable ? m_driver->buildDeviceView(deviceContext, this, m_driverData.get(), (components != nullptr) ? components->getRoot() : nullptr) : shared_ptr<DeviceView>();

   lockProperties();

   if (m_components != nullptr)
   {
      if (components == nullptr)
      {
         time_t expirationTime = static_cast<time_t>(ConfigReadULong(_T("Objects.Nodes.CapabilityExpirationTime"), 604800));
         if (m_components->getTimestamp() + expirationTime < time(nullptr))
         {
            m_components = components;
            setModified(MODIFY_COMPONENTS, false);
         }
      }
      else if (!components->equals(m_components.get()))
      {
         m_components = components;
         setModified(MODIFY_COMPONENTS, false);
      }
   }
   else if (components != nullptr)
   {
      m_components = components;
      setModified(MODIFY_COMPONENTS, false);
   }

   if (m_deviceView != nullptr)
   {
      if (deviceView == nullptr)
      {
         time_t expirationTime = static_cast<time_t>(ConfigReadULong(_T("Objects.Nodes.CapabilityExpirationTime"), 604800));
         if (m_deviceView->getTimestamp() + expirationTime < time(nullptr))
         {
            m_deviceView = deviceView;
            m_capabilities &= ~NC_DEVICE_VIEW;
         }
      }
      else
      {
         m_deviceView = deviceView;
      }
   }
   else if (deviceView != nullptr)
   {
      m_deviceView = deviceView;
      m_capabilities |= NC_DEVICE_VIEW;
   }

   unlockProperties();

   // Check for printer MIB support
   SNMP_Variable printerMibObject;
   if (SnmpGetVariable(pTransport, { 1, 3, 6, 1, 2, 1, 43 }, &printerMibObject, SG_GET_NEXT_REQUEST) == SNMP_ERR_SUCCESS)
   {
      lockProperties();
      m_capabilities |= NC_IS_PRINTER;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_PRINTER;
      unlockProperties();
   }

   // Check for CDP (Cisco Discovery Protocol) support
   if (CheckSNMPIntegerValue(pTransport, _T(".1.3.6.1.4.1.9.9.23.1.3.1.0"), 1))
   {
      lockProperties();
      m_capabilities |= NC_IS_CDP;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_CDP;
      unlockProperties();
   }

   // Check for NDP (Nortel Discovery Protocol) support
   if (CheckSNMPIntegerValue(pTransport, _T(".1.3.6.1.4.1.45.1.6.13.1.2.0"), 1))
   {
      lockProperties();
      m_capabilities |= NC_IS_NDP;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_NDP;
      unlockProperties();
   }

   // Check for LLDP (Link Layer Discovery Protocol) support
   // MikroTik devices are known to not return lldpLocChassisId and lldpLocChassisIdSubtype so we
   // use lldpLocSysCapEnabled as fallback check
   bool lldpMIB = (SnmpGet(m_snmpVersion, pTransport, { 1, 0, 8802, 1, 1, 2, 1, 3, 2, 0 }, buffer, sizeof(buffer), 0) == SNMP_ERR_SUCCESS) ||
                  (SnmpGet(m_snmpVersion, pTransport, { 1, 0, 8802, 1, 1, 2, 1, 3, 6, 0 }, buffer, sizeof(buffer), 0) == SNMP_ERR_SUCCESS);
   bool lldpV2MIB = (SnmpGet(m_snmpVersion, pTransport, { 1, 3, 111, 2, 802, 1, 1, 13, 1, 3, 2, 0 }, buffer, sizeof(buffer), 0) == SNMP_ERR_SUCCESS);
   if (lldpMIB || lldpV2MIB)
   {
      lockProperties();
      m_capabilities |= NC_IS_LLDP;
      if (lldpV2MIB)
         m_capabilities |= NC_LLDP_V2_MIB;
      else
         m_capabilities &= ~NC_LLDP_V2_MIB;
      unlockProperties();

      uint32_t type;
      BYTE data[MAX_LLDP_ID_LEN];
      uint32_t dataLen;
      if ((SnmpGetEx(pTransport, LLDP_OID(_T("1.3.1.0"), lldpV2MIB), nullptr, 0, &type, sizeof(uint32_t), 0, nullptr) == SNMP_ERR_SUCCESS) &&
          (SnmpGetEx(pTransport, LLDP_OID(_T("1.3.2.0"), lldpV2MIB), nullptr, 0, data, MAX_LLDP_ID_LEN, SG_RAW_RESULT, &dataLen) == SNMP_ERR_SUCCESS))
      {
         String lldpId = BuildLldpId(type, data, dataLen);
         lockProperties();
         if ((m_lldpNodeId == nullptr) || _tcscmp(m_lldpNodeId, lldpId))
         {
            MemFree(m_lldpNodeId);
            m_lldpNodeId = MemCopyString(lldpId);
            hasChanges = true;
            sendPollerMsg(_T("   LLDP node ID changed to %s"), m_lldpNodeId);
         }
         unlockProperties();
      }

      ObjectArray<LLDP_LOCAL_PORT_INFO> *lldpPorts = GetLLDPLocalPortInfo(*this, pTransport);
      lockProperties();
      delete m_lldpLocalPortInfo;
      m_lldpLocalPortInfo = lldpPorts;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~(NC_IS_LLDP | NC_LLDP_V2_MIB);
      unlockProperties();
   }

   // Check for 802.1x support
   if (driverUsable)
   {
      bool supported = m_driver->is8021xSupported(deviceContext, this, m_driverData.get());
      lockProperties();
      if (supported)
         m_capabilities |= NC_IS_8021X;
      else
         m_capabilities &= ~NC_IS_8021X;
      unlockProperties();
   }

   checkOSPFSupport(pTransport);

   // Get VRRP information
   VrrpInfo *vrrpInfo = GetVRRPInfo(this);
   if (vrrpInfo != nullptr)
   {
      lockProperties();
      m_capabilities |= NC_IS_VRRP;
      m_vrrpInfo = shared_ptr<VrrpInfo>(vrrpInfo);
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_VRRP;
      unlockProperties();
   }

   // Get wireless controller data
   if (!driverUsable)
   {
      // Keep wireless capabilities reported by driver
   }
   else if (m_driver->isWirelessController(deviceContext, this, m_driverData.get()))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): node is a wireless controller"), m_name);
      sendPollerMsg(_T("   This device is a wireless controller"));
      lockProperties();
      m_capabilities |= NC_IS_WIFI_CONTROLLER;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_WIFI_CONTROLLER;
      unlockProperties();
   }

   // Get wireless access point data
   if (!driverUsable)
   {
      // Keep wireless capabilities reported by driver
   }
   else if (m_driver->isWirelessAccessPoint(deviceContext, this, m_driverData.get()))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): node is a wireless access point"), m_name);
      sendPollerMsg(_T("   This device is a wireless access point"));
      sendPollerMsg(_T("   Reading radio interface information"));
      lockProperties();
      m_capabilities |= NC_IS_WIFI_AP;
      unlockProperties();

      StructArray<RadioInterfaceInfo> *radioInterfaces = m_driver->getRadioInterfaces(deviceContext, this, m_driverData.get());
      if (radioInterfaces != nullptr)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   %d radio interfaces found"), radioInterfaces->size());
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): got information about %d radio interfaces"), m_name, radioInterfaces->size());
         lockProperties();
         if (!CompareRadioInterfaceLists(radioInterfaces, m_radioInterfaces))
         {
            delete m_radioInterfaces;
            m_radioInterfaces = radioInterfaces;
            setModified(MODIFY_RADIO_INTERFACES, false);
         }
         else
         {
            delete radioInterfaces;
         }
         unlockProperties();
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ConfPoll(%s): failed to read radio interface information"), m_name);
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Failed to read radio interface information"));
      }
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_IS_WIFI_AP;
      unlockProperties();
   }

   return hasChanges;
}

/**
 * Check if this node is reachable via SSH
 */
bool Node::checkSshConnection()
{
   SharedString sshLogin = getSshLogin(); // Use getter instead of direct access because we need proper lock
   if (sshLogin.isNull() || sshLogin.isEmpty())
      return false;
   return SSHCheckConnection(getEffectiveSshProxy(), m_ipAddress, m_sshPort, sshLogin, getSshPassword(), m_sshKeyId);
}

/**
 * Check if this node is reachable via NETCONF
 */
bool Node::checkNetconfConnection()
{
   if (isPortBlocked(m_netconfPort, true))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Node::checkNetconfConnection(%s [%u]): NETCONF port %u blocked by port stop list"), m_name, m_id, m_netconfPort);
      return false;
   }
   SharedString sshLogin = getSshLogin(); // Use getter instead of direct access because we need proper lock
   if (sshLogin.isNull() || sshLogin.isEmpty())
      return false;
   return NetconfCheckConnection(getEffectiveNetconfProxy(), m_ipAddress, m_netconfPort, sshLogin, getSshPassword(), m_sshKeyId, nullptr);
}

/**
 * Configuration poll: check for NETCONF support (uses SSH credentials)
 */
bool Node::confPollNetconf(uint32_t *transports)
{
   if ((m_flags & (NF_DISABLE_SSH | NF_DISABLE_NETCONF)) || !m_ipAddress.isValidUnicast())
      return false;

   if (isPortBlocked(m_netconfPort, true))
   {
      sendPollerMsg(_T("   NETCONF check skipped (port blocked by port stop list)"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): NETCONF check skipped (port %u blocked by port stop list)"), m_name, m_netconfPort);
      return false;
   }

   sendPollerMsg(_T("   Checking NETCONF connectivity..."));

   bool modified = false;

   SharedString sshLogin = getSshLogin(); // Use getter instead of direct access because we need proper lock
   if (sshLogin.isNull() || sshLogin.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): NETCONF check skipped (no SSH credentials)"), m_name);
      return false;
   }

   StringList capabilities;
   if (NetconfCheckConnection(getEffectiveNetconfProxy(), m_ipAddress, m_netconfPort, sshLogin, getSshPassword(), m_sshKeyId, &capabilities))
   {
      sendPollerMsg(PollOutputLevel::INFO, _T("   NETCONF connection is available"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): NETCONF connected (%d capabilities)"), m_name, capabilities.size());

      lockProperties();
      if (!(m_capabilities & NC_IS_NETCONF))
      {
         m_capabilities |= NC_IS_NETCONF;
         modified = true;
      }
      m_netconfCapabilities = std::move(capabilities);
      unlockProperties();

      *transports |= NDD_TRANSPORT_NETCONF;
      ExitFromUnreachableState();
   }
   else
   {
      sendPollerMsg(_T("   Cannot connect to NETCONF"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): NETCONF unreachable"), m_name);
   }

   return modified;
}

/**
 * Check if SSH interactive channel can be used with prompt patterns and terminal type from given SSH driver hints
 */
bool Node::checkSshInteractiveChannel(const SSHDriverHints& hints)
{
   SharedString sshLogin = getSshLogin(); // Use getter instead of direct access because we need proper lock
   bool available = SSHCheckInteractiveChannel(getEffectiveSshProxy(), m_ipAddress, m_sshPort,
         sshLogin, getSshPassword(), m_sshKeyId, hints.promptPattern, hints.terminalType);
   if (!available && (hints.enabledPromptPattern != nullptr))
   {
      // Retry with enabled prompt pattern
      available = SSHCheckInteractiveChannel(getEffectiveSshProxy(), m_ipAddress, m_sshPort,
            sshLogin, getSshPassword(), m_sshKeyId, hints.enabledPromptPattern, hints.terminalType);
   }
   return available;
}

/**
 * Configuration poll: check for SSH
 */
bool Node::confPollSsh(uint32_t *transports)
{
   if ((m_flags & NF_DISABLE_SSH) || !m_ipAddress.isValidUnicast())
      return false;

   sendPollerMsg(_T("   Checking SSH connectivity..."));

   bool modified = false;
   bool success = false;

   SharedString sshLogin = getSshLogin(); // Use getter instead of direct access because we need proper lock
   if (!sshLogin.isNull() && !sshLogin.isEmpty())
   {
      success = SSHCheckConnection(getEffectiveSshProxy(), m_ipAddress, m_sshPort, sshLogin, getSshPassword(), m_sshKeyId);
   }

   if (!success)
   {
      SSHCredentials credentials;
      uint16_t port;
      if (SSHCheckCommSettings(getEffectiveSshProxy(), m_ipAddress, m_zoneUIN, &credentials, &port))
      {
         lockProperties();
         m_sshPort = port;
         m_sshLogin = credentials.login;
         m_sshPassword = credentials.password;
         m_sshKeyId = credentials.keyId;
         unlockProperties();
         sshLogin = getSshLogin();
         modified = true;
         success = true;
      }
   }

   // Process result
   if (success)
   {
      sendPollerMsg(PollOutputLevel::INFO, _T("   SSH connection is available"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): SSH connected"), m_name);

      // Check for command channel and interactive shell support
      SSHDriverHints hints;
      if (m_driver != nullptr)
      {
         m_driver->getSSHDriverHints(&hints);
      }

      // Check command channel using driver hints or defaults
      sendPollerMsg(_T("   Checking SSH command channel..."));
      bool commandChannelAvailable = SSHCheckCommandChannel(getEffectiveSshProxy(), m_ipAddress, m_sshPort,
            sshLogin, getSshPassword(), m_sshKeyId, hints.testCommand, hints.testCommandPattern);
      if (commandChannelAvailable)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   SSH command channel is available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): SSH command channel available"), m_name);
      }
      else
      {
         sendPollerMsg(_T("   SSH command channel is not available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SSH command channel not available"), m_name);
      }

      // Check interactive shell channel using driver hints or defaults
      sendPollerMsg(_T("   Checking SSH interactive channel..."));
      bool shellChannelAvailable = checkSshInteractiveChannel(hints);
      if (shellChannelAvailable)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   SSH interactive channel is available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): SSH interactive channel available"), m_name);
      }
      else
      {
         sendPollerMsg(_T("   SSH interactive channel is not available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SSH interactive channel not available"), m_name);
      }

      lockProperties();

      if (!(m_capabilities & NC_IS_SSH))
      {
         m_capabilities |= NC_IS_SSH;
         modified = true;
      }

      // Update command channel capability
      if (commandChannelAvailable)
      {
         if (!(m_capabilities & NC_SSH_COMMAND_CHANNEL))
         {
            m_capabilities |= NC_SSH_COMMAND_CHANNEL;
            modified = true;
         }
      }
      else
      {
         if (m_capabilities & NC_SSH_COMMAND_CHANNEL)
         {
            m_capabilities &= ~NC_SSH_COMMAND_CHANNEL;
            modified = true;
         }
      }

      // Update shell channel capability
      if (shellChannelAvailable)
      {
         if (!(m_capabilities & NC_SSH_INTERACTIVE_CHANNEL))
         {
            m_capabilities |= NC_SSH_INTERACTIVE_CHANNEL;
            modified = true;
         }
      }
      else
      {
         if (m_capabilities & NC_SSH_INTERACTIVE_CHANNEL)
         {
            m_capabilities &= ~NC_SSH_INTERACTIVE_CHANNEL;
            modified = true;
         }
      }

      unlockProperties();

      if (commandChannelAvailable)
         *transports |= NDD_TRANSPORT_SSH_COMMAND;
      if (shellChannelAvailable)
         *transports |= NDD_TRANSPORT_SSH_INTERACTIVE;

      ExitFromUnreachableState();

      if (confPollSmclp())
         modified = true;
   }
   else
   {
      sendPollerMsg(_T("   Cannot connect to SSH"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SSH unreachable"), m_name);
   }

   return modified;
}

/**
 * SM-CLP configuraiton poll
 */
bool Node::confPollSmclp()
{
   bool modified = false;

   StringBuffer output;
   bool success = getDataFromSmclp(L"version", &output);
   if (success)
   {
      success = output.contains(L"status=0");
   }

   if(success)
   {
      sendPollerMsg(PollOutputLevel::INFO, _T("   SM-CLP protocol is supported"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): SM-CLP protocol is supported"), m_name);
      if (!(m_capabilities & NC_IS_SMCLP))
      {
         m_capabilities |= NC_IS_SMCLP;
         modified = true;
      }
   }
   else
   {
      sendPollerMsg(_T("   SM-CLP protocol is not supported"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): SM-CLP protocol is not supported"), m_name);
   }

   if (success && !(m_flags & NF_DISABLE_SMCLP_PROPERTIES))
   {
      sendPollerMsg(_T("   Reading list of available SM-CLP targets and properties..."));
      StringList *metrics = getAvailableMetricFromSmclp();
      lockProperties();
      delete m_smclpMetrics;
      m_smclpMetrics = metrics;
      if (m_smclpMetrics != nullptr)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   %d SM-CLP metrics read"), m_smclpMetrics->size());
      }
      else
      {
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Unable to get SM-CLP metric list"));
      }
      unlockProperties();
   }

   return modified;
}

/**
 * Configuration poll: check for VNC
 */
bool Node::confPollVnc()
{
   if (m_flags & NF_DISABLE_VNC)
      return false;

   bool modified = false;

   // Check if VNC is reachable from proxy
   if (m_ipAddress.isValidUnicast())
   {
      sendPollerMsg(_T("   Checking direct VNC connectivity..."));

      bool success = VNCCheckConnection(getEffectiveVncProxy(), m_ipAddress, m_vncPort);
      if (!success)
      {
         uint16_t port;
         if (VNCCheckCommSettings(getEffectiveVncProxy(), m_ipAddress, m_zoneUIN, &port))
         {
            lockProperties();
            m_vncPort = port;
            unlockProperties();
            modified = true;
         }
      }

      if (success)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   Direct VNC connection is available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): VNC connected (direct connection)"), m_name);
         lockProperties();
         if (!(m_capabilities & NC_IS_VNC))
         {
            m_capabilities |= NC_IS_VNC;
            modified = true;
         }
         unlockProperties();

         ExitFromUnreachableState();
      }
      else
      {
         sendPollerMsg(_T("   Cannot connect to VNC"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): VNC unreachable directly"), m_name);
      }
   }

   // Check if VNC is reachable from local agent
   if (isNativeAgent())
   {
      sendPollerMsg(_T("   Checking VNC connectivity via local agent..."));

      bool success = VNCCheckConnection(this, InetAddress::LOOPBACK, m_vncPort);
      if (!success)
      {
         uint16_t port;
         if (VNCCheckCommSettings(m_id, InetAddress::LOOPBACK, m_zoneUIN, &port))
         {
            lockProperties();
            m_vncPort = port;
            unlockProperties();
            modified = true;
         }
      }

      if (success)
      {
         sendPollerMsg(PollOutputLevel::INFO, _T("   VNC connection via local agent is available"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("ConfPoll(%s): VNC connected (via local agent)"), m_name);
         lockProperties();
         if (!(m_capabilities & NC_IS_LOCAL_VNC))
         {
            m_capabilities |= NC_IS_LOCAL_VNC;
            modified = true;
         }
         unlockProperties();

         ExitFromUnreachableState();
      }
      else
      {
         sendPollerMsg(_T("   Cannot connect to VNC"));
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ConfPoll(%s): VNC unreachable via local agent"), m_name);
      }
   }

   return modified;
}

/**
 * Query SNMP sys property (sysName, sysLocation, etc.)
 */
bool Node::querySnmpSysProperty(SNMP_Transport *snmp, const TCHAR *oid, const TCHAR *propName, TCHAR **value)
{
   TCHAR buffer[256];
   bool hasChanges = false;

   if (SnmpGet(m_snmpVersion, snmp, oid, nullptr, 0, buffer, sizeof(buffer), SG_STRING_RESULT) == SNMP_ERR_SUCCESS)
   {
      lockProperties();
      if ((*value == nullptr) || _tcscmp(*value, buffer))
      {
         MemFree(*value);
         *value = MemCopyString(buffer);
         hasChanges = true;
         sendPollerMsg(_T("   System %s changed to %s"), propName, *value);
      }
      unlockProperties();
   }
   return hasChanges;
}

/**
 * Configuration poll: check for BRIDGE MIB
 */
void Node::checkBridgeMib(SNMP_Transport *snmp, NodeDeviceContext *deviceContext)
{
   MacAddress baseBridgeAddress;
   if (IsBridgeMibSupported(snmp, &baseBridgeAddress))
   {
      // Devices running MC-LAG / V-STP use an additional bridge ID in STP that is shared by both members
      // of the pair (normally the bridge MAC of one of them). Read it via driver so STP topology can
      // recognize the node's own designated ports and avoid false inter-switch links toward the MC-LAG peer.
      // Previous value is kept if driver cannot be used with transports available during this poll.
      bool driverUsable = IsDriverUsable(m_driver, deviceContext->getAvailableTransports());
      MacAddress stpBridgeId = driverUsable ? m_driver->getStpBridgeId(deviceContext, this, m_driverData.get()) : MacAddress();

      lockProperties();
      m_capabilities |= NC_IS_BRIDGE;
      m_baseBridgeAddress = baseBridgeAddress;
      if (driverUsable)
         m_stpBridgeId = stpBridgeId;
      unlockProperties();

      // Check for Spanning Tree (IEEE 802.1d) MIB support
      uint32_t stpVersion;
      if (SnmpGet(m_snmpVersion, snmp, { 1, 3, 6, 1, 2, 1, 17, 2, 1, 0 }, &stpVersion, sizeof(uint32_t), 0) == SNMP_ERR_SUCCESS)
      {
         // Cisco Nexus devices may return 1 (unknown) instead of 3 (ieee8021d)
         lockProperties();
         if ((stpVersion == 3) || (stpVersion == 1))
            m_capabilities |= NC_IS_STP;
         else
            m_capabilities &= ~NC_IS_STP;
         unlockProperties();
      }
      else
      {
         lockProperties();
         m_capabilities &= ~NC_IS_STP;
         unlockProperties();
      }
   }
   else
   {
      lockProperties();
      m_capabilities &= ~(NC_IS_BRIDGE | NC_IS_STP);
      unlockProperties();
   }
}

/**
 * Configuration poll: check for ifXTable
 */
void Node::checkIfXTable(SNMP_Transport *snmp)
{
   SNMP_Variable ifName;
   if (SnmpGetVariable(snmp, { 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 1 }, &ifName, SG_GET_NEXT_REQUEST) == SNMP_ERR_SUCCESS)
   {
      lockProperties();
      m_capabilities |= NC_HAS_IFXTABLE;
      unlockProperties();
   }
   else
   {
      lockProperties();
      m_capabilities &= ~NC_HAS_IFXTABLE;
      unlockProperties();
   }
}

/**
 * Read switch forwarding database from device using given driver. Returns nullptr on failure.
 */
shared_ptr<ForwardingDatabase> Node::readSwitchForwardingDatabase(NetworkDeviceDriver *driver, DeviceContext *context, DriverData *driverData)
{
   StructArray<ForwardingDatabaseEntry> *fdbEntries = driver->getForwardingDatabase(context, this, driverData);
   if (fdbEntries == nullptr)
      return shared_ptr<ForwardingDatabase>();

   // Driver leaves VLAN ID at 0 for entries where it knows only filtering database ID
   bool vlanResolutionNeeded = false;
   for(int i = 0; i < fdbEntries->size(); i++)
   {
      if (fdbEntries->get(i)->vlanId == 0)
      {
         vlanResolutionNeeded = true;
         break;
      }
   }
   if (vlanResolutionNeeded)
   {
      StructArray<VlanFdbId> *vlanFdbIds = driver->getVlanFdbIds(context, this, driverData);
      nxlog_debug_tag(DEBUG_TAG_TOPO_FDB, 5, L"Node::readSwitchForwardingDatabase(%s [%u]): VLAN to filtering database mapping has %d entries",
         m_name, m_id, (vlanFdbIds != nullptr) ? vlanFdbIds->size() : 0);
      shared_ptr<VlanList> vlans = getVlans();
      ResolveFdbVlans(fdbEntries, vlanFdbIds, vlans.get());
      delete vlanFdbIds;
   }

   StructArray<BridgePort> *bridgePorts = nullptr;
   if (!driver->isFdbUsingIfIndex(this, driverData))
      bridgePorts = driver->getBridgePorts(context, this, driverData);
   shared_ptr<ForwardingDatabase> fdb = make_shared<ForwardingDatabase>(m_id, *fdbEntries, bridgePorts);
   delete bridgePorts;
   delete fdbEntries;
   return fdb;
}

/**
 * Get switch forwarding database. If it was not collected by topology poll yet, it is read from device
 * and cached until next topology poll.
 */
shared_ptr<ForwardingDatabase> Node::getSwitchForwardingDatabase()
{
   shared_ptr<ForwardingDatabase> fdb = getCachedSwitchForwardingDatabase();
   if ((fdb != nullptr) || !isBridge())
      return fdb;

   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return fdb;

   fdb = readSwitchForwardingDatabase(driver.first, &context, driver.second.get());
   if (fdb == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"Failed to read switch forwarding database from node %s [%u] on demand", m_name, m_id);
      return fdb;
   }
   nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"Switch forwarding database read from node %s [%u] on demand", m_name, m_id);

   // Topology poll could complete while database was being read
   LockGuard lockGuard(m_topologyMutex);
   if (m_fdb == nullptr)
      m_fdb = fdb;
   return m_fdb;
}

/**
 * Check if SNMP agent supports GETBULK requests. Updates node capabilities and enables or disables
 * use of GETBULK on given transport, so the rest of current poll already works according to check result.
 */
void Node::checkSnmpGetBulk(SNMP_Transport *snmp)
{
   bool supported = false;
   if (snmp->getSnmpVersion() != SNMP_VERSION_1)
   {
      // Request same number of repetitions as MIB walk does, starting from MIB-II root where any agent has enough
      // objects to fill the response, so that agents and network paths unable to pass large responses fail the check.
      // Number of repetitions is halved up to two times if agent reports that response is too big.
      uint32_t repetitions = snmp->getBulkRepetitions();
      for(int pass = 0; pass < 3; pass++)
      {
         SNMP_PDU request(SNMP_GET_BULK_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
         request.setBulkParameters(0, repetitions);
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1 }));
         SNMP_PDU *response = nullptr;
         uint32_t rc = snmp->doRequest(&request, &response);
         if (rc != SNMP_ERR_SUCCESS)
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"ConfPoll(%s): SNMP GETBULK request with %u repetitions failed (%s)", m_name, repetitions, SnmpGetErrorText(rc));
            break;
         }

         uint32_t errorCode = response->getErrorCode();
         supported = (errorCode == SNMP_PDU_ERR_SUCCESS) && (response->getNumVariables() > 1);
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"ConfPoll(%s): response to SNMP GETBULK request with %u repetitions has error code %u and %d variables",
            m_name, repetitions, errorCode, static_cast<int>(response->getNumVariables()));
         delete response;

         if ((errorCode != SNMP_PDU_ERR_TOO_BIG) || (repetitions < 4))
            break;
         repetitions /= 2;
      }
      if (supported)
         snmp->setBulkRepetitions(repetitions);
   }

   sendPollerMsg(L"   SNMP GETBULK requests are %s", supported ? L"supported" : L"not supported");
   snmp->setBulkRequestsEnabled(supported);

   lockProperties();
   if (supported)
      m_capabilities |= NC_SNMP_GETBULK;
   else
      m_capabilities &= ~NC_SNMP_GETBULK;
   unlockProperties();
}

/**
 * Execute interface update hook
 */
void Node::executeInterfaceUpdateHook(Interface *iface)
{
   NXSL_VM *vm = CreateServerScriptVM(_T("Hook::UpdateInterface"), self());
   if (vm == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 7, _T("Node::executeInterfaceUpdateHook(%s [%u]): hook script \"Hook::UpdateInterface\" not found"), m_name, m_id);
      return;
   }

   vm->setUserData(this);
   vm->setGlobalVariable("$interface", iface->createNXSLObject(vm));
   NXSL_Value *argv = iface->createNXSLObject(vm);
   if (!vm->run(1, &argv))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Node::executeInterfaceUpdateHook(%s [%u]): hook script execution error: %s"), m_name, m_id, vm->getErrorText());
      ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, vm->getErrorText(), _T("Hook::UpdateInterface"));
   }
   delete vm;
}

/**
 * Update interface physical port flag and location from ENTITY MIB component tree
 */
void Node::updateInterfacesFromEntityMib(const Component *component)
{
   if (component == nullptr)
      return;

   if ((component->getClass() == COMPONENT_CLASS_PORT) && (component->getIfIndex() != 0))
   {
      shared_ptr<Interface> iface = findInterfaceByIndex(component->getIfIndex());
      if (iface != nullptr)
      {
         bool updated = false;

         // Mark as physical port if not already set
         if (!iface->isPhysicalPort())
         {
            iface->setPhysicalPortFlag(true);
            updated = true;
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5,
               _T("Node::updateInterfacesFromEntityMib(%s [%u]): interface %s marked as physical port"),
               m_name, m_id, iface->getName());
         }

         // Set physical location if not already set by driver. ENTITY MIB cannot provide lane number, so interfaces
         // of a split port could get identical locations - only first one is accepted.
         if (!iface->getPhysicalLocation().valid)
         {
            InterfacePhysicalLocation loc = InterfacePhysicalLocationFromEntityMib(component);
            if (loc.valid && (findInterfaceByLocation(loc) == nullptr))
            {
               iface->setPhysicalLocation(loc);
               updated = true;
               wchar_t buffer[64];
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5,
                  L"Node::updateInterfacesFromEntityMib(%s [%u]): interface %s location set to %s",
                  m_name, m_id, iface->getName(), loc.toString(buffer, 64));
            }
         }

         if (updated)
            executeInterfaceUpdateHook(iface.get());
      }
   }

   for (int i = 0; i < component->getChildren().size(); i++)
      updateInterfacesFromEntityMib(component->getChildren().get(i));
}

/**
 * Delete duplicate interfaces
 * (find and delete multiple interfaces with same ifIndex value created by version prior to 2.0-M3)
 */
bool Node::deleteDuplicateInterfaces()
{
   ObjectArray<Interface> deleteList;

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() != OBJECT_INTERFACE) || static_cast<Interface*>(curr)->isManuallyCreated())
         continue;

      Interface *iface = static_cast<Interface*>(curr);
      for(int j = i + 1; j < getChildList().size(); j++)
      {
         NetObj *next = getChildList().get(j);
         if ((next->getObjectClass() != OBJECT_INTERFACE) ||
             static_cast<Interface*>(next)->isManuallyCreated() ||
             deleteList.contains(static_cast<Interface*>(next)))
            continue;

         if (iface->getIfIndex() == static_cast<Interface*>(next)->getIfIndex())
         {
            deleteList.add(static_cast<Interface*>(next));
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::deleteDuplicateInterfaces(%s [%d]): found duplicate interface %s [%d], original %s [%d], ifIndex=%d"),
               m_name, m_id, next->getName(), next->getId(), iface->getName(), iface->getId(), iface->getIfIndex());
         }
      }
   }
   unlockChildList();

   for(int i = 0; i < deleteList.size(); i++)
   {
      Interface *iface = deleteList.get(i);
      sendPollerMsg(PollOutputLevel::WARNING, L"   Duplicate interface \"%s\" deleted", iface->getName());
      deleteInterface(iface);
   }

   return deleteList.size() > 0;
}

/**
 * Update interface configuration
 */
bool Node::updateInterfaceConfiguration()
{
   sendPollerMsg(L"Checking interface configuration...");

   bool hasChanges = deleteDuplicateInterfaces();

   InterfaceList *ifList = getInterfaceList();
   if ((ifList != nullptr) && (ifList->size() > 0))
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::updateInterfaceConfiguration(%s [%u]): got %d interfaces"), m_name, m_id, ifList->size());

      // Find non-existing interfaces
      readLockChildList();
      ObjectArray<Interface> deleteList(getChildList().size());
      for(int i = 0; i < getChildList().size(); i++)
      {
         if (getChildList().get(i)->getObjectClass() == OBJECT_INTERFACE)
         {
            auto iface = static_cast<Interface*>(getChildList().get(i));
            if (iface->isPseudoInterface())
            {
               // always delete fake interfaces if we got actual interface list
               deleteList.add(iface);
               continue;
            }

            if (!iface->isManuallyCreated())
            {
               int j;
               for(j = 0; j < ifList->size(); j++)
               {
                  if (ifList->get(j)->index == iface->getIfIndex())
                     break;
               }

               if (j == ifList->size())
               {
                  // No such interface in current configuration, add it to delete list
                  deleteList.add(iface);
               }
            }
         }
      }
      unlockChildList();

      // Delete non-existent interfaces
      if (deleteList.size() > 0)
      {
         for(int j = 0; j < deleteList.size(); j++)
            deleteObsoleteInterface(deleteList.get(j));
         hasChanges = true;
      }

      int useAliases = ConfigReadInt(_T("Objects.Interfaces.UseAliases"), 0);

      // Add new interfaces and check configuration of existing
      for(int j = 0; j < ifList->size(); j++)
      {
         InterfaceInfo *ifInfo = ifList->get(j);
         bool interfaceUpdated = false;

         TCHAR ifObjectName[MAX_OBJECT_NAME];
         BuildInterfaceObjectName(ifObjectName, *ifInfo, useAliases);

         // Child list should not be locked while interface is checked: name expansion can run a script that accesses this list
         shared_ptr<Interface> pInterface = findInterfaceByIndex(ifInfo->index);
         if (pInterface != nullptr)
         {
            // Existing interface, check configuration
            if (memcmp(ifInfo->macAddr, "\x00\x00\x00\x00\x00\x00", MAC_ADDR_LENGTH) &&
                !pInterface->getMacAddress().equals(ifInfo->macAddr, MAC_ADDR_LENGTH))
            {
               wchar_t macAddrTextOld[64], macAddrTextNew[64];
               pInterface->getMacAddress().toString(macAddrTextOld);
               MACToStr(ifInfo->macAddr, macAddrTextNew);
               EventBuilder(EVENT_MAC_ADDR_CHANGED, m_id)
                  .param(L"interfaceObjectId", pInterface->getId(), EventBuilder::OBJECT_ID_FORMAT)
                  .param(L"interfaceIndex", pInterface->getIfIndex())
                  .param(L"interfaceName", pInterface->getName())
                  .param(L"oldMacAddress", macAddrTextOld)
                  .param(L"newMacAddress", macAddrTextNew)
                  .post();

               pInterface->setMacAddress(MacAddress(ifInfo->macAddr, MAC_ADDR_LENGTH), true);
               interfaceUpdated = true;
            }
            wchar_t expandedName[MAX_OBJECT_NAME];
            pInterface->expandName(ifObjectName, expandedName);
            if (_tcscmp(expandedName, pInterface->getName()))
            {
               pInterface->setName(expandedName);
               interfaceUpdated = true;
            }
            if (_tcscmp(ifInfo->name, pInterface->getIfName()))
            {
               pInterface->setIfName(ifInfo->name);
               interfaceUpdated = true;
            }
            if (_tcscmp(ifInfo->description, pInterface->getDescription()))
            {
               pInterface->setDescription(ifInfo->description);
               interfaceUpdated = true;
            }
            if (_tcscmp(ifInfo->alias, pInterface->getIfAlias()))
            {
               if (pInterface->getAlias().isEmpty() || !_tcscmp(pInterface->getIfAlias(), pInterface->getAlias()))
                  pInterface->setAlias(ifInfo->alias);
               pInterface->setIfAlias(ifInfo->alias);
               interfaceUpdated = true;
            }
            if (ifInfo->bridgePort != pInterface->getBridgePortNumber())
            {
               pInterface->setBridgePortNumber(ifInfo->bridgePort);
               interfaceUpdated = true;
            }
            if (!ifInfo->location.equals(pInterface->getPhysicalLocation()))
            {
               pInterface->setPhysicalLocation(ifInfo->location);
               interfaceUpdated = true;
            }
            if (ifInfo->isPhysicalPort != pInterface->isPhysicalPort())
            {
               pInterface->setPhysicalPortFlag(ifInfo->isPhysicalPort);
               interfaceUpdated = true;
            }
            if (ifInfo->mtu != pInterface->getMTU())
            {
               pInterface->setMTU(ifInfo->mtu);
               interfaceUpdated = true;
            }
            if (ifInfo->type != pInterface->getIfType())
            {
               pInterface->setIfType(ifInfo->type);
               interfaceUpdated = true;
            }
            if ((ifInfo->ifTableSuffixLength != pInterface->getIfTableSuffixLen()) ||
                memcmp(ifInfo->ifTableSuffix, pInterface->getIfTableSuffix(),
                   std::min(ifInfo->ifTableSuffixLength, pInterface->getIfTableSuffixLen())))
            {
               pInterface->setIfTableSuffix(ifInfo->ifTableSuffixLength, ifInfo->ifTableSuffix);
               interfaceUpdated = true;
            }
            if (ifInfo->maxSpeed != pInterface->getMaxSpeed())
            {
               pInterface->setMaxSpeed(ifInfo->maxSpeed);
               if ((ifInfo->maxSpeed > 0) && (pInterface->getSpeed() < ifInfo->maxSpeed))
               {
                  pInterface->setSpeed(0); // reset current speed to force check against max speed at next status poll
               }
               interfaceUpdated = true;
            }

            // Check for deleted IPs and changed masks
            InetAddressList ifList = pInterface->getIpAddressList();
            for(int n = 0; n < ifList.size(); n++)
            {
               InetAddress ifAddr = ifList.get(n);
               InetAddress addr = ifInfo->ipAddrList.findAddress(ifAddr);
               if (addr.isValid())
               {
                  if (addr.getMaskBits() == 0)
                  {
                     shared_ptr<Subnet> subnet = FindSubnetForNode(m_zoneUIN, addr);
                     if (subnet != nullptr)
                     {
                        TCHAR buffer[64];
                        nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::getInterfaceList(node=%s [%u]): missing subnet mask for interface %s address %s set from subnet %s"),
                           m_name, m_id, pInterface->getName(), addr.toString(buffer), subnet->getName());
                        addr.setMaskBits(subnet->getIpAddress().getMaskBits());
                     }
                  }

                  if (addr.getMaskBits() != ifAddr.getMaskBits())
                  {
                     EventBuilder(EVENT_IF_MASK_CHANGED, m_id)
                        .param(_T("interfaceObjectId"), pInterface->getId())
                        .param(_T("interfaceName"), pInterface->getName())
                        .param(_T("interfaceIpAddress"), addr)
                        .param(_T("interfaceNetmask"), addr.getMaskBits())
                        .param(_T("interfaceIndex"), pInterface->getIfIndex())
                        .param(_T("interfaceOldMask"), ifAddr.getMaskBits())
                        .post();

                     pInterface->setNetMask(addr);
                     sendPollerMsg(PollOutputLevel::INFO, _T("   IP network mask changed to /%d on interface \"%s\" address %s"),
                        addr.getMaskBits(), pInterface->getName(), (const TCHAR *)ifAddr.toString());
                     interfaceUpdated = true;
                  }
               }
               else
               {
                  sendPollerMsg(PollOutputLevel::WARNING, _T("   IP address %s removed from interface \"%s\""),
                     (const TCHAR *)ifAddr.toString(), pInterface->getName());

                  EventBuilder(EVENT_IF_IPADDR_DELETED, m_id)
                     .param(_T("interfaceObjectId"), pInterface->getId())
                     .param(_T("interfaceName"), pInterface->getName())
                     .param(_T("ipAddress"), ifAddr)
                     .param(_T("networkMask"), ifAddr.getMaskBits())
                     .param(_T("interfaceIndex"), pInterface->getIfIndex())
                     .post();
                  pInterface->deleteIpAddress(ifAddr);
                  interfaceUpdated = true;
               }
            }

            // Check for added IPs
            for(int m = 0; m < ifInfo->ipAddrList.size(); m++)
            {
               InetAddress addr = ifInfo->ipAddrList.get(m);
               if (!ifList.hasAddress(addr))
               {
                  if (addr.getMaskBits() == 0)
                  {
                     shared_ptr<Subnet> subnet = FindSubnetForNode(m_zoneUIN, addr);
                     if (subnet != nullptr)
                     {
                        TCHAR buffer[64];
                        nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::getInterfaceList(node=%s [%u]): missing subnet mask for interface %s address %s set from subnet %s"),
                           m_name, m_id, pInterface->getName(), addr.toString(buffer), subnet->getName());
                        addr.setMaskBits(subnet->getIpAddress().getMaskBits());
                     }
                  }

                  pInterface->addIpAddress(addr);
                  EventBuilder(EVENT_IF_IPADDR_ADDED, m_id)
                     .param(_T("interfaceObjectId"), pInterface->getId())
                     .param(_T("interfaceName"), pInterface->getName())
                     .param(_T("ipAddress"), addr)
                     .param(_T("networkMask"), addr.getMaskBits())
                     .param(_T("interfaceIndex"), pInterface->getIfIndex())
                     .post();

                  sendPollerMsg(PollOutputLevel::INFO, _T("   IP address %s added to interface \"%s\""),
                     (const TCHAR *)addr.toString(), pInterface->getName());
                  interfaceUpdated = true;
               }
            }

            if (interfaceUpdated)
            {
               executeInterfaceUpdateHook(pInterface.get());
            }
         }
         else
         {
            // New interface
            sendPollerMsg(PollOutputLevel::INFO, _T("   Found new interface \"%s\""), ifInfo->name);
            if (createNewInterface(ifInfo, false, false) != nullptr)
            {
               hasChanges = true;
            }
         }
      }

      // Set parent interfaces
      for(int j = 0; j < ifList->size(); j++)
      {
         InterfaceInfo *ifInfo = ifList->get(j);
         if (ifInfo->parentIndex != 0)
         {
            shared_ptr<Interface> parent = findInterfaceByIndex(ifInfo->parentIndex);
            if (parent != nullptr)
            {
               shared_ptr<Interface> iface = findInterfaceByIndex(ifInfo->index);
               if (iface != nullptr)
               {
                  iface->setParentInterface(parent->getId());
                  nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::updateInterfaceConfiguration(%s [%u]): set sub-interface: %s [%d] -> %s [%d]"),
                           m_name, m_id, parent->getName(), parent->getId(), iface->getName(), iface->getId());
               }
            }
         }
         else
         {
            shared_ptr<Interface> iface = findInterfaceByIndex(ifInfo->index);
            if ((iface != nullptr) && (iface->getParentInterfaceId() != 0))
            {
               iface->setParentInterface(0);
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::updateInterfaceConfiguration(%s [%u]): removed reference to parent interface from %s [%d]"),
                        m_name, m_id, iface->getName(), iface->getId());
            }
         }
      }

      // Set link aggregation membership
      for(int j = 0; j < ifList->size(); j++)
      {
         InterfaceInfo *ifInfo = ifList->get(j);
         if (ifInfo->aggregateIndex == AGGREGATE_INDEX_UNKNOWN)
            continue;   // membership cannot be determined at the moment, keep existing information

         shared_ptr<Interface> iface = findInterfaceByIndex(ifInfo->index);
         if (iface == nullptr)
            continue;

         shared_ptr<Interface> aggregate = (ifInfo->aggregateIndex != 0) ? findInterfaceByIndex(ifInfo->aggregateIndex) : shared_ptr<Interface>();
         uint32_t aggregateId = ((aggregate != nullptr) && (aggregate != iface)) ? aggregate->getId() : 0;
         if (iface->getAggregateInterfaceId() != aggregateId)
         {
            iface->setAggregateInterface(aggregateId);
            if (aggregateId != 0)
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"Node::updateInterfaceConfiguration(%s [%u]): interface %s [%u] is member of link aggregation %s [%u]",
                        m_name, m_id, iface->getName(), iface->getId(), aggregate->getName(), aggregate->getId());
            else
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"Node::updateInterfaceConfiguration(%s [%u]): interface %s [%u] is no longer member of link aggregation",
                        m_name, m_id, iface->getName(), iface->getId());
            hasChanges = true;
         }
      }
   }
   else if (!(m_flags & NF_EXTERNAL_GATEWAY))    /* pIfList == nullptr or empty */
   {
      sendPollerMsg(PollOutputLevel::FAILURE, _T("Unable to get interface list from node"));
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::updateInterfaceConfiguration(%s [%u]): Unable to get interface list from node"), m_name, m_id);

      // Delete all existing interfaces in case of forced capability recheck
      if (m_runtimeFlags & NDF_RECHECK_CAPABILITIES)
      {
         SharedObjectArray<Interface> deleteList;
         readLockChildList();
         for(int i = 0; i < getChildList().size(); i++)
         {
            NetObj *curr = getChildList().get(i);
            if ((curr->getObjectClass() == OBJECT_INTERFACE) && !static_cast<Interface*>(curr)->isManuallyCreated())
               deleteList.add(static_pointer_cast<Interface>(getChildList().getShared(i)));
         }
         unlockChildList();
         for(int j = 0; j < deleteList.size(); j++)
            deleteObsoleteInterface(deleteList.get(j));
         if (!deleteList.isEmpty())
            hasChanges = true;
      }

      // Check if we have pseudo-interface object
      MacAddress macAddr(MacAddress::ZERO);
      Interface *iface = nullptr;
      uint32_t ifaceCount = getInterfaceCount(&iface);
      if ((ifList != nullptr) && ((ifaceCount > 1) || ((ifaceCount == 1) && !iface->isPseudoInterface())))
      {
         // Node has interfaces from previous polls but do not report them anymore
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"Node::updateInterfaceConfiguration(%s [%u]): clearing interface list", m_name, m_id);
         unique_ptr<SharedObjectArray<NetObj>> ifaces = getChildren(OBJECT_INTERFACE);
         for(int i = 0; i < ifaces->size(); i++)
         {
            auto curr = static_cast<Interface*>(ifaces->get(i));
            if (!curr->isManuallyCreated())
            {
               deleteObsoleteInterface(curr);
               hasChanges = true;
            }
         }
         iface = nullptr;
         ifaceCount = getInterfaceCount(&iface);
      }
      if (ifaceCount == 1)
      {
         if (iface->isPseudoInterface())
         {
            // Check if primary IP is different from interface's IP
            if (!iface->hasIpAddress(m_ipAddress))
            {
               deleteObsoleteInterface(iface);
               if (m_ipAddress.isValidUnicast())
               {
                  macAddr = FindMacAddressByIP(m_zoneUIN, m_ipAddress);
                  TCHAR szMac[32];
                  macAddr.toString(szMac);
                  nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::updateInterfaceConfiguration(%s [%u]): got MAC for unknown interface: %s"), m_name, m_id, szMac);
                  InetAddress ifaceAddr = m_ipAddress;
                  ifaceAddr.setMaskBits(0);  // autodetect
                  createNewInterface(ifaceAddr, macAddr, true);
               }
            }
            else
            {
               // check MAC address
               macAddr = FindMacAddressByIP(m_zoneUIN, m_ipAddress);
               if (macAddr.isValid() && !macAddr.equals(iface->getMacAddress()))
               {
                  TCHAR oldMAC[32], newMAC[32];
                  iface->getMacAddress().toString(oldMAC);
                  macAddr.toString(newMAC);
                  nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::updateInterfaceConfiguration(%s [%u]): MAC change for unknown interface: %s to %s"), m_name, m_id, oldMAC, newMAC);
                  EventBuilder(EVENT_MAC_ADDR_CHANGED, m_id)
                        .param(_T("interfaceObjectId"), iface->getId(), EventBuilder::OBJECT_ID_FORMAT)
                        .param(_T("interfaceIndex"), iface->getIfIndex())
                        .param(_T("interfaceName"), iface->getName())
                        .param(_T("oldMacAddress"), oldMAC)
                        .param(_T("newMacAddress"), newMAC)
                        .post();
                  iface->setMacAddress(macAddr, true);
               }
            }
         }
      }
      else if (ifaceCount == 0)
      {
         // No interfaces at all, create pseudo-interface
         if (m_ipAddress.isValidUnicast())
         {
            macAddr = FindMacAddressByIP(m_zoneUIN, m_ipAddress);
            TCHAR szMac[32];
            macAddr.toString(szMac);
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::updateInterfaceConfiguration(%s [%u]): got MAC for unknown interface: %s"), m_name, m_id, szMac);
            InetAddress ifaceAddr = m_ipAddress;
            ifaceAddr.setMaskBits(0);  // autodetect
            createNewInterface(ifaceAddr, macAddr, true);
         }
      }
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Node::updateInterfaceConfiguration(%s [%u]): pIfList == nullptr, dwCount = %u"), m_name, m_id, ifaceCount);
   }

   delete ifList;
   checkSubnetBinding();

   sendPollerMsg(_T("Interface configuration check finished"));
   return hasChanges;
}

/**
 * Get instances for instance discovery DCO
 */
StringMap *Node::getInstanceList(DCObject *dco)
{
   shared_ptr<DataCollectionTarget> source = resolveDataSource(dco);
   if (source == nullptr)
      return nullptr;
   if (source->getObjectClass() != OBJECT_NODE)
      return getInstanceListFromSourceNodeOrSelf(dco);
   shared_ptr<Node> node = static_pointer_cast<Node>(source);

   StringList *instances = nullptr;
   StringMap *instanceMap = nullptr;
   shared_ptr<Table> instanceTable;
   wchar_t tableName[MAX_DB_STRING], nameColumn[MAX_DB_STRING];
   switch(dco->getInstanceDiscoveryMethod())
   {
      case IDM_AGENT_LIST:
         node->getListFromAgent(dco->getInstanceDiscoveryData(), &instances);
         break;
      case IDM_AGENT_TABLE:
      case IDM_INTERNAL_TABLE:
         parseInstanceDiscoveryTableName(dco->getInstanceDiscoveryData(), tableName, nameColumn);
         if (dco->getInstanceDiscoveryMethod() == IDM_AGENT_TABLE)
            node->getTableFromAgent(tableName, &instanceTable);
         else
            node->getInternalTable(tableName, &instanceTable);
         if (instanceTable != nullptr)
         {
            instanceMap = new StringMap();
            wchar_t buffer[1024];
            int nameColumnIndex = (nameColumn[0] != 0) ? instanceTable->getColumnIndex(nameColumn) : -1;
            for(int i = 0; i < instanceTable->getNumRows(); i++)
            {
               instanceTable->buildInstanceString(i, buffer, 1024);
               if (nameColumnIndex != -1)
               {
                  const wchar_t *name = instanceTable->getAsString(i, nameColumnIndex, buffer);
                  if (name != nullptr)
                     instanceMap->set(buffer, name);
                  else
                     instanceMap->set(buffer, buffer);
               }
               else
               {
                  instanceMap->set(buffer, buffer);
               }
            }
         }
         break;
      case IDM_SCRIPT:
         node->getStringMapFromScript(dco->getInstanceDiscoveryData(), &instanceMap, this);
         break;
      case IDM_SNMP_WALK_VALUES:
         node->getListFromSNMP(dco->getSnmpPort(), dco->getSnmpVersion(), dco->getInstanceDiscoveryData(), &instances, dco->getSnmpContext(), dco->getSnmpAgentName());
         break;
      case IDM_SNMP_WALK_OIDS:
         node->getOIDSuffixListFromSNMP(dco->getSnmpPort(), dco->getSnmpVersion(), dco->getInstanceDiscoveryData(), &instanceMap, dco->getSnmpContext(), dco->getSnmpAgentName());
         break;
      case IDM_WEB_SERVICE:
         node->getListFromWebService(dco->getInstanceDiscoveryData(), &instances);
         break;
      case IDM_WINPERF:
         wchar_t query[256];
         _sntprintf(query, 256, L"PDH.ObjectInstances(\"%s\")", EscapeStringForAgent(dco->getInstanceDiscoveryData()).cstr());
         node->getListFromAgent(query, &instances);
         break;
      case IDM_SMCLP_TARGETS:
         node->getTargetListFromSmclp(dco->getInstanceDiscoveryData(), &instances);
         break;
      case IDM_SMCLP_PROPERTIES:
         node->getPropertyListFromSmclp(dco->getInstanceDiscoveryData(), &instances);
         break;
      case IDM_OTLP:
         // OTLP instance discovery is push-based, handled in OTLP module
         break;
      default:
         instances = nullptr;
         break;
   }
   if ((instances == nullptr) && (instanceMap == nullptr))
      return nullptr;

   if (instanceMap == nullptr)
   {
      instanceMap = new StringMap;
      for(int i = 0; i < instances->size(); i++)
         instanceMap->set(instances->get(i), instances->get(i));
   }
   delete instances;
   return instanceMap;
}

/**
 * Connect to native agent. Assumes that access to agent connection is already locked.
 */
bool Node::connectToAgent(uint32_t *error, uint32_t *socketError, bool *newConnection, bool forceConnect, uint32_t *proxyNodeId)
{
   if (proxyNodeId != nullptr)
      *proxyNodeId = 0;

   if ((g_flags & AF_SHUTDOWN) || m_isDeleteInitiated)
      return false;

   if (!forceConnect && (m_agentConnection == nullptr) && (time(nullptr) - m_lastAgentConnectAttempt < 30))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): agent is unreachable, will not retry connection"), m_name, m_id);
      if (error != nullptr)
         *error = ERR_CONNECT_FAILED;
      if (socketError != nullptr)
         *socketError = 0;
      return false;
   }

   // Close connection established without TLS before agent TLS mode was changed to REQUIRED
   if ((m_agentConnection != nullptr) && (m_agentTlsMode == AGENT_TLS_MODE_REQUIRED) && !m_agentConnection->isOverTunnel() && m_agentConnection->isConnected())
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::connectToAgent(%s [%u]): closing existing non-TLS connection because TLS connection is required", m_name, m_id);
      m_agentConnection->disconnect();
   }

   // Keep existing connection if it is still alive
   if ((m_agentConnection != nullptr) && (m_agentConnection->nop() == ERR_SUCCESS))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 7, L"Node::connectToAgent(%s [%u]): already connected", m_name, m_id);
      if (newConnection != nullptr)
         *newConnection = false;
      setLastAgentCommTime();
      return true;
   }

   // New connection or reconnect is needed - check if tunnel is available
   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(m_id);
   bool legacyAllowed = true;
   if (tunnel == nullptr)
      tunnel = establishReverseAgentTunnel(&legacyAllowed);
   if ((tunnel == nullptr) && !legacyAllowed)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::connectToAgent(%s [%u]): TLS connection required but tunnel cannot be established"), m_name, m_id);
      if (error != nullptr)
         *error = ERR_CONNECT_FAILED;
      if (socketError != nullptr)
         *socketError = 0;
      m_lastAgentConnectAttempt = time(nullptr);
      return false;
   }
   if ((tunnel == nullptr) && ((!m_ipAddress.isValidUnicast() && !((m_capabilities & NC_IS_LOCAL_MGMT) && m_ipAddress.isLoopback())) || (m_flags & NF_AGENT_OVER_TUNNEL_ONLY)))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): %s and there are no active tunnels"), m_name, m_id,
               (m_flags & NF_AGENT_OVER_TUNNEL_ONLY) ? _T("direct agent connections are disabled") : _T("node primary IP is invalid"));
      return false;
   }

   // Create new agent connection object if needed
   if (m_agentConnection == nullptr)
   {
      if (tunnel != nullptr)
      {
         m_agentConnection = make_shared<AgentConnectionEx>(m_id, tunnel, m_agentSecret, isAgentCompressionAllowed());
      }
      else
      {
         InetAddress addr = m_ipAddress;
         if ((m_capabilities & NC_IS_LOCAL_MGMT) && (g_mgmtAgentAddress[0] != 0))
         {
            // If node is local management node and external agent address is set, use it instead of node's primary IP address
            addr = InetAddress::resolveHostName(g_mgmtAgentAddress);
            if (addr.isValid())
            {
               nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): using external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): cannot resolve external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
               return false;
            }
         }
         m_agentConnection = make_shared<AgentConnectionEx>(m_id, addr, m_agentPort, m_agentSecret, isAgentCompressionAllowed());
      }
      nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%d]): new agent connection created"), m_name, m_id);
   }
   else
   {
      // Clean up after broken connection
      m_agentConnection->disconnect();
      m_agentConnection->setTunnel(tunnel);
      nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): existing connection reset"), m_name, m_id);
   }
   if (newConnection != nullptr)
      *newConnection = true;
   m_agentConnection->setPort(m_agentPort);
   m_agentConnection->setSharedSecret(m_agentSecret);
   if (tunnel == nullptr)
      setAgentProxy(m_agentConnection.get());
   else
      m_agentConnection->setProxyNodeId(0);
   if (proxyNodeId != nullptr)
      *proxyNodeId = m_agentConnection->getProxyNodeId();
   m_agentConnection->setCommandTimeout(g_agentCommandTimeout);
   m_agentConnection->setConnectionTimeout(g_agentConnectionTimeout);
   m_agentConnection->setConnectionRetries(g_agentConnectionRetries);
   nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::connectToAgent(%s [%u]): calling connect on port %d"), m_name, m_id, (int)m_agentPort);
   uint32_t connectError = 0, connectSocketError = 0;
   bool success = m_agentConnection->connect(g_serverKey, &connectError, &connectSocketError, g_serverId);
   if (!success && (connectError == ERR_TLS_REQUIRED) && (tunnel == nullptr) && (m_agentTlsMode != AGENT_TLS_MODE_DISABLED))
   {
      // Agent enforces TLS connections; record capability and retry through TLS tunnel
      nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::connectToAgent(%s [%u]): agent requires TLS connection, retrying through TLS tunnel"), m_name, m_id);
      updateTlsTunnelCapability(true);
      m_agentEnforcesTls = true;

      tunnel = establishReverseAgentTunnel(&legacyAllowed);
      if (tunnel != nullptr)
      {
         m_agentConnection->disconnect();
         m_agentConnection->setTunnel(tunnel);
         m_agentConnection->setProxyNodeId(0);
         success = m_agentConnection->connect(g_serverKey, &connectError, &connectSocketError, g_serverId);
      }
   }
   if (error != nullptr)
      *error = connectError;
   if (socketError != nullptr)
      *socketError = connectSocketError;
   if (success)
   {
      updateTlsTunnelCapability(m_agentConnection->isTlsTunnelSupported());
      uint32_t rcc = m_agentConnection->setServerId(g_serverId);
      if (rcc == ERR_SUCCESS)
      {
         syncDataCollectionWithAgent(m_agentConnection.get());
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::connectToAgent(%s [%u]): cannot set server ID on agent (%s)"), m_name, m_id, AgentErrorCodeToText(rcc));
         if (rcc == ERR_UNKNOWN_COMMAND)
         {
            m_state |= NSF_CACHE_MODE_NOT_SUPPORTED;
         }
      }
      syncEnvironmentWithAgent(m_agentConnection.get());
      m_agentConnection->enableTraps();
      clearFileUpdateConnection();
      setLastAgentCommTime();
      CALL_ALL_MODULES(pfOnConnectToAgent, (self(), m_agentConnection));
   }
   else
   {
      deleteAgentConnection();
      m_lastAgentConnectAttempt = time(nullptr);
   }
   return success;
}

/**
 * Convert SNMP error code to DC collection error code
 */
static inline DataCollectionError DCErrorFromSNMPError(uint32_t snmpError)
{
   switch(snmpError)
   {
      case SNMP_ERR_SUCCESS:
         return DCE_SUCCESS;
      case SNMP_ERR_NO_OBJECT:
      case SNMP_ERR_BAD_OID:
      case SNMP_ERR_PARAM:
         return DCE_NOT_SUPPORTED;
      case SNMP_ERR_AGENT:
         return DCE_COLLECTION_ERROR;
      default:
         return DCE_COMM_ERROR;
   }
}

/**
 * Convert context string to UTF-8
 */
static inline char *ContextToUtf8(const wchar_t *context, char *buffer, size_t size)
{
   if ((context != nullptr) && (*context != 0))
   {
      wchar_to_utf8(context, -1, buffer, size);
      return buffer;
   }
   return nullptr;
}

/**
 * Get DCI value via SNMP. Buffer size should be at least 64 characters.
 */
DataCollectionError Node::getMetricFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *name, TCHAR *buffer, size_t size, int interpretRawValue, const TCHAR *context, const TCHAR *snmpAgentName)
{
   bool useAdditionalAgent = (snmpAgentName != nullptr) && (*snmpAgentName != 0);
   if ((((m_state & NSF_SNMP_UNREACHABLE) || !(m_capabilities & NC_IS_SNMP)) && (port == 0) && !useAdditionalAgent) ||
       (m_state & DCSF_UNREACHABLE) ||
       (m_flags & NF_DISABLE_SNMP))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP _T(".error"), 7, _T("Node(%s)->getMetricFromSNMP(%s): SNMP unreachable or disabled (state=0x%08x flags=0x%08x is_snmp=%s)"),
         m_name, name, m_state, m_flags, BooleanToString((m_capabilities & NC_IS_SNMP) != 0));
      return DCErrorFromSNMPError(SNMP_ERR_COMM);
   }

   if (size < 64)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP _T(".error"), 7, _T("Node(%s)->getMetricFromSNMP(%s): result buffer is too small"), m_name, name);
      return DCE_COLLECTION_ERROR;
   }

   uint32_t snmpResult;
   char contextUtf8[256];
   bool agentNotFound = false;
   SNMP_Transport *snmp = useAdditionalAgent ?
      createSnmpTransportForAgent(snmpAgentName, &agentNotFound) :
      createSnmpTransport(port, version, ContextToUtf8(context, contextUtf8, sizeof(contextUtf8)));
   if (agentNotFound)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP _T(".error"), 7, _T("Node(%s)->getMetricFromSNMP(%s): additional SNMP agent \"%s\" is not configured"), m_name, name, snmpAgentName);
      return DCE_NOT_SUPPORTED;
   }
   if (snmp != nullptr)
   {
      if (interpretRawValue == SNMP_RAWTYPE_NONE)
      {
         SNMP_ObjectId oid = SNMP_ObjectId::parse(name);
         if (oid.isValid())
         {
            SNMP_Variable varbind;
            snmpResult = SnmpGetVariable(snmp, oid, &varbind);
            if (snmpResult == SNMP_ERR_SUCCESS)
               FormatSNMPValue(&varbind, buffer, size);
         }
         else
         {
            snmpResult = SNMP_ERR_BAD_OID;
         }
      }
      else
      {
         BYTE rawValue[1024];
         memset(rawValue, 0, 1024);
         uint32_t length;
         snmpResult = SnmpGetEx(snmp, name, nullptr, 0, rawValue, 1024, SG_RAW_RESULT, &length);
         if (snmpResult == SNMP_ERR_SUCCESS)
         {
            switch(interpretRawValue)
            {
               case SNMP_RAWTYPE_INT32:
                  IntegerToString(static_cast<int32_t>(ntohl(*reinterpret_cast<uint32_t*>(rawValue))), buffer);
                  break;
               case SNMP_RAWTYPE_UINT32:
                  IntegerToString(static_cast<uint32_t>(ntohl(*reinterpret_cast<uint32_t*>(rawValue))), buffer);
                  break;
               case SNMP_RAWTYPE_INT64:
                  IntegerToString(static_cast<int64_t>(ntohq(*reinterpret_cast<uint64_t*>(rawValue))), buffer);
                  break;
               case SNMP_RAWTYPE_UINT64:
                  IntegerToString(ntohq(*reinterpret_cast<uint64_t*>(rawValue)), buffer);
                  break;
               case SNMP_RAWTYPE_DOUBLE:
                  nx_swprintf(buffer, size, L"%f", ntohd(*reinterpret_cast<double*>(rawValue)));
                  break;
               case SNMP_RAWTYPE_IP_ADDR:
                  if (length == 4)
                     IpToStr(ntohl(*reinterpret_cast<uint32_t*>(rawValue)), buffer);
                  else
                     buffer[0] = 0;
                  break;
               case SNMP_RAWTYPE_IP6_ADDR:
                  if (length == 16)
                     Ip6ToStr(rawValue, buffer);
                  else
                     buffer[0] = 0;
                  break;
               case SNMP_RAWTYPE_MAC_ADDR:
                  if ((length == 6) || (length == 8))
                     BinToStrEx(rawValue, length, buffer, _T(':'), 0);
                  else
                     buffer[0] = 0;
                  break;
               default:
                  buffer[0] = 0;
                  break;
            }
         }
      }
      delete snmp;

      if (snmpResult == SNMP_ERR_SUCCESS)
      {
         nxlog_debug_tag(DEBUG_TAG_DC_SNMP, 7, _T("Node(%s)->getMetricFromSNMP(%s): success"), m_name, name);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_DC_SNMP _T(".error"), 7, _T("Node(%s)->getMetricFromSNMP(%s): SNMP error %u (%s)"),
            m_name, name, snmpResult, SnmpGetErrorText(snmpResult));
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP _T(".error"), 7, _T("Node(%s)->getMetricFromSNMP(%s): cannot create SNMP transport"), m_name, name);
      snmpResult = SNMP_ERR_COMM;
   }
   return DCErrorFromSNMPError(snmpResult);
}

/**
 * Read one row for SNMP table
 */
/**
 * Set table cell value from SNMP variable
 */
static void SetTableCellFromSNMPVariable(Table *table, int column, SNMP_Variable *v, const DCTableColumn *c)
{
   if ((v == nullptr) || (v->getType() == ASN_NO_SUCH_OBJECT) || (v->getType() == ASN_NO_SUCH_INSTANCE))
      return;

   if ((c != nullptr) && c->isConvertSnmpStringToHex())
   {
      size_t size = v->getValueLength();
      TCHAR *buffer = MemAllocString(size * 2 + 1);
      BinToStr(v->getValue(), size, buffer);
      table->setPreallocated(column, buffer);
   }
   else
   {
      TCHAR buffer[1024];
      table->set(column, FormatSNMPValue(v, buffer, 1024));
   }
}

/**
 * Build OID for SNMP table cell (column OID + row suffix) in buffer of MAX_OID_LEN elements.
 * Returns length of OID or 0 if it does not fit into buffer.
 */
static size_t BuildSNMPTableCellOID(const DCTableColumn *c, const SNMP_ObjectId *rowOid, size_t baseOidLen, uint32_t index, uint32_t *oid)
{
   size_t oidLen = c->getSnmpOid().length();
   size_t suffixLen = (rowOid != nullptr) ? rowOid->length() - baseOidLen : 1;
   if (oidLen + suffixLen > MAX_OID_LEN)
      return 0;

   memcpy(oid, c->getSnmpOid().value(), oidLen * sizeof(uint32_t));
   if (rowOid != nullptr)
      memcpy(&oid[oidLen], rowOid->value() + baseOidLen, suffixLen * sizeof(uint32_t));
   else
      oid[oidLen] = index;
   return oidLen + suffixLen;
}

/**
 * Set value of synthetic instance column (always at index 0) in last added table row to instance part of row OID
 */
static void SetInstanceOidCell(Table *table, const SNMP_ObjectId *rowOid, size_t baseOidLen, uint32_t index)
{
   wchar_t buffer[MAX_OID_LEN * 5];
   if (rowOid != nullptr)
      SnmpConvertOIDToText(rowOid->length() - baseOidLen, rowOid->value() + baseOidLen, buffer, MAX_OID_LEN * 5);
   else
      IntegerToString(index, buffer);
   table->set(0, buffer);
}

/**
 * Read SNMP table row using individual GET requests (one per column).
 * Used as fallback when multi-varbind request returns tooBig error.
 */
static uint32_t ReadSNMPTableRowOneByOne(SNMP_Transport *snmp, const SNMP_ObjectId *rowOid, size_t baseOidLen,
         uint32_t index, const ObjectArray<DCTableColumn> &columns, Table *table, bool addInstanceOidColumn)
{
   table->addRow();
   if (addInstanceOidColumn)
      SetInstanceOidCell(table, rowOid, baseOidLen, index);
   int columnOffset = addInstanceOidColumn ? 1 : 0;
   for (int i = 0; i < columns.size(); i++)
   {
      const DCTableColumn *c = columns.get(i);
      if (!c->getSnmpOid().isValid())
         continue;

      uint32_t oid[MAX_OID_LEN];
      size_t oidLen = BuildSNMPTableCellOID(c, rowOid, baseOidLen, index, oid);
      if (oidLen == 0)
         return SNMP_ERR_BAD_OID;

      SNMP_PDU singleRequest(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
      singleRequest.bindVariable(new SNMP_Variable(oid, oidLen));

      SNMP_PDU *singleResponse;
      uint32_t rc = snmp->doRequest(&singleRequest, &singleResponse);
      if (rc == SNMP_ERR_SUCCESS)
      {
         if ((singleResponse->getErrorCode() == SNMP_PDU_ERR_SUCCESS) && (singleResponse->getNumVariables() > 0))
         {
            SetTableCellFromSNMPVariable(table, i + columnOffset, singleResponse->getVariable(0), c);
         }
         delete singleResponse;
      }
      else
      {
         return rc;
      }
   }
   return SNMP_ERR_SUCCESS;
}

static uint32_t ReadSNMPTableRow(SNMP_Transport *snmp, const SNMP_ObjectId *rowOid, size_t baseOidLen,
         uint32_t index, const ObjectArray<DCTableColumn> &columns, Table *table, bool addInstanceOidColumn)
{
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   for(int i = 0; i < columns.size(); i++)
   {
      const DCTableColumn *c = columns.get(i);
      if (c->getSnmpOid().isValid())
      {
         uint32_t oid[MAX_OID_LEN];
         size_t oidLen = BuildSNMPTableCellOID(c, rowOid, baseOidLen, index, oid);
         if (oidLen == 0)
            return SNMP_ERR_BAD_OID;
         request.bindVariable(new SNMP_Variable(oid, oidLen));
      }
   }

   SNMP_PDU *response;
   uint32_t rc = snmp->doRequest(&request, &response);
   if (rc == SNMP_ERR_SUCCESS)
   {
      if (response->getErrorCode() == SNMP_PDU_ERR_TOO_BIG)
      {
         delete response;
         nxlog_debug_tag(_T("snmp.table"), 5, _T("SNMP tooBig response for table row, retrying with individual GET requests"));
         return ReadSNMPTableRowOneByOne(snmp, rowOid, baseOidLen, index, columns, table, addInstanceOidColumn);
      }
      if (((int)response->getNumVariables() >= columns.size()) &&
          (response->getErrorCode() == SNMP_PDU_ERR_SUCCESS))
      {
         table->addRow();
         if (addInstanceOidColumn)
            SetInstanceOidCell(table, rowOid, baseOidLen, index);
         int columnOffset = addInstanceOidColumn ? 1 : 0;
         for(int i = 0; i < response->getNumVariables(); i++)
         {
            SetTableCellFromSNMPVariable(table, i + columnOffset, response->getVariable(i), columns.get(i));
         }
      }
      delete response;
   }
   return rc;
}

/**
 * Get table from SNMP
 */
DataCollectionError Node::getTableFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *oid, const ObjectArray<DCTableColumn> &columns, shared_ptr<Table> *table, const TCHAR *context, bool addInstanceOidColumn, const TCHAR *snmpAgentName)
{
   char contextUtf8[256];
   bool agentNotFound = false;
   SNMP_Transport *snmp = ((snmpAgentName != nullptr) && (*snmpAgentName != 0)) ?
      createSnmpTransportForAgent(snmpAgentName, &agentNotFound) :
      createSnmpTransport(port, version, ContextToUtf8(context, contextUtf8, sizeof(contextUtf8)));
   if (snmp == nullptr)
      return agentNotFound ? DCE_NOT_SUPPORTED : DCE_COMM_ERROR;

   ObjectArray<SNMP_ObjectId> oidList(64, 64, Ownership::True);
   uint32_t rc = SnmpWalk(snmp, oid,
      [&oidList] (SNMP_Variable *varbind) -> uint32_t
      {
         oidList.add(new SNMP_ObjectId(varbind->getName()));
         return SNMP_ERR_SUCCESS;
      });
   if (rc == SNMP_ERR_SUCCESS)
   {
      *table = make_shared<Table>();
      if (addInstanceOidColumn)
         (*table)->addColumn(L"INSTANCE", DCI_DT_STRING, L"Instance", true);
      for(int i = 0; i < columns.size(); i++)
      {
         const DCTableColumn *c = columns.get(i);
         if (c->getSnmpOid().isValid())
            (*table)->addColumn(c->getName(), c->getDataType(), c->getDisplayName(), c->isInstanceColumn());
      }

      size_t baseOidLen = SnmpGetOIDLength(oid);
      for(int i = 0; i < oidList.size(); i++)
      {
         rc = ReadSNMPTableRow(snmp, oidList.get(i), baseOidLen, 0, columns, table->get(), addInstanceOidColumn);
         if (rc != SNMP_ERR_SUCCESS)
         {
            table->reset();
            break;
         }
      }
   }
   delete snmp;
   return DCErrorFromSNMPError(rc);
}

/**
 * Callback for SnmpWalk in Node::getListFromSNMP
 */
static uint32_t SNMPGetListCallback(SNMP_Variable *varbind, SNMP_Transport *snmp, StringList *values)
{
   bool convert = false;
   TCHAR buffer[256];
   values->add(varbind->getValueAsPrintableString(buffer, 256, &convert));
   return SNMP_ERR_SUCCESS;
}

/**
 * Get list of values from SNMP
 */
DataCollectionError Node::getListFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *oid, StringList **list, const TCHAR *context, const TCHAR *snmpAgentName)
{
   *list = nullptr;
   char contextUtf8[256];
   bool agentNotFound = false;
   SNMP_Transport *snmp = ((snmpAgentName != nullptr) && (*snmpAgentName != 0)) ?
      createSnmpTransportForAgent(snmpAgentName, &agentNotFound) :
      createSnmpTransport(port, version, ContextToUtf8(context, contextUtf8, sizeof(contextUtf8)));
   if (snmp == nullptr)
      return agentNotFound ? DCE_NOT_SUPPORTED : DCE_COMM_ERROR;

   *list = new StringList;
   uint32_t rc = SnmpWalk(snmp, oid, SNMPGetListCallback, *list);
   delete snmp;
   if (rc != SNMP_ERR_SUCCESS)
   {
      delete *list;
      *list = nullptr;
   }
   return DCErrorFromSNMPError(rc);
}

/**
 * Get list of OID suffixes from SNMP
 */
DataCollectionError Node::getOIDSuffixListFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *baseOid, StringMap **values, const TCHAR *context, const TCHAR *snmpAgentName)
{
   *values = nullptr;
   char contextUtf8[256];
   bool agentNotFound = false;
   SNMP_Transport *snmp = ((snmpAgentName != nullptr) && (*snmpAgentName != 0)) ?
      createSnmpTransportForAgent(snmpAgentName, &agentNotFound) :
      createSnmpTransport(port, version, ContextToUtf8(context, contextUtf8, sizeof(contextUtf8)));
   if (snmp == nullptr)
      return agentNotFound ? DCE_NOT_SUPPORTED : DCE_COMM_ERROR;

   uint32_t baseOidBin[256];
   size_t baseOidLen = SnmpParseOID(baseOid, baseOidBin, 256);
   if (baseOidLen == 0)
   {
      delete snmp;
      return DCE_NOT_SUPPORTED;
   }

   auto oidSuffixes = new StringMap();
   uint32_t rc = SnmpWalk(snmp, baseOidBin, baseOidLen,
      [baseOidLen, oidSuffixes] (SNMP_Variable *varbind) -> uint32_t
      {
         const SNMP_ObjectId& oid = varbind->getName();
         if (oid.length() <= baseOidLen)
            return SNMP_ERR_SUCCESS;
         TCHAR buffer[MAX_INSTANCE_LEN];
         SnmpConvertOIDToText(oid.length() - baseOidLen, &(oid.value()[baseOidLen]), buffer, MAX_INSTANCE_LEN);

         const TCHAR *key = (buffer[0] == _T('.')) ? &buffer[1] : buffer;

         TCHAR value[MAX_INSTANCE_LEN] = _T("");
         bool convert = false;
         varbind->getValueAsPrintableString(value, MAX_INSTANCE_LEN, &convert);
         oidSuffixes->set(key, (value[0] != 0) ? value : key);
         return SNMP_ERR_SUCCESS;
      });
   delete snmp;
   if (rc == SNMP_ERR_SUCCESS)
   {
      *values = oidSuffixes;
   }
   else
   {
      delete oidSuffixes;
   }
   return DCErrorFromSNMPError(rc);
}

/**
 * Get item's value via native agent
 */
DataCollectionError Node::getMetricFromAgent(const TCHAR *name, TCHAR *buffer, size_t size)
{
   if ((m_state & NSF_AGENT_UNREACHABLE) ||
       (m_state & DCSF_UNREACHABLE) ||
       (m_flags & NF_DISABLE_NXCP) ||
       !(m_capabilities & NC_IS_NATIVE_AGENT))
      return DCE_COMM_ERROR;

   uint32_t agentError = ERR_NOT_CONNECTED;
   DataCollectionError rc = DCE_COMM_ERROR;
   int retry = 3;

   shared_ptr<AgentConnectionEx> conn = getAgentConnection();
   if (conn == nullptr)
      goto end_loop;

   // Get parameter from agent
   while(retry-- > 0)
   {
      agentError = conn->getParameter(name, buffer, size);
      switch(agentError)
      {
         case ERR_SUCCESS:
            rc = DCE_SUCCESS;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_UNKNOWN_METRIC:
         case ERR_UNSUPPORTED_METRIC:
            rc = DCE_NOT_SUPPORTED;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NO_SUCH_INSTANCE:
            rc = DCE_NO_SUCH_INSTANCE;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NOT_CONNECTED:
         case ERR_CONNECTION_BROKEN:
         case ERR_REQUEST_TIMEOUT:
            conn = getAgentConnection();
            if (conn == nullptr)
               goto end_loop;
            break;
         case ERR_INTERNAL_ERROR:
            rc = DCE_COLLECTION_ERROR;
            setLastAgentCommTime();
            goto end_loop;
      }
   }

end_loop:
   nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 7, _T("Node(%s)->getMetricFromAgent(%s): agentError=%u rc=%d"), m_name, name, agentError, rc);
   return rc;
}

/**
 * Helper function to get metric from agent as double
 */
double Node::getMetricFromAgentAsDouble(const TCHAR *name, double defaultValue)
{
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (getMetricFromAgent(name, buffer, MAX_RESULT_LENGTH) != DCE_SUCCESS)
      return defaultValue;

   TCHAR *eptr;
   double v = _tcstod(buffer, &eptr);
   return (*eptr == 0) ? v : defaultValue;
}

/**
 * Helper function to get metric from agent as INT32
 */
int32_t Node::getMetricFromAgentAsInt32(const TCHAR *name, int32_t defaultValue)
{
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (getMetricFromAgent(name, buffer, MAX_RESULT_LENGTH) != DCE_SUCCESS)
      return defaultValue;

   TCHAR *eptr;
   int32_t v = _tcstol(buffer, &eptr, 0);
   return (*eptr == 0) ? v : defaultValue;
}

/**
 * Helper function to get metric from agent as UINT32
 */
uint32_t Node::getMetricFromAgentAsUInt32(const TCHAR *name, uint32_t defaultValue)
{
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (getMetricFromAgent(name, buffer, MAX_RESULT_LENGTH) != DCE_SUCCESS)
      return defaultValue;

   TCHAR *eptr;
   uint32_t v = _tcstoul(buffer, &eptr, 0);
   return (*eptr == 0) ? v : defaultValue;
}

/**
 * Helper function to get metric from agent as INT64
 */
int64_t Node::getMetricFromAgentAsInt64(const TCHAR *name, int64_t defaultValue)
{
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (getMetricFromAgent(name, buffer, MAX_RESULT_LENGTH) != DCE_SUCCESS)
      return defaultValue;

   TCHAR *eptr;
   int64_t v = _tcstoll(buffer, &eptr, 0);
   return (*eptr == 0) ? v : defaultValue;
}

/**
 * Helper function to get metric from agent as UINT64
 */
uint64_t Node::getMetricFromAgentAsUInt64(const TCHAR *name, uint64_t defaultValue)
{
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (getMetricFromAgent(name, buffer, MAX_RESULT_LENGTH) != DCE_SUCCESS)
      return defaultValue;

   TCHAR *eptr;
   uint64_t v = _tcstoull(buffer, &eptr, 0);
   return (*eptr == 0) ? v : defaultValue;
}

/**
 * Get table from agent
 */
DataCollectionError Node::getTableFromAgent(const TCHAR *name, shared_ptr<Table> *table)
{
   uint32_t error = ERR_NOT_CONNECTED;
   DataCollectionError result = DCE_COMM_ERROR;
   uint32_t retries = 3;

   if ((m_state & NSF_AGENT_UNREACHABLE) ||
       (m_state & DCSF_UNREACHABLE) ||
       (m_flags & NF_DISABLE_NXCP) ||
       !(m_capabilities & NC_IS_NATIVE_AGENT))
      return DCE_COMM_ERROR;

   shared_ptr<AgentConnectionEx> conn = getAgentConnection();
   if (conn == nullptr)
      goto end_loop;

   // Get parameter from agent
   while(retries-- > 0)
   {
      Table *tableObject;
      error = conn->getTable(name, &tableObject);
      switch(error)
      {
         case ERR_SUCCESS:
            *table = shared_ptr<Table>(tableObject);
            result = DCE_SUCCESS;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_UNKNOWN_METRIC:
         case ERR_UNSUPPORTED_METRIC:
            result = DCE_NOT_SUPPORTED;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NO_SUCH_INSTANCE:
            result = DCE_NO_SUCH_INSTANCE;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NOT_CONNECTED:
         case ERR_CONNECTION_BROKEN:
         case ERR_REQUEST_TIMEOUT:
            conn = getAgentConnection();
            if (conn == nullptr)
               goto end_loop;
            break;
         case ERR_INTERNAL_ERROR:
            result = DCE_COLLECTION_ERROR;
            setLastAgentCommTime();
            goto end_loop;
      }
   }

end_loop:
   nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 7, _T("Node(%s)->getTableFromAgent(%s): error=%u result=%d"), m_name, name, error, result);
   return result;
}

/**
 * Get list from agent
 */
DataCollectionError Node::getListFromAgent(const TCHAR *name, StringList **list)
{
   uint32_t agentError = ERR_NOT_CONNECTED;
   DataCollectionError rc = DCE_COMM_ERROR;
   int retryCount = 3;

   *list = nullptr;

   if ((m_state & NSF_AGENT_UNREACHABLE) ||
       (m_state & DCSF_UNREACHABLE) ||
       (m_flags & NF_DISABLE_NXCP) ||
       !(m_capabilities & NC_IS_NATIVE_AGENT))
      return DCE_COMM_ERROR;

   shared_ptr<AgentConnectionEx> conn = getAgentConnection();
   if (conn == nullptr)
      goto end_loop;

   // Get parameter from agent
   while(retryCount-- > 0)
   {
      agentError = conn->getList(name, list);
      switch(agentError)
      {
         case ERR_SUCCESS:
            rc = DCE_SUCCESS;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_UNKNOWN_METRIC:
         case ERR_UNSUPPORTED_METRIC:
            rc = DCE_NOT_SUPPORTED;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NO_SUCH_INSTANCE:
            rc = DCE_NO_SUCH_INSTANCE;
            setLastAgentCommTime();
            goto end_loop;
         case ERR_NOT_CONNECTED:
         case ERR_CONNECTION_BROKEN:
         case ERR_REQUEST_TIMEOUT:
            conn = getAgentConnection();
            if (conn == nullptr)
               goto end_loop;
            break;
         case ERR_INTERNAL_ERROR:
            rc = DCE_COLLECTION_ERROR;
            setLastAgentCommTime();
            goto end_loop;
      }
   }

end_loop:
   nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 7, _T("Node(%s)->getListFromAgent(%s): agentError=%u rc=%d"), m_name, name, agentError, rc);
   return rc;
}

/**
 * Get data form SM-CLP (internal method)
 */
bool Node::getDataFromSmclp(const wchar_t *command, StringBuffer *output)
{
   uint32_t proxyId = getEffectiveSshProxy();
   shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   uint32_t rcc = ERR_NOT_CONNECTED;
   if (proxy != nullptr)
   {
      shared_ptr<AgentConnectionEx> conn = proxy->acquireProxyConnection(ProxyType::SMCLP_PROXY);
      if (conn != nullptr)
      {
         StringList arguments;

         lockProperties();
         wchar_t ipAddr[64];
         arguments.add(m_ipAddress.toString(ipAddr));
         arguments.add(m_sshPort);
         arguments.add(m_sshLogin);
         arguments.add(m_sshPassword);
         arguments.add(command);
         arguments.add(m_sshKeyId);
         unlockProperties();

         rcc = conn->executeCommand(L"SSH.Command", arguments, true,
            [] (ActionCallbackEvent event, const void *text, void *context) -> void
            {
               if (event == ACE_DATA)
                  static_cast<StringBuffer*>(context)->append(static_cast<const wchar_t*>(text));
            }, output);
      }
   }
   return rcc == ERR_SUCCESS;
}

/**
 * Get item's value via SM-CLP protocol
 */
DataCollectionError Node::getMetricFromSmclp(const wchar_t *metric, wchar_t *buffer, size_t size)
{
   DataCollectionError result = DCE_COLLECTION_ERROR;

   if (!(m_capabilities & NC_IS_SMCLP))
      return DCE_NOT_SUPPORTED;

   if ((m_state & DCSF_UNREACHABLE) || (m_state & NSF_SSH_UNREACHABLE))
      return DCE_COMM_ERROR;

   if (wcsspn(metric, SMCLP_ALLOWED_SYMBOLS) != wcslen(metric))
      return DCE_NOT_SUPPORTED;

   const wchar_t *separator = wcsrchr(metric, L'/');
   if (separator == nullptr)
      return DCE_NOT_SUPPORTED;
   const wchar_t *property = separator + 1;

   StringBuffer output;
   StringBuffer command(L"show ");
   command.append(metric, separator - metric);
   command.append(L" ");
   command.append(property);
   if (getDataFromSmclp(command, &output))
   {
      StringBuffer prefix(property);
      prefix.append(L"=");

      StringList lines = output.split(L"\n", true);
      for (int i = 0; i < lines.size(); i++)
      {
         const wchar_t *line = lines.get(i);
         if (!wcsncmp(line, prefix, prefix.length()))
         {
            wcslcpy(buffer, line + prefix.length(), size);
            result = DCE_SUCCESS;
            break;
         }
      }
   }

   nxlog_debug_tag(_T("dc.smclp"), 7, _T("Node(%s)->getMetricFromSmclp(%s): result=%d"), m_name, metric, result);
   return result;
}

/**
 * Get list of targets for provided path
 */
DataCollectionError Node::getTargetListFromSmclp(const wchar_t *target, StringList **list)
{
   *list = nullptr;
   DataCollectionError result = DCE_COLLECTION_ERROR;

   if (!(m_capabilities & NC_IS_SMCLP))
      return DCE_NOT_SUPPORTED;

   if ((m_state & DCSF_UNREACHABLE) || (m_state & NSF_SSH_UNREACHABLE))
      return DCE_COMM_ERROR;

   if (wcsspn(target, SMCLP_ALLOWED_SYMBOLS) != wcslen(target))
      return DCE_NOT_SUPPORTED;

   StringBuffer output;

   StringBuffer command(L"show ");
   command.append(target);
   if (getDataFromSmclp(command, &output))
   {
      if (!output.contains(L"Properties"))
         return DCE_COLLECTION_ERROR;

      StringList lines = output.split(L"\n", true);
      *list = new StringList();
      int state = 0;
      for (int i = 0; i < lines.size(); i++)
      {
         String line = lines.get(i);
         if (state == 1)
         {
            if (line.contains(L"Properties"))
               break;

            (*list)->add(line);
         }
         if (line.contains(L"Targets"))
         {
            state = 1;
         }
      }
      result = DCE_SUCCESS;
   }

   nxlog_debug_tag(_T("dc.smclp"), 7, _T("Node(%s)->getTargetListFromSmclp(%s): result=%d"), m_name, target, result);
   return result;
}

/**
 * Get list of properties for provided path
 */
DataCollectionError Node::getPropertyListFromSmclp(const wchar_t *target, StringList **list)
{
   *list = nullptr;
   DataCollectionError result = DCE_COLLECTION_ERROR;

   if (!(m_capabilities & NC_IS_SMCLP))
      return DCE_NOT_SUPPORTED;

   if ((m_state & DCSF_UNREACHABLE) || (m_state & NSF_SSH_UNREACHABLE))
      return DCE_COMM_ERROR;

   if (wcsspn(target, SMCLP_ALLOWED_SYMBOLS) != wcslen(target))
      return DCE_NOT_SUPPORTED;

   StringBuffer output;

   StringBuffer command(L"show ");
   command.append(target);
   if (getDataFromSmclp(command, &output))
   {
      if (!output.contains(L"Verbs"))
         return DCE_COLLECTION_ERROR;

      StringList lines = output.split(L"\n", true);
      *list = new StringList();
      int state = 0;
      for (int i = 0; i < lines.size(); i++)
      {
         String line = lines.get(i);
         if (state == 1)
         {
            if (line.contains(L"Verbs"))
               break;

            (*list)->add(line.substring(0, line.find(L"=")));
         }
         if (line.contains(L"Properties"))
         {
            state = 1;
         }
      }
      result = DCE_SUCCESS;
   }

   nxlog_debug_tag(_T("dc.smclp"), 7, _T("Node(%s)->getPropertyListFromSmclp(%s): result=%d"), m_name, target, result);
   return result;
}

/**
 * Update list of possible parameters via SM-CLP protocol
 * Object should be locked while call
 */
StringList *Node::getAvailableMetricFromSmclp()
{
   if ((m_state & DCSF_UNREACHABLE) || (m_state & NSF_SSH_UNREACHABLE) || !(m_capabilities & NC_IS_SMCLP))
      return nullptr;

   StringBuffer output;
   StringList *metrics = nullptr;
   if (getDataFromSmclp(L"show -a", &output))
   {
      metrics = new StringList();
      StringList currentElements;
      int state = 0;
      StringBuffer root;

      StringList list = output.split(L"\n", true);
      for (int i = 0; i < list.size(); i++)
      {
         String string = list.get(i);
         switch (state)
         {
            case 0: //previous entry point finished
               if (string.startsWith(L"/"))
               {
                  root = string;
                  state = 1;
               }
               break;
            case 1: //search for target
               if (string.equals(L"Properties"))
               {
                  state = 2;
               }
               break;
            case 2: //read all targets will it's not
               if (string.equals(L"Verbs"))
               {
                  state = 3;
               }
               else
               {
                  StringBuffer sb(root);
                  sb.append(L"/");
                  sb.append(string.substring(0, string.find(L"=")));
                  currentElements.add(sb);
               }
               break;
            case 3: // check if target is dynamic
               if (!string.contains(L"delete")) // ignore dynamic target properties
               {
                  metrics->addAll(currentElements);
               }
               currentElements.clear();
               state = 0;
               break;
         }
      }
   }

   nxlog_debug_tag(_T("dc.smclp"), 7, _T("Node::getAvailableMetricFromSMCLP(%s)"), m_name);
   return metrics;
}

/**
 * Get network device driver together with its data if driver can be used with transports available in
 * given device context. For driver that requires SNMP this also means that SNMP transport can be created,
 * so driver methods can rely on it. Returns nullptr as driver if driver cannot be used.
 */
std::pair<NetworkDeviceDriver*, shared_ptr<DriverData>> Node::getUsableDriverWithData(DeviceContext *context) const
{
   auto driver = getDriverWithData();
   if (!IsDriverUsable(driver.first, context->getAvailableTransports()) ||
       ((driver.first->getRequiredTransports() & NDD_TRANSPORT_SNMP) && (context->getSNMPTransport() == nullptr)))
   {
      driver.first = nullptr;
      driver.second.reset();
   }
   return driver;
}

/**
 * Get metric value from network device driver
 */
DataCollectionError Node::getMetricFromDeviceDriver(const TCHAR *metric, TCHAR *buffer, size_t size)
{
   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return getDriver()->hasMetrics() ? DCE_COMM_ERROR : DCE_NOT_SUPPORTED;
   if (!driver.first->hasMetrics())
      return DCE_NOT_SUPPORTED;
   return driver.first->getMetric(&context, this, driver.second.get(), metric, buffer, size);
}

/**
 * Get metric value via Modbus protocol
 */
DataCollectionError Node::getMetricFromModbus(const TCHAR *metric, TCHAR *buffer, size_t size, uint16_t defaultUnitId)
{
   if (!(m_capabilities & NC_IS_MODBUS_TCP))
      return DCE_NOT_SUPPORTED;

   uint16_t unitId = (defaultUnitId != 0xFFFF) ? defaultUnitId : m_modbusUnitId;
   const TCHAR *source;
   const TCHAR *conversion;
   int address = 0;
   if (!ParseModbusMetric(metric, &unitId, &source, &address, &conversion))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_MODBUS, 7, _T("Node(%s)->getMetricFromModbus(%s): cannot parse metric"), m_name, metric);
      return DCE_NOT_SUPPORTED;
   }

   ModbusTransport *transport = createModbusTransport(unitId);
   if (transport == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_MODBUS, 7, _T("Node(%s)->getMetricFromModbus(%s): cannot create Modbus transport"), m_name, metric);
      return DCE_COMM_ERROR;
   }

   ModbusOperationStatus status;
   if (!_tcsnicmp(source, _T("hold:"), 5))
   {
      status = transport->readHoldingRegisters(address, conversion, buffer);
   }
   else if (!_tcsnicmp(source, _T("input:"), 6))
   {
      status = transport->readInputRegisters(address, conversion, buffer);
   }
   else if (!_tcsnicmp(source, _T("coil:"), 5))
   {
      status = transport->readCoil(address, buffer);
   }
   else if (!_tcsnicmp(source, _T("discrete:"), 9))
   {
      status = transport->readDiscreteInput(address, buffer);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_MODBUS, 7, _T("Node(%s)->getMetricFromModbus(%s): invalid source"), m_name, metric);
      status = MODBUS_STATUS_PROTOCOL_ERROR;
   }
   delete transport;

   DataCollectionError result = (status == MODBUS_STATUS_SUCCESS) ? DCE_SUCCESS :
            ((status == MODBUS_STATUS_PROTOCOL_ERROR) ? DCE_NOT_SUPPORTED : DCE_COMM_ERROR);
   nxlog_debug_tag(DEBUG_TAG_DC_MODBUS, 7, _T("Node(%s)->getMetricFromModbus(%s): modbusStatus=%d result=%d"), m_name, metric, status, result);
   return result;
}

/**
 * Get metric value via BACnet. Metric is a property reference in form [device:]object-type:instance[.property][[index]].
 */
DataCollectionError Node::getMetricFromBACnet(const wchar_t *metric, wchar_t *buffer, size_t size)
{
   if (!(m_capabilities & NC_IS_BACNET) || (m_flags & NF_DISABLE_BACNET))
      return DCE_NOT_SUPPORTED;
   DataCollectionError rc = readBACnetProperty(metric, buffer, size);
   nxlog_debug_tag(DEBUG_TAG_DC_BACNET, 7, L"Node(%s)->getMetricFromBACnet(%s): rc=%d", m_name, metric, rc);
   return rc;
}

/**
 * Get metric value via EtherNet/IP protocol
 */
DataCollectionError Node::getMetricFromEtherNetIP(const TCHAR *metric, TCHAR *buffer, size_t size)
{
   if (!(m_capabilities & NC_IS_ETHERNET_IP))
      return DCE_NOT_SUPPORTED;

   if (isPortBlocked(m_eipPort, true))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_EIP, 5, _T("Node::getMetricFromEtherNetIP(%s [%u]): port %u blocked by port stop list"), m_name, m_id, m_eipPort);
      return DCE_COMM_ERROR;
   }

   DataCollectionError result;
   uint32_t eipProxy = getEffectiveEtherNetIPProxy();
   if (eipProxy != 0)
   {
      shared_ptr<Node> proxyNode = (eipProxy == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(eipProxy));
      if (proxyNode != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(ETHERNET_IP_PROXY);
         if (conn != nullptr)
         {
            InetAddress targetAddr = (eipProxy == m_id) ? InetAddress::LOOPBACK : getEffectiveEtherNetIPAddress();
            result = GetEtherNetIPAttributeViaProxy(conn, targetAddr, m_eipPort, metric, buffer, size);
         }
         else
         {
            result = DCE_COMM_ERROR;
         }
      }
      else
      {
         result = DCE_COMM_ERROR;
      }
   }
   else
   {
      result = GetEtherNetIPAttribute(getEffectiveEtherNetIPAddress(), m_eipPort, metric, 5000, buffer, size);
   }
   nxlog_debug_tag(DEBUG_TAG_DC_EIP, 7, _T("Node(%s)->getMetricFromEtherNetIP(%s): result=%d"), m_name, metric, result);
   return result;
}

/**
 * Get value for server's internal table parameter
 */
DataCollectionError Node::getInternalTable(const TCHAR *name, shared_ptr<Table> *result)
{
   DataCollectionError rc = super::getInternalTable(name, result);
   if (rc != DCE_NOT_SUPPORTED)
      return rc;
   rc = DCE_SUCCESS;

   if (!_tcsicmp(name, _T("Traffic.ObservationPoints")))
   {
      rc = GetNodeObservationPointsTable(this, result);
   }
   else if (!wcsicmp(name, L"DHCP.Scopes"))
   {
      rc = getDhcpScopeTable(result);
   }
   else if (!_tcsicmp(name, _T("Hardware.Components")))
   {
      lockProperties();
      if (m_hardwareComponents != nullptr)
      {
         auto table = make_shared<Table>();
         table->addColumn(_T("CATEGORY"), DCI_DT_STRING, _T("Category"), true);
         table->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"), true);
         table->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
         table->addColumn(_T("VENDOR"), DCI_DT_STRING, _T("Vendor"));
         table->addColumn(_T("MODEL"), DCI_DT_STRING, _T("Model"));
         table->addColumn(_T("CAPACITY"), DCI_DT_UINT64, _T("Capacity"));
         table->addColumn(_T("PART_NUMBER"), DCI_DT_STRING, _T("Part number"));
         table->addColumn(_T("SERIAL_NUMBER"), DCI_DT_STRING, _T("Serial number"));
         table->addColumn(_T("LOCATION"), DCI_DT_STRING, _T("Location"));
         table->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));

         int hcSize = m_hardwareComponents->size();
         for (int i = 0; i < hcSize; i++)
         {
            HardwareComponent *hc = m_hardwareComponents->get(i);
            table->addRow();
            table->set(0, hc->getCategoryName());
            table->set(1, hc->getIndex());
            table->set(2, hc->getType());
            table->set(3, hc->getVendor());
            table->set(4, hc->getModel());
            table->set(5, hc->getCapacity());
            table->set(6, hc->getPartNumber());
            table->set(7, hc->getSerialNumber());
            table->set(8, hc->getLocation());
            table->set(9, hc->getDescription());
         }
         *result = table;
      }
      else
      {
         rc = DCE_COLLECTION_ERROR;
      }
      unlockProperties();
   }
   else if (!wcsicmp(name, L"System.Firmware"))
   {
      auto table = make_shared<Table>();
      table->addColumn(L"COMPONENT_INDEX", DCI_DT_INT, L"Component index", true);
      table->addColumn(L"ROLE", DCI_DT_STRING, L"Role", true);
      table->addColumn(L"NAME", DCI_DT_STRING, L"Name", true);
      table->addColumn(L"PLATFORM", DCI_DT_STRING, L"Platform");
      table->addColumn(L"VERSION", DCI_DT_STRING, L"Version");
      table->addColumn(L"RAW_VERSION", DCI_DT_STRING, L"Raw version");

      lockProperties();
      for(int i = 0; i < m_firmware.size(); i++)
      {
         const FirmwareInfo *fw = m_firmware.get(i);
         table->addRow();
         table->set(0, fw->componentIndex);
         table->set(1, FirmwareRoleName(fw->role));
         table->set(2, fw->name);
         table->set(3, fw->platform);
         table->set(4, fw->version);
         table->set(5, fw->raw);
      }
      unlockProperties();
      *result = table;
   }
   else if (!_tcsicmp(name, _T("Network.Interfaces")))
   {
      auto table = make_shared<Table>();
      table->addColumn(_T("ID"), DCI_DT_UINT, _T("ID"), true);
      table->addColumn(_T("INDEX"), DCI_DT_UINT, _T("Index"));
      table->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));
      table->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
      table->addColumn(_T("ALIAS"), DCI_DT_STRING, _T("Alias"));
      table->addColumn(_T("TYPE"), DCI_DT_UINT, _T("Type"));
      table->addColumn(_T("SPEED"), DCI_DT_UINT64, _T("Speed"));
      table->addColumn(_T("MTU"), DCI_DT_UINT, _T("MTU"));
      table->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("MAC address"));
      table->addColumn(_T("IP_ADDRESSES"), DCI_DT_STRING, _T("IP addresses"));
      table->addColumn(_T("ADMIN_STATE"), DCI_DT_UINT, _T("Administrative state"));
      table->addColumn(_T("OPER_STATE"), DCI_DT_UINT, _T("Operational state"));
      table->addColumn(_T("UTILIZATION_IN"), DCI_DT_FLOAT, _T("Inbound utilization"));
      table->addColumn(_T("UTILIZATION_OUT"), DCI_DT_FLOAT, _T("Outbound utilization"));
      table->addColumn(_T("BPORT"), DCI_DT_UINT, _T("Bridge port"));
      table->addColumn(_T("LOCATION"), DCI_DT_STRING, _T("Location"));
      table->addColumn(_T("PEER_IFACE_ID"), DCI_DT_UINT, _T("Peer interface ID"));
      table->addColumn(_T("PEER_NODE_ID"), DCI_DT_UINT, _T("Peer node ID"));
      table->addColumn(_T("PEER_PROTO"), DCI_DT_UINT, _T("Peer discovery protocol"));

      TCHAR buffer[256];
      readLockChildList();
      for (int i = 0; i < getChildList().size(); i++)
      {
         const NetObj *object = getChildList().get(i);
         if (object->getObjectClass() != OBJECT_INTERFACE)
            continue;

         const Interface *iface = static_cast<const Interface*>(object);
         table->addRow();
         table->set(0, iface->getId());
         table->set(1, iface->getIfIndex());
         table->set(2, iface->getName());
         table->set(3, iface->getDescription());
         table->set(4, iface->getIfAlias());
         table->set(5, iface->getIfType());
         table->set(6, iface->getSpeed());
         table->set(7, iface->getMTU());
         table->set(8, iface->getMacAddress().toString(buffer));
         table->set(9, iface->getIpAddressListAsString());
         table->set(10, iface->getAdminState());
         table->set(11, iface->getOperState());
         if (iface->getInboundUtilization() >= 0)
            table->set(12, static_cast<float>(iface->getInboundUtilization()) / 10.0);
         if (iface->getOutboundUtilization() >= 0)
            table->set(13, static_cast<float>(iface->getOutboundUtilization()) / 10.0);
         table->set(14, iface->getBridgePortNumber());
         table->set(15, iface->getPhysicalLocation().toString(buffer, 256));
         table->set(16, iface->getPeerInterfaceId());
         table->set(17, iface->getPeerNodeId());
         table->set(18, iface->getPeerDiscoveryProtocol());
      }
      unlockChildList();
      *result = table;
   }
   else if (!_tcsicmp(name, _T("Topology.OSPF.Areas")))
   {
      if (isOSPFSupported())
      {
         auto table = make_shared<Table>();
         table->addColumn(_T("ID"), DCI_DT_STRING, _T("ID"), true);
         table->addColumn(_T("LSA"), DCI_DT_UINT, _T("LSA count"));
         table->addColumn(_T("ABR"), DCI_DT_UINT, _T("Area border router count"));
         table->addColumn(_T("ASBR"), DCI_DT_UINT, _T("AS border router count"));

         TCHAR areaId[16];
         lockProperties();
         for(int i = 0; i < m_ospfAreas.size(); i++)
         {
            OSPFArea *a = m_ospfAreas.get(i);
            table->addRow();
            table->set(0, IpToStr(a->id, areaId));
            table->set(1, a->lsaCount);
            table->set(2, a->areaBorderRouterCount);
            table->set(3, a->asBorderRouterCount);
         }
         unlockProperties();
         *result = table;
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("Topology.OSPF.Neighbors")))
   {
      if (isOSPFSupported())
      {
         auto table = make_shared<Table>();
         table->addColumn(_T("ROUTER_ID"), DCI_DT_STRING, _T("Router ID"), true);
         table->addColumn(_T("IP_ADDRESS"), DCI_DT_STRING, _T("IP address"), true);
         table->addColumn(_T("NODE_ID"), DCI_DT_UINT, _T("Node ID"));
         table->addColumn(_T("NODE_NAME"), DCI_DT_STRING, _T("Node name"));
         table->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
         table->addColumn(_T("IF_NAME"), DCI_DT_STRING, _T("Interface name"));
         table->addColumn(_T("AREA_ID"), DCI_DT_STRING, _T("Area ID"));
         table->addColumn(_T("IS_VIRTUAL"), DCI_DT_INT, _T("Is virtual"));
         table->addColumn(_T("STATE"), DCI_DT_STRING, _T("State"));

         TCHAR id[16];
         lockProperties();
         for(int i = 0; i < m_ospfNeighbors.size(); i++)
         {
            OSPFNeighbor *n = m_ospfNeighbors.get(i);
            table->addRow();
            table->set(0, IpToStr(n->routerId, id));
            table->set(1, n->ipAddress.toString());
            table->set(2, n->nodeId);
            table->set(3, GetObjectName(n->nodeId, _T("")));
            table->set(4, n->ifIndex);
            table->set(5, GetObjectName(n->ifObject, _T("")));
            table->set(6, n->isVirtual ? IpToStr(n->areaId, id) : _T(""));
            table->set(7, static_cast<int32_t>(n->isVirtual ? 1 : 0));
            table->set(8, OSPFNeighborStateToText(n->state));
         }
         unlockProperties();
         *result = table;
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("Topology.RoutingTable")))
   {
      shared_ptr<RoutingTable> rt = getCachedRoutingTable();
      if (rt != nullptr)
      {
         auto table = make_shared<Table>();
         table->addColumn(_T("ID"), DCI_DT_INT, _T("ID"), true);
         table->addColumn(_T("DEST_ADDR"), DCI_DT_UINT, _T("Destination address"));
         table->addColumn(_T("DEST_MASK"), DCI_DT_UINT, _T("Destination mask"));
         table->addColumn(_T("NEXT_HOP"), DCI_DT_UINT, _T("Next hop"));
         table->addColumn(_T("IF_INDEX"), DCI_DT_UINT, _T("Interface index"));
         table->addColumn(_T("IF_NAME"), DCI_DT_STRING, _T("Interface name"));
         table->addColumn(_T("ROUTE_TYPE"), DCI_DT_UINT, _T("Route type"));
         table->addColumn(_T("METRIC"), DCI_DT_UINT, _T("Metric"));
         table->addColumn(_T("PROTOCOL"), DCI_DT_STRING, _T("Protocol"));

         for(int i = 0; i < rt->size(); i++)
         {
            auto *r = rt->get(i);
            table->addRow();
            table->set(0, i + 1);
            table->set(1, r->destination.toString());
            table->set(2, r->destination.getMaskBits());
            table->set(3, r->nextHop.toString());
            table->set(4, r->ifIndex);
            auto iface = findInterfaceByIndex(r->ifIndex);
            table->set(5, (iface != nullptr) ? iface->getName() : _T(""));
            table->set(6, r->routeType);
            table->set(7, r->metric);
            table->set(8, r->protocol);
         }
         *result = table;
      }
      else
      {
         rc = isBridge() ? DCE_COLLECTION_ERROR : DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("Topology.SwitchForwardingDatabase")))
   {
      shared_ptr<ForwardingDatabase> fdb = getCachedSwitchForwardingDatabase();
      if (fdb != nullptr)
      {
         *result = fdb->getAsTable();
      }
      else
      {
         rc = isBridge() ? DCE_COLLECTION_ERROR : DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("Topology.WirelessStations")))
   {
      *result = wsListAsTable();
      if (*result == nullptr)
      {
         rc = isWirelessController() ? DCE_COLLECTION_ERROR : DCE_NOT_SUPPORTED;
      }
   }
   else if (m_capabilities & NC_IS_LOCAL_MGMT)
   {
      if (!_tcsicmp(name, _T("Server.AI.Providers")))
      {
         auto table = make_shared<Table>();
         GetAIProviderTable(table.get());
         *result = table;
      }
      else if (!_tcsicmp(name, _T("Server.EventProcessors")))
      {
         auto table = make_shared<Table>();
         table->addColumn(_T("ID"), DCI_DT_INT, _T("ID"), true);
         table->addColumn(_T("BINDINGS"), DCI_DT_UINT, _T("Bindings"));
         table->addColumn(_T("QUEUE_SIZE"), DCI_DT_UINT, _T("Queue Size"));
         table->addColumn(_T("AVG_WAIT_TIME"), DCI_DT_UINT, _T("Avg. Wait Time"));
         table->addColumn(_T("MAX_WAIT_TIME"), DCI_DT_UINT, _T("Max Wait Time"));
         table->addColumn(_T("PROCESSED_EVENTS"), DCI_DT_COUNTER64, _T("Processed Events"));

         StructArray<EventProcessingThreadStats> *stats = GetEventProcessingThreadStats();
         for(int i = 0; i < stats->size(); i++)
         {
            EventProcessingThreadStats *s = stats->get(i);
            table->addRow();
            table->set(0, i + 1);
            table->set(1, s->bindings);
            table->set(2, s->queueSize);
            table->set(3, s->averageWaitTime);
            table->set(4, s->maxWaitTime);
            table->set(5, s->processedEvents);
         }
         delete stats;

         *result = table;
      }
      else if (!_tcsicmp(name, _T("Server.NotificationChannels")))
      {
         auto table = make_shared<Table>();
         GetNotificationChannels(table.get());
         *result = table;
      }
      else if (!_tcsicmp(name, _T("Server.Queues")))
      {
         auto table = make_shared<Table>();
         GetAllQueueStatistics(table.get());
         *result = table;
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else
   {
      rc = DCE_NOT_SUPPORTED;
   }

   return rc;
}

/**
 * Get value for server's internal parameter
 */
DataCollectionError Node::getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size)
{
   DataCollectionError rc = super::getInternalMetric(name, buffer, size);
   if (rc != DCE_NOT_SUPPORTED)
      return rc;
   rc = DCE_SUCCESS;

   if (!_tcsicmp(name, _T("AgentStatus")))
   {
      if (m_capabilities & NC_IS_NATIVE_AGENT)
      {
         buffer[0] = (m_state & NSF_AGENT_UNREACHABLE) ? _T('1') : _T('0');
         buffer[1] = 0;
      }
      else
      {
         _tcscpy(buffer, _T("-1"));
      }
   }
   else if (!wcsnicmp(name, L"DHCP.Scope.", 11))
   {
      rc = getDhcpScopeMetric(name, buffer, size);
   }
   else if (!wcsicmp(name, L"BACnet.SystemStatus"))
   {
      if (m_bacnetSystemStatus >= 0)
         IntegerToString(m_bacnetSystemStatus, buffer);
      else
         rc = (m_capabilities & NC_IS_BACNET) ? DCE_NO_SUCH_INSTANCE : DCE_NOT_SUPPORTED;
   }
   else if (!wcsicmp(name, L"AgentTraffic.BytesReceived"))
   {
      IntegerToString(static_cast<uint64_t>(m_agentTrafficBytesReceived), buffer);
   }
   else if (!wcsicmp(name, L"AgentTraffic.BytesSent"))
   {
      IntegerToString(static_cast<uint64_t>(m_agentTrafficBytesSent), buffer);
   }
   else if (!_tcsicmp(_T("ICMP.Jitter"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::JITTER, buffer);
   }
   else if (MatchString(_T("ICMP.Jitter(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::JITTER, buffer);
   }
   else if (!_tcsicmp(_T("ICMP.PacketLoss"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::LOSS, buffer);
   }
   else if (MatchString(_T("ICMP.PacketLoss(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::LOSS, buffer);
   }
   else if (!_tcsicmp(_T("ICMP.ResponseTime.Average"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::AVERAGE, buffer);
   }
   else if (MatchString(_T("ICMP.ResponseTime.Average(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::AVERAGE, buffer);
   }
   else if (!_tcsicmp(_T("ICMP.ResponseTime.Last"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::LAST, buffer);
   }
   else if (MatchString(_T("ICMP.ResponseTime.Last(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::LAST, buffer);
   }
   else if (!_tcsicmp(_T("ICMP.ResponseTime.Max"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::MAX, buffer);
   }
   else if (MatchString(_T("ICMP.ResponseTime.Max(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::MAX, buffer);
   }
   else if (!_tcsicmp(_T("ICMP.ResponseTime.Min"), name))
   {
      rc = getIcmpStatistic(nullptr, IcmpStatFunction::MIN, buffer);
   }
   else if (MatchString(_T("ICMP.ResponseTime.Min(*)"), name, false))
   {
      rc = getIcmpStatistic(name, IcmpStatFunction::MIN, buffer);
   }
   else if (MatchString(_T("Net.IP.NextHop(*)"), name, false))
   {
      if ((m_capabilities & NC_IS_NATIVE_AGENT) || (m_capabilities & NC_IS_SNMP))
      {
         TCHAR arg[256] = _T("");
         AgentGetParameterArg(name, 1, arg, 256);
         InetAddress destAddr = InetAddress::parse(arg);
         if (destAddr.isValidUnicast())
         {
            bool isVpn;
            uint32_t ifIndex;
            InetAddress nextHop;
            InetAddress route;
            TCHAR name[MAX_OBJECT_NAME];
            if (getNextHop(m_ipAddress, destAddr, &nextHop, &route, &ifIndex, &isVpn, name))
            {
               nextHop.toString(buffer);
            }
            else
            {
               _tcscpy(buffer, _T("UNREACHABLE"));
            }
         }
         else
         {
            rc = DCE_NOT_SUPPORTED;
         }
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (MatchString(_T("NetSvc.ResponseTime(*)"), name, false))
   {
      shared_ptr<NetObj> object = objectFromParameter(name);
      if ((object != nullptr) && (object->getObjectClass() == OBJECT_NETWORKSERVICE))
      {
         IntegerToString(static_cast<NetworkService*>(object.get())->getResponseTime(), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("ReceivedSNMPTraps")))
   {
      lockProperties();
      IntegerToString(m_snmpTrapCount, buffer);
      unlockProperties();
   }
   else if (!_tcsicmp(name, _T("ReceivedSyslogMessages")))
   {
      lockProperties();
      IntegerToString(m_syslogMessageCount, buffer);
      unlockProperties();
   }
   else if (!_tcsicmp(name, _T("ZoneProxy.Assignments")))
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         IntegerToString(zone->getProxyNodeAssignments(m_id), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("ZoneProxy.State")))
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         buffer[0] = zone->isProxyNodeAvailable(m_id) ? _T('1') : _T('0');
         buffer[1] = 0;
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("ZoneProxy.ZoneUIN")))
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         IntegerToString(zone->getUIN(), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("WirelessController.APCount.Down")))
   {
      if (m_capabilities & NC_IS_WIFI_CONTROLLER)
      {
         IntegerToString(getAccessPointCount(AP_DOWN), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("WirelessController.APCount.Operational")))
   {
      if (m_capabilities & NC_IS_WIFI_CONTROLLER)
      {
         IntegerToString(getAccessPointCount(AP_UP), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("WirelessController.APCount.Total")))
   {
      if (m_capabilities & NC_IS_WIFI_CONTROLLER)
      {
         IntegerToString(getAccessPointCount(), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (!_tcsicmp(name, _T("WirelessController.APCount.Unprovisioned")))
   {
      if (m_capabilities & NC_IS_WIFI_CONTROLLER)
      {
         IntegerToString(getAccessPointCount(AP_UNPROVISIONED), buffer);
      }
      else
      {
         rc = DCE_NOT_SUPPORTED;
      }
   }
   else if (m_capabilities & NC_IS_LOCAL_MGMT)
   {
      rc = GetLocalManagementServerMetric(name, buffer, size);
   }
   else
   {
      rc = DCE_NOT_SUPPORTED;
   }

   return rc;
}

/**
 * Get metric value for client
 */
uint32_t Node::getMetricForClient(int origin, uint32_t userId, const wchar_t *name, wchar_t *buffer, size_t size)
{
   DataCollectionError rc = DCE_ACCESS_DENIED;
   switch(origin)
   {
      case DS_NATIVE_AGENT:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_AGENT))
            rc = getMetricFromAgent(name, buffer, size);
         break;
      case DS_SNMP_AGENT:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_SNMP))
            rc = getMetricFromSNMP(0, SNMP_VERSION_DEFAULT, name, buffer, size, SNMP_RAWTYPE_NONE);
         break;
      case DS_DEVICE_DRIVER:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_SNMP))
            rc = getMetricFromDeviceDriver(name, buffer, size);
         break;
      case DS_SMCLP:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_AGENT))
            rc = getMetricFromSmclp(name, buffer, size);
         break;
      case DS_NETCONF:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_DEVICE_CONFIG))
            rc = getMetricFromNetconf(name, buffer, size);
         break;
      default:
         return super::getMetricForClient(origin, userId, name, buffer, size);
   }
   return RCCFromDCIError(rc);
}

/**
 * Get list for client
 */
uint32_t Node::getListForClient(int origin, uint32_t userId, const wchar_t *name, StringList **list)
{
   DataCollectionError rc = DCE_ACCESS_DENIED;
   switch(origin)
   {
      case DS_NATIVE_AGENT:
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_AGENT))
            rc = getListFromAgent(name, list);
         break;
      default:
         return super::getListForClient(origin, userId, name, list);
   }
   return RCCFromDCIError(rc);
}

/**
 * Get table for client
 */
uint32_t Node::getTableForClient(int origin, uint32_t userId, const wchar_t *name, shared_ptr<Table> *table)
{
   DataCollectionError rc = DCE_ACCESS_DENIED;
   switch(origin)
   {
      case DS_NATIVE_AGENT:
         // Allow access to agent table Agent.SessionAgents if user has access rights for taking screenshots
         // Data from this table required by client to determine correct UI session name
         if (checkAccessRights(userId, OBJECT_ACCESS_READ_AGENT) ||
             (!_tcsicmp(name, _T("Agent.SessionAgents")) && checkAccessRights(userId, OBJECT_ACCESS_SCREENSHOT)))
            rc = getTableFromAgent(name, table);
         break;
      default:
         return super::getTableForClient(origin, userId, name, table);
   }
   return RCCFromDCIError(rc);
}

/**
 * Create NXCP message with essential object's data
 */
void Node::fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLockedEssential(msg, userId);

   msg->setField(VID_STATE_FLAGS, m_state);
   msg->setField(VID_CAPABILITIES, m_capabilities);
   msg->setField(VID_EXPECTED_CAPABILITIES, m_expectedCapabilities);
   msg->setField(VID_IP_ADDRESS, m_ipAddress);
   msg->setField(VID_PRODUCT_NAME, m_productName);
   msg->setField(VID_VENDOR, m_vendor);
   if (m_capabilities & NC_IS_ETHERNET_IP)
   {
      msg->setField(VID_CIP_DEVICE_TYPE_NAME, CIP_DeviceTypeNameFromCode(m_cipDeviceType));
   }

   if (m_radioInterfaces != nullptr)
   {
      msg->setField(VID_RADIO_COUNT, static_cast<uint16_t>(m_radioInterfaces->size()));
      uint32_t fieldId = VID_RADIO_LIST_BASE;
      for(int i = 0; i < m_radioInterfaces->size(); i++)
      {
         RadioInterfaceInfo *rif = m_radioInterfaces->get(i);
         msg->setField(fieldId++, rif->index);
         msg->setField(fieldId++, rif->name);
         msg->setField(fieldId++, rif->bssid, MAC_ADDR_LENGTH);
         msg->setField(fieldId++, rif->frequency);
         msg->setField(fieldId++, static_cast<int16_t>(rif->band));
         msg->setField(fieldId++, rif->channel);
         msg->setField(fieldId++, rif->powerDBm);
         msg->setField(fieldId++, rif->powerMW);
         msg->setField(fieldId++, rif->ssid);
         fieldId++;
      }
   }
   else
   {
      msg->setField(VID_RADIO_COUNT, static_cast<uint16_t>(0));
   }
}

/**
 * Create NXCP message with object's data
 */
void Node::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   msg->setField(VID_PRIMARY_NAME, m_primaryHostName);
   msg->setField(VID_NODE_TYPE, (INT16)m_type);
   msg->setField(VID_NODE_SUBTYPE, m_subType);
   msg->setField(VID_HYPERVISOR_TYPE, m_hypervisorType);
   msg->setField(VID_HYPERVISOR_INFO, m_hypervisorInfo);
   msg->setField(VID_PRODUCT_CODE, m_productCode);
   msg->setField(VID_PRODUCT_VERSION, m_productVersion);
   msg->setField(VID_SERIAL_NUMBER, m_serialNumber);

   msg->setField(VID_FIRMWARE_COUNT, static_cast<uint32_t>(m_firmware.size()));
   uint32_t firmwareFieldId = VID_FIRMWARE_LIST_BASE;
   for(int i = 0; i < m_firmware.size(); i++, firmwareFieldId += 10)
   {
      const FirmwareInfo *fw = m_firmware.get(i);
      msg->setField(firmwareFieldId, static_cast<int16_t>(fw->role));
      msg->setField(firmwareFieldId + 1, fw->componentIndex);
      msg->setField(firmwareFieldId + 2, fw->name);
      msg->setField(firmwareFieldId + 3, fw->platform);
      msg->setField(firmwareFieldId + 4, fw->version);
      msg->setField(firmwareFieldId + 5, fw->raw);
   }

   msg->setField(VID_AGENT_PORT, m_agentPort);
   msg->setField(VID_AGENT_CACHE_MODE, m_agentCacheMode);
   msg->setField(VID_SHARED_SECRET, m_agentSecret);
   msg->setFieldFromMBString(VID_SNMP_AUTH_OBJECT, m_snmpSecurity.getAuthName());
   msg->setFieldFromMBString(VID_SNMP_AUTH_PASSWORD, m_snmpSecurity.getAuthPassword());
   msg->setFieldFromMBString(VID_SNMP_PRIV_PASSWORD, m_snmpSecurity.getPrivPassword());
   msg->setField(VID_SNMP_USM_METHODS, (WORD)((WORD)m_snmpSecurity.getAuthMethod() | ((WORD)m_snmpSecurity.getPrivMethod() << 8)));
   msg->setField(VID_SNMP_OID, m_snmpObjectId.toString());  // String form is fine - client stores and displays it as string, and VID_SNMP_OID is also used as string in SNMP walk commands
   msg->setField(VID_SNMP_PORT, m_snmpPort);
   msg->setField(VID_SNMP_VERSION, (WORD)m_snmpVersion);
   msg->setField(VID_AGENT_VERSION, m_agentVersion);
   msg->setField(VID_AGENT_ID, m_agentId);
   msg->setField(VID_HARDWARE_ID, m_hardwareId.value(), HARDWARE_ID_LENGTH);
   msg->setField(VID_PLATFORM_NAME, m_platformName);
   msg->setField(VID_AGENT_PLATFORM_NAME, m_agentPlatformName);
   msg->setField(VID_POLLER_NODE_ID, m_pollerNode);
   msg->setField(VID_ZONE_UIN, m_zoneUIN);
   msg->setField(VID_AGENT_PROXY, m_agentProxy);
   msg->setField(VID_SNMP_PROXY, m_snmpProxy);
   msg->setField(VID_MQTT_PROXY, m_mqttProxy);
   msg->setField(VID_MODBUS_PROXY, m_modbusProxy);
   msg->setField(VID_ETHERNET_IP_PROXY, m_eipProxy);
   msg->setField(VID_ICMP_PROXY, m_icmpProxy);
   msg->setField(VID_REQUIRED_POLLS, (WORD)m_requiredPollCount);
   msg->setField(VID_SYS_NAME, CHECK_NULL_EX(m_sysName));
   msg->setField(VID_SYS_DESCRIPTION, CHECK_NULL_EX(m_sysDescription));
   msg->setField(VID_SYS_CONTACT, CHECK_NULL_EX(m_sysContact));
   msg->setField(VID_SYS_LOCATION, CHECK_NULL_EX(m_sysLocation));
   msg->setFieldFromTime(VID_BOOT_TIME, m_bootTime);
   msg->setFieldFromTime(VID_AGENT_COMM_TIME, m_lastAgentCommTime);
   msg->setField(VID_BRIDGE_BASE_ADDRESS, m_baseBridgeAddress);
   if (m_lldpNodeId != nullptr)
      msg->setField(VID_LLDP_NODE_ID, m_lldpNodeId);
   msg->setField(VID_USE_IFXTABLE, m_nUseIfXTable);
   if (m_vrrpInfo != nullptr)
   {
      msg->setField(VID_VRRP_VERSION, static_cast<uint16_t>(m_vrrpInfo->getVersion()));
      msg->setField(VID_VRRP_VR_COUNT, static_cast<uint16_t>(m_vrrpInfo->size()));
   }
   msg->setField(VID_DRIVER_NAME, m_driver->getName());
   msg->setField(VID_DRIVER_VERSION, m_driver->getVersion());
   msg->setField(VID_PHYSICAL_CONTAINER_ID, m_physicalContainer);
   msg->setField(VID_RACK_IMAGE_FRONT, m_rackImageFront);
   msg->setField(VID_RACK_IMAGE_REAR, m_rackImageRear);
   msg->setField(VID_RACK_POSITION, m_rackPosition);
   msg->setField(VID_RACK_HEIGHT, m_rackHeight);
   msg->setField(VID_SSH_PROXY, m_sshProxy);
   msg->setField(VID_SSH_LOGIN, m_sshLogin);
   msg->setField(VID_SSH_KEY_ID, m_sshKeyId);
   msg->setField(VID_SSH_PASSWORD, m_sshPassword);
   msg->setField(VID_SSH_PORT, m_sshPort);
   msg->setField(VID_NETCONF_PORT, m_netconfPort);
   msg->setField(VID_NETCONF_PROXY, m_netconfProxy);
   msg->setField(VID_VNC_PROXY, m_vncProxy);
   msg->setField(VID_VNC_PASSWORD, m_vncPassword);
   msg->setField(VID_VNC_PORT, m_vncPort);
   msg->setField(VID_PORT_ROW_COUNT, m_portRowCount);
   msg->setField(VID_PORT_NUMBERING_SCHEME, m_portNumberingScheme);
   msg->setField(VID_AGENT_COMPRESSION_MODE, m_agentCompressionMode);
   msg->setField(VID_RACK_ORIENTATION, static_cast<int16_t>(m_rackOrientation));
   msg->setField(VID_ICMP_COLLECTION_MODE, static_cast<int16_t>(m_icmpStatCollectionMode));
   msg->setFieldFromUtf8String(VID_CHASSIS_PLACEMENT, m_chassisPlacementConf);
   // Statistics of the primary address are reported only after at least one ICMP poll result is recorded
   IcmpStatCollector *collector = (isIcmpStatCollectionEnabled() && (m_icmpStatCollectors != nullptr) && m_ipAddress.isValidUnicast()) ?
            m_icmpStatCollectors->get(L"PRI") : nullptr;
   if ((collector != nullptr) && !collector->empty())
   {
      msg->setField(VID_ICMP_LAST_RESPONSE_TIME, collector->last());
      msg->setField(VID_ICMP_MIN_RESPONSE_TIME, collector->min());
      msg->setField(VID_ICMP_MAX_RESPONSE_TIME, collector->max());
      msg->setField(VID_ICMP_AVG_RESPONSE_TIME, collector->average());
      msg->setField(VID_ICMP_PACKET_LOSS, collector->packetLoss());
      msg->setField(VID_ICMP_JITTER, collector->jitter());
      msg->setField(VID_HAS_ICMP_DATA, true);
   }
   else
   {
      msg->setField(VID_HAS_ICMP_DATA, false);
   }

   msg->setField(VID_ICMP_TARGET_COUNT, m_icmpTargets.size());
   uint32_t fieldId = VID_ICMP_TARGET_LIST_BASE;
   for(int i = 0; i < m_icmpTargets.size(); i++)
      msg->setField(fieldId++, m_icmpTargets.get(i));

   msg->setField(VID_ETHERNET_IP_PORT, m_eipPort);
   if (m_eipAddress.isValidUnicast())
      msg->setField(VID_ETHERNET_IP_ADDRESS, m_eipAddress);
   if (m_capabilities & NC_IS_ETHERNET_IP)
   {
      msg->setField(VID_CIP_DEVICE_TYPE, m_cipDeviceType);
      msg->setField(VID_CIP_STATUS, m_cipStatus);
      msg->setField(VID_CIP_STATUS_TEXT, CIP_DecodeDeviceStatus(m_cipStatus));
      msg->setField(VID_CIP_EXT_STATUS_TEXT, CIP_DecodeExtendedDeviceStatus(m_cipStatus));
      msg->setField(VID_CIP_STATE, static_cast<uint16_t>(m_cipState));
      msg->setField(VID_CIP_STATE_TEXT, CIP_DeviceStateTextFromCode(m_cipState));
      msg->setField(VID_CIP_VENDOR_CODE, m_cipVendorCode);
   }

   msg->setField(VID_MODBUS_TCP_PORT, m_modbusTcpPort);
   msg->setField(VID_MODBUS_UNIT_ID, m_modbusUnitId);
   msg->setField(VID_BACNET_PORT, m_bacnetPort);
   msg->setField(VID_BACNET_DEVICE_INSTANCE, m_bacnetDeviceInstance);
   msg->setField(VID_BACNET_PROXY, m_bacnetProxy);

   msg->setField(VID_LAST_BACKUP_JOB_STATUS, static_cast<int16_t>(m_lastConfigBackupJobStatus));
   msg->setFieldFromTime(VID_LAST_BACKUP_JOB_TIME, m_lastConfigBackupJobTime);
   msg->setField(VID_LAST_BACKUP_JOB_MESSAGE, m_lastConfigBackupJobMessage);

   msg->setField(VID_RECONCILIATION_ACTIVE, (m_reconciliation != nullptr) && m_reconciliation->active);

   msg->setField(VID_CERT_MAPPING_METHOD, static_cast<int16_t>(m_agentCertMappingMethod));
   msg->setField(VID_CERT_MAPPING_DATA, m_agentCertMappingData);
   msg->setField(VID_AGENT_CERT_SUBJECT, m_agentCertSubject);
   msg->setField(VID_AGENT_TLS_MODE, static_cast<int16_t>(m_agentTlsMode));
   if (m_agentCertFingerprintSet)
   {
      TCHAR fingerprint[SHA256_DIGEST_SIZE * 2 + 1];
      msg->setField(VID_AGENT_CERT_FINGERPRINT, BinToStr(m_agentCertFingerprint, SHA256_DIGEST_SIZE, fingerprint));
   }
   else
   {
      msg->setField(VID_AGENT_CERT_FINGERPRINT, _T(""));
   }
   msg->setFieldFromUtf8String(VID_SYSLOG_CODEPAGE, m_syslogCodepage);
   msg->setFieldFromUtf8String(VID_SNMP_CODEPAGE, m_snmpCodepage);
   msg->setField(VID_OSPF_ROUTER_ID, InetAddress(m_ospfRouterId));

   msg->setField(VID_PATH_CHECK_REASON, static_cast<int16_t>(m_pathCheckResult.reason));
   msg->setField(VID_PATH_CHECK_NODE_ID, m_pathCheckResult.rootCauseNodeId);
   msg->setField(VID_PATH_CHECK_INTERFACE_ID, m_pathCheckResult.rootCauseInterfaceId);
   msg->setFieldFromTime(VID_DECOMMISSION_TIME, m_decommissionTime);

   IntegerArray<uint32_t> observationPoints;
   GetObservationPointIdsForNode(m_id, &observationPoints);
   msg->setFieldFromInt32Array(VID_OBSERVATION_POINTS, &observationPoints);

   if (m_snmpTrapSecurity != nullptr)
   {
      msg->setField(VID_SNMP_TRAP_VERSION, static_cast<uint16_t>(m_snmpTrapVersion));
      msg->setFieldFromMBString(VID_SNMP_TRAP_AUTH_OBJECT, m_snmpTrapSecurity->getAuthName());
      msg->setFieldFromMBString(VID_SNMP_TRAP_AUTH_PASSWORD, m_snmpTrapSecurity->getAuthPassword());
      msg->setFieldFromMBString(VID_SNMP_TRAP_PRIV_PASSWORD, m_snmpTrapSecurity->getPrivPassword());
      msg->setField(VID_SNMP_TRAP_USM_METHODS, static_cast<uint16_t>(static_cast<uint16_t>(m_snmpTrapSecurity->getAuthMethod()) | (static_cast<uint16_t>(m_snmpTrapSecurity->getPrivMethod()) << 8)));
   }

   msg->setField(VID_SNMP_AGENT_COUNT, m_additionalSnmpAgents.size());
   uint32_t snmpAgentFieldId = VID_SNMP_AGENT_LIST_BASE;
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++, snmpAgentFieldId += 10)
      m_additionalSnmpAgents.get(i)->fillMessage(msg, snmpAgentFieldId);
}

/**
 * Fill NXCP message with object's data - property lock is not held
 */
void Node::fillMessageUnlocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageUnlocked(msg, userId);
   msg->setField(VID_MAC_ADDR, getPrimaryMacAddress());

   int networkServiceCount = 0;
   int vpnCount = 0;
   readLockChildList();
   for (int i = 0; i < getChildList().size(); i++)
   {
      NetObj *iface = getChildList().get(i);
      if (iface->getObjectClass() == OBJECT_NETWORKSERVICE)
         networkServiceCount++;
      if (iface->getObjectClass() == OBJECT_VPNCONNECTOR)
         vpnCount++;
   }
   unlockChildList();
   msg->setField(VID_NETWORK_SERVICE_COUNT, networkServiceCount);
   msg->setField(VID_VPN_CONNECTOR_COUNT, vpnCount);
}

/**
 * Update flags
 */
void Node::updateFlags(uint32_t flags, uint32_t mask)
{
   bool wasRemoteAgent = ((m_flags & NF_EXTERNAL_GATEWAY) != 0);
   super::updateFlags(flags, mask);

   if (wasRemoteAgent && !(m_flags & NF_EXTERNAL_GATEWAY) && m_ipAddress.isValidUnicast())
   {
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
         if (zone != nullptr)
         {
            zone->addToIndex(m_ipAddress, self());
         }
         else
         {
            nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for node object %s [%u]"), m_zoneUIN, m_name, m_id);
         }
      }
      else
      {
         g_idxNodeByAddr.put(m_ipAddress, self());
      }
   }
   else if (!wasRemoteAgent && (m_flags & NF_EXTERNAL_GATEWAY) && m_ipAddress.isValidUnicast())
   {
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
         if (zone != nullptr)
         {
            zone->removeFromNodeIndex(m_ipAddress);
         }
         else
         {
            nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for node object %s [%u]"), m_zoneUIN, m_name, m_id);
         }
      }
      else
      {
         g_idxNodeByAddr.remove(m_ipAddress);
      }
   }
}

/**
 * Modify object from NXCP message
 */
uint32_t Node::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   // Change primary host name
   if (msg.isFieldExist(VID_PRIMARY_NAME))
   {
      TCHAR primaryName[MAX_DNS_NAME];
      msg.getFieldAsString(VID_PRIMARY_NAME, primaryName, MAX_DNS_NAME);

      if (_tcscmp(m_primaryHostName, primaryName))
      {
         // Property lock should not be held during name resolution (it can be done by zone proxy agent, and
         // this node can be that proxy) and when child list lock is acquired
         unlockProperties();
         InetAddress ipAddr = ResolveHostName(m_zoneUIN, primaryName);
         if (ipAddr.isValid() && !(m_flags & NF_EXTERNAL_GATEWAY))
         {
            // Check if received IP address is one of node's interface addresses
            readLockChildList();
            int i, count = getChildList().size();
            for(i = 0; i < count; i++)
            {
               NetObj *curr = getChildList().get(i);
               if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
                   static_cast<Interface*>(curr)->hasIpAddress(ipAddr))
                  break;
            }
            unlockChildList();
            if (i == count)
            {
               // Check that there is no node, subnet, or access point with same IP as we try to change
               if ((FindNodeByIP(m_zoneUIN, ipAddr) != nullptr) || (FindSubnetByIP(m_zoneUIN, ipAddr) != nullptr) || (FindAccessPointByIP(m_zoneUIN, ipAddr) != nullptr))
               {
                  lockProperties();
                  return RCC_IP_ADDRESS_CONFLICT;
               }
            }
         }
         lockProperties();

         m_primaryHostName = primaryName;
         m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL | NDF_RECHECK_CAPABILITIES;
      }
   }

   // Poller node ID
   if (msg.isFieldExist(VID_POLLER_NODE_ID))
   {
      uint32_t nodeId = msg.getFieldAsUInt32(VID_POLLER_NODE_ID);
      if (nodeId != 0)
      {
         shared_ptr<NetObj> pObject = FindObjectById(nodeId);

         // Check if received id is a valid node id
         if (pObject == nullptr)
         {
            return RCC_INVALID_OBJECT_ID;
         }
         if (pObject->getObjectClass() != OBJECT_NODE)
         {
            return RCC_INVALID_OBJECT_ID;
         }
      }
      m_pollerNode = nodeId;
   }

   // Change expected capabilities
   if (msg.isFieldExist(VID_EXPECTED_CAPABILITIES))
      m_expectedCapabilities = msg.getFieldAsUInt64(VID_EXPECTED_CAPABILITIES);

   // Change listen port of native agent
   if (msg.isFieldExist(VID_AGENT_PORT))
      m_agentPort = msg.getFieldAsUInt16(VID_AGENT_PORT);

   // Change cache mode for agent DCI
   if (msg.isFieldExist(VID_AGENT_CACHE_MODE))
      m_agentCacheMode = msg.getFieldAsInt16(VID_AGENT_CACHE_MODE);

   // Change shared secret of native agent
   if (msg.isFieldExist(VID_SHARED_SECRET))
      msg.getFieldAsString(VID_SHARED_SECRET, m_agentSecret, MAX_SECRET_LENGTH);

   // Change agent TLS connection mode
   if (msg.isFieldExist(VID_AGENT_TLS_MODE))
   {
      int16_t mode = msg.getFieldAsInt16(VID_AGENT_TLS_MODE);
      if ((mode < AGENT_TLS_MODE_DISABLED) || (mode > AGENT_TLS_MODE_REQUIRED))
         return RCC_INVALID_ARGUMENT;
      m_agentTlsMode = mode;
   }

   // Change or clear pinned agent certificate fingerprint
   if (msg.isFieldExist(VID_AGENT_CERT_FINGERPRINT))
   {
      TCHAR fingerprintText[80];
      msg.getFieldAsString(VID_AGENT_CERT_FINGERPRINT, fingerprintText, 80);
      if (fingerprintText[0] != 0)
      {
         BYTE fingerprint[SHA256_DIGEST_SIZE];
         if ((_tcslen(fingerprintText) != SHA256_DIGEST_SIZE * 2) || (StrToBin(fingerprintText, fingerprint, SHA256_DIGEST_SIZE) != SHA256_DIGEST_SIZE))
            return RCC_INVALID_ARGUMENT;
         memcpy(m_agentCertFingerprint, fingerprint, SHA256_DIGEST_SIZE);
         m_agentCertFingerprintSet = true;
      }
      else
      {
         m_agentCertFingerprintSet = false;
      }
      memset(m_mismatchedCertFingerprint, 0, SHA256_DIGEST_SIZE);   // Re-arm mismatch reporting
   }

   // Change SNMP protocol version
   if (msg.isFieldExist(VID_SNMP_VERSION))
   {
      SNMP_Version requestedVersion = static_cast<SNMP_Version>(msg.getFieldAsUInt16(VID_SNMP_VERSION));
      SNMP_Version minVersion = SNMP_VersionFromInt(
         getCustomAttributeAsUInt32(L"SysConfig:SNMP.MinVersion", static_cast<uint32_t>(g_snmpMinVersion)));
      if (requestedVersion < minVersion)
         requestedVersion = minVersion;
      m_snmpVersion = requestedVersion;
      m_snmpSecurity.setSecurityModel((m_snmpVersion == SNMP_VERSION_3) ? SNMP_SECURITY_MODEL_USM : SNMP_SECURITY_MODEL_V2C);
   }

   // Change SNMP port
   if (msg.isFieldExist(VID_SNMP_PORT))
      m_snmpPort = msg.getFieldAsUInt16(VID_SNMP_PORT);

   // Change SNMP authentication data
   if (msg.isFieldExist(VID_SNMP_AUTH_OBJECT))
   {
      char mbBuffer[256];

      msg.getFieldAsMBString(VID_SNMP_AUTH_OBJECT, mbBuffer, 256);
      if (m_snmpSecurity.getSecurityModel() == SNMP_SECURITY_MODEL_USM)
         m_snmpSecurity.setUserName(mbBuffer);
      else
         m_snmpSecurity.setCommunity(mbBuffer);

      msg.getFieldAsMBString(VID_SNMP_AUTH_PASSWORD, mbBuffer, 256);
      m_snmpSecurity.setAuthPassword(mbBuffer);

      msg.getFieldAsMBString(VID_SNMP_PRIV_PASSWORD, mbBuffer, 256);
      m_snmpSecurity.setPrivPassword(mbBuffer);

      uint16_t methods = msg.getFieldAsUInt16(VID_SNMP_USM_METHODS);
      m_snmpSecurity.setAuthMethod(static_cast<SNMP_AuthMethod>(methods & 0xFF));
      m_snmpSecurity.setPrivMethod(static_cast<SNMP_EncryptionMethod>(methods >> 8));

      if (m_snmpVersion == SNMP_VERSION_3)
         m_snmpSecurity.recalculateKeys();
   }

   // Change SNMP trap credentials
   if (msg.isFieldExist(VID_SNMP_TRAP_AUTH_OBJECT))
   {
      char mbBuffer[256];
      msg.getFieldAsMBString(VID_SNMP_TRAP_AUTH_OBJECT, mbBuffer, 256);
      if (mbBuffer[0] != 0)
      {
         // Set separate trap credentials
         if (msg.isFieldExist(VID_SNMP_TRAP_VERSION))
            m_snmpTrapVersion = static_cast<SNMP_Version>(msg.getFieldAsUInt16(VID_SNMP_TRAP_VERSION));

         delete m_snmpTrapSecurity;
         if (m_snmpTrapVersion == SNMP_VERSION_3)
         {
            char authPassword[256], privPassword[256];
            msg.getFieldAsMBString(VID_SNMP_TRAP_AUTH_PASSWORD, authPassword, 256);
            msg.getFieldAsMBString(VID_SNMP_TRAP_PRIV_PASSWORD, privPassword, 256);
            uint16_t methods = msg.getFieldAsUInt16(VID_SNMP_TRAP_USM_METHODS);
            m_snmpTrapSecurity = new SNMP_SecurityContext(mbBuffer, authPassword, privPassword,
                     static_cast<SNMP_AuthMethod>(methods & 0xFF), static_cast<SNMP_EncryptionMethod>(methods >> 8));
            m_snmpTrapSecurity->recalculateKeys();
         }
         else
         {
            m_snmpTrapSecurity = new SNMP_SecurityContext(mbBuffer);
         }
      }
      else
      {
         // Empty auth object means revert to polling credentials
         delete m_snmpTrapSecurity;
         m_snmpTrapSecurity = nullptr;
      }
   }

   // Replace list of additional SNMP agents
   if (msg.isFieldExist(VID_SNMP_AGENT_COUNT))
   {
      int count = msg.getFieldAsInt32(VID_SNMP_AGENT_COUNT);
      ObjectArray<AdditionalSnmpAgent> agents(count, 8, Ownership::True);
      uint32_t fieldId = VID_SNMP_AGENT_LIST_BASE;
      for(int i = 0; i < count; i++, fieldId += 10)
      {
         auto agent = new AdditionalSnmpAgent(msg, fieldId);
         if ((agent->getName()[0] == 0) || (agent->getPort() == 0) || (agent->getSnmpVersion() == SNMP_VERSION_DEFAULT) ||
             (agent->getIpAddress().isValid() && !agent->getIpAddress().isValidUnicast()))
         {
            delete agent;
            return RCC_INVALID_ARGUMENT;
         }
         // Names must be unique case-insensitively: primary key on node_snmp_agents is case-insensitive on some databases
         for(int j = 0; j < agents.size(); j++)
         {
            if (!wcsicmp(agents.get(j)->getName(), agent->getName()))
            {
               delete agent;
               return RCC_INVALID_ARGUMENT;
            }
         }
         agents.add(agent);
      }
      m_additionalSnmpAgents.clear();
      for(int i = 0; i < agents.size(); i++)
         m_additionalSnmpAgents.add(agents.get(i));
      agents.setOwner(Ownership::False);
   }

   // Reset SYS_SNMP_TRAP_AUTH_FAILURE rate-limit timer whenever SNMP credentials change,
   // so the next mismatched trap after a credentials update fires an event immediately.
   if (msg.isFieldExist(VID_SNMP_VERSION) || msg.isFieldExist(VID_SNMP_AUTH_OBJECT) || msg.isFieldExist(VID_SNMP_TRAP_AUTH_OBJECT) || msg.isFieldExist(VID_SNMP_AGENT_COUNT))
      m_lastSnmpTrapAuthFailureEventTime = 0;

   // Change EtherNet/IP port
   if (msg.isFieldExist(VID_ETHERNET_IP_PORT))
      m_eipPort = msg.getFieldAsUInt16(VID_ETHERNET_IP_PORT);

   // Change EtherNet/IP address
   if (msg.isFieldExist(VID_ETHERNET_IP_ADDRESS))
      m_eipAddress = msg.getFieldAsInetAddress(VID_ETHERNET_IP_ADDRESS);

   // Change proxy node
   if (msg.isFieldExist(VID_AGENT_PROXY))
      m_agentProxy = msg.getFieldAsUInt32(VID_AGENT_PROXY);

   // Change SNMP proxy node
   if (msg.isFieldExist(VID_SNMP_PROXY))
   {
      uint32_t oldProxy = m_snmpProxy;
      m_snmpProxy = msg.getFieldAsUInt32(VID_SNMP_PROXY);
      if (oldProxy != m_snmpProxy)
      {
         ThreadPoolExecute(g_mainThreadPool, this, &Node::onSnmpProxyChange, oldProxy);
      }
   }

   // Change ICMP proxy node
   if (msg.isFieldExist(VID_ICMP_PROXY))
      m_icmpProxy = msg.getFieldAsUInt32(VID_ICMP_PROXY);

   // Change EtherNet/IP proxy node
   if (msg.isFieldExist(VID_ETHERNET_IP_PROXY))
      m_eipProxy = msg.getFieldAsUInt32(VID_ETHERNET_IP_PROXY);

   // Change MQTT proxy node
   if (msg.isFieldExist(VID_MQTT_PROXY))
      m_mqttProxy = msg.getFieldAsUInt32(VID_MQTT_PROXY);

   // Change MODBUS proxy node
   if (msg.isFieldExist(VID_MODBUS_PROXY))
      m_modbusProxy = msg.getFieldAsUInt32(VID_MODBUS_PROXY);

   // Change MODBUS-TCP port
   if (msg.isFieldExist(VID_MODBUS_TCP_PORT))
      m_modbusTcpPort = msg.getFieldAsUInt16(VID_MODBUS_TCP_PORT);

   // Change MODBUS unit ID
   if (msg.isFieldExist(VID_MODBUS_UNIT_ID))
      m_modbusUnitId = msg.getFieldAsUInt16(VID_MODBUS_UNIT_ID);

   // Change BACnet port
   if (msg.isFieldExist(VID_BACNET_PORT))
   {
      uint16_t port = msg.getFieldAsUInt16(VID_BACNET_PORT);
      if (port == 0)
         return RCC_INVALID_ARGUMENT;
      m_bacnetPort = port;
   }

   // Change BACnet proxy node
   if (msg.isFieldExist(VID_BACNET_PROXY))
      m_bacnetProxy = msg.getFieldAsUInt32(VID_BACNET_PROXY);

   // Number of required polls
   if (msg.isFieldExist(VID_REQUIRED_POLLS))
      m_requiredPollCount = (int)msg.getFieldAsUInt16(VID_REQUIRED_POLLS);

   // Enable/disable usage of ifXTable
   if (msg.isFieldExist(VID_USE_IFXTABLE))
      m_nUseIfXTable = (BYTE)msg.getFieldAsUInt16(VID_USE_IFXTABLE);

   // Physical container settings
   if (msg.isFieldExist(VID_PHYSICAL_CONTAINER_ID))
   {
      m_physicalContainer = msg.getFieldAsUInt32(VID_PHYSICAL_CONTAINER_ID);
      ThreadPoolExecuteSerialized(g_mainThreadPool, PHYSICAL_BINDING_TASK_KEY, this, &Node::updatePhysicalContainerBinding);
   }
   if (msg.isFieldExist(VID_RACK_IMAGE_FRONT))
      m_rackImageFront = msg.getFieldAsGUID(VID_RACK_IMAGE_FRONT);
   if (msg.isFieldExist(VID_RACK_IMAGE_REAR))
      m_rackImageRear = msg.getFieldAsGUID(VID_RACK_IMAGE_REAR);
   if (msg.isFieldExist(VID_RACK_POSITION))
      m_rackPosition = msg.getFieldAsInt16(VID_RACK_POSITION);
   if (msg.isFieldExist(VID_RACK_HEIGHT))
      m_rackHeight = msg.getFieldAsInt16(VID_RACK_HEIGHT);
   if (msg.isFieldExist(VID_CHASSIS_PLACEMENT))
   {
      MemFree(m_chassisPlacementConf);
      m_chassisPlacementConf = msg.getFieldAsUtf8String(VID_CHASSIS_PLACEMENT);
   }

   if (msg.isFieldExist(VID_SSH_PROXY))
      m_sshProxy = msg.getFieldAsUInt32(VID_SSH_PROXY);

   if (msg.isFieldExist(VID_SSH_LOGIN))
      m_sshLogin = msg.getFieldAsSharedString(VID_SSH_LOGIN);

   if (msg.isFieldExist(VID_SSH_PASSWORD))
      m_sshPassword = msg.getFieldAsSharedString(VID_SSH_PASSWORD);

   if (msg.isFieldExist(VID_SSH_KEY_ID))
      m_sshKeyId = msg.getFieldAsUInt32(VID_SSH_KEY_ID);

   if (msg.isFieldExist(VID_SSH_PORT))
      m_sshPort = msg.getFieldAsUInt16(VID_SSH_PORT);

   if (msg.isFieldExist(VID_NETCONF_PROXY))
      m_netconfProxy = msg.getFieldAsUInt32(VID_NETCONF_PROXY);

   if (msg.isFieldExist(VID_NETCONF_PORT))
      m_netconfPort = msg.getFieldAsUInt16(VID_NETCONF_PORT);

   if (msg.isFieldExist(VID_VNC_PROXY))
      m_vncProxy = msg.getFieldAsUInt32(VID_VNC_PROXY);

   if (msg.isFieldExist(VID_VNC_PASSWORD))
      m_vncPassword = msg.getFieldAsSharedString(VID_VNC_PASSWORD);

   if (msg.isFieldExist(VID_VNC_PORT))
      m_vncPort = msg.getFieldAsUInt16(VID_VNC_PORT);

   if (msg.isFieldExist(VID_AGENT_COMPRESSION_MODE))
      m_agentCompressionMode = msg.getFieldAsInt16(VID_AGENT_COMPRESSION_MODE);

   if (msg.isFieldExist(VID_RACK_ORIENTATION))
      m_rackOrientation = static_cast<RackOrientation>(msg.getFieldAsUInt16(VID_RACK_ORIENTATION));

   if (msg.isFieldExist(VID_ICMP_COLLECTION_MODE))
   {
      switch(msg.getFieldAsInt16(VID_ICMP_COLLECTION_MODE))
      {
         case 1:
            setIcmpStatCollectionMode(IcmpStatCollectionMode::ON);
            break;
         case 2:
            setIcmpStatCollectionMode(IcmpStatCollectionMode::OFF);
            break;
         default:
            setIcmpStatCollectionMode(IcmpStatCollectionMode::DEFAULT);
            break;
      }
   }

   if (msg.isFieldExist(VID_ICMP_TARGET_COUNT))
   {
      m_icmpTargets.clear();
      int count = msg.getFieldAsInt32(VID_ICMP_TARGET_COUNT);
      uint32_t fieldId = VID_ICMP_TARGET_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         InetAddress addr = msg.getFieldAsInetAddress(fieldId++);
         if (addr.isValidUnicast() && !m_icmpTargets.hasAddress(addr))
            m_icmpTargets.add(addr);
      }
   }

   if (msg.isFieldExist(VID_CERT_MAPPING_METHOD))
   {
      auto method = static_cast<CertificateMappingMethod>(msg.getFieldAsInt16(VID_CERT_MAPPING_METHOD));
      wchar_t *data = msg.getFieldAsString(VID_CERT_MAPPING_DATA);
      uint32_t rcc = updateAgentCertificateMapping(method, data);
      MemFree(data);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   if (msg.isFieldExist(VID_SYSLOG_CODEPAGE))
   {
      msg.getFieldAsUtf8String(VID_SYSLOG_CODEPAGE, m_syslogCodepage, 16);
   }

   if (msg.isFieldExist(VID_SNMP_CODEPAGE))
   {
      msg.getFieldAsUtf8String(VID_SNMP_CODEPAGE, m_snmpCodepage, 16);
   }

   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Mapping of poll-type flag bits to JSON field names used by the "polling"
 * property group (WebAPI). Shared by Node::modifyFromJSONInternal and toJson.
 */
static const struct
{
   const char *key;
   uint32_t bit;
} s_nodePollFlags[] =
{
   { "disableAgent",            NF_DISABLE_NXCP },
   { "disableSNMP",             NF_DISABLE_SNMP },
   { "disableICMP",             NF_DISABLE_ICMP },
   { "disableSSH",              NF_DISABLE_SSH },
   { "disableNETCONF",          NF_DISABLE_NETCONF },
   { "disableVNC",              NF_DISABLE_VNC },
   { "disableSMCLPProperties",  NF_DISABLE_SMCLP_PROPERTIES },
   { "disableEtherNetIP",       NF_DISABLE_ETHERNET_IP },
   { "disableModbus",           NF_DISABLE_MODBUS_TCP },
   { "disableBACnet",           NF_DISABLE_BACNET },
   { "disable8021xStatusPoll",  NF_DISABLE_8021X_STATUS_POLL },
   { "disableRoutePoll",        NF_DISABLE_ROUTE_POLL },
   { "disableTopologyPoll",     NF_DISABLE_TOPOLOGY_POLL },
   { "disableDiscoveryPoll",    NF_DISABLE_DISCOVERY_POLL },
   { "disablePerfCount",        NF_DISABLE_PERF_COUNT },
   { "disableStatusPoll",       DCF_DISABLE_STATUS_POLL },
   { "disableConfigurationPoll", DCF_DISABLE_CONF_POLL },
   { "disableDataCollection",   DCF_DISABLE_DATA_COLLECT }
};

/**
 * Symbolic names for agent DCI cache mode and protocol compression mode.
 */
static const char *AgentCacheModeToName(int16_t mode)
{
   switch(mode)
   {
      case AGENT_CACHE_ON:
         return "on";
      case AGENT_CACHE_OFF:
         return "off";
      default:
         return "default";
   }
}

static bool AgentCacheModeFromName(const char *name, int16_t *mode)
{
   if (!stricmp(name, "default"))
      *mode = AGENT_CACHE_DEFAULT;
   else if (!stricmp(name, "on"))
      *mode = AGENT_CACHE_ON;
   else if (!stricmp(name, "off"))
      *mode = AGENT_CACHE_OFF;
   else
      return false;
   return true;
}

static const char *AgentCompressionModeToName(int16_t mode)
{
   switch(mode)
   {
      case NODE_AGENT_COMPRESSION_ENABLED:
         return "enabled";
      case NODE_AGENT_COMPRESSION_DISABLED:
         return "disabled";
      default:
         return "default";
   }
}

static bool AgentCompressionModeFromName(const char *name, int16_t *mode)
{
   if (!stricmp(name, "default"))
      *mode = NODE_AGENT_COMPRESSION_DEFAULT;
   else if (!stricmp(name, "enabled"))
      *mode = NODE_AGENT_COMPRESSION_ENABLED;
   else if (!stricmp(name, "disabled"))
      *mode = NODE_AGENT_COMPRESSION_DISABLED;
   else
      return false;
   return true;
}

/**
 * Get certificate mapping method name for JSON representation
 */
const char *CertificateMappingMethodToName(CertificateMappingMethod method)
{
   switch(method)
   {
      case MAP_CERTIFICATE_BY_SUBJECT:
         return "subject";
      case MAP_CERTIFICATE_BY_PUBKEY:
         return "publicKey";
      case MAP_CERTIFICATE_BY_TEMPLATE_ID:
         return "templateId";
      default:
         return "commonName";
   }
}

/**
 * Parse certificate mapping method name from JSON representation
 */
bool CertificateMappingMethodFromName(const char *name, CertificateMappingMethod *method)
{
   if (!stricmp(name, "subject"))
      *method = MAP_CERTIFICATE_BY_SUBJECT;
   else if (!stricmp(name, "publicKey"))
      *method = MAP_CERTIFICATE_BY_PUBKEY;
   else if (!stricmp(name, "commonName"))
      *method = MAP_CERTIFICATE_BY_CN;
   else if (!stricmp(name, "templateId"))
      *method = MAP_CERTIFICATE_BY_TEMPLATE_ID;
   else
      return false;
   return true;
}

static const char *AgentTlsModeToName(int16_t mode)
{
   switch(mode)
   {
      case AGENT_TLS_MODE_DISABLED:
         return "disabled";
      case AGENT_TLS_MODE_REQUIRED:
         return "required";
      default:
         return "allowed";
   }
}

static bool AgentTlsModeFromName(const char *name, int16_t *mode)
{
   if (!stricmp(name, "disabled"))
      *mode = AGENT_TLS_MODE_DISABLED;
   else if (!stricmp(name, "allowed"))
      *mode = AGENT_TLS_MODE_ALLOWED;
   else if (!stricmp(name, "required"))
      *mode = AGENT_TLS_MODE_REQUIRED;
   else
      return false;
   return true;
}

/**
 * Apply SNMP credential fields (authName, authMethod, privMethod, authPassword,
 * privPassword) from a JSON object onto a security context in merge-patch fashion.
 * The context's security model must already be set, as it selects whether authName
 * is stored as the community string (v1/v2c) or the USM user name (v3). Sets
 * *changed to true if any field was applied. Returns an RCC_* code.
 */
static uint32_t ApplySnmpCredentialFields(json_t *json, SNMP_SecurityContext *security, bool *changed)
{
   json_t *value = json_object_get(json, "authName");
   if (value != nullptr)
   {
      if (!json_is_string(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      const char *authName = json_is_string(value) ? json_string_value(value) : "";
      if (security->getSecurityModel() == SNMP_SECURITY_MODEL_USM)
         security->setUserName(authName);
      else
         security->setCommunity(authName);
      *changed = true;
   }

   value = json_object_get(json, "authMethod");
   if (value != nullptr)
   {
      SNMP_AuthMethod method;
      if (!json_is_string(value) || !SnmpAuthMethodFromName(json_string_value(value), &method))
         return RCC_INVALID_ARGUMENT;
      security->setAuthMethod(method);
      *changed = true;
   }

   value = json_object_get(json, "privMethod");
   if (value != nullptr)
   {
      SNMP_EncryptionMethod method;
      if (!json_is_string(value) || !SnmpPrivMethodFromName(json_string_value(value), &method))
         return RCC_INVALID_ARGUMENT;
      security->setPrivMethod(method);
      *changed = true;
   }

   value = json_object_get(json, "authPassword");
   if (value != nullptr)
   {
      if (!json_is_string(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      security->setAuthPassword(json_is_string(value) ? json_string_value(value) : "");
      *changed = true;
   }

   value = json_object_get(json, "privPassword");
   if (value != nullptr)
   {
      if (!json_is_string(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      security->setPrivPassword(json_is_string(value) ? json_string_value(value) : "");
      *changed = true;
   }

   return RCC_SUCCESS;
}

/**
 * Apply the "snmp" property group from a JSON document (WebAPI path). Mirrors the
 * SNMP-related fields of Node::modifyFromMessageInternal. Runs under the property
 * lock. Returns an RCC_* code.
 */
uint32_t Node::modifyJsonSnmpConfig(json_t *snmp)
{
   if (!json_is_object(snmp))
      return RCC_INVALID_ARGUMENT;

   bool credentialsChanged = false;

   // Version must be applied first: it selects the security model (community vs USM)
   // and therefore where the "authName" field below is stored.
   json_t *value = json_object_get(snmp, "version");
   if (value != nullptr)
   {
      if (!json_is_string(value))
         return RCC_INVALID_ARGUMENT;
      SNMP_Version version;
      if (!SnmpVersionFromName(json_string_value(value), &version))
         return RCC_INVALID_ARGUMENT;
      SNMP_Version minVersion = SNMP_VersionFromInt(
         getCustomAttributeAsUInt32(L"SysConfig:SNMP.MinVersion", static_cast<uint32_t>(g_snmpMinVersion)));
      if (version < minVersion)
         version = minVersion;
      m_snmpVersion = version;
      m_snmpSecurity.setSecurityModel((m_snmpVersion == SNMP_VERSION_3) ? SNMP_SECURITY_MODEL_USM : SNMP_SECURITY_MODEL_V2C);
      credentialsChanged = true;
   }

   if (!json_object_update_integer(snmp, "port", &m_snmpPort))
      return RCC_INVALID_ARGUMENT;

   uint32_t rcc = ApplySnmpCredentialFields(snmp, &m_snmpSecurity, &credentialsChanged);
   if (rcc != RCC_SUCCESS)
      return rcc;

   value = json_object_get(snmp, "contextName");
   if (value != nullptr)
   {
      if (!json_is_string(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      m_snmpSecurity.setContextName(json_is_string(value) ? json_string_value(value) : "");
   }

   if (credentialsChanged && (m_snmpVersion == SNMP_VERSION_3))
      m_snmpSecurity.recalculateKeys();

   if (!json_object_update_string_utf8(snmp, "codepage", m_snmpCodepage, sizeof(m_snmpCodepage)))
      return RCC_INVALID_ARGUMENT;

   value = json_object_get(snmp, "proxy");
   if (value != nullptr)
   {
      if (!json_is_integer(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      uint32_t oldProxy = m_snmpProxy;
      m_snmpProxy = static_cast<uint32_t>(json_integer_value(value));
      if (oldProxy != m_snmpProxy)
         ThreadPoolExecute(g_mainThreadPool, this, &Node::onSnmpProxyChange, oldProxy);
   }

   value = json_object_get(snmp, "settingsLocked");
   if (value != nullptr)
   {
      if (!json_is_boolean(value))
         return RCC_INVALID_ARGUMENT;
      updateFlags(json_is_true(value) ? NF_SNMP_SETTINGS_LOCKED : 0, NF_SNMP_SETTINGS_LOCKED);
   }

   // Separate SNMP trap credentials. JSON null reverts to using the polling
   // credentials; a JSON object is merge-patched onto the trap credentials,
   // creating them if they did not exist yet.
   json_t *trap = json_object_get(snmp, "trap");
   if (trap != nullptr)
   {
      if (json_is_null(trap))
      {
         delete_and_null(m_snmpTrapSecurity);
      }
      else if (json_is_object(trap))
      {
         bool newTrapSecurity = (m_snmpTrapSecurity == nullptr);
         if (newTrapSecurity)
         {
            m_snmpTrapSecurity = new SNMP_SecurityContext();
            m_snmpTrapVersion = SNMP_VERSION_2C;
         }

         // Version selects the security model (and therefore the meaning of authName)
         value = json_object_get(trap, "version");
         if (value != nullptr)
         {
            SNMP_Version trapVersion;
            if (!json_is_string(value) || !SnmpVersionFromName(json_string_value(value), &trapVersion))
               return RCC_INVALID_ARGUMENT;
            m_snmpTrapVersion = trapVersion;
         }
         if ((value != nullptr) || newTrapSecurity)
            m_snmpTrapSecurity->setSecurityModel((m_snmpTrapVersion == SNMP_VERSION_3) ? SNMP_SECURITY_MODEL_USM : SNMP_SECURITY_MODEL_V2C);

         bool trapCredentialsChanged = false;
         rcc = ApplySnmpCredentialFields(trap, m_snmpTrapSecurity, &trapCredentialsChanged);
         if (rcc != RCC_SUCCESS)
            return rcc;

         if (m_snmpTrapVersion == SNMP_VERSION_3)
            m_snmpTrapSecurity->recalculateKeys();
      }
      else
      {
         return RCC_INVALID_ARGUMENT;
      }
   }

   // Additional SNMP agents. JSON array fully replaces the existing list.
   json_t *agents = json_object_get(snmp, "agents");
   if (agents != nullptr)
   {
      if (!json_is_array(agents))
         return RCC_INVALID_ARGUMENT;

      ObjectArray<AdditionalSnmpAgent> newAgents(static_cast<int>(json_array_size(agents)), 8, Ownership::True);
      size_t i;
      json_t *element;
      json_array_foreach(agents, i, element)
      {
         AdditionalSnmpAgent *agent = AdditionalSnmpAgent::createFromJson(element, &rcc);
         if (agent == nullptr)
            return rcc;
         // Names must be unique case-insensitively: primary key on node_snmp_agents is case-insensitive on some databases
         for(int j = 0; j < newAgents.size(); j++)
         {
            if (!wcsicmp(newAgents.get(j)->getName(), agent->getName()))
            {
               delete agent;
               return RCC_INVALID_ARGUMENT;
            }
         }
         newAgents.add(agent);
      }
      m_additionalSnmpAgents.clear();
      for(int j = 0; j < newAgents.size(); j++)
         m_additionalSnmpAgents.add(newAgents.get(j));
      newAgents.setOwner(Ownership::False);
   }

   // Reset SYS_SNMP_TRAP_AUTH_FAILURE rate-limit timer whenever SNMP credentials change,
   // so the next mismatched trap after a credentials update fires an event immediately.
   if (credentialsChanged || (trap != nullptr) || (agents != nullptr))
      m_lastSnmpTrapAuthFailureEventTime = 0;

   return RCC_SUCCESS;
}

/**
 * Apply the "agent" property group from a JSON document (WebAPI path). Mirrors the
 * agent-related fields of Node::modifyFromMessageInternal. Runs under the property
 * lock. Returns an RCC_* code.
 */
uint32_t Node::modifyJsonAgentConfig(json_t *agent)
{
   if (!json_is_object(agent))
      return RCC_INVALID_ARGUMENT;

   if (!json_object_update_integer(agent, "port", &m_agentPort))
      return RCC_INVALID_ARGUMENT;

   if (!json_object_update_integer(agent, "proxy", &m_agentProxy))
      return RCC_INVALID_ARGUMENT;

   if (!json_object_update_string(agent, "sharedSecret", m_agentSecret, MAX_SECRET_LENGTH))
      return RCC_INVALID_ARGUMENT;

   json_t *value = json_object_get(agent, "cacheMode");
   if (value != nullptr)
   {
      int16_t mode;
      if (!json_is_string(value) || !AgentCacheModeFromName(json_string_value(value), &mode))
         return RCC_INVALID_ARGUMENT;
      m_agentCacheMode = mode;
   }

   value = json_object_get(agent, "compressionMode");
   if (value != nullptr)
   {
      int16_t mode;
      if (!json_is_string(value) || !AgentCompressionModeFromName(json_string_value(value), &mode))
         return RCC_INVALID_ARGUMENT;
      m_agentCompressionMode = mode;
   }

   // Mapping data is validated against resulting mapping method, so method change alone re-validates existing data
   json_t *certMappingMethod = json_object_get(agent, "certificateMappingMethod");
   json_t *certMappingData = json_object_get(agent, "certificateMappingData");
   if ((certMappingMethod != nullptr) || (certMappingData != nullptr))
   {
      CertificateMappingMethod method = m_agentCertMappingMethod;
      if ((certMappingMethod != nullptr) && (!json_is_string(certMappingMethod) || !CertificateMappingMethodFromName(json_string_value(certMappingMethod), &method)))
         return RCC_INVALID_ARGUMENT;
      if ((certMappingData != nullptr) && !json_is_string(certMappingData) && !json_is_null(certMappingData))
         return RCC_INVALID_ARGUMENT;

      uint32_t rcc;
      if (certMappingData != nullptr)
      {
         wchar_t *data = json_is_string(certMappingData) ? WideStringFromUTF8String(json_string_value(certMappingData)) : nullptr;
         rcc = updateAgentCertificateMapping(method, data);
         MemFree(data);
      }
      else
      {
         rcc = updateAgentCertificateMapping(method, m_agentCertMappingData);
      }
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   value = json_object_get(agent, "tlsMode");
   if (value != nullptr)
   {
      int16_t mode;
      if (!json_is_string(value) || !AgentTlsModeFromName(json_string_value(value), &mode))
         return RCC_INVALID_ARGUMENT;
      m_agentTlsMode = mode;
   }

   value = json_object_get(agent, "certificateFingerprint");
   if (value != nullptr)
   {
      if (!json_is_string(value) && !json_is_null(value))
         return RCC_INVALID_ARGUMENT;
      const char *fingerprintText = json_is_string(value) ? json_string_value(value) : "";
      if (*fingerprintText != 0)
      {
         BYTE fingerprint[SHA256_DIGEST_SIZE];
         if ((strlen(fingerprintText) != SHA256_DIGEST_SIZE * 2) || (StrToBinA(fingerprintText, fingerprint, SHA256_DIGEST_SIZE) != SHA256_DIGEST_SIZE))
            return RCC_INVALID_ARGUMENT;
         memcpy(m_agentCertFingerprint, fingerprint, SHA256_DIGEST_SIZE);
         m_agentCertFingerprintSet = true;
      }
      else
      {
         m_agentCertFingerprintSet = false;
      }
      memset(m_mismatchedCertFingerprint, 0, SHA256_DIGEST_SIZE);   // Re-arm mismatch reporting
   }

   uint32_t setFlags = 0, mask = 0;
   if (!json_object_update_flag(agent, "tunnelOnly", NF_AGENT_OVER_TUNNEL_ONLY, &setFlags, &mask))
      return RCC_INVALID_ARGUMENT;
   if (mask != 0)
      updateFlags(setFlags, mask);

   return RCC_SUCCESS;
}

/**
 * Set ICMP statistic collection mode, creating or destroying statistic collectors as
 * needed. Must be called with object properties locked.
 */
void Node::setIcmpStatCollectionMode(IcmpStatCollectionMode mode)
{
   m_icmpStatCollectionMode = mode;
   if (isIcmpStatCollectionEnabled())
   {
      if (m_icmpStatCollectors == nullptr)
         m_icmpStatCollectors = new StringObjectMap<IcmpStatCollector>(Ownership::True);
      if (!m_icmpStatCollectors->contains(L"PRI"))
         m_icmpStatCollectors->set(L"PRI", new IcmpStatCollector(ConfigReadInt(L"ICMP.StatisticPeriod", 60)));
   }
   else
   {
      delete_and_null(m_icmpStatCollectors);
   }
}

/**
 * ICMP statistic collection mode to JSON name
 */
static const char *IcmpStatCollectionModeToName(IcmpStatCollectionMode mode)
{
   switch(mode)
   {
      case IcmpStatCollectionMode::ON:
         return "on";
      case IcmpStatCollectionMode::OFF:
         return "off";
      default:
         return "default";
   }
}

/**
 * ICMP statistic collection mode from JSON name
 */
static bool IcmpStatCollectionModeFromName(const char *name, IcmpStatCollectionMode *mode)
{
   if (!stricmp(name, "default"))
      *mode = IcmpStatCollectionMode::DEFAULT;
   else if (!stricmp(name, "on"))
      *mode = IcmpStatCollectionMode::ON;
   else if (!stricmp(name, "off"))
      *mode = IcmpStatCollectionMode::OFF;
   else
      return false;
   return true;
}

/**
 * Update port number from a JSON object property. Field is left unchanged when the property
 * is absent. Returns false if the property is present but is not an integer in range 1..65535.
 */
static bool UpdatePortFromJson(json_t *object, const char *tag, uint16_t *port)
{
   json_t *value = json_object_get(object, tag);
   if (value == nullptr)
      return true;
   if (!json_is_integer(value))
      return false;
   json_int_t n = json_integer_value(value);
   if ((n < 1) || (n > 65535))
      return false;
   *port = static_cast<uint16_t>(n);
   return true;
}

/**
 * Apply the "ssh", "vnc", "modbus", "bacnet", "etherNetIp", "netconf" and "icmp" property groups from
 * a JSON document (WebAPI path). Mirrors the corresponding fields of
 * Node::modifyFromMessageInternal. Runs under the property lock. Returns an RCC_* code.
 */
uint32_t Node::modifyJsonProtocolGroups(json_t *json)
{
   json_t *ssh = json_object_get(json, "ssh");
   if (ssh != nullptr)
   {
      if (!json_is_object(ssh) ||
          !UpdatePortFromJson(ssh, "port", &m_sshPort) ||
          !json_object_update_integer(ssh, "proxy", &m_sshProxy) ||
          !json_object_update_integer(ssh, "keyId", &m_sshKeyId) ||
          !UpdateSharedStringFromJson(ssh, "login", &m_sshLogin) ||
          !UpdateSharedStringFromJson(ssh, "password", &m_sshPassword))
         return RCC_INVALID_ARGUMENT;
   }

   json_t *vnc = json_object_get(json, "vnc");
   if (vnc != nullptr)
   {
      if (!json_is_object(vnc) ||
          !UpdatePortFromJson(vnc, "port", &m_vncPort) ||
          !json_object_update_integer(vnc, "proxy", &m_vncProxy) ||
          !UpdateSharedStringFromJson(vnc, "password", &m_vncPassword))
         return RCC_INVALID_ARGUMENT;
   }

   json_t *modbus = json_object_get(json, "modbus");
   if (modbus != nullptr)
   {
      int32_t unitId = m_modbusUnitId;
      if (!json_is_object(modbus) ||
          !UpdatePortFromJson(modbus, "tcpPort", &m_modbusTcpPort) ||
          !json_object_update_integer(modbus, "unitId", &unitId) ||
          !json_object_update_integer(modbus, "proxy", &m_modbusProxy))
         return RCC_INVALID_ARGUMENT;
      if ((unitId < 0) || (unitId > 255))
         return RCC_INVALID_ARGUMENT;
      m_modbusUnitId = static_cast<uint16_t>(unitId);
   }

   json_t *bacnet = json_object_get(json, "bacnet");
   if (bacnet != nullptr)
   {
      if (!json_is_object(bacnet) ||
          !UpdatePortFromJson(bacnet, "port", &m_bacnetPort) ||
          !json_object_update_integer(bacnet, "proxy", &m_bacnetProxy))
         return RCC_INVALID_ARGUMENT;
   }

   json_t *eip = json_object_get(json, "etherNetIp");
   if (eip != nullptr)
   {
      if (!json_is_object(eip))
         return RCC_INVALID_ARGUMENT;

      // Address different from primary; null or empty string reverts to using primary address
      json_t *address = json_object_get(eip, "address");
      if (address != nullptr)
      {
         if (json_is_string(address) && (*json_string_value(address) != 0))
         {
            InetAddress a = InetAddress::parse(json_string_value(address));
            if (!a.isValidUnicast())
               return RCC_INVALID_ARGUMENT;
            m_eipAddress = a;
         }
         else if (json_is_string(address) || json_is_null(address))
         {
            m_eipAddress = InetAddress();
         }
         else
         {
            return RCC_INVALID_ARGUMENT;
         }
      }

      if (!UpdatePortFromJson(eip, "port", &m_eipPort) ||
          !json_object_update_integer(eip, "proxy", &m_eipProxy))
         return RCC_INVALID_ARGUMENT;
   }

   json_t *netconf = json_object_get(json, "netconf");
   if (netconf != nullptr)
   {
      if (!json_is_object(netconf) ||
          !UpdatePortFromJson(netconf, "port", &m_netconfPort) ||
          !json_object_update_integer(netconf, "proxy", &m_netconfProxy))
         return RCC_INVALID_ARGUMENT;
   }

   json_t *icmp = json_object_get(json, "icmp");
   if (icmp != nullptr)
   {
      if (!json_is_object(icmp) || !json_object_update_integer(icmp, "proxy", &m_icmpProxy))
         return RCC_INVALID_ARGUMENT;

      json_t *value = json_object_get(icmp, "statCollectionMode");
      if (value != nullptr)
      {
         IcmpStatCollectionMode mode;
         if (!json_is_string(value) || !IcmpStatCollectionModeFromName(json_string_value(value), &mode))
            return RCC_INVALID_ARGUMENT;
         setIcmpStatCollectionMode(mode);
      }

      // Additional ICMP targets. JSON array fully replaces the existing list.
      json_t *targets = json_object_get(icmp, "targets");
      if (targets != nullptr)
      {
         if (!json_is_array(targets))
            return RCC_INVALID_ARGUMENT;

         InetAddressList newTargets;
         size_t i;
         json_t *element;
         json_array_foreach(targets, i, element)
         {
            if (!json_is_string(element))
               return RCC_INVALID_ARGUMENT;
            InetAddress a = InetAddress::parse(json_string_value(element));
            if (!a.isValidUnicast())
               return RCC_INVALID_ARGUMENT;
            if (!newTargets.hasAddress(a))
               newTargets.add(a);
         }
         m_icmpTargets.clear();
         m_icmpTargets.add(newTargets);
      }
   }

   return RCC_SUCCESS;
}

/**
 * Modify physical placement from JSON property group. Must be called with property lock held; the lock
 * is released while new values are validated (see ModifyPhysicalPlacementFromJson).
 */
uint32_t Node::modifyPhysicalPlacementLocked(json_t *group, bool *changed)
{
   *changed = false;

   uint32_t containerId = m_physicalContainer;
   int16_t position = m_rackPosition;
   int16_t height = m_rackHeight;
   RackOrientation orientation = m_rackOrientation;
   uuid imageFront = m_rackImageFront;
   uuid imageRear = m_rackImageRear;
   PhysicalPlacementRef staged = { &containerId, &position, &height, &orientation, &imageFront, &imageRear };
   unlockProperties();
   uint32_t rcc = ModifyPhysicalPlacementFromJson(group, this, staged, true);
   lockProperties();
   if (rcc != RCC_SUCCESS)
      return rcc;

   PhysicalPlacementRef target = { &m_physicalContainer, &m_rackPosition, &m_rackHeight, &m_rackOrientation, &m_rackImageFront, &m_rackImageRear };
   *changed = CommitPhysicalPlacement(group, staged, target);

   // Relink at the point the container id is committed, exactly as modifyFromMessageInternal
   // does. NetObj::modifyFromJSON marks the object as modified regardless of the result code, so the
   // new container id reaches the database even when a later property of the same document is
   // rejected; a rebind deferred until after that result code would then be skipped, leaving
   // the node naming a container it is not a child of.
   if (json_object_get(group, "containerId") != nullptr)
      ThreadPoolExecuteSerialized(g_mainThreadPool, PHYSICAL_BINDING_TASK_KEY, this, &Node::updatePhysicalContainerBinding);
   return RCC_SUCCESS;
}

/**
 * Modify physical placement from JSON property group. Object is marked as modified only if new values
 * are accepted and at least one of them differs from the current one.
 */
uint32_t Node::modifyPhysicalPlacement(json_t *group, bool *changed)
{
   lockProperties();
   uint32_t rcc = modifyPhysicalPlacementLocked(group, changed);
   if (*changed)
      setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
   return rcc;
}

/**
 * Modify node from JSON document (WebAPI path). Handles primary host name, per-protocol
 * property groups ("polling", "snmp", "agent", "ssh", "vnc", "modbus", "bacnet", "etherNetIp", "netconf",
 * "icmp"), physical placement, and node level scalars; all other fields are delegated to the
 * base class implementation. Runs under the property lock (see NetObj::modifyFromJSON).
 */
uint32_t Node::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   // Change primary host name. Primary IP address is always derived from it (host name may be
   // given as a literal IP address) and is updated by the forced configuration poll below.
   json_t *primaryName = json_object_get(json, "primaryName");
   if (primaryName != nullptr)
   {
      if (!json_is_string(primaryName))
         return RCC_INVALID_ARGUMENT;

      wchar_t hostName[MAX_DNS_NAME];
      utf8_to_wchar(json_string_value(primaryName), -1, hostName, MAX_DNS_NAME);
      hostName[MAX_DNS_NAME - 1] = 0;

      if (wcscmp(m_primaryHostName, hostName))
      {
         // Property lock should not be held during name resolution (it can be done by zone proxy agent, and
         // this node can be that proxy) and when child list lock is acquired
         unlockProperties();
         InetAddress ipAddr = ResolveHostName(m_zoneUIN, hostName);
         if (ipAddr.isValid() && !(m_flags & NF_EXTERNAL_GATEWAY))
         {
            // Check if resolved IP address is one of node's interface addresses
            readLockChildList();
            int i, count = getChildList().size();
            for(i = 0; i < count; i++)
            {
               NetObj *curr = getChildList().get(i);
               if ((curr->getObjectClass() == OBJECT_INTERFACE) &&
                   static_cast<Interface*>(curr)->hasIpAddress(ipAddr))
                  break;
            }
            unlockChildList();
            if (i == count)
            {
               // Check that there is no other node, subnet, or access point with same IP
               shared_ptr<Node> conflictNode = FindNodeByIP(m_zoneUIN, ipAddr);
               if (((conflictNode != nullptr) && (conflictNode->getId() != m_id)) || (FindSubnetByIP(m_zoneUIN, ipAddr) != nullptr) || (FindAccessPointByIP(m_zoneUIN, ipAddr) != nullptr))
               {
                  lockProperties();
                  return RCC_IP_ADDRESS_CONFLICT;
               }
            }
         }
         lockProperties();

         m_primaryHostName = hostName;
         m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL | NDF_RECHECK_CAPABILITIES;
      }
   }

   json_t *polling = json_object_get(json, "polling");
   if (polling != nullptr)
   {
      if (!json_is_object(polling))
         return RCC_INVALID_ARGUMENT;

      // Poller node ID (0 = use server); when set it must reference a node object
      json_t *value = json_object_get(polling, "pollerNode");
      if (value != nullptr)
      {
         if (!json_is_integer(value) && !json_is_null(value))
            return RCC_INVALID_ARGUMENT;
         uint32_t nodeId = static_cast<uint32_t>(json_integer_value(value));
         if (nodeId != 0)
         {
            shared_ptr<NetObj> pollerObject = FindObjectById(nodeId);
            if ((pollerObject == nullptr) || (pollerObject->getObjectClass() != OBJECT_NODE))
               return RCC_INVALID_OBJECT_ID;
         }
         m_pollerNode = nodeId;
      }

      if (!json_object_update_integer(polling, "requiredPollCount", &m_requiredPollCount))
         return RCC_INVALID_ARGUMENT;

      if (!json_object_update_integer(polling, "expectedCapabilities", &m_expectedCapabilities))
         return RCC_INVALID_ARGUMENT;

      if (!json_object_update_integer(polling, "useIfXTable", &m_nUseIfXTable))
         return RCC_INVALID_ARGUMENT;

      // Poll-type flags as named booleans; only flags present in the document are changed
      json_t *flags = json_object_get(polling, "flags");
      if (flags != nullptr)
      {
         if (!json_is_object(flags))
            return RCC_INVALID_ARGUMENT;
         uint32_t setFlags = 0, mask = 0;
         for(const auto& f : s_nodePollFlags)
         {
            if (!json_object_update_flag(flags, f.key, f.bit, &setFlags, &mask))
               return RCC_INVALID_ARGUMENT;
         }
         if (mask != 0)
            updateFlags(setFlags, mask);
      }
   }

   json_t *snmp = json_object_get(json, "snmp");
   if (snmp != nullptr)
   {
      uint32_t rcc = modifyJsonSnmpConfig(snmp);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   json_t *agent = json_object_get(json, "agent");
   if (agent != nullptr)
   {
      uint32_t rcc = modifyJsonAgentConfig(agent);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }

   uint32_t protocolGroupsRCC = modifyJsonProtocolGroups(json);
   if (protocolGroupsRCC != RCC_SUCCESS)
      return protocolGroupsRCC;

   if (!json_object_update_integer(json, "mqttProxy", &m_mqttProxy))
      return RCC_INVALID_ARGUMENT;

   if (!json_object_update_string_utf8(json, "syslogCodepage", m_syslogCodepage, sizeof(m_syslogCodepage)))
      return RCC_INVALID_ARGUMENT;

   uint32_t setFlags = 0, flagMask = 0;
   if (!json_object_update_flag(json, "externalGateway", NF_EXTERNAL_GATEWAY, &setFlags, &flagMask))
      return RCC_INVALID_ARGUMENT;
   if (flagMask != 0)
      updateFlags(setFlags, flagMask);

   json_t *physicalPlacement = json_object_get(json, "physicalPlacement");
   if (physicalPlacement != nullptr)
   {
      if (!json_is_object(physicalPlacement))
         return RCC_INVALID_ARGUMENT;

      // Validate the nested chassis geometry - both its own type and every key inside it -
      // before anything is committed
      json_t *chassisPlacement = json_object_get(physicalPlacement, "chassisPlacement");
      if (chassisPlacement != nullptr)
      {
         if (!json_is_null(chassisPlacement) && !json_is_object(chassisPlacement))
            return RCC_INVALID_ARGUMENT;
         if (!json_is_null(chassisPlacement))
         {
            uint32_t rcc = ValidateChassisPlacementJson(chassisPlacement);
            if (rcc != RCC_SUCCESS)
               return rcc;
         }
      }

      bool changed;
      uint32_t rcc = modifyPhysicalPlacementLocked(physicalPlacement, &changed);
      if (rcc != RCC_SUCCESS)
         return rcc;

      if (chassisPlacement != nullptr)
      {
         if (json_is_null(chassisPlacement))
         {
            MemFree(m_chassisPlacementConf);
            m_chassisPlacementConf = nullptr;
         }
         else
         {
            // Merge onto the current geometry so a partial update does not zero the rest. A node
            // with no stored geometry has no orientation to merge onto, and an orientation of 0
            // matches neither the front nor the rear chassis view, so the node would be linked
            // under the chassis but drawn in neither. Seed the base with the front view, the
            // same default the Java ChassisPlacement class uses.
            json_t *merged = chassisPlacementToJsonLocked();
            if (merged == nullptr)
            {
               merged = json_object();
               json_object_set_new(merged, "orientation", json_integer(FRONT));
            }
            json_object_update(merged, chassisPlacement);
            char *xml = ChassisPlacementToXml(merged);
            json_decref(merged);
            MemFree(m_chassisPlacementConf);
            m_chassisPlacementConf = xml;
         }
      }
   }

   return super::modifyFromJSONInternal(json, session);
}

/**
 * Thread pool callback executed when SNMP proxy changes
 */
void Node::onSnmpProxyChange(uint32_t oldProxy)
{
   // resync data collection configuration with new proxy
   shared_ptr<NetObj> node = FindObjectById(m_snmpProxy, OBJECT_NODE);
   if (node != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP, 4, _T("Node::onSnmpProxyChange(%s [%d]): data collection sync needed for %s [%u]"), m_name, m_id, node->getName(), node->getId());
      static_cast<Node*>(node.get())->scheduleDataCollectionSyncWithAgent();
   }

   // resync data collection configuration with old proxy
   node = FindObjectById(oldProxy, OBJECT_NODE);
   if (node != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_SNMP, 4, _T("Node::onSnmpProxyChange(%s [%d]): data collection sync needed for %s [%u]"), m_name, m_id, node->getName(), node->getId());
      static_cast<Node*>(node.get())->scheduleDataCollectionSyncWithAgent();
   }
}

/**
 * Wakeup node using magic packet
 */
uint32_t Node::wakeUp()
{
   uint32_t rcc = RCC_NO_WOL_INTERFACES;

   readLockChildList();

   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if ((object->getObjectClass() == OBJECT_INTERFACE) &&
          (object->getStatus() != STATUS_UNMANAGED) &&
          static_cast<Interface*>(object)->getFirstUnicastAddressV4().isValid())
      {
         rcc = static_cast<Interface*>(object)->wakeUp();
         if (rcc == RCC_SUCCESS)
            break;
      }
   }

   // If no interface found try to find interface in unmanaged state
   if (rcc != RCC_SUCCESS)
   {
      for(int i = 0; i < getChildList().size(); i++)
      {
         NetObj *object = getChildList().get(i);
         if ((object->getObjectClass() == OBJECT_INTERFACE) &&
             (object->getStatus() == STATUS_UNMANAGED) &&
             static_cast<Interface*>(object)->getFirstUnicastAddressV4().isValid())
         {
            rcc = static_cast<Interface*>(object)->wakeUp();
            if (rcc == RCC_SUCCESS)
               break;
         }
      }
   }

   unlockChildList();
   return rcc;
}

/**
 * Get status of interface with given index from native agent
 */
void Node::getInterfaceStateFromAgent(uint32_t index, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed)
{
   TCHAR metric[128], buffer[32];

   // Get administrative status
   _sntprintf(metric, 128, _T("Net.Interface.AdminStatus(%u)"), index);
   if (getMetricFromAgent(metric, buffer, 32) == DCE_SUCCESS)
   {
      *adminState = static_cast<InterfaceAdminState>(_tcstol(buffer, nullptr, 10));

      switch(*adminState)
      {
         case IF_ADMIN_STATE_TESTING:
            *operState = IF_OPER_STATE_UNKNOWN;
            break;
         case IF_ADMIN_STATE_DOWN:
         case 0:     // Agents before 0.2.1 may return 0 instead of 2
            *operState = IF_OPER_STATE_DOWN;
            break;
         case IF_ADMIN_STATE_UP:     // Interface administratively up, check link state
            _sntprintf(metric, 128, _T("Net.Interface.Link(%u)"), index);
            if (getMetricFromAgent(metric, buffer, 32) == DCE_SUCCESS)
            {
               uint32_t linkState = _tcstoul(buffer, nullptr, 10);
               if (linkState)
               {
                  *operState = IF_OPER_STATE_UP;
                  _sntprintf(metric, 128, _T("Net.Interface.Speed(%u)"), index);
                  if (getMetricFromAgent(metric, buffer, 32) == DCE_SUCCESS)
                  {
                     *speed = _tcstoull(buffer, nullptr, 10);
                  }
               }
               else
               {
                  *operState = IF_OPER_STATE_DOWN;
               }
            }
            else
            {
               *operState = IF_OPER_STATE_UNKNOWN;
            }
            break;
         default:
            *adminState = IF_ADMIN_STATE_UNKNOWN;
            *operState = IF_OPER_STATE_UNKNOWN;
            break;
      }
   }
   else
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_UNKNOWN;
   }
}

/**
 * Add SM-CLP metrics supported by this node to provided set
 */
void Node::getSmclpMetrics(StringSet *metrics) const
{
   lockProperties();
   if (m_smclpMetrics != nullptr)
   {
      metrics->addAll(m_smclpMetrics);
      nxlog_debug_tag(_T("dc.smclp"), 6, _T("Node::getSmclpProperties(%s): added %d metrics"), m_name, m_smclpMetrics->size());
   }
   unlockProperties();
}

/**
 * Put list of supported parameters into NXCP message
 */
void Node::writeParamListToMessage(NXCPMessage *pMsg, int origin, WORD flags)
{
   lockProperties();

   ObjectArray<AgentParameterDefinition> *parameters = ((origin == DS_NATIVE_AGENT) ? m_agentParameters : ((origin == DS_DEVICE_DRIVER) ? m_driverParameters : nullptr));
   if ((flags & 0x01) && (parameters != nullptr))
   {
      pMsg->setField(VID_NUM_PARAMETERS, (UINT32)parameters->size());

      int i;
      UINT32 dwId;
      for(i = 0, dwId = VID_PARAM_LIST_BASE; i < parameters->size(); i++)
      {
         dwId += parameters->get(i)->fillMessage(pMsg, dwId);
      }
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeParamListToMessage(): sending %d parameters (origin=%d)"), m_name, parameters->size(), origin);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeParamListToMessage(): parameter list is missing (origin=%d)"), m_name, origin);
      pMsg->setField(VID_NUM_PARAMETERS, (UINT32)0);
   }

   ObjectArray<AgentTableDefinition> *tables = ((origin == DS_NATIVE_AGENT) ? m_agentTables : nullptr);
   if ((flags & 0x02) && (tables != nullptr))
   {
      pMsg->setField(VID_NUM_TABLES, (UINT32)tables->size());

      int i;
      UINT32 dwId;
      for(i = 0, dwId = VID_TABLE_LIST_BASE; i < tables->size(); i++)
      {
         dwId += tables->get(i)->fillMessage(pMsg, dwId);
      }
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeParamListToMessage(): sending %d tables (origin=%d)"), m_name, tables->size(), origin);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeParamListToMessage(): table list is missing (origin=%d)"), m_name, origin);
      pMsg->setField(VID_NUM_TABLES, (UINT32)0);
   }

   unlockProperties();
}

/**
 * Put list of supported lists into NXCP message
 */
void Node::writeListListToMessage(NXCPMessage *msg)
{
   lockProperties();

   if (m_agentLists != nullptr)
   {
      msg->setField(VID_NUM_ENUMS, static_cast<uint32_t>(m_agentLists->size()));

      uint32_t fieldId = VID_ENUM_LIST_BASE;
      for(int i = 0; i < m_agentLists->size(); i++)
      {
         m_agentLists->get(i)->fillMessage(msg, fieldId);
         fieldId += 10;
      }
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeListListToMessage(): sending %d lists"), m_name, m_agentLists->size());
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeListListToMessage(): list is missing"), m_name);
      msg->setField(VID_NUM_ENUMS, static_cast<uint32_t>(0));
   }

   unlockProperties();
}

/**
 * Put list of supported Windows performance counters into NXCP message
 */
void Node::writeWinPerfObjectsToMessage(NXCPMessage *msg)
{
   bool onDemand = ConfigReadBoolean(_T("Objects.Nodes.ReadWinPerfCountersOnDemand"), true);
   time_t now = time(nullptr);

   lockProperties();

   if (onDemand && ((m_winPerfObjects == nullptr) || (m_winPerfObjectsTimestamp < now - 14400)))
   {
      unlockProperties();

      ObjectArray<WinPerfObject> *perfObjects = nullptr;

      shared_ptr<AgentConnection> conn = getAgentConnection();
      if (conn != nullptr)
      {
         perfObjects = WinPerfObject::getWinPerfObjectsFromNode(this, conn.get());
      }

      lockProperties();
      if (perfObjects != nullptr)
      {
         delete m_winPerfObjects;
         m_winPerfObjects = perfObjects;
      }
      m_winPerfObjectsTimestamp = now;
   }

   if (m_winPerfObjects != nullptr)
   {
      msg->setField(VID_NUM_OBJECTS, static_cast<uint32_t>(m_winPerfObjects->size()));

      uint32_t id = VID_PARAM_LIST_BASE;
      for(int i = 0; i < m_winPerfObjects->size(); i++)
      {
         WinPerfObject *o = m_winPerfObjects->get(i);
         id = o->fillMessage(msg, id);
      }
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeWinPerfObjectsToMessage(): sending %d objects"), m_name, m_winPerfObjects->size());
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT, 6, _T("Node[%s]::writeWinPerfObjectsToMessage(): m_winPerfObjects == nullptr"), m_name);
      msg->setField(VID_NUM_OBJECTS, static_cast<uint32_t>(0));
   }

   unlockProperties();
}

/**
 * Open list of supported parameters for reading
 */
ObjectArray<AgentParameterDefinition> *Node::openParamList(int origin)
{
   lockProperties();
   return (origin == DS_NATIVE_AGENT) ? m_agentParameters : ((origin == DS_DEVICE_DRIVER) ? m_driverParameters : nullptr);
}

/**
 * Open list of supported tables for reading
 */
ObjectArray<AgentTableDefinition> *Node::openTableList()
{
   lockProperties();
   return m_agentTables;
}

/**
 * Open list of supported lists for reading
 */
ObjectArray<AgentListDefinition> *Node::openListList()
{
   lockProperties();
   return m_agentLists;
}

/**
 * Check status of network service
 */
UINT32 Node::checkNetworkService(UINT32 *pdwStatus, const InetAddress& ipAddr, int iServiceType,
                                WORD wPort, WORD wProto, TCHAR *pszRequest,
                                TCHAR *pszResponse, UINT32 *responseTime)
{
   UINT32 dwError = ERR_NOT_CONNECTED;
   *responseTime = 0;

   if ((m_capabilities & NC_IS_NATIVE_AGENT) &&
       (!(m_state & NSF_AGENT_UNREACHABLE)) &&
       (!(m_state & DCSF_UNREACHABLE)))
   {
      shared_ptr<AgentConnectionEx> conn = createAgentConnection();
      if (conn != nullptr)
      {
         dwError = conn->checkNetworkService(pdwStatus, ipAddr, iServiceType, wPort, wProto, pszRequest, pszResponse, responseTime);
      }
   }
   return dwError;
}

/**
 * Handler for object deletion
 */
void Node::onObjectDelete(const NetObj& object)
{
   lockProperties();
   uint32_t objectId = object.getId();
   if (objectId == m_pollerNode)
   {
      // If deleted object is our poller node, change it to default
      m_pollerNode = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): poller node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }

   // If deleted object is our proxy, change proxy to default
   if (objectId == m_snmpProxy)
   {
      uint32_t oldProxy = m_snmpProxy;
      m_snmpProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): SNMP proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
      ThreadPoolExecute(g_mainThreadPool, this, &Node::onSnmpProxyChange, oldProxy);
   }
   if (objectId == m_agentProxy)
   {
      m_agentProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): agent proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_icmpProxy)
   {
      m_icmpProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): ICMP proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_eipProxy)
   {
      m_eipProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): EtherNet/IP proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_mqttProxy)
   {
      m_mqttProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): MQTT proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_modbusProxy)
   {
      m_modbusProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): MODBUS proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_bacnetProxy)
   {
      m_bacnetProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, L"Node::onObjectDelete(%s [%u]): BACnet proxy node %s [%u] deleted", m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_sshProxy)
   {
      m_sshProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): SSH proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   if (objectId == m_netconfProxy)
   {
      m_netconfProxy = 0;
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): NETCONF proxy node %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }

   // If deleted object is our physical container
   if (objectId == m_physicalContainer)
   {
      m_physicalContainer = 0;
      // Queued rather than run here: the task takes the parent list lock and the container's child
      // list lock, which must not be acquired under the property lock (see modifyFromJSONInternal),
      // and it must not overlap a rebind already queued for this node.
      ThreadPoolExecuteSerialized(g_mainThreadPool, PHYSICAL_BINDING_TASK_KEY, this, &Node::updatePhysicalContainerBinding);
      setModified(MODIFY_NODE_PROPERTIES);
      nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 3, _T("Node::onObjectDelete(%s [%u]): physical container %s [%u] deleted"), m_name, m_id, object.getName(), objectId);
   }
   unlockProperties();

   super::onObjectDelete(object);
}

/**
 * Check node for OSPF support
 */
void Node::checkOSPFSupport(SNMP_Transport *snmp)
{
   int32_t adminStatus;
   if (SnmpGet(m_snmpVersion, snmp, { 1, 3, 6, 1, 2, 1, 14, 1, 2, 0 }, &adminStatus, sizeof(int32_t), 0) == SNMP_ERR_SUCCESS)
   {
      lockProperties();
      if (adminStatus)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::checkOSPFSupport(%s [%u]): OSPF is enabled"), m_name, m_id);
         m_capabilities |= NC_IS_OSPF;
      }
      else
      {
         m_capabilities &= ~NC_IS_OSPF;
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::checkOSPFSupport(%s [%u]): OSPF is disabled"), m_name, m_id);
      }
      unlockProperties();
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::checkOSPFSupport(%s [%u]): OSPF MIB not supported"), m_name, m_id);
   }

   if (m_capabilities & NC_IS_OSPF)
   {
      uint32_t routerId = 0;
      if (SnmpGet(m_snmpVersion, snmp, { 1, 3, 6, 1, 2, 1, 14, 1, 1, 0 }, &routerId, sizeof(int32_t), 0) == SNMP_ERR_SUCCESS)
      {
         lockProperties();
         if (m_ospfRouterId != routerId)
         {
            TCHAR buffer[16];
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::checkOSPFSupport(%s [%u]): OSPF router ID changed to %s"), m_name, m_id, IpToStr(routerId, buffer));
            m_ospfRouterId = routerId;
            setModified(MODIFY_NODE_PROPERTIES);
         }
         unlockProperties();
      }
   }
}

/**
 * Write node's OSPF data to NXCP message
 */
void Node::writeOSPFDataToMessage(NXCPMessage *msg)
{
   lockProperties();

   msg->setField(VID_OSPF_ROUTER_ID, m_ospfRouterId);

   uint32_t fieldId = VID_OSPF_AREA_LIST_BASE;
   for(OSPFArea *a : m_ospfAreas)
   {
      msg->setField(fieldId++, a->id);
      msg->setField(fieldId++, a->lsaCount);
      msg->setField(fieldId++, a->areaBorderRouterCount);
      msg->setField(fieldId++, a->asBorderRouterCount);
      fieldId += 6;
   }
   msg->setField(VID_OSPF_AREA_COUNT, m_ospfAreas.size());

   fieldId = VID_OSPF_NEIGHBOR_LIST_BASE;
   for(OSPFNeighbor *n : m_ospfNeighbors)
   {
      msg->setField(fieldId++, n->routerId);
      msg->setField(fieldId++, n->nodeId);
      msg->setField(fieldId++, n->ipAddress);
      msg->setField(fieldId++, n->ifIndex);
      msg->setField(fieldId++, n->ifObject);
      msg->setField(fieldId++, n->areaId);
      msg->setField(fieldId++, n->isVirtual);
      msg->setField(fieldId++, static_cast<uint16_t>(n->state));
      fieldId += 2;
   }
   msg->setField(VID_OSPF_NEIGHBOR_COUNT, m_ospfNeighbors.size());

   unlockProperties();
}

/**
 * Create ready to use agent connection
 */
/**
 * Update TLS tunnel support capability flag from agent connection state
 */
void Node::updateTlsTunnelCapability(bool supported)
{
   if (!supported)
      m_agentEnforcesTls = false;
   if (supported == ((m_capabilities & NC_HAS_TLS_TUNNEL) != 0))
      return;
   nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::updateTlsTunnelCapability(%s [%u]): agent %s TLS tunnel connections"),
         m_name, m_id, supported ? _T("supports") : _T("no longer supports"));
   lockProperties();
   if (supported)
      m_capabilities |= NC_HAS_TLS_TUNNEL;
   else
      m_capabilities &= ~NC_HAS_TLS_TUNNEL;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Global reverse agent tunnel mode (Agent.TLS.ReverseTunnels), applies to nodes with agent TLS mode ALLOWED
 */
#define REVERSE_TUNNEL_MODE_DISABLED   0
#define REVERSE_TUNNEL_MODE_ALLOWED    1
#define REVERSE_TUNNEL_MODE_PREFERRED  2
static int s_reverseTunnelMode = REVERSE_TUNNEL_MODE_PREFERRED;

/**
 * Update global reverse agent tunnel mode from server configuration
 */
void UpdateAgentReverseTunnelMode()
{
   int mode = ConfigReadInt(L"Agent.TLS.ReverseTunnels", REVERSE_TUNNEL_MODE_PREFERRED);
   if ((mode < REVERSE_TUNNEL_MODE_DISABLED) || (mode > REVERSE_TUNNEL_MODE_PREFERRED))
      mode = REVERSE_TUNNEL_MODE_PREFERRED;
   s_reverseTunnelMode = mode;
   nxlog_debug_tag(DEBUG_TAG_AGENT, 2, L"Reverse agent TLS tunnel mode set to %s",
      (mode == REVERSE_TUNNEL_MODE_DISABLED) ? L"DISABLED" : ((mode == REVERSE_TUNNEL_MODE_ALLOWED) ? L"ALLOWED" : L"PREFERRED"));
}

/**
 * Establish reverse (server-initiated) TLS tunnel to the node's agent if node settings allow it.
 * Returns tunnel or null pointer. Sets *legacyAllowed to false if fallback to legacy
 * connection should not be attempted. For nodes with agent TLS mode ALLOWED, global
 * reverse tunnel mode decides if tunnel is used: never (DISABLED), only if agent rejected
 * legacy connection (ALLOWED), or whenever agent supports TLS tunnels (PREFERRED).
 */
shared_ptr<AgentTunnel> Node::establishReverseAgentTunnel(bool *legacyAllowed)
{
   *legacyAllowed = (m_agentTlsMode != AGENT_TLS_MODE_REQUIRED);

   if (m_agentTlsMode == AGENT_TLS_MODE_DISABLED)
      return shared_ptr<AgentTunnel>();

   if (m_agentTlsMode == AGENT_TLS_MODE_ALLOWED)
   {
      int mode = s_reverseTunnelMode;
      if (mode == REVERSE_TUNNEL_MODE_DISABLED)
      {
         if (m_agentEnforcesTls)
            nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::establishReverseAgentTunnel(%s [%u]): agent requires TLS but reverse tunnels are disabled by server configuration (only agent-initiated tunnel can be used)", m_name, m_id);
         return shared_ptr<AgentTunnel>();
      }
      if ((mode == REVERSE_TUNNEL_MODE_ALLOWED) && !m_agentEnforcesTls)
         return shared_ptr<AgentTunnel>();
      if ((mode == REVERSE_TUNNEL_MODE_PREFERRED) && !(m_capabilities & NC_HAS_TLS_TUNNEL))
         return shared_ptr<AgentTunnel>();
   }

   if (m_flags & NF_AGENT_OVER_TUNNEL_ONLY)
      return shared_ptr<AgentTunnel>();  // Direct connections to agent are disabled

   if (getEffectiveAgentProxy() != 0)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::establishReverseAgentTunnel(%s [%u]): TLS tunnel connections through agent proxy are not supported"), m_name, m_id);
      return shared_ptr<AgentTunnel>();
   }

   InetAddress addr = m_ipAddress;
   if ((m_capabilities & NC_IS_LOCAL_MGMT) && (g_mgmtAgentAddress[0] != 0))
      addr = InetAddress::resolveHostName(g_mgmtAgentAddress);
   if (!addr.isValidUnicast() && !((m_capabilities & NC_IS_LOCAL_MGMT) && addr.isLoopback()))
      return shared_ptr<AgentTunnel>();

   // Serialize tunnel establishment per node
   LockGuard lockGuard(m_reverseTunnelLock);

   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(m_id);
   if (tunnel != nullptr)
      return tunnel;  // Tunnel was established concurrently

   BYTE expectedFingerprint[SHA256_DIGEST_SIZE];
   lockProperties();
   bool checkFingerprint = m_agentCertFingerprintSet;
   if (checkFingerprint)
      memcpy(expectedFingerprint, m_agentCertFingerprint, SHA256_DIGEST_SIZE);
   unlockProperties();

   BYTE actualFingerprint[SHA256_DIGEST_SIZE];
   AgentTunnelEstablishmentStatus status;
   shared_ptr<OutboundAgentTunnel> newTunnel = OutboundAgentTunnel::establish(addr, m_agentPort, m_id, m_zoneUIN,
         checkFingerprint ? expectedFingerprint : nullptr, actualFingerprint, &status, SetupAgentTunnelTlsContext, UnregisterOutboundTunnel);
   if (newTunnel == nullptr)
   {
      if (status == AgentTunnelEstablishmentStatus::CERTIFICATE_MISMATCH)
      {
         *legacyAllowed = false;  // Possible MITM, do not fall back to legacy connection
         TCHAR expectedText[SHA256_DIGEST_SIZE * 2 + 1], actualText[SHA256_DIGEST_SIZE * 2 + 1];
         BinToStr(expectedFingerprint, SHA256_DIGEST_SIZE, expectedText);
         BinToStr(actualFingerprint, SHA256_DIGEST_SIZE, actualText);
         nxlog_debug_tag(DEBUG_TAG_AGENT, 3, _T("Node::establishReverseAgentTunnel(%s [%u]): agent certificate fingerprint mismatch (expected %s, actual %s)"),
               m_name, m_id, expectedText, actualText);

         // Report each mismatched certificate only once to avoid event flooding on connection retries
         lockProperties();
         bool reportMismatch = memcmp(m_mismatchedCertFingerprint, actualFingerprint, SHA256_DIGEST_SIZE) != 0;
         if (reportMismatch)
            memcpy(m_mismatchedCertFingerprint, actualFingerprint, SHA256_DIGEST_SIZE);
         unlockProperties();
         if (reportMismatch)
         {
            EventBuilder(EVENT_AGENT_TLS_CERT_MISMATCH, m_id)
               .param(_T("expectedFingerprint"), expectedText)
               .param(_T("actualFingerprint"), actualText)
               .param(_T("ipAddress"), addr)
               .post();
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::establishReverseAgentTunnel(%s [%u]): cannot establish TLS tunnel (status=%d)"),
               m_name, m_id, static_cast<int>(status));
      }
      return shared_ptr<AgentTunnel>();
   }

   lockProperties();
   memset(m_mismatchedCertFingerprint, 0, SHA256_DIGEST_SIZE);   // Re-arm mismatch reporting
   unlockProperties();

   if (!checkFingerprint)
   {
      // Pin agent certificate fingerprint on first successful TLS connection
      lockProperties();
      memcpy(m_agentCertFingerprint, actualFingerprint, SHA256_DIGEST_SIZE);
      m_agentCertFingerprintSet = true;
      setModified(MODIFY_NODE_PROPERTIES);
      unlockProperties();

      TCHAR fingerprintText[SHA256_DIGEST_SIZE * 2 + 1];
      BinToStr(actualFingerprint, SHA256_DIGEST_SIZE, fingerprintText);
      nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::establishReverseAgentTunnel(%s [%u]): agent certificate fingerprint %s pinned"), m_name, m_id, fingerprintText);
      EventBuilder(EVENT_AGENT_TLS_CERT_PINNED, m_id)
         .param(_T("fingerprint"), fingerprintText)
         .param(_T("ipAddress"), addr)
         .post();
   }

   return RegisterOutboundTunnel(newTunnel);
}

/**
 * Read agent configuration of given type. Reads from agent if possible (updating cached copy),
 * otherwise falls back to cached copy stored in database. On success *content is set to allocated
 * configuration text (caller is responsible for freeing it), and *cacheTime is set to time when cached
 * copy was last updated, or 0 if configuration was read directly from agent.
 */
uint32_t Node::readAgentConfiguration(AgentConfigType type, char **content, time_t *cacheTime)
{
   *content = nullptr;
   *cacheTime = 0;

   uint32_t rcc;
   shared_ptr<AgentConnectionEx> conn = createAgentConnection();
   if (conn != nullptr)
   {
      rcc = (type == AgentConfigType::MASTER_FILE) ? conn->readConfigFile(content) : conn->readEffectiveConfig(content);
      if (rcc == ERR_SUCCESS)
      {
         updateAgentConfigCache(type, *content);
         return ERR_SUCCESS;
      }
      if (rcc == ERR_ACCESS_DENIED)
         return rcc;
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::readAgentConfiguration(%s [%u]): cannot read configuration from agent (%s), trying cached copy", m_name, m_id, AgentErrorCodeToText(rcc));
   }
   else
   {
      rcc = ERR_NOT_CONNECTED;
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::readAgentConfiguration(%s [%u]): agent connection not available, trying cached copy", m_name, m_id);
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT update_time,content FROM agent_config_cache WHERE node_id=? AND config_type=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            *cacheTime = DBGetFieldTime(hResult, 0, 0);
            *content = DBGetFieldUTF8(hResult, 0, 1, nullptr, 0);
            if (*content == nullptr)
               *content = MemCopyStringA("");
            rcc = ERR_SUCCESS;
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Update cached copy of agent configuration. Content is rewritten only when changed, timestamp is always updated.
 */
void Node::updateAgentConfigCache(AgentConfigType type, const char *content)
{
   if (content == nullptr)
      return;

   BYTE hash[MD5_DIGEST_SIZE];
   CalculateMD5Hash(content, strlen(content), hash);
   wchar_t hashText[MD5_DIGEST_SIZE * 2 + 1];
   BinToStr(hash, MD5_DIGEST_SIZE, hashText);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   bool exists = false;
   wchar_t storedHash[64] = L"";
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT content_hash FROM agent_config_cache WHERE node_id=? AND config_type=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            exists = true;
            DBGetField(hResult, 0, 0, storedHash, 64);
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }

   if (!exists)
   {
      hStmt = DBPrepare(hdb, L"INSERT INTO agent_config_cache (node_id,config_type,update_time,content_hash,content) VALUES (?,?,?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int64_t>(time(nullptr)));
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, hashText, DB_BIND_STATIC);
         DBBind(hStmt, 5, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, content, DB_BIND_STATIC);
         DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
   }
   else if (wcscmp(storedHash, hashText))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 6, L"Node::updateAgentConfigCache(%s [%u]): cached %s configuration updated", m_name, m_id,
            (type == AgentConfigType::MASTER_FILE) ? L"master" : L"effective");
      hStmt = DBPrepare(hdb, L"UPDATE agent_config_cache SET update_time=?,content_hash=?,content=? WHERE node_id=? AND config_type=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int64_t>(time(nullptr)));
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, hashText, DB_BIND_STATIC);
         DBBind(hStmt, 3, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, content, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
         DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
   }
   else
   {
      hStmt = DBPrepare(hdb, L"UPDATE agent_config_cache SET update_time=? WHERE node_id=? AND config_type=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int64_t>(time(nullptr)));
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(type));
         DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
   }

   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Create agent connection
 */
shared_ptr<AgentConnectionEx> Node::createAgentConnection(bool sendServerId)
{
   if (!(m_capabilities & NC_IS_NATIVE_AGENT) ||
       (m_flags & NF_DISABLE_NXCP) ||
       ((m_state & NSF_AGENT_UNREACHABLE) && (m_pollCountAgent == 0)) ||
       (m_status == STATUS_UNMANAGED) ||
       m_isDeleteInitiated)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::createAgentConnection(%s [%u]): connection to agent is not possible (status=%d flags=0x%08x)"), m_name, m_id, m_status, m_flags);
      return shared_ptr<AgentConnectionEx>();
   }

   // Check port stop list for agent port (only applies to direct connections, not tunnels)
   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(m_id);
   if ((tunnel == nullptr) && isPortBlocked(m_agentPort, true))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::createAgentConnection(%s [%u]): port %u blocked by port stop list"), m_name, m_id, m_agentPort);
      return shared_ptr<AgentConnectionEx>();
   }

   bool legacyAllowed = true;
   if (tunnel == nullptr)
      tunnel = establishReverseAgentTunnel(&legacyAllowed);

   shared_ptr<AgentConnectionEx> conn;
   if (tunnel != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::createAgentConnection(%s [%u]): using agent tunnel"), m_name, m_id);
      conn = make_shared<AgentConnectionEx>(m_id, tunnel, m_agentSecret, isAgentCompressionAllowed());
   }
   else if (!legacyAllowed)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::createAgentConnection(%s [%u]): TLS connection required but tunnel cannot be established"), m_name, m_id);
      return shared_ptr<AgentConnectionEx>();
   }
   else
   {
      InetAddress addr = m_ipAddress;
      if ((m_capabilities & NC_IS_LOCAL_MGMT) && (g_mgmtAgentAddress[0] != 0))
      {
         // If node is local management node and external agent address is set, use it instead of node's primary IP address
         addr = InetAddress::resolveHostName(g_mgmtAgentAddress);
         if (addr.isValid())
         {
            nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::createAgentConnection(%s [%u]): using external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::createAgentConnection(%s [%u]): cannot resolve external agent address %s"), m_name, m_id, g_mgmtAgentAddress);
         }
      }
      if ((!addr.isValidUnicast() && !((m_capabilities & NC_IS_LOCAL_MGMT) && addr.isLoopback())) || (m_flags & NF_AGENT_OVER_TUNNEL_ONLY))
      {
         nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::createAgentConnection(%s [%u]): %s and there are no active tunnels"), m_name, m_id,
                  (m_flags & NF_AGENT_OVER_TUNNEL_ONLY) ? _T("direct agent connections are disabled") : _T("node primary IP is invalid"));
         return shared_ptr<AgentConnectionEx>();
      }
      conn = make_shared<AgentConnectionEx>(m_id, addr, m_agentPort, m_agentSecret, isAgentCompressionAllowed());
      if (!setAgentProxy(conn.get()))
      {
         return shared_ptr<AgentConnectionEx>();
      }
   }
   conn->setCommandTimeout(g_agentCommandTimeout);
   conn->setConnectionTimeout(g_agentConnectionTimeout);
   conn->setConnectionRetries(g_agentConnectionRetries);
   uint32_t errorCode, socketErrorCode;
   if (!conn->connect(g_serverKey, &errorCode, &socketErrorCode, sendServerId ? g_serverId : 0))
   {
      conn.reset();
      if ((errorCode == ERR_TLS_REQUIRED) && (tunnel == nullptr) && (m_agentTlsMode != AGENT_TLS_MODE_DISABLED))
      {
         // Agent enforces TLS connections; record capability and retry through TLS tunnel
         nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::createAgentConnection(%s [%u]): agent requires TLS connection, retrying through TLS tunnel"), m_name, m_id);
         updateTlsTunnelCapability(true);
         m_agentEnforcesTls = true;

         tunnel = establishReverseAgentTunnel(&legacyAllowed);
         if (tunnel != nullptr)
         {
            conn = make_shared<AgentConnectionEx>(m_id, tunnel, m_agentSecret, isAgentCompressionAllowed());
            conn->setCommandTimeout(g_agentCommandTimeout);
            conn->setConnectionTimeout(g_agentConnectionTimeout);
            conn->setConnectionRetries(g_agentConnectionRetries);
            if (!conn->connect(g_serverKey, &errorCode, &socketErrorCode, sendServerId ? g_serverId : 0))
               conn.reset();
         }
      }
      if (conn == nullptr)
      {
         wchar_t errorText[256];
         nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::createAgentConnection(%s [%u]): connect failed, error = \"%d %s\", socket error = \"%s\""),
            m_name, m_id, errorCode, AgentErrorCodeToText(errorCode), GetSocketErrorText(socketErrorCode, errorText, 256));
      }
   }
   if (conn != nullptr)
   {
      setLastAgentCommTime();
      updateTlsTunnelCapability(conn->isTlsTunnelSupported());
   }
   nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::createAgentConnection(%s [%u]): conn=%p"), m_name, m_id, conn.get());
   return conn;
}

/**
 * Get agent connection. It may or may not be primary connection.
 * File transfers and other long running oprations should be avoided.
 */
shared_ptr<AgentConnectionEx> Node::getAgentConnection(bool forcePrimary)
{
   if (m_status == STATUS_UNMANAGED)
      return shared_ptr<AgentConnectionEx>();

   shared_ptr<AgentConnectionEx> conn;

   bool success;
   int retryCount = 5;
   while(--retryCount >= 0)
   {
      success = m_agentMutex.tryLock();
      if (success)
      {
         if (connectToAgent())
         {
            conn = m_agentConnection;
         }
         m_agentMutex.unlock();
         break;
      }
      ThreadSleepMs(50);
   }

   if (!success && !forcePrimary)
   {
      // was unable to obtain lock on primary connection
      nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::getAgentConnection(%s [%d]): cannot obtain lock on primary connection"), m_name, (int)m_id);
      conn = createAgentConnection(false);
   }

   return conn;
}

/**
 * Skip nop()-based proxy connection validation if a successful message was
 * received from the agent within this many seconds. Recent traffic is stronger
 * proof of liveness than a keepalive RTT, and avoids tearing down a fleet-shared
 * connection because of transient scheduling jitter on the server side.
 */
#define PROXY_VALIDATION_FRESHNESS_THRESHOLD 5

/**
 * Compute exponential backoff (in seconds) before the next proxy reconnect attempt
 * is allowed. Returns 0 for failureCount == 0 (immediate retry permitted), then
 * 1, 2, 4, 8, 16, 32, capping at 60 seconds.
 */
static inline uint32_t ProxyReconnectBackoff(uint32_t failureCount)
{
   if (failureCount == 0)
      return 0;
   if (failureCount >= 7)
      return 60;
   return 1U << (failureCount - 1);
}

/**
 * Acquire SNMP proxy agent connection
 */
shared_ptr<AgentConnectionEx> Node::acquireProxyConnection(ProxyType type, bool validate)
{
   if (!m_proxyConnections[type].timedLock(4000))
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::acquireProxyConnection(%s [%u] type=%d): cannot acquire lock on proxy connection"), m_name, m_id, (int)type);
      return shared_ptr<AgentConnectionEx>();
   }

   shared_ptr<AgentConnectionEx> conn = m_proxyConnections[type].get();
   if ((conn != nullptr) && !conn->isConnected())
   {
      conn.reset();
      m_proxyConnections[type].set(shared_ptr<AgentConnectionEx>());
      nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::acquireProxyConnection(%s [%u] type=%d): existing agent connection dropped"), m_name, m_id, (int)type);
   }
   else if ((conn != nullptr) && (m_agentTlsMode == AGENT_TLS_MODE_REQUIRED) && !conn->isOverTunnel())
   {
      // Connection was established without TLS before agent TLS mode was changed to REQUIRED
      // (it is closed when last user releases it)
      conn.reset();
      m_proxyConnections[type].set(shared_ptr<AgentConnectionEx>());
      nxlog_debug_tag(DEBUG_TAG_AGENT, 4, L"Node::acquireProxyConnection(%s [%u] type=%d): existing non-TLS agent connection dropped because TLS connection is required", m_name, m_id, (int)type);
   }

   time_t now = time(nullptr);

   if ((conn != nullptr) && validate)
   {
      time_t lastCmd = conn->getLastCommandTime();
      if ((lastCmd != 0) && (now - lastCmd <= PROXY_VALIDATION_FRESHNESS_THRESHOLD))
      {
         nxlog_debug_tag(DEBUG_TAG_AGENT, 7, _T("Node::acquireProxyConnection(%s [%u] type=%d): skipping validation, last activity %d seconds ago"),
                  m_name, m_id, (int)type, (int)(now - lastCmd));
      }
      else
      {
         uint32_t rcc = conn->nop();
         if (rcc == ERR_SUCCESS)
         {
            nxlog_debug_tag(DEBUG_TAG_AGENT, 6, _T("Node::acquireProxyConnection(%s [%u] type=%d): existing agent connection passed validation"), m_name, m_id, (int)type);
         }
         else
         {
            conn.reset();
            m_proxyConnections[type].set(shared_ptr<AgentConnectionEx>());
            nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::acquireProxyConnection(%s [%u] type=%d): existing agent connection failed validation (RCC=%u) and dropped"),
                     m_name, m_id, (int)type, rcc);
         }
      }
   }

   if (conn == nullptr)
   {
      uint32_t backoff = ProxyReconnectBackoff(m_proxyConnections[type].getFailureCount());
      if (now - m_proxyConnections[type].getLastConnectTime() > static_cast<time_t>(backoff))
      {
         conn = createAgentConnection();
         if ((conn != nullptr) && conn->isMasterServer())
         {
            m_proxyConnections[type].set(conn);
            m_proxyConnections[type].resetReconnectThrottle();
            nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::acquireProxyConnection(%s [%u] type=%d): new agent connection created"), m_name, m_id, (int)type);
         }
         else
         {
            if (conn != nullptr)
            {
               nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::acquireProxyConnection(%s [%u] type=%d): server does not have master access to agent"), m_name, m_id, (int)type);
               conn.reset();
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::acquireProxyConnection(%s [%u] type=%d): cannot create new agent connection"), m_name, m_id, (int)type);
            }
            m_proxyConnections[type].incrementFailureCount();
            m_proxyConnections[type].setLastConnectTime(now);
            nxlog_debug_tag(DEBUG_TAG_AGENT, 5, _T("Node::acquireProxyConnection(%s [%u] type=%d): reconnect failure count %u, next attempt in %u seconds"),
                     m_name, m_id, (int)type, m_proxyConnections[type].getFailureCount(), ProxyReconnectBackoff(m_proxyConnections[type].getFailureCount()));
         }
      }
   }

   m_proxyConnections[type].unlock();
   return conn;
}

/**
 * Set node's primary IP address.
 * Assumed that all necessary locks already in place
 */
void Node::setPrimaryIPAddress(const InetAddress& addr)
{
   if (addr.equals(m_ipAddress))
      return;

   InetAddress oldIpAddr = m_ipAddress;
   m_ipAddress = addr;
   if (!(m_flags & NF_EXTERNAL_GATEWAY))
   {
      UpdateNodeIndex(oldIpAddr, addr, self());
      if (!(m_capabilities & (NC_IS_NATIVE_AGENT | NC_IS_SNMP | NC_IS_ETHERNET_IP)))
      {
         unlockProperties(); // to avoid deadlock
         readLockChildList();
         for (int i = 0; i < getChildList().size(); i++)
         {
            NetObj *iface = getChildList().get(i);
            if (iface->getObjectClass() == OBJECT_INTERFACE && static_cast<Interface*>(iface)->isPseudoInterface())
            {
               static_cast<Interface*>(iface)->setIpAddress(m_ipAddress);
            }
         }
         unlockChildList();
         lockProperties();
      }
   }

   setModified(MODIFY_NODE_PROPERTIES);
}

/**
 * Change node's IP address.
 *
 * @param ipAddr new IP address
 */
void Node::changeIPAddress(const InetAddress& ipAddr)
{
   _pollerLock();

   lockProperties();

   // check if primary name is an IP address
   if (InetAddress::resolveHostName(m_primaryHostName).equals(m_ipAddress))
   {
      TCHAR ipAddrText[64];
      m_ipAddress.toString(ipAddrText);
      if (!_tcscmp(ipAddrText, m_primaryHostName))
         m_primaryHostName = ipAddr.toString();

      // If node name is the old IP address, update it to the new one
      if (!wcscmp(ipAddrText, m_name))
      {
         ipAddr.toString(m_name);
         setModified(MODIFY_COMMON_PROPERTIES);
      }

      setPrimaryIPAddress(ipAddr);
      m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL | NDF_RECHECK_CAPABILITIES;

      // Change status of node and all it's children to UNKNOWN, keeping unmanaged objects unmanaged
      if (m_status != STATUS_UNMANAGED)
         m_status = STATUS_UNKNOWN;
      readLockChildList();
      for(int i = 0; i < getChildList().size(); i++)
      {
         NetObj *object = getChildList().get(i);
         object->resetStatus();
         if ((object->getObjectClass() == OBJECT_INTERFACE) && static_cast<Interface*>(object)->isPseudoInterface())
         {
            static_cast<Interface*>(object)->setIpAddress(ipAddr);
         }
      }
      unlockChildList();

      setModified(MODIFY_NODE_PROPERTIES);
   }
   unlockProperties();

   agentLock();
   deleteAgentConnection();
   agentUnlock();

   _pollerUnlock();
}

/**
 * Change node's zone
 */
void Node::changeZone(UINT32 newZoneUIN)
{
   int i;

   _pollerLock();

   // Unregister from old zone
   shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
   if (zone != nullptr)
      zone->removeFromIndex(*this);

   lockProperties();
   m_zoneUIN = newZoneUIN;
   m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL | NDF_RECHECK_CAPABILITIES;
   unlockProperties();

   // Snapshot is bound to old zone, next topology poll will create new one
   RemoveDhcpLeaseSnapshot(m_id);

   // Remove from subnets
   readLockParentList();
   NetObj **subnets = MemAllocArray<NetObj*>(getParentList().size());
   int count = 0;
   for(i = 0; i < getParentList().size(); i++)
   {
      NetObj *curr = getParentList().get(i);
      if (curr->getObjectClass() == OBJECT_SUBNET)
         subnets[count++] = curr;
   }
   unlockParentList();

   for(i = 0; i < count; i++)
   {
      unlinkObjects(subnets[i], this);
   }
   MemFree(subnets);

   // Register in new zone
   zone = FindZoneByUIN(newZoneUIN);
   if (zone != nullptr)
      zone->addToIndex(self());

   // Change zone UIN on interfaces
   readLockChildList();
   for(i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if (curr->getObjectClass() == OBJECT_INTERFACE)
         static_cast<Interface*>(curr)->updateZoneUIN();
   }
   unlockChildList();

   lockProperties();
   setModified(MODIFY_RELATIONS | MODIFY_NODE_PROPERTIES);
   unlockProperties();

   agentLock();
   deleteAgentConnection();
   agentUnlock();

   _pollerUnlock();
}

/**
 * Set connection for file update messages
 */
bool Node::setFileUpdateConnection(const shared_ptr<AgentConnection>& connection)
{
   bool changed = false;
   lockProperties();
   if (m_fileUpdateConnection == nullptr)
   {
      m_fileUpdateConnection = connection;
      changed = true;
   }
   unlockProperties();

   if (changed)
   {
      connection->enableFileUpdates();
      nxlog_debug_tag(_T("file.monitor"), 6, _T("Set file monitor connection for node %s [%u]"), m_name, m_id);
   }
   return changed;
}

/**
 * Clear connection for file update messages
 */
void Node::clearFileUpdateConnection()
{
   lockProperties();
   m_fileUpdateConnection.reset();
   unlockProperties();
   nxlog_debug_tag(_T("file.monitor"), 6, _T("Cleared file monitor connection for node %s [%d]"), m_name, m_id);
}

/**
 * Get number of interface objects and pointer to the last one
 */
uint32_t Node::getInterfaceCount(Interface **lastInterface)
{
   readLockChildList();
   uint32_t count = 0;
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if (curr->getObjectClass() == OBJECT_INTERFACE)
      {
         count++;
         *lastInterface = static_cast<Interface*>(curr);
      }
   }
   unlockChildList();
   return count;
}

/**
 * Read routing table from node and update cached version on success. Caller must hold routing table read mutex,
 * so that there is only one reader for the node at any given time.
 */
shared_ptr<RoutingTable> Node::readRoutingTable()
{
   shared_ptr<RoutingTable> routingTable;

   if ((m_capabilities & NC_IS_NATIVE_AGENT) && (!(m_flags & NF_DISABLE_NXCP)))
   {
      shared_ptr<AgentConnectionEx> conn = getAgentConnection();
      if (conn != nullptr)
      {
         size_t limit = getCustomAttributeAsInt32(L"SysConfig:Topology.RoutingTable.MaxSize" , ConfigReadInt(L"Topology.RoutingTable.MaxSize", 4000));
         routingTable = conn->getRoutingTable(limit);
      }
   }
   if ((routingTable == nullptr) && (m_capabilities & NC_IS_SNMP) && (!(m_flags & NF_DISABLE_SNMP)))
   {
      SNMP_Transport *snmp = createSnmpTransport();
      if (snmp != nullptr)
      {
         routingTable = SnmpGetRoutingTable(snmp, *this);
         delete snmp;
      }
   }

   if (routingTable != nullptr)
   {
      routingTable->sort();
      routingTable->updateTimestamp();   // Cache age is counted from the moment when reading was completed

      routingTableLock();
      m_routingTable = routingTable;
      routingTableUnlock();
   }

   return routingTable;
}

/**
 * Check if routing table can be used without reading it from node again
 */
static inline bool IsRoutingTableFresh(const shared_ptr<RoutingTable>& routingTable)
{
   return (routingTable != nullptr) && (routingTable->timestamp() >= time(nullptr) - ROUTING_TABLE_CACHE_TIMEOUT);
}

/**
 * Get routing table. Cached version is returned if it is not older than cache timeout, otherwise routing table
 * is read from node and cached version is updated.
 */
shared_ptr<RoutingTable> Node::getRoutingTable()
{
   shared_ptr<RoutingTable> routingTable = getCachedRoutingTable();
   if (IsRoutingTableFresh(routingTable))
      return routingTable;

   // Cached version could be updated by routing table poll or another request while waiting for the mutex
   LockGuard lockGuard(m_routingTableReadMutex);
   routingTable = getCachedRoutingTable();
   if (IsRoutingTableFresh(routingTable))
      return routingTable;

   return readRoutingTable();
}

/**
 * Get outward interface for routing to given destination address
 */
bool Node::getOutwardInterface(const InetAddress& destAddr, InetAddress *srcAddr, uint32_t *srcIfIndex)
{
   bool found = false;
   routingTableLock();
   if (m_routingTable != nullptr)
   {
      const ROUTE *route = SelectBestRoute(*m_routingTable, destAddr);
      if (route != nullptr)
      {
         *srcIfIndex = route->ifIndex;
         shared_ptr<Interface> iface = findInterfaceByIndex(route->ifIndex);
         if (iface != nullptr)
         {
            *srcAddr = iface->getFirstUnicastAddressV4();
         }
         else
         {
            *srcAddr = m_ipAddress;  // use primary IP if outward interface does not have IP address or cannot be found
         }
         found = true;
      }
   }
   else
   {
      nxlog_debug_tag(_T("topology.ip"), 6, _T("Node::getOutwardInterface(%s [%u]): no routing table"), m_name, m_id);
   }
   routingTableUnlock();
   return found;
}

/**
 * Get next hop for given destination address
 */
bool Node::getNextHop(const InetAddress& srcAddr, const InetAddress& destAddr, InetAddress *nextHop, InetAddress *route, uint32_t *ifIndex, bool *isVpn, TCHAR *name)
{
   bool nextHopFound = false;
   *name = 0;

   // Check directly connected networks and VPN connectors
   bool nonFunctionalInterfaceFound = false;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getObjectClass() == OBJECT_VPNCONNECTOR)
      {
         if (static_cast<VPNConnector*>(object)->isRemoteAddr(destAddr) && static_cast<VPNConnector*>(object)->isLocalAddr(srcAddr))
         {
            *nextHop = static_cast<VPNConnector*>(object)->getPeerGatewayAddr();
            *route = InetAddress::INVALID;
            *ifIndex = object->getId();
            *isVpn = true;
            _tcslcpy(name, object->getName(), MAX_OBJECT_NAME);
            nextHopFound = true;
            break;
         }
      }
      else if ((object->getObjectClass() == OBJECT_INTERFACE) &&
               static_cast<Interface*>(object)->findSameSubnetAddress(destAddr).isValid())
      {
         *nextHop = destAddr;
         *route = InetAddress::INVALID;
         *ifIndex = static_cast<Interface*>(object)->getIfIndex();
         *isVpn = false;
         _tcslcpy(name, object->getName(), MAX_OBJECT_NAME);
         if ((static_cast<Interface*>(object)->getAdminState() == IF_ADMIN_STATE_UP) && (static_cast<Interface*>(object)->getOperState() == IF_OPER_STATE_UP))
         {
            // found operational interface
            nextHopFound = true;
            break;
         }
         // non-operational interface found, continue search
         // but will use this interface if other suitable interfaces will not be found
         nonFunctionalInterfaceFound = true;
      }
   }
   unlockChildList();

   // Check routing table
   // If directly connected subnet found, only check host routes
   nextHopFound = nextHopFound || nonFunctionalInterfaceFound;
   routingTableLock();
   if (m_routingTable != nullptr)
   {
      const ROUTE *bestRoute = SelectBestRoute(*m_routingTable, destAddr);
      if ((bestRoute != nullptr) && (!nextHopFound || (bestRoute->destination.getHostBits() == 0)))
      {
         shared_ptr<Interface> iface = findInterfaceByIndex(bestRoute->ifIndex);
         if (bestRoute->nextHop.isAnyLocal() && (iface != nullptr) &&
             (iface->getFirstUnicastAddressV4().getHostBits() == 0))
         {
            // On Linux XEN VMs can be pointed by individual host routes to virtual interfaces
            // where each vif has netmask 255.255.255.255 and next hop in routing table set to 0.0.0.0
            *nextHop = destAddr;
         }
         else
         {
            *nextHop = bestRoute->nextHop;
         }
         *route = bestRoute->destination;
         *ifIndex = bestRoute->ifIndex;
         *isVpn = false;
         if (iface != nullptr)
         {
            _tcslcpy(name, iface->getName(), MAX_OBJECT_NAME);
         }
         else
         {
            _sntprintf(name, MAX_OBJECT_NAME, _T("%d"), bestRoute->ifIndex);
         }
         nextHopFound = true;
      }
   }
   else
   {
      nxlog_debug_tag(_T("topology.ip"), 6, _T("Node::getNextHop(%s [%u]): no routing table"), m_name, m_id);
   }
   routingTableUnlock();

   return nextHopFound;
}

/**
 * Routing table poll
 */
void Node::routingTablePoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_routingPollState.complete(0);
      unlockProperties();
      return;
   }
   unlockProperties();

   pollerLock(routing, output);
   m_routingTableReadMutex.lock();
   readRoutingTable();   // will update m_routingTable on success
   m_routingTableReadMutex.unlock();
   pollerUnlock();
}

/**
 * Call SNMP Enumerate with node's SNMP parameters
 */
uint32_t Node::callSnmpEnumerate(const TCHAR *rootOid, uint32_t (*handler)(SNMP_Variable *, SNMP_Transport *, void *), void *callerData, const char *context, bool failOnShutdown)
{
   if (!(m_capabilities & NC_IS_SNMP) || (m_state & NSF_SNMP_UNREACHABLE) || (m_state & DCSF_UNREACHABLE))
      return SNMP_ERR_COMM;

   uint32_t rc;
   SNMP_Transport *transport = createSnmpTransport(0, SNMP_VERSION_DEFAULT, context);
   if (transport != nullptr)
   {
      rc = SnmpWalk(transport, rootOid, handler, callerData, false, failOnShutdown);
      delete transport;
   }
   else
   {
      rc = SNMP_ERR_COMM;
   }
   return rc;
}

/**
 * Call SNMP Enumerate with parameters of given additional SNMP agent
 */
uint32_t Node::callSnmpEnumerate(const wchar_t *agentName, const TCHAR *rootOid, uint32_t (*handler)(SNMP_Variable *, SNMP_Transport *, void *), void *callerData, const char *context, bool failOnShutdown)
{
   if (agentName == nullptr)
      return callSnmpEnumerate(rootOid, handler, callerData, context, failOnShutdown);

   if (m_state & DCSF_UNREACHABLE)
      return SNMP_ERR_COMM;

   uint32_t rc;
   SNMP_Transport *transport = createSnmpTransportForAgent(agentName);
   if (transport != nullptr)
   {
      rc = SnmpWalk(transport, rootOid, handler, callerData, false, failOnShutdown);
      delete transport;
   }
   else
   {
      rc = SNMP_ERR_COMM;
   }
   return rc;
}

/**
 * Set proxy information for agent's connection
 */
bool Node::setAgentProxy(AgentConnectionEx *conn)
{
   uint32_t proxyNode = m_agentProxy;

   if (IsZoningEnabled() && (proxyNode == 0) && (m_zoneUIN != 0))
   {
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if ((zone != nullptr) && !zone->isProxyNode(m_id))
      {
         proxyNode = zone->getAvailableProxyNodeId(this);
      }
   }

   if (proxyNode == 0)
   {
      conn->setProxyNodeId(0);
      return true;
   }

   shared_ptr<Node> node = static_pointer_cast<Node>(g_idxNodeById.get(proxyNode));
   if (node == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Node::setAgentProxy(%s [%d]): cannot find proxy node [%d]"), m_name, m_id, proxyNode);
      conn->setProxyNodeId(0);
      return false;
   }

   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(proxyNode);
   if (tunnel != nullptr)
   {
      conn->setProxy(tunnel, node->m_agentSecret);
   }
   else
   {
      conn->setProxy(node->m_ipAddress, node->m_agentPort, node->m_agentSecret);
   }
   conn->setProxyNodeId(proxyNode);
   return true;
}

/**
 * Get event code for object deletion event
 */
uint32_t Node::getDeleteEventCode() const
{
   return EVENT_NODE_DELETED;
}

/**
 * Prepare node object for deletion
 */
void Node::prepareForDeletion()
{
   // Wait for all pending polls
   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, L"Node::prepareForDeletion(%s [%u]): waiting for outstanding polls to finish", m_name, m_id);
   while (m_statusPollState.isPending() || m_configurationPollState.isPending() ||
          m_discoveryPollState.isPending() || m_routingPollState.isPending() ||
          m_topologyPollState.isPending() || m_instancePollState.isPending() ||
          m_icmpPollState.isPending())
   {
      ThreadSleepMs(100);
   }
   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, L"Node::prepareForDeletion(%s [%u]): no outstanding polls left", m_name, m_id);

   UnbindAgentTunnel(m_id, 0);
   DropNodeObservationRecords(m_id);
   RemoveDhcpLeaseSnapshot(m_id);

   // Clear possible references to self and other nodes
   m_lastKnownNetworkPath.reset();

   // Remove interfaces from all circuits
   unique_ptr<SharedObjectArray<NetObj>> interfaces = getChildren(OBJECT_INTERFACE);
   for(int i = 0; i < interfaces->size(); i++)
   {
      NetObj *iface = interfaces->get(i);
      if (iface->getParentCount() > 1)
      {
         unique_ptr<SharedObjectArray<NetObj>> circuits = iface->getParents(OBJECT_CIRCUIT);
         for(int j = 0; j < circuits->size(); j++)
         {
            NetObj *circuit = circuits->get(j);
            NetObj::unlinkObjects(circuit, iface);
            circuit->calculateCompoundStatus();
            nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, L"Node::prepareForDeletion(%s [%u]): interface \"%s\" removed from circuit \"%s\" [%u]",
               m_name, m_id, iface->getName(), circuit->getName(), circuit->getId());
         }
      }
   }

   super::prepareForDeletion();
}

/**
 * Cleanup object before server shutdown
 */
void Node::cleanup()
{
   // Clear possible references to self and other nodes
   m_lastKnownNetworkPath.reset();

   super::cleanup();
}

/**
 * Check and update if needed interface names
 */
void Node::checkInterfaceNames(InterfaceList *pIfList)
{
   // Cut interface names to MAX_OBJECT_NAME and check for unnamed interfaces
   for(int i = 0; i < pIfList->size(); i++)
   {
      pIfList->get(i)->name[MAX_OBJECT_NAME - 1] = 0;
      if (pIfList->get(i)->name[0] == 0)
         _sntprintf(pIfList->get(i)->name, MAX_OBJECT_NAME, _T("%u"), pIfList->get(i)->index);
   }
}

/**
 * Get cluster object this node belongs to, if any
 */
shared_ptr<Cluster> Node::getCluster() const
{
   shared_ptr<Cluster> cluster;
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
      if (getParentList().get(i)->getObjectClass() == OBJECT_CLUSTER)
      {
         cluster = static_pointer_cast<Cluster>(getParentList().getShared(i));
         break;
      }
   unlockParentList();
   return cluster;
}

/**
 * Get wireless domain object this node belongs to, if any
 */
shared_ptr<WirelessDomain> Node::getWirelessDomain() const
{
   shared_ptr<WirelessDomain> wd;
   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
      if (getParentList().get(i)->getObjectClass() == OBJECT_WIRELESSDOMAIN)
      {
         wd = static_pointer_cast<WirelessDomain>(getParentList().getShared(i));
         break;
      }
   unlockParentList();
   return wd;
}

/**
 * Generic function for calculating effective proxy node ID
 */
static uint32_t GetEffectiveProtocolProxy(Node *node, uint32_t configuredProxy, uint32_t zoneUIN, ProxySelection proxySelection = ProxySelection::AVAILABLE, uint32_t defaultProxy = 0)
{
   uint32_t effectiveProxy = (proxySelection == ProxySelection::BACKUP) ? 0 : configuredProxy;
   if (IsZoningEnabled() && (effectiveProxy == 0) && (zoneUIN != 0))
   {
      // Use zone default proxy if set
      shared_ptr<Zone> zone = FindZoneByUIN(zoneUIN);
      if (zone != nullptr)
      {
         effectiveProxy = zone->isProxyNode(node->getId()) ? node->getId() :
            ((proxySelection == ProxySelection::AVAILABLE) ? zone->getAvailableProxyNodeId(node) :
                zone->getProxyNodeId(node, proxySelection == ProxySelection::BACKUP));
      }
   }
   return (effectiveProxy != 0) ? effectiveProxy : defaultProxy;
}

/**
 * Get effective SNMP proxy for this node
 */
uint32_t Node::getEffectiveSnmpProxy(ProxySelection proxySelection)
{
   return GetEffectiveProtocolProxy(this, m_snmpProxy, m_zoneUIN, proxySelection);
}

/**
 * Get effective EtherNet/IP proxy for this node
 */
uint32_t Node::getEffectiveEtherNetIPProxy(ProxySelection proxySelection)
{
   return GetEffectiveProtocolProxy(this, m_eipProxy, m_zoneUIN, proxySelection);
}

/**
 * Get effective MQTT proxy for this node
 */
uint32_t Node::getEffectiveMqttProxy()
{
   return GetEffectiveProtocolProxy(this, m_mqttProxy, m_zoneUIN, ProxySelection::AVAILABLE, g_dwMgmtNode);
}

/**
 * Get effective MODBUS proxy for this node
 */
uint32_t Node::getEffectiveModbusProxy(ProxySelection proxySelection)
{
   return GetEffectiveProtocolProxy(this, m_modbusProxy, m_zoneUIN, proxySelection);
}

/**
 * Get effective BACnet proxy for this node
 */
uint32_t Node::getEffectiveBACnetProxy(ProxySelection proxySelection)
{
   return GetEffectiveProtocolProxy(this, m_bacnetProxy, m_zoneUIN, proxySelection);
}

/**
 * Get effective SSH proxy for this node
 */
uint32_t Node::getEffectiveSshProxy()
{
   return GetEffectiveProtocolProxy(this, m_sshProxy, m_zoneUIN, ProxySelection::AVAILABLE, g_dwMgmtNode);
}

/**
 * Get effective NETCONF proxy for this node
 */
uint32_t Node::getEffectiveNetconfProxy()
{
   return GetEffectiveProtocolProxy(this, m_netconfProxy, m_zoneUIN, ProxySelection::AVAILABLE, g_dwMgmtNode);
}

/**
 * Get effective VNC proxy for this node
 */
uint32_t Node::getEffectiveVncProxy()
{
   return GetEffectiveProtocolProxy(this, m_vncProxy, m_zoneUIN, ProxySelection::AVAILABLE, g_dwMgmtNode);
}

/**
 * Get effective TCP proxy for this node
 */
uint32_t Node::getEffectiveTcpProxy()
{
   return GetEffectiveProtocolProxy(this, 0, m_zoneUIN, ProxySelection::AVAILABLE, g_dwMgmtNode);
}

/**
 * Get effective ICMP proxy for this node
 */
uint32_t Node::getEffectiveIcmpProxy()
{
   return GetEffectiveProtocolProxy(this, m_icmpProxy, m_zoneUIN);
}

/**
 * Ping address via ICMP proxy over established agent connection. Returns ICMP_SUCCESS (round trip time in *rtt) or
 * ICMP_TIMEOUT when PING subagent reports result (it reports 10000 for no response), ICMP_SEND_FAILED when proxy
 * agent does not answer the request, and ICMP_API_ERROR for any other failure (metric not supported by proxy,
 * malformed response). Agent error code is stored in *agentError for diagnostics.
 */
static uint32_t PingViaProxy(AgentConnection *conn, const InetAddress& addr, uint32_t *rtt, uint32_t *agentError, const wchar_t *debugTag)
{
   wchar_t addrText[64], metric[128], buffer[64];
   addr.toString(addrText);
   nx_swprintf(metric, 128, L"Icmp.Ping(%s)", addrText);
   uint32_t rcc = conn->getParameter(metric, buffer, 64);
   *agentError = rcc;
   if (rcc != ERR_SUCCESS)
   {
      nxlog_debug_tag(debugTag, 7, L"PingViaProxy(%s): request failed (%u: %s)", addrText, rcc, AgentErrorCodeToText(rcc));
      return (rcc == ERR_REQUEST_TIMEOUT) ? ICMP_SEND_FAILED : ICMP_API_ERROR;
   }

   nxlog_debug_tag(debugTag, 7, L"PingViaProxy(%s): proxy response \"%s\"", addrText, buffer);
   wchar_t *eptr;
   long value = wcstol(buffer, &eptr, 10);
   if ((*eptr != 0) || (value < 0))
      return ICMP_API_ERROR;
   if (value >= 10000)
      return ICMP_TIMEOUT;
   *rtt = static_cast<uint32_t>(value);
   return ICMP_SUCCESS;
}

/**
 * Ping given address from server or via effective ICMP proxy for this node. Returns ICMP_SUCCESS if address responds,
 * ICMP_TIMEOUT or ICMP_UNREACHABLE if it does not respond, and other ICMP_* codes if ping cannot be performed
 * (proxy not available, PING subagent not loaded on proxy, etc.). Reason for failure to perform ping is reported
 * to poller output, each line prefixed with given indent; caller is expected to report only the outcome.
 */
uint32_t Node::pingAddress(const InetAddress& addr, const wchar_t *indent)
{
   wchar_t addrText[64];
   addr.toString(addrText);

   // Zone proxy node is its own effective ICMP proxy; its agent may be the reason for the status poll,
   // so ping directly from server instead of going through it
   uint32_t icmpProxy = getEffectiveIcmpProxy();
   if ((icmpProxy == 0) || (icmpProxy == m_id))
   {
      uint32_t status = IcmpPing(addr, 3, g_icmpPingTimeout, nullptr, g_icmpPingSize, false);
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Node::pingAddress(%s [%u]): direct ping of %s, status %u", m_name, m_id, addrText, status);
      if ((status != ICMP_SUCCESS) && (status != ICMP_TIMEOUT) && (status != ICMP_UNREACHABLE))
         sendPollerMsg(PollOutputLevel::WARNING, L"%lsUnable to send ICMP ping to %ls (status %u)", indent, addrText, status);
      return status;
   }

   shared_ptr<Node> proxyNode = static_pointer_cast<Node>(g_idxNodeById.get(icmpProxy));
   if ((proxyNode == nullptr) || !proxyNode->isNativeAgent() || proxyNode->isDown())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Node::pingAddress(%s [%u]): ICMP proxy [%u] not available", m_name, m_id, icmpProxy);
      sendPollerMsg(PollOutputLevel::FAILURE, L"%lsICMP proxy not available", indent);
      return ICMP_SEND_FAILED;
   }

   shared_ptr<AgentConnection> conn = proxyNode->acquireProxyConnection(ICMP_PROXY);
   if (conn == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Node::pingAddress(%s [%u]): cannot connect to agent on ICMP proxy %s [%u]", m_name, m_id, proxyNode->getName(), icmpProxy);
      sendPollerMsg(PollOutputLevel::FAILURE, L"%lsUnable to establish connection with ICMP proxy", indent);
      return ICMP_SEND_FAILED;
   }

   uint32_t rtt, rcc;
   uint32_t status = PingViaProxy(conn.get(), addr, &rtt, &rcc, DEBUG_TAG_STATUS_POLL);
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Node::pingAddress(%s [%u]): ping of %s via proxy %s [%u], status %u", m_name, m_id, addrText, proxyNode->getName(), icmpProxy, status);
   if (status == ICMP_SEND_FAILED)
   {
      // Proxy agent did not answer in time; this says nothing about target reachability
      sendPollerMsg(PollOutputLevel::WARNING, L"%lsICMP proxy did not respond to ping request", indent);
   }
   else if (status == ICMP_API_ERROR)
   {
      if ((rcc == ERR_UNKNOWN_METRIC) || (rcc == ERR_UNSUPPORTED_METRIC))
         sendPollerMsg(PollOutputLevel::WARNING, L"%lsICMP ping metric is not supported by proxy agent (PING subagent may not be loaded)", indent);
      else if (rcc != ERR_SUCCESS)
         sendPollerMsg(PollOutputLevel::WARNING, L"%lsICMP proxy returned error: %ls", indent, AgentErrorCodeToText(rcc));
      else
         sendPollerMsg(PollOutputLevel::WARNING, L"%lsInvalid response from ICMP proxy", indent);
   }
   return status;
}

/**
 * Get effective Agent proxy for this node
 */
uint32_t Node::getEffectiveAgentProxy()
{
   uint32_t agentProxy = m_agentProxy;
   if (IsZoningEnabled() && (agentProxy == 0) && (m_zoneUIN != 0))
   {
      // Use zone default proxy if set
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if ((zone != nullptr) && !zone->isProxyNode(m_id))
      {
         agentProxy = zone->getAvailableProxyNodeId(this);
      }
   }
   return agentProxy;
}

/**
 * Create SNMP transport.
 * If pollerMessageOnFailure is set, an SNMP proxy that is unavailable (missing, down, or with an
 * unreachable agent) is reported via poller messages at the point of failure.
 */
SNMP_Transport *Node::createSnmpTransport(uint16_t port, SNMP_Version version, const char *context, const char *community, bool pollerMessageOnFailure, uint32_t *proxyNodeId, bool *proxyConnectionFailed)
{
   if (proxyNodeId != nullptr)
      *proxyNodeId = 0;
   if (proxyConnectionFailed != nullptr)
      *proxyConnectionFailed = false;

   if (community != nullptr)
   {
      // Check community from list
      bool valid = false;
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT count(*) FROM snmp_communities WHERE (zone=? OR zone=-1) AND community=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_zoneUIN);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, community, DB_BIND_STATIC);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            valid = (DBGetFieldLong(hResult, 0, 0) > 0);
            DBFreeResult(hResult);
         }
         DBFreeStatement(hStmt);
      }
      DBConnectionPoolReleaseConnection(hdb);

      if (!valid)
         return nullptr;
   }

   if ((m_flags & NF_DISABLE_SNMP) || (m_status == STATUS_UNMANAGED) || (g_flags & AF_SHUTDOWN) || m_isDeleteInitiated)
      return nullptr;

   uint16_t effectivePort = (port != 0) ? port : m_snmpPort;
   if (isPortBlocked(effectivePort, false))
   {
      nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransport(%s [%u]): port %u blocked by port stop list", m_name, m_id, effectivePort);
      return nullptr;
   }

   SNMP_Transport *transport = createSnmpTransportInternal(m_ipAddress, effectivePort, pollerMessageOnFailure, proxyNodeId, proxyConnectionFailed);

   // Set security
   if (transport != nullptr)
   {
      lockProperties();
      SNMP_Version effectiveVersion = (version != SNMP_VERSION_DEFAULT) ? version : m_snmpVersion;
      SNMP_Version minVersion = SNMP_VersionFromInt(getCustomAttributeAsInt32(L"SysConfig:SNMP.MinVersion", static_cast<int32_t>(g_snmpMinVersion)));
      if (effectiveVersion < minVersion)
      {
         nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransport(%s [%u]): effective SNMP version %d is below minimum %d", m_name, m_id, effectiveVersion, minVersion);
         unlockProperties();
         delete transport;
         return nullptr;
      }
      transport->setSnmpVersion(effectiveVersion);
      transport->setBulkRequestsEnabled((m_capabilities & NC_SNMP_GETBULK) != 0);
      if (m_snmpCodepage[0] != 0)
      {
         transport->setCodepage(m_snmpCodepage);
      }
      else if (g_snmpCodepage[0] != 0)
      {
         transport->setCodepage(g_snmpCodepage);
      }

      if (context == nullptr)
      {
         if (community == nullptr)
            transport->setSecurityContext(m_snmpSecurity);
         else
            transport->setSecurityContext(SNMP_SecurityContext(community));
      }
      else
      {
         if (effectiveVersion < SNMP_VERSION_3)
         {
            char fullCommunity[128];
            if (community == nullptr)
               snprintf(fullCommunity, 128, "%s@%s", m_snmpSecurity.getCommunity(), context);
            else
               snprintf(fullCommunity, 128, "%s@%s", community, context);
            transport->setSecurityContext(SNMP_SecurityContext(fullCommunity));
         }
         else
         {
            SNMP_SecurityContext securityContext(m_snmpSecurity);
            securityContext.setContextName(context);
            transport->setSecurityContext(std::move(securityContext));
         }
      }
      unlockProperties();
   }
   return transport;
}

/**
 * Create SNMP transport to given address and port, either directly or through SNMP proxy.
 * Common part of createSnmpTransport and createSnmpTransportForAgent; does not set version,
 * security context, or codepage on the created transport.
 */
SNMP_Transport *Node::createSnmpTransportInternal(const InetAddress& targetAddr, uint16_t port, bool pollerMessageOnFailure, uint32_t *proxyNodeId, bool *proxyConnectionFailed)
{
   SNMP_Transport *transport = nullptr;
   uint32_t snmpProxy = getEffectiveSnmpProxy();
   if (proxyNodeId != nullptr)
      *proxyNodeId = snmpProxy;
   if (snmpProxy == 0)
   {
      transport = new SNMP_UDPTransport();
      static_cast<SNMP_UDPTransport*>(transport)->createUDPTransport(targetAddr, port);
   }
   else
   {
      shared_ptr<Node> proxyNode = (snmpProxy == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(snmpProxy));
      if (proxyNode != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(SNMP_PROXY);
         if (conn != nullptr)
         {
            // Use loopback address if node is SNMP proxy for itself (but not for additional agents on other addresses)
            transport = new SNMP_ProxyTransport(conn, ((snmpProxy == m_id) && targetAddr.equals(m_ipAddress)) ? InetAddress::LOOPBACK : targetAddr, port);
         }
         else
         {
            if (proxyConnectionFailed != nullptr)
               *proxyConnectionFailed = true;
            if (pollerMessageOnFailure)
            {
               if (proxyNode->isDown())
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot reach SNMP agent - SNMP proxy %s is down"), proxyNode->getName());
               else if (proxyNode->isNativeAgent() && (proxyNode->getState() & NSF_AGENT_UNREACHABLE))
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot reach SNMP agent - agent on SNMP proxy %s is unreachable"), proxyNode->getName());
               else
                  sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot reach SNMP agent - cannot establish connection to SNMP proxy %s"), proxyNode->getName());
            }
            nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransport(%s [%u]): cannot acquire connection to SNMP proxy %s [%u]", m_name, m_id, proxyNode->getName(), snmpProxy);
         }
      }
      else
      {
         if (proxyConnectionFailed != nullptr)
            *proxyConnectionFailed = true;
         if (pollerMessageOnFailure)
            sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot reach SNMP agent - SNMP proxy node [%u] does not exist"), snmpProxy);
         nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransport(%s [%u]): SNMP proxy node [%u] does not exist", m_name, m_id, snmpProxy);
      }
   }
   return transport;
}

/**
 * Create SNMP transport for additional SNMP agent configured on this node, selected by name.
 * If agentNotFound is not null, it is set to true when no agent with given name is configured
 * (allowing the caller to distinguish configuration errors from communication failures).
 */
SNMP_Transport *Node::createSnmpTransportForAgent(const wchar_t *agentName, bool *agentNotFound)
{
   if (agentNotFound != nullptr)
      *agentNotFound = false;

   if ((m_flags & NF_DISABLE_SNMP) || (m_status == STATUS_UNMANAGED) || (g_flags & AF_SHUTDOWN) || m_isDeleteInitiated)
      return nullptr;

   lockProperties();
   const AdditionalSnmpAgent *agent = nullptr;
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++)
   {
      if (!wcscmp(m_additionalSnmpAgents.get(i)->getName(), agentName))
      {
         agent = m_additionalSnmpAgents.get(i);
         break;
      }
   }
   if (agent == nullptr)
   {
      unlockProperties();
      if (agentNotFound != nullptr)
         *agentNotFound = true;
      nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransportForAgent(%s [%u]): additional SNMP agent \"%s\" is not configured", m_name, m_id, agentName);
      return nullptr;
   }
   InetAddress targetAddr = agent->getIpAddress().isValidUnicast() ? agent->getIpAddress() : m_ipAddress;
   uint16_t port = agent->getPort();
   SNMP_Version version = agent->getSnmpVersion();
   SNMP_SecurityContext securityContext(agent->getSecurityContext());
   char codepage[16];
   memcpy(codepage, m_snmpCodepage, sizeof(codepage));
   unlockProperties();

   SNMP_Version minVersion = SNMP_VersionFromInt(getCustomAttributeAsInt32(L"SysConfig:SNMP.MinVersion", static_cast<int32_t>(g_snmpMinVersion)));
   if (version < minVersion)
   {
      nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransportForAgent(%s [%u]): SNMP version %d of agent \"%s\" is below minimum %d", m_name, m_id, version, agentName, minVersion);
      return nullptr;
   }

   if (isPortBlocked(port, false))
   {
      nxlog_debug_tag(L"snmp", 5, L"Node::createSnmpTransportForAgent(%s [%u]): port %u blocked by port stop list", m_name, m_id, port);
      return nullptr;
   }

   SNMP_Transport *transport = createSnmpTransportInternal(targetAddr, port, false, nullptr, nullptr);
   if (transport == nullptr)
      return nullptr;

   transport->setSnmpVersion(version);
   if (codepage[0] != 0)
      transport->setCodepage(codepage);
   else if (g_snmpCodepage[0] != 0)
      transport->setCodepage(g_snmpCodepage);

   // For SNMP versions 1 and 2c context name is passed as community@context
   const char *context = securityContext.getContextName();
   if ((version < SNMP_VERSION_3) && (context[0] != 0))
   {
      char fullCommunity[128];
      snprintf(fullCommunity, 128, "%s@%s", securityContext.getCommunity(), context);
      securityContext = SNMP_SecurityContext(fullCommunity);
   }
   transport->setSecurityContext(std::move(securityContext));
   return transport;
}

/**
 * Get SNMP security context
 * ATTENTION: This method returns new copy of security context
 * which must be destroyed by the caller
 */
SNMP_SecurityContext Node::getSnmpSecurityContext() const
{
   lockProperties();
   SNMP_SecurityContext ctx(m_snmpSecurity);
   unlockProperties();
   return ctx;
}

/**
 * Get SNMP security context for trap reception
 * Returns separate trap credentials if configured, otherwise falls back to polling credentials
 * ATTENTION: This method returns new copy of security context
 * which must be destroyed by the caller
 */
SNMP_SecurityContext Node::getSnmpTrapSecurityContext() const
{
   lockProperties();
   SNMP_SecurityContext ctx((m_snmpTrapSecurity != nullptr) ? *m_snmpTrapSecurity : m_snmpSecurity);
   unlockProperties();
   return ctx;
}

/**
 * Get additional SNMP agent configuration by name.
 * ATTENTION: This method returns new copy of agent configuration which must be destroyed
 * by the caller. Returns nullptr if agent with given name is not configured.
 */
AdditionalSnmpAgent *Node::getAdditionalSnmpAgent(const wchar_t *name) const
{
   AdditionalSnmpAgent *agent = nullptr;
   lockProperties();
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++)
   {
      if (!wcscmp(m_additionalSnmpAgents.get(i)->getName(), name))
      {
         agent = new AdditionalSnmpAgent(*m_additionalSnmpAgents.get(i));
         break;
      }
   }
   unlockProperties();
   return agent;
}

/**
 * Get names of all configured additional SNMP agents
 */
void Node::getAdditionalSnmpAgentNames(StringList *names) const
{
   lockProperties();
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++)
      names->add(m_additionalSnmpAgents.get(i)->getName());
   unlockProperties();
}

/**
 * Get security contexts of all configured additional SNMP agents (for trap credential validation).
 * ATTENTION: This method returns new copies of security contexts; caller owns the returned array.
 */
ObjectArray<SNMP_SecurityContext> *Node::getAdditionalSnmpSecurityContexts() const
{
   lockProperties();
   auto contexts = new ObjectArray<SNMP_SecurityContext>(m_additionalSnmpAgents.size(), 8, Ownership::True);
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++)
      contexts->add(new SNMP_SecurityContext(m_additionalSnmpAgents.get(i)->getSecurityContext()));
   unlockProperties();
   return contexts;
}

/**
 * Report SNMP trap credential validation failure.
 * Posts SYS_SNMP_TRAP_AUTH_FAILURE at most once per 24 hours per node; the timer
 * is reset by Node::modifyFromMessageInternal() when SNMP credentials are changed.
 */
void Node::reportSnmpTrapAuthFailure(TrapCredentialCheckResult reason, const SNMP_PDU& pdu, const InetAddress& sourceAddress)
{
   static const time_t INTERVAL = 86400;  // 24 hours

   time_t now = time(nullptr);
   lockProperties();
   if ((m_lastSnmpTrapAuthFailureEventTime != 0) && (now - m_lastSnmpTrapAuthFailureEventTime < INTERVAL))
   {
      unlockProperties();
      return;
   }
   m_lastSnmpTrapAuthFailureEventTime = now;
   unlockProperties();

   const wchar_t *reasonCode;
   const wchar_t *reasonText;
   switch (reason)
   {
      case TrapCredentialCheckResult::CommunityMismatch:
         reasonCode = L"community-mismatch";
         reasonText = L"community string does not match";
         break;
      case TrapCredentialCheckResult::UsernameMismatch:
         reasonCode = L"username-mismatch";
         reasonText = L"USM user name does not match";
         break;
      case TrapCredentialCheckResult::SecurityLevelMismatch:
         reasonCode = L"security-level-mismatch";
         reasonText = L"security level lower than configured";
         break;
      case TrapCredentialCheckResult::VersionMismatch:
         reasonCode = L"version-mismatch";
         reasonText = L"SNMP version does not match configured security model";
         break;
      default:
         reasonCode = L"unknown";
         reasonText = L"unknown reason";
         break;
   }

   const wchar_t *versionText;
   switch (pdu.getVersion())
   {
      case SNMP_VERSION_1: versionText = L"1"; break;
      case SNMP_VERSION_2C: versionText = L"2c"; break;
      case SNMP_VERSION_3: versionText = L"3"; break;
      default: versionText = L"unknown"; break;
   }

   wchar_t oidText[1024];
   oidText[0] = 0;
   if (pdu.getTrapId().length() > 0)
      pdu.getTrapId().toString(oidText, 1024);

   EventBuilder(EVENT_SNMP_TRAP_AUTH_FAILURE, m_id)
      .origin(EventOrigin::SNMP)
      .param(L"reasonCode", reasonCode)
      .param(L"sourceIP", sourceAddress)
      .param(L"reason", reasonText)
      .param(L"snmpVersion", versionText)
      .param(L"trapOid", oidText)
      .post();
}

/**
 * Open interactive SSH channel to the node via SSH proxy
 */
shared_ptr<SSHInteractiveChannel> Node::openInteractiveSSHChannel(const wchar_t *login, const wchar_t *password, uint32_t keyId)
{
   // Check SSH capability
   if (!(m_capabilities & NC_IS_SSH))
   {
      nxlog_debug_tag(L"ssh", 5, L"Node::openSSHInteractiveChannel(%s [%u]): node does not support SSH", m_name, m_id);
      return shared_ptr<SSHInteractiveChannel>();
   }

   uint32_t proxyId = getEffectiveSshProxy();
   shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   if (proxyNode == nullptr)
   {
      nxlog_debug_tag(L"ssh", 5, L"Node::openSSHInteractiveChannel(%s [%u]): SSH proxy node [%u] not found", m_name, m_id, proxyId);
      return shared_ptr<SSHInteractiveChannel>();
   }

   shared_ptr<AgentConnectionEx> agentConn = proxyNode->createAgentConnection();
   if (agentConn == nullptr)
   {
      nxlog_debug_tag(L"ssh", 5, L"Node::openSSHInteractiveChannel(%s [%u]): cannot connect to SSH proxy node %s [%u]",
               m_name, m_id, proxyNode->getName(), proxyId);
      return shared_ptr<SSHInteractiveChannel>();
   }

   // Get driver hints before opening channel (needed for terminal type)
   SSHDriverHints hints;
   if (m_driver != nullptr)
   {
      m_driver->getSSHDriverHints(&hints);
   }

   // Open SSH channel through agent (200 columns so that long output lines are not wrapped before parsing)
   shared_ptr<SSHInteractiveChannel> channel = make_shared<SSHInteractiveChannel>(agentConn, hints);
   uint32_t rcc = channel->open(m_ipAddress, m_sshPort, (login != nullptr) ? login : m_sshLogin.cstr(),
            (password != nullptr) ? password : m_sshPassword.cstr(), (keyId != 0) ? keyId : m_sshKeyId, 200, 24);
   if (rcc != ERR_SUCCESS)
   {
      nxlog_debug_tag(L"ssh", 5, L"Node::openSSHInteractiveChannel(%s [%u]): cannot open interactive SSH channel via proxy node %s [%u] (%u: %s)",
               m_name, m_id, proxyNode->getName(), proxyId, rcc, AgentErrorCodeToText(rcc));
      return shared_ptr<SSHInteractiveChannel>();
   }
   return channel;
}

/**
 * Resolve node's name. Resolved name is stored into provided buffer (must be at least MAX_OBJECT_NAME characters),
 * node's name is not changed. Domain part is removed unless server is configured to use FQDN for node names.
 * Names that look like systemd synthetic records or cannot be used as object name are skipped and next source is tried.
 */
bool Node::resolveName(bool useOnlyDNS, wchar_t *name, const wchar_t **facility)
{
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Resolving name for node %s [%u]", m_name, m_id);

   // Validate name obtained from given source and convert it to final form
   auto acceptName = [this, name, facility] (const wchar_t *source) -> bool
   {
      if (name[0] == L'_')
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Name \"%s\" for node %s [%u] provided by %s looks like systemd synthetic record and therefore ignored", name, m_name, m_id, source);
         return false;
      }
      if (!(g_flags & AF_USE_FQDN_FOR_NODE_NAMES))
      {
         wchar_t *p = wcschr(name, L'.');
         if (p != nullptr)
         {
            *p = 0;
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"Name for node %s [%u] provided by %s truncated to host part \"%s\"", m_name, m_id, source, name);
         }
      }
      if (!IsValidObjectName(name, TRUE))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Name \"%s\" for node %s [%u] provided by %s cannot be used as object name and therefore ignored", name, m_name, m_id, source);
         return false;
      }
      *facility = source;
      return true;
   };

   // Nodes in non-default zones are resolved through zone proxy, never with server's own resolver
   shared_ptr<AgentConnectionEx> proxyConnection;
   if (m_zoneUIN != 0)
   {
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if (zone != nullptr)
         proxyConnection = zone->acquireConnectionToProxy();
      if (proxyConnection == nullptr)
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Connection to proxy for zone %u is not available, address resolution for node %s [%u] skipped", m_zoneUIN, m_name, m_id);
   }

   auto resolveAddress = [this, name, &proxyConnection, &acceptName] (const InetAddress& addr) -> bool
   {
      if (m_zoneUIN != 0)
         return (proxyConnection != nullptr) && (proxyConnection->getHostByAddr(addr, name, MAX_OBJECT_NAME) != nullptr) && acceptName(L"proxy agent");
      return (addr.getHostByAddr(name, MAX_OBJECT_NAME) != nullptr) && acceptName(L"system resolver");
   };

   bool resolved = false;
   if (isMyIP(m_ipAddress))
   {
      resolved = resolveAddress(m_ipAddress);
   }
   else
   {
      wchar_t buffer[64];
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Primary IP address %s of node %s [%u] cannot be found on any of node's interfaces and therefore ignored", m_ipAddress.toString(buffer), m_name, m_id);
   }

   if (!resolved)
   {
      // Try to resolve each interface's IP address (collected first so that lookups are not done under child list lock)
      if ((m_zoneUIN == 0) || (proxyConnection != nullptr))
      {
         InetAddressList addrList;
         readLockChildList();
         for(int i = 0; i < getChildList().size(); i++)
         {
            NetObj *curr = getChildList().get(i);
            if ((curr->getObjectClass() == OBJECT_INTERFACE) && !static_cast<Interface*>(curr)->isLoopback())
            {
               InetAddressList ifAddrList = static_cast<Interface*>(curr)->getIpAddressList();
               for(int n = 0; n < ifAddrList.size(); n++)
               {
                  const InetAddress& a = ifAddrList.get(n);
                  if (a.isValidUnicast())
                     addrList.add(a);
               }
            }
         }
         unlockChildList();

         for(int i = 0; (i < addrList.size()) && !resolved; i++)
            resolved = resolveAddress(addrList.get(i));
      }

      // Try to get hostname from agent if address resolution fails
      if (!(resolved || useOnlyDNS))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Resolving name for node %s [%u] via agent", m_name, m_id);
         wchar_t buffer[256];
         if (getMetricFromAgent(L"System.Hostname", buffer, 256) == DCE_SUCCESS)
         {
            Trim(buffer);
            wcslcpy(name, buffer, MAX_OBJECT_NAME);
            resolved = acceptName(L"agent");
         }
      }

      // Try to get hostname from SNMP if other methods fails
      if (!(resolved || useOnlyDNS))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Resolving name for node %s [%u] via SNMP", m_name, m_id);
         wchar_t buffer[MAX_RESULT_LENGTH];
         if (getMetricFromSNMP(0, SNMP_VERSION_DEFAULT, L".1.3.6.1.2.1.1.5.0", buffer, MAX_RESULT_LENGTH, SNMP_RAWTYPE_NONE) == DCE_SUCCESS)
         {
            Trim(buffer);
            wcslcpy(name, buffer, MAX_OBJECT_NAME);
            resolved = acceptName(L"SNMP");
         }
      }

      // Use host name provided by DHCP client as last resort
      if (!(resolved || useOnlyDNS) && ConfigReadBoolean(L"Objects.Nodes.ResolveNames.UseDHCPLeases", false))
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Resolving name for node %s [%u] via DHCP leases", m_name, m_id);
         DhcpLeaseRecord lease;
         if (FindDhcpLeaseByIP(m_zoneUIN, m_ipAddress, &lease) && !lease.hostname.empty())
         {
            // Leased address could be used by other device
            shared_ptr<Interface> iface = findInterfaceByIP(m_ipAddress);
            if ((iface == nullptr) || !iface->getMacAddress().isValid() || iface->getMacAddress().equals(lease.macAddress))
            {
               size_t chars = utf8_to_wchar(lease.hostname.c_str(), -1, name, MAX_OBJECT_NAME - 1);
               name[chars] = 0;
               Trim(name);
               resolved = acceptName(L"DHCP lease");
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Host name from DHCP lease ignored for node %s [%u] because lease was given to other MAC address", m_name, m_id);
            }
         }
      }
   }

   if (resolved)
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Name for node [%u] was resolved to %s using %s", m_id, name, *facility);
   else
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Name for node [%u] was not resolved", m_id);
   return resolved;
}

/**
 * Check if link layer neighbor list is not available yet while it is expected to be built by topology poll
 */
bool Node::isLinkLayerNeighborListPending() const
{
   if (!isSNMPSupported() || ((m_capabilities & (NC_IS_CDP | NC_IS_LLDP | NC_IS_NDP | NC_IS_BRIDGE)) == 0) ||
       (m_status == STATUS_UNMANAGED) || (m_flags & NF_DISABLE_TOPOLOGY_POLL))
      return false;
   return getLinkLayerNeighbors() == nullptr;
}

/**
 * Get current layer 2 topology cache or rebuild it. Will return nullptr if link layer neighbor list of this node
 * is not available yet. Topology that is incomplete because neighbor list of some other node is not available yet
 * is returned but not cached.
 */
shared_ptr<NetworkMapObjectList> Node::getAndUpdateL2Topology(uint32_t *status, int radius, bool useL1Topology)
{
   shared_ptr<NetworkMapObjectList> result;
   time_t expTime = ConfigReadULong(_T("Topology.AdHocRequest.ExpirationTime"), 900);
   int nDepth = ((radius <= 0) || (radius > MAX_DISCOVERY_RADIUS)) ? ConfigReadInt(_T("Topology.DefaultDiscoveryRadius"), 5) : radius;

   m_topologyMutex.lock();
   if ((m_topology != nullptr) && (m_topologyRebuildTimestamp + expTime >= time(nullptr)) && (m_l1TopologyUsed == useL1Topology) && (m_topologyDepth == nDepth))
   {
      result = m_topology;
   }
   m_topologyMutex.unlock();

   if (result != nullptr)
      return result;

   if (isLinkLayerNeighborListPending())
   {
      m_topologyMutex.lock();
      m_topology.reset();
      m_topologyMutex.unlock();
      *status = RCC_NO_L2_TOPOLOGY_SUPPORT;
      return result;
   }

   result = make_shared<NetworkMapObjectList>();
   bool complete = BuildL2Topology(*result, this, nullptr, nDepth, true, useL1Topology);

   m_topologyMutex.lock();
   if (complete)
   {
      m_topology = result;
      m_l1TopologyUsed = useL1Topology;
      m_topologyDepth = nDepth;
      m_topologyRebuildTimestamp = time(nullptr);
   }
   else
   {
      m_topology.reset();
   }
   m_topologyMutex.unlock();
   return result;
}

/**
 * Rebuild layer 2 topology and return it. Will return nullptr if link layer neighbor list of this node or any other
 * node within given radius is not available yet.
 */
shared_ptr<NetworkMapObjectList> Node::buildL2Topology(int radius, bool includeEndNodes, bool useL1Topology, bool includeWiFiClients, NetworkMap *filterProvider)
{
   shared_ptr<NetworkMapObjectList> result = make_shared<NetworkMapObjectList>();
   int nDepth = ((radius <= 0) || (radius > MAX_DISCOVERY_RADIUS)) ? ConfigReadInt(_T("Topology.DefaultDiscoveryRadius"), 5) : radius;
   if (!BuildL2Topology(*result, this, filterProvider, nDepth, includeEndNodes, useL1Topology, includeWiFiClients))
   {
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, L"Node::buildL2Topology(%s [%u]): link layer neighbor list of some nodes within radius %d is not available yet", m_name, m_id, nDepth);
      return shared_ptr<NetworkMapObjectList>();
   }
   return result;
}

/**
 * Get L2 connections for given second node ID
 * Will return empty list if no connections found
 */
void Node::getL2Connections(uint32_t secondNodeId, ObjectArray<ObjLink> *links)
{
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getObjectClass() == OBJECT_INTERFACE)
      {
         Interface *iface = static_cast<Interface*>(object);
         if (iface->getPeerNodeId() == secondNodeId)
         {
            ObjLink *link = new ObjLink();
            link->object1 = m_id;
            link->iface1 = iface->getId();
            link->object2 = secondNodeId;
            link->iface2 = iface->getPeerInterfaceId();
            link->type = LINK_TYPE_NORMAL;
            links->add(link);
         }
      }
   }
   unlockChildList();
}

/**
 * Topology poll
 */
void Node::topologyPoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_topologyPollState.complete(0);
      unlockProperties();
      return;
   }
   unlockProperties();

   poller->setStatus(_T("wait for lock"));
   pollerLock(topology, output);

   POLL_CANCELLATION_CHECKPOINT();

   if (m_status == STATUS_UNMANAGED)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Node %s is unmanaged, topology poll aborted"), m_name);
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node %s [%u] is unmanaged, topology poll aborted"), m_name, m_id);
      pollerUnlock();
      return;
   }

   sendPollerMsg(_T("Starting topology poll of node %s"), m_name);
   nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Started topology poll of node %s [%d]"), m_name, m_id);

   {
      unique_ptr<SNMP_Transport> snmp(isSNMPSupported() ? createSnmpTransportForPoller() : nullptr);
      NodeDeviceContext context(self(), snmp.get());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         poller->setStatus(_T("reading VLANs"));
         VlanList *vlanList = driver.first->getVlans(&context, this, driver.second.get());

         m_topologyMutex.lock();
         if (vlanList != nullptr)
         {
            resolveVlanPorts(vlanList);
            sendPollerMsg(PollOutputLevel::INFO, _T("VLAN list successfully retrieved from node"));
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("VLAN list retrieved from node %s [%d]"), m_name, m_id);
            m_vlans = shared_ptr<VlanList>(vlanList);
         }
         else
         {
            sendPollerMsg(PollOutputLevel::WARNING, _T("Cannot get VLAN list"));
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Cannot retrieve VLAN list from node %s [%d]"), m_name, m_id);
            m_vlans.reset();
         }
         m_topologyMutex.unlock();

         lockProperties();
         uint64_t oldCaps = m_capabilities;
         if (vlanList != nullptr)
            m_capabilities |= NC_HAS_VLANS;
         else
            m_capabilities &= ~NC_HAS_VLANS;
         if (oldCaps != m_capabilities)
            setModified(MODIFY_NODE_PROPERTIES);
         unlockProperties();
      }
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Leases are read before FDB because they are used to resolve IP addresses for connection history
   poller->setStatus(L"reading DHCP leases");
   updateDhcpLeaseSnapshot();

   POLL_CANCELLATION_CHECKPOINT();

   if (isBridge())
   {
      poller->setStatus(_T("reading FDB"));

      shared_ptr<ForwardingDatabase> fdb;

      NodeDeviceContext context(self());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         fdb = readSwitchForwardingDatabase(driver.first, &context, driver.second.get());

         shared_ptr<ForwardingDatabase> prevFdb;
         m_topologyMutex.lock();
         prevFdb = m_fdb;
         m_fdb = fdb;
         m_topologyMutex.unlock();

         UpdateConnectionHistory(m_id, fdb, prevFdb);

         if (fdb != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Switch forwarding database retrieved for node %s [%u]"), m_name, m_id);
            sendPollerMsg(PollOutputLevel::INFO, _T("Switch forwarding database retrieved"));
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Failed to get switch forwarding database from node %s [%u]"), m_name, m_id);
            sendPollerMsg(PollOutputLevel::WARNING, _T("Failed to get switch forwarding database"));
         }
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node %s [%u] is not a bridge - skipping FDB retrieval"), m_name, m_id);
   }

   POLL_CANCELLATION_CHECKPOINT();

   poller->setStatus(_T("building neighbor list"));
   shared_ptr<LinkLayerNeighbors> nbs = BuildLinkLayerNeighborList(this);
   if (nbs != nullptr)
   {
      sendPollerMsg(PollOutputLevel::INFO, _T("Link layer topology retrieved (%d connections found)"), nbs->size());
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Link layer topology retrieved for node %s [%d] (%d connections found)"), m_name, (int)m_id, nbs->size());

      m_topologyMutex.lock();
      bool changed = (m_linkLayerNeighbors == nullptr) || !m_linkLayerNeighbors->equals(*nbs);
      m_linkLayerNeighbors = nbs;
      m_topologyMutex.unlock();
      if (changed)
         setModified(MODIFY_LINK_LAYER_NEIGHBORS, false);

      // Walk through interfaces and update peers
      sendPollerMsg(_T("Updating peer information on interfaces"));
      for(int i = 0; i < nbs->size(); i++)
      {
         LL_NEIGHBOR_INFO *ni = nbs->getConnection(i);
         if (ni->isCached)
            continue;   // ignore cached information

         shared_ptr<NetObj> object = FindObjectById(ni->objectId);
         if (object == nullptr)
            continue;

         if (object->getObjectClass() == OBJECT_NODE)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::topologyPoll(%s [%u]): found peer node %s [%u], localIfIndex=%u remoteIfIndex=%u"),
                      m_name, m_id, object->getName(), object->getId(), ni->ifLocal, ni->ifRemote);
            shared_ptr<Interface> ifLocal = findInterfaceByIndex(ni->ifLocal);
            shared_ptr<Interface> ifRemote = static_cast<Node*>(object.get())->findInterfaceByIndex(ni->ifRemote);
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::topologyPoll(%s [%u]): localIfObject=%s remoteIfObject=%s"), m_name, m_id,
                      (ifLocal != nullptr) ? ifLocal->getName() : _T("(null)"),
                      (ifRemote != nullptr) ? ifRemote->getName() : _T("(null)"));
            if ((ifLocal != nullptr) && (ifRemote != nullptr))
            {
               // Update old peers for local and remote interfaces, if any
               if ((ifRemote->getPeerInterfaceId() != 0) && (ifRemote->getPeerInterfaceId() != ifLocal->getId()))
               {
                  ClearPeer(ifRemote->getPeerInterfaceId());
               }
               if ((ifLocal->getPeerInterfaceId() != 0) && (ifLocal->getPeerInterfaceId() != ifRemote->getId()))
               {
                  ClearPeer(ifLocal->getPeerInterfaceId());
               }

               ifLocal->setPeer(static_cast<Node*>(object.get()), ifRemote.get(), ni->protocol, false);
               ifRemote->setPeer(this, ifLocal.get(), ni->protocol, true);
               sendPollerMsg(_T("   Local interface %s linked to remote interface %s:%s"),
                             ifLocal->getName(), object->getName(), ifRemote->getName());
               nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Local interface %s:%s linked to remote interface %s:%s"),
                         m_name, ifLocal->getName(), object->getName(), ifRemote->getName());
            }
         }
         else if (object->getObjectClass() == OBJECT_ACCESSPOINT)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::topologyPoll(%s [%u]): found peer access point %s [%u], localIfIndex=%u"),
                      m_name, m_id, object->getName(), object->getId(), ni->ifLocal);
            shared_ptr<Interface> ifLocal = findInterfaceByIndex(ni->ifLocal);
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::topologyPoll(%s [%u]): localIfObject=%s"), m_name, m_id,
                      (ifLocal != nullptr) ? ifLocal->getName() : _T("(null)"));
            if (ifLocal != nullptr)
            {
               // Update old peers for local interface, if any
               if ((static_cast<AccessPoint&>(*object).getPeerInterfaceId() != 0) && (static_cast<AccessPoint&>(*object).getPeerInterfaceId() != ifLocal->getId()))
               {
                  ClearPeer(static_cast<AccessPoint&>(*object).getPeerInterfaceId());
               }
               if ((ifLocal->getPeerInterfaceId() != 0) && (ifLocal->getPeerInterfaceId() != object->getId()))
               {
                  ClearPeer(ifLocal->getPeerInterfaceId());
               }

               ifLocal->setPeer(static_cast<AccessPoint*>(object.get()), ni->protocol);
               static_cast<AccessPoint&>(*object).setPeer(this, ifLocal.get(), ni->protocol);
               sendPollerMsg(_T("   Local interface %s linked to access point %s"), ifLocal->getName(), object->getName());
               nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Local interface %s:%s linked to access point %s"), m_name, ifLocal->getName(), object->getName());
            }
         }
      }

      uint32_t peerRetentionTime = ConfigReadULong(_T("Objects.Interfaces.PeerRetentionTime"), 30) * 86400; // Default 30 days

      readLockChildList();
      for(int i = 0; i < getChildList().size(); i++)
      {
         if (getChildList().get(i)->getObjectClass() != OBJECT_INTERFACE)
            continue;

         Interface *iface = static_cast<Interface*>(getChildList().get(i));

         // Clear self-linked interfaces caused by bug in previous release
         if ((iface->getPeerNodeId() == m_id) && (iface->getPeerInterfaceId() == iface->getId()))
         {
            iface->clearPeer();
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("Node::topologyPoll(%s [%u]): Self-linked interface %s [%u] fixed"), m_name, m_id, iface->getName(), iface->getId());
         }
         // Remove outdated peer information
         else if (iface->getPeerNodeId() != 0)
         {
            shared_ptr<NetObj> peerObject = FindObjectById(iface->getPeerNodeId());
            if ((peerObject == nullptr) || ((peerObject->getObjectClass() != OBJECT_NODE) && (peerObject->getObjectClass() != OBJECT_ACCESSPOINT)))
            {
               sendPollerMsg(_T("   Removed outdated peer information from interface %s"), iface->getName());
               nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("Node::topologyPoll(%s [%u]): peer node set on interface \"%s\" but node or access point object does not exist"), m_name, m_id, iface->getName());
               iface->clearPeer();
               continue;
            }

            // Remove peer information if more than one MAC address detected on port
            // Do not change information when interface is down
            if ((iface->getConfirmedOperState() == IF_OPER_STATE_UP) && (iface->getPeerDiscoveryProtocol() == LL_PROTO_FDB) && nbs->isMultipointInterface(iface->getIfIndex()))
            {
               ClearPeer(iface->getPeerInterfaceId());
               iface->clearPeer();
               nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("Node::topologyPoll(%s [%u]): Removed outdated peer information from interface %s [%u] (multiple MAC addresses detected)"), m_name, m_id, iface->getName(), iface->getId());
               continue;
            }

            // Remove expired peer information
            if (iface->clearExpiredPeerData(peerRetentionTime))
            {
               sendPollerMsg(_T("   Removed outdated peer information from interface %s"), iface->getName());
               nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("Node::topologyPoll(%s [%u]): removed outdated peer information from interface \"%s\" [%u] (no confirmation for more than %d days)"),
                  m_name, m_id, iface->getName(), iface->getId(), peerRetentionTime / 86400);
            }
         }
      }
      unlockChildList();

      sendPollerMsg(_T("Link layer topology processed"));
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Link layer topology processed for node %s [%d]"), m_name, m_id);
   }
   else
   {
      sendPollerMsg(PollOutputLevel::FAILURE, _T("Cannot get link layer topology"));
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Read list of associated wireless stations
   if (m_capabilities & (NC_IS_WIFI_CONTROLLER | NC_IS_WIFI_AP))
   {
      poller->setStatus(_T("reading wireless stations"));
      NodeDeviceContext context(self());
      auto driver = getUsableDriverWithData(&context);
      if (driver.first != nullptr)
      {
         ObjectArray<WirelessStationInfo> *stations = driver.first->getWirelessStations(&context, this, driver.second.get());
         if (stations != nullptr)
         {
            sendPollerMsg(_T("   %d wireless stations found"), stations->size());
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("%d wireless stations found on controller node %s [%u]"), stations->size(), m_name, m_id);

            for(int i = 0; i < stations->size(); i++)
            {
               WirelessStationInfo *ws = stations->get(i);

               if (m_capabilities & NC_IS_WIFI_CONTROLLER)
               {
                  shared_ptr<WirelessDomain> wirelessDomain = getWirelessDomain();
                  shared_ptr<AccessPoint> ap = (wirelessDomain != nullptr) ? wirelessDomain->findAccessPointForStation(*ws) : shared_ptr<AccessPoint>();
                  if (ap != nullptr)
                  {
                     ws->apObjectId = ap->getId();
                     ap->getRadioName(ws->rfIndex, ws->rfName, MAX_OBJECT_NAME);
                  }
                  else
                  {
                     ws->apObjectId = 0;
                     ws->rfName[0] = 0;
                  }
               }
               else
               {
                  ws->apObjectId = m_id;
                  getRadioName(ws->rfIndex, ws->rfName, MAX_OBJECT_NAME);
               }

               shared_ptr<Node> node = FindNodeByMAC(ws->macAddr);
               ws->nodeId = (node != nullptr) ? node->getId() : 0;
               if ((node != nullptr) && (!ws->ipAddr.isValid()))
               {
                  shared_ptr<Interface> iface = node->findInterfaceByMAC(MacAddress(ws->macAddr, MAC_ADDR_LENGTH));
                  if ((iface != nullptr) && iface->getFirstUnicastAddressV4().isValid())
                     ws->ipAddr = iface->getFirstUnicastAddressV4();
                  else
                     ws->ipAddr = node->getIpAddress();
               }
            }
         }

         lockProperties();
         delete m_wirelessStations;
         m_wirelessStations = stations;
         unlockProperties();
      }
   }

   if (m_capabilities & NC_IS_OSPF)
   {
      StructArray<OSPFArea> areas;
      StructArray<OSPFInterface> interfaces;
      StructArray<OSPFNeighbor> neighbors;
      bool success = CollectOSPFInformation(this, &areas, &interfaces, &neighbors);

      if (success)
      {
         neighbors.sort(
            []  (const void *a1, const void *a2) -> int
            {
               uint32_t id1 = static_cast<const OSPFNeighbor*>(a1)->routerId;
               uint32_t id2 = static_cast<const OSPFNeighbor*>(a2)->routerId;
               if (id1 < id2)
                  return -1;
               if (id1 > id2)
                  return 1;

               uint32_t ifIndex1 = static_cast<const OSPFNeighbor*>(a1)->ifIndex;
               uint32_t ifIndex2 = static_cast<const OSPFNeighbor*>(a2)->ifIndex;
               return (ifIndex1 < ifIndex2) ? -1 : ((ifIndex1 > ifIndex2) ? 1 : 0);
            });

         areas.sort(
            [] (const void *a1, const void *a2) -> int
            {
               uint32_t id1 = static_cast<const OSPFArea*>(a1)->id;
               uint32_t id2 = static_cast<const OSPFArea*>(a2)->id;
               return (id1 < id2) ? -1 : ((id1 > id2) ? 1 : 0);
            });

         lockProperties();

         bool changed = (m_ospfAreas.size() != areas.size());
         if (!changed)
         {
            for(int i = 0; (i < areas.size()) && !changed; i++)
            {
               if (areas.get(i)->id != m_ospfAreas.get(i)->id)
               {
                  changed = true;
                  break;
               }
            }
         }

         m_ospfAreas.clear();
         m_ospfAreas.addAll(areas);
         if (changed)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("OSPF area configuration changed for node %s [%u]"), m_name, m_id);
            setModified(MODIFY_OSPF_AREAS);
         }

         changed = (m_ospfNeighbors.size() != neighbors.size());
         if (!changed)
         {
            for(int i = 0; (i < neighbors.size()) && !changed; i++)
            {
               OSPFNeighbor *n1 = m_ospfNeighbors.get(i);
               OSPFNeighbor *n2 = neighbors.get(i);
               if ((n1->routerId != n2->routerId) || (n1->ifIndex != n2->ifIndex) || (n1->nodeId != n2->nodeId) || (n1->areaId != n2->areaId) || (n1->state != n2->state) || !n1->ipAddress.equals(n2->ipAddress))
               {
                  changed = true;
                  break;
               }
            }
         }

         m_ospfNeighbors.clear();
         m_ospfNeighbors.addAll(neighbors);
         if (changed)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("OSPF neighbor configuration changed for node %s [%u]"), m_name, m_id);
            setModified(MODIFY_OSPF_NEIGHBORS);
         }

         unlockProperties();
      }
      else
      {
         lockProperties();
         m_ospfAreas.clear();
         m_ospfNeighbors.clear();
         unlockProperties();
      }

      // Update OSPF information on interfaces
      readLockChildList();
      for(int i = 0; i < getChildList().size(); i++)
      {
         NetObj *curr = getChildList().get(i);
         if (curr->getObjectClass() != OBJECT_INTERFACE)
            continue;

         Interface *iface = static_cast<Interface*>(curr);
         bool found = false;
         for(int j = 0; j < interfaces.size(); j++)
         {
            OSPFInterface *ospfInterface = interfaces.get(j);
            if (iface->getIfIndex() == ospfInterface->ifIndex)
            {
               iface->setOSPFInformation(*ospfInterface);
               found = true;
               break;
            }
         }
         if (!found)
         {
            iface->clearOSPFInformation();
         }
      }
      unlockChildList();
   }

   if (m_ipAddress.isValidUnicast())
   {
      POLL_CANCELLATION_CHECKPOINT();

      shared_ptr<NetObj> mgmtNode = FindObjectById(g_dwMgmtNode, OBJECT_NODE);
      if (mgmtNode != nullptr)
      {
         shared_ptr<NetworkPath> trace = TraceRoute(static_pointer_cast<Node>(mgmtNode), self());
         if ((trace != nullptr) && trace->isComplete())
         {
            lockProperties();
            m_lastKnownNetworkPath = trace;
            unlockProperties();
            nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("TopologyPoll(%s [%d]): network path updated"), m_name, m_id);
         }
      }
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Call hooks in loaded modules
   poller->setStatus(_T("calling modules"));
   ENUMERATE_MODULES(pfTopologyPollHook)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("TopologyPoll(%s [%d]): calling hook in module %s"), m_name, m_id, CURRENT_MODULE.name);
      CURRENT_MODULE.pfTopologyPollHook(this, poller);
   }

   POLL_CANCELLATION_CHECKPOINT();

   // Execute hook script
   poller->setStatus(_T("hook"));
   executeHookScript(_T("TopologyPoll"));

   sendPollerMsg(_T("Finished topology poll of node %s"), m_name);

   pollerUnlock();

   nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Finished topology poll of node %s [%d]"), m_name, m_id);
}

/**
 * Add host connections from forwarding database information (ports with single MAC address) to
 * neighbor records and mark ports with more than one MAC address as multipoint
 */
void Node::addHostConnections(LinkLayerNeighbors *nbs)
{
   shared_ptr<ForwardingDatabase> fdb = getCachedSwitchForwardingDatabase();
   if (fdb == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::addHostConnections(%s [%u]): FDB retrieved"), m_name, m_id);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      if (getChildList().get(i)->getObjectClass() != OBJECT_INTERFACE)
         continue;

      Interface *ifLocal = static_cast<Interface*>(getChildList().get(i));
      MacAddress macAddr;
      if (fdb->isSingleMacOnPort(ifLocal->getIfIndex(), &macAddr))
      {
         TCHAR macAddrText[64];
         nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("Node::addHostConnections(%s [%u]): found single MAC %s on interface %s"),
            m_name, m_id, macAddr.toString(macAddrText), ifLocal->getName());
         auto observation = new LinkLayerObservation(LinkLayerDataSource::FDB, LL_PROTO_FDB);
         observation->localPort = ifLocal->getIfIndex();
         observation->remoteMacAddress = macAddr;
         nbs->addObservation(observation);
      }
      else
      {
         nbs->markMultipointInterface(ifLocal->getIfIndex());
      }
   }
   unlockChildList();
}

/**
 * Add existing connections to link layer neighbors table
 */
void Node::addExistingConnections(LinkLayerNeighbors *nbs)
{
   readLockChildList();
   for(int i = 0; i < (int)getChildList().size(); i++)
   {
      if (getChildList().get(i)->getObjectClass() != OBJECT_INTERFACE)
         continue;

      Interface *ifLocal = (Interface *)getChildList().get(i);
      if ((ifLocal->getPeerNodeId() != 0) && (ifLocal->getPeerInterfaceId() != 0))
      {
         shared_ptr<Interface> ifRemote = static_pointer_cast<Interface>(FindObjectById(ifLocal->getPeerInterfaceId(), OBJECT_INTERFACE));
         if (ifRemote != nullptr)
         {
            LL_NEIGHBOR_INFO info;
            info.ifLocal = ifLocal->getIfIndex();
            info.ifRemote = ifRemote->getIfIndex();
            info.objectId = ifLocal->getPeerNodeId();
            info.isPtToPt = true;
            info.protocol = ifLocal->getPeerDiscoveryProtocol();
            info.isCached = true;
            nbs->addConnection(info);
         }
      }
   }
   unlockChildList();
}

/**
 * Invalidate cached link layer neighbor entry for given local interface.
 * Creates a copy of the neighbor list without entries for the specified interface and replaces the cached version.
 */
void Node::invalidateLinkLayerNeighbor(uint32_t ifIndex)
{
   bool changed = false;
   m_topologyMutex.lock();
   if (m_linkLayerNeighbors != nullptr)
   {
      shared_ptr<LinkLayerNeighbors> nbs = m_linkLayerNeighbors->copyWithoutLocalInterface(ifIndex);
      changed = (nbs->size() != m_linkLayerNeighbors->size());
      m_linkLayerNeighbors = nbs;
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 5, _T("Node::invalidateLinkLayerNeighbor(%s [%u]): removed cached entry for ifIndex %u"), m_name, m_id, ifIndex);
   }
   m_topologyMutex.unlock();
   if (changed)
      setModified(MODIFY_LINK_LAYER_NEIGHBORS, false);
}

/**
 * Resolve port indexes in VLAN list
 */
void Node::resolveVlanPorts(VlanList *vlanList)
{
   HashMap<uint32_t, IntegerArray<uint32_t>> vlansByIface(Ownership::False);
   for(int i = 0; i < vlanList->size(); i++)
   {
      VlanInfo *vlan = vlanList->get(i);
      for(int j = 0; j < vlan->getNumPorts(); j++)
      {
         const VlanPortInfo *port = vlan->getPort(j);
         shared_ptr<Interface> iface;
         switch(vlan->getPortReferenceMode())
         {
            case VLAN_PRM_IFINDEX:  // interface index
               iface = findInterfaceByIndex(port->portId);
               break;
            case VLAN_PRM_BPORT:    // bridge port number
               iface = findBridgePort(port->portId);
               break;
            case VLAN_PRM_PHYLOC:   // physical location
               iface = findInterfaceByLocation(port->location);
               break;
         }
         if (iface != nullptr)
         {
            vlan->resolvePort(j, iface->getPhysicalLocation(), iface->getIfIndex(), iface->getId());
            IntegerArray<uint32_t> *vlans = vlansByIface.get(iface->getId());
            if (vlans == nullptr)
            {
               vlans = new IntegerArray<uint32_t>(16, 16);
               vlansByIface.set(iface->getId(), vlans);
            }
            vlans->add(vlan->getVlanId());
         }
      }
   }

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *o = getChildList().get(i);
      if (o->getObjectClass() == OBJECT_INTERFACE)
      {
         IntegerArray<uint32_t> *vlans = vlansByIface.get(o->getId());
         if (vlans != nullptr)
            vlans->sortAscending();
         static_cast<Interface*>(o)->updateVlans(vlans);
      }
   }
   unlockChildList();
}

/**
 * Subnet creation lock
 */
static Mutex s_subnetCreationMutex;

/**
 * Create new subnet and binds to this node
 */
shared_ptr<Subnet> Node::createSubnet(InetAddress& baseAddr, bool syntheticMask)
{
   if (syntheticMask)
   {
      // For synthetic mask, adjust base address using the host-bearing address so that
      // AdjustSubnetBaseAddress() can narrow the mask to the largest non-overlapping subnet around the host.
      if (!AdjustSubnetBaseAddress(baseAddr, m_zoneUIN))
         return shared_ptr<Subnet>();
   }

   InetAddress addr = baseAddr.getSubnetAddress();

   // Subnet with non-unicast base address (for example ::/64 derived from malformed IPv6 address with zeroed prefix)
   // will not be added to address index, and therefore will be created again on each poll.
   // Reserved ranges (0.0.0.0/8, IPv4-mapped, NAT64, Teredo, 6to4, SRv6 SIDs, etc.) never form
   // a segment where nodes communicate, so no subnet is created for them either.
   if (!addr.isValidUnicast() || addr.isReserved())
   {
      wchar_t buffer[64];
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Node::createSubnet(%s [%u]): refusing to create subnet with invalid base address %s/%d",
            m_name, m_id, addr.toString(buffer), addr.getMaskBits());
      return shared_ptr<Subnet>();
   }

   if (IsAddressInTopologyExcludedSubnet(m_zoneUIN, addr))
      return shared_ptr<Subnet>();

   shared_ptr<Subnet> subnet = make_shared<Subnet>(addr, m_zoneUIN, syntheticMask);

   ScriptVMHandle vm = CreateServerScriptVM(_T("Hook::CreateSubnet"), self());
   if (vm.isValid())
   {
      bool pass;
      vm->setUserData(this);
      NXSL_Value *argv = subnet->createNXSLObject(vm);
      if (vm->run(1, &argv))
      {
         pass = vm->getResult()->getValueAsBoolean();
      }
      else
      {
         pass = false;  // Consider script runtime error as blocking
         nxlog_debug(4, _T("Node::createSubnet(%s [%u]): hook script execution error: %s"), m_name, m_id, vm->getErrorText());
         ReportScriptError(SCRIPT_CONTEXT_OBJECT, this, 0, vm->getErrorText(), _T("Hook::CreateSubnet"));
      }
      vm.destroy();
      nxlog_debug(6, _T("Node::createSubnet(%s [%u]): subnet \"%s\" %s by filter"),
                m_name, m_id, subnet->getName(), pass ? _T("accepted") : _T("rejected"));
      if (!pass)
      {
         subnet.reset();
      }
   }
   else
   {
      nxlog_debug(7, _T("Node::createSubnet(%s [%u]): hook script \"Hook::CreateSubnet\" %s"), m_name, m_id, HookScriptLoadErrorToText(vm.failureReason()));
   }

   if (subnet != nullptr)
   {
      // Insert new subnet atomically - otherwise two polls running in parallel could create same subnet twice
      s_subnetCreationMutex.lock();
      shared_ptr<Subnet> s = FindSubnetByIP(m_zoneUIN, subnet->getIpAddress());
      if (s == nullptr)
      {
         NetObjInsert(subnet, true, false);
         if (g_flags & AF_ENABLE_ZONING)
         {
            shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
            if (zone != nullptr)
            {
               linkObjects(zone, subnet);
            }
            else
            {
               nxlog_debug(1, _T("Node::createSubnet(): Inconsistent configuration - zone %d does not exist"), (int)m_zoneUIN);
            }
         }
         else
         {
            linkObjects(g_entireNetwork, subnet);
         }
         nxlog_debug(4, _T("Node::createSubnet(): Created new subnet %s [%u] for node %s [%u]"),
                  subnet->getName(), subnet->getId(), m_name, m_id);
      }
      else
      {
         // This subnet already exist
         subnet = s;
      }
      s_subnetCreationMutex.unlock();
      subnet->addNode(self());
   }
   return subnet;
}

/**
 * Check subnet bindings
 */
void Node::checkSubnetBinding()
{
   shared_ptr<Cluster> cluster = getCluster();

   // Build consolidated IP address list
   InetAddressList addrList;
   unique_ptr<SharedObjectArray<NetObj>> interfaces = getChildren(OBJECT_INTERFACE);
   for(const shared_ptr<NetObj>& curr : *interfaces)
   {
      Interface *iface = static_cast<Interface*>(curr.get());
      if (iface->isExcludedFromTopology())
         continue;

      InetAddressList ifaceAddrList = iface->getIpAddressList();
      for(int m = 0; m < ifaceAddrList.size(); m++)
      {
         InetAddress a = ifaceAddrList.get(m);
         if (a.isValidUnicast())
         {
            addrList.add(a);
         }
      }
   }

   // Check if we have subnet bindings for all interfaces
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Checking subnet bindings for node %s [%u]", m_name, m_id);
   for(int i = 0; i < addrList.size(); i++)
   {
      InetAddress addr = addrList.get(i);

      if (IsAddressInTopologyExcludedSubnet(m_zoneUIN, addr))
         continue;

      wchar_t buffer[64];
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, L"Node::checkSubnetBinding(%s [%u]): checking address %s/%d", m_name, m_id, addr.toString(buffer), addr.getMaskBits());

      shared_ptr<Interface> iface = findInterfaceByIP(addr);
      if (iface == nullptr)
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_CONF_POLL, _T("Internal error: cannot find interface object in Node::checkSubnetBinding()"));
         continue;   // Something goes really wrong
      }

      // Is cluster interconnect interface?
      bool isSync = (cluster != nullptr) ? cluster->isSyncAddr(addr) : false;

      shared_ptr<Subnet> pSubnet = FindSubnetForNode(m_zoneUIN, addr);
      if (pSubnet != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node::checkSubnetBinding(%s [%d]): found subnet %s [%u]"), m_name, m_id, pSubnet->getName(), pSubnet->getId());
         if (isSync)
         {
            pSubnet.reset();   // No further checks on this subnet
         }
         else
         {
            if (pSubnet->isSyntheticMask() && !iface->isSyntheticMask() && (addr.getMaskBits() > 0))
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Setting correct netmask for subnet %s [%u] from node %s [%u]"),
                        pSubnet->getName(), pSubnet->getId(), m_name, m_id);
               if ((addr.getHostBits() < 2) && (getParentCount() > 1))
               {
                  /* Delete subnet object if we try to change it's netmask to 255.255.255.255 or 255.255.255.254 and
                   node has more than one parent. hasIfaceForPrimaryIp parameter should prevent us from going in
                   loop (creating and deleting all the time subnet). */
                  pSubnet->deleteObject();
                  pSubnet.reset();   // prevent binding to deleted subnet
               }
               else
               {
                  pSubnet->setCorrectMask(addr.getSubnetAddress());
               }
            }

            // Check if node is linked to this subnet
            if ((pSubnet != nullptr) && !pSubnet->isDirectChild(m_id))
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"Restored link between subnet %s [%u] and node %s [%u]",
                        pSubnet->getName(), pSubnet->getId(), m_name, m_id);
               pSubnet->addNode(self());
            }
         }
      }
      else if (!isSync)
      {
         wchar_t buffer[64];
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, L"Missing subnet for address %s/%d on interface %s [%u]",
            addr.toString(buffer), addr.getMaskBits(), iface->getName(), iface->getIfIndex());

         // Ignore masks 255.255.255.255 and 255.255.255.254 - some point-to-point interfaces can have such mask
         if (addr.getHostBits() > 1)
         {
            if (addr.getMaskBits() > 0)
            {
               pSubnet = createSubnet(addr, iface->isSyntheticMask());
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Zero subnet mask on interface %s [%u]"), iface->getName(), iface->getIfIndex());
               addr.setMaskBits((addr.getFamily() == AF_INET) ? ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv4"), 24) : ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv6"), 64));
               pSubnet = createSubnet(addr, true);
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Subnet not required for address %s/%d on interface %s [%u]"),
               addr.toString(buffer), addr.getMaskBits(), iface->getName(), iface->getIfIndex());
         }
      }

      // Check if subnet mask is correct on interface
      if ((pSubnet != nullptr) && (pSubnet->getIpAddress().getMaskBits() != addr.getMaskBits()) && (addr.getHostBits() > 0))
      {
         EventBuilder(EVENT_INCORRECT_NETMASK, m_id)
            .param(_T("interfaceObjectId"), iface->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("interfaceIndex"), iface->getIfIndex())
            .param(_T("interfaceName"), iface->getName())
            .param(_T("actualNetworkMask"), addr.getMaskBits())
            .param(_T("correctNetworkMask"), pSubnet->getIpAddress().getMaskBits())
            .post();
      }
   }

   // Some devices may report interface list, but without IP
   // To prevent such nodes from hanging at top of the tree, attempt
   // to find subnet for node's primary IP
   if ((getParentsCount(OBJECT_SUBNET) == 0) && m_ipAddress.isValidUnicast() && !(m_flags & NF_EXTERNAL_GATEWAY) && !addrList.hasAddress(m_ipAddress))
   {
      shared_ptr<Subnet> pSubnet = FindSubnetForNode(m_zoneUIN, m_ipAddress);
      if (pSubnet != nullptr)
      {
         // Check if node is linked to this subnet
         if (!pSubnet->isDirectChild(m_id))
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Restored link between subnet %s [%u] and node %s [%u]"), pSubnet->getName(), pSubnet->getId(), m_name, m_id);
            pSubnet->addNode(self());
         }
      }
      else
      {
         InetAddress addr(m_ipAddress);
         addr.setMaskBits((addr.getFamily() == AF_INET) ? ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv4"), 24) : ConfigReadInt(_T("Objects.Subnets.DefaultSubnetMaskIPv6"), 64));
         createSubnet(addr, true);
      }
   }

   // Check for incorrect parent subnets
   unique_ptr<SharedObjectArray<NetObj>> subnets = getParents(OBJECT_SUBNET);
   SharedObjectArray<NetObj> unlinkList(subnets->size());
   for(const shared_ptr<NetObj>& parent : *subnets)
   {
      Subnet *subnet = static_cast<Subnet*>(parent.get());
      if (subnet->getIpAddress().contains(m_ipAddress) && !(m_flags & NF_EXTERNAL_GATEWAY))
         continue;   // primary IP is in given subnet

      int j;
      for(j = 0; j < addrList.size(); j++)
      {
         const InetAddress& addr = addrList.get(j);
         if (subnet->getIpAddress().contains(addr))
         {
            if ((cluster != nullptr) && cluster->isSyncAddr(addr))
            {
               j = addrList.size(); // Cause to unbind from this subnet
            }
            break;
         }
      }
      if (j == addrList.size())
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Node::CheckSubnetBinding(): Subnet %s [%u] is incorrect for node %s [%u]"),
               subnet->getName(), subnet->getId(), m_name, m_id);
         unlinkList.add(parent);
      }
   }

   // Unlink for incorrect subnet objects
   for(const shared_ptr<NetObj>& o : unlinkList)
   {
      unlinkObjects(o.get(), this);
      o->calculateCompoundStatus();
   }
}

/**
 * Update interface names
 */
void Node::updateInterfaceNames(PollOutputWriter *output)
{
   _pollerLock();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      _pollerUnlock();
      return;
   }

   m_pollOutputWriter = output;

   if (m_status == STATUS_UNMANAGED)
   {
      sendPollerMsg(PollOutputLevel::WARNING, _T("Node %s is unmanaged, interface names poll aborted"), m_name);
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("Node %s [%u] is unmanaged, interface names poll aborted"), m_name, m_id);
      m_pollOutputWriter = nullptr;
      _pollerUnlock();
      return;
   }

   sendPollerMsg(_T("Starting interface names poll of node %s"), m_name);
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Starting interface names poll of node %s (ID: %d)"), m_name, m_id);

   // Retrieve interface list
   InterfaceList *pIfList = getInterfaceList();
   if (pIfList != nullptr)
   {
      int useAliases = ConfigReadInt(_T("Objects.Interfaces.UseAliases"), 0);

      // Check names of existing interfaces
      for(int j = 0; j < pIfList->size(); j++)
      {
         InterfaceInfo *ifInfo = pIfList->get(j);

         // Child list should not be locked while interface is checked: name expansion can run a script that accesses this list
         shared_ptr<Interface> iface = findInterfaceByIndex(ifInfo->index);
         if (iface != nullptr)
         {
            sendPollerMsg(_T("   Checking interface %u (%s)"), iface->getIfIndex(), iface->getName());

            TCHAR ifObjectName[MAX_OBJECT_NAME], expandedName[MAX_OBJECT_NAME];
            BuildInterfaceObjectName(ifObjectName, *ifInfo, useAliases);
            iface->expandName(ifObjectName, expandedName);
            if (_tcscmp(expandedName, iface->getName()))
            {
               iface->setName(expandedName);
               sendPollerMsg(PollOutputLevel::WARNING, _T("   Object name of interface %u changed to %s"), iface->getIfIndex(), expandedName);
            }
            if (_tcscmp(ifInfo->name, iface->getIfName()))
            {
               iface->setIfName(ifInfo->name);
               sendPollerMsg(PollOutputLevel::WARNING, _T("   Name of interface %u changed to %s"), iface->getIfIndex(), ifInfo->name);
            }
            if (_tcscmp(ifInfo->description, iface->getDescription()))
            {
               iface->setDescription(ifInfo->description);
               sendPollerMsg(PollOutputLevel::WARNING, _T("   Description of interface %u changed to %s"), iface->getIfIndex(), ifInfo->description);
            }
            if (_tcscmp(ifInfo->alias, iface->getIfAlias()))
            {
               if (iface->getAlias().isEmpty() || !_tcscmp(iface->getIfAlias(), iface->getAlias()))
               {
                  iface->setAlias(ifInfo->alias);
                  sendPollerMsg(PollOutputLevel::WARNING, _T("   Alias of interface %u changed to %s"), iface->getIfIndex(), ifInfo->alias);
               }
               iface->setIfAlias(ifInfo->alias);
               sendPollerMsg(PollOutputLevel::WARNING, _T("   SNMP alias of interface %u changed to %s"), iface->getIfIndex(), ifInfo->alias);
            }
         }
      }

      delete pIfList;
   }
   else     /* pIfList == nullptr */
   {
      sendPollerMsg(PollOutputLevel::FAILURE, _T("   Unable to get interface list from node"));
   }

   // Finish poll
   sendPollerMsg(_T("Finished interface names poll of node %s"), m_name);
   m_pollOutputWriter = nullptr;
   _pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("Finished interface names poll of node %s (ID: %d)"), m_name, m_id);
}

/**
 * Get list of hardware components as JSON array
 */
json_t *Node::getHardwareComponentsAsJSON()
{
   json_t *componentsArray = nullptr;
   lockProperties();
   if (m_hardwareComponents != nullptr)
   {
      componentsArray = json_array();
      int hcSize = m_hardwareComponents->size();
      for (int i = 0; i < hcSize; i++)
      {
         json_array_append_new(componentsArray, m_hardwareComponents->get(i)->toJson());
      }
   }
   unlockProperties();
   return componentsArray;
}

/**
 * Get list of software packages as JSON array
 */
json_t *Node::getSoftwarePackagesAsJSON(const wchar_t *filter)
{
   json_t *packagesArray = nullptr;
   lockProperties();
   if (m_softwarePackages != nullptr)
   {
      packagesArray = json_array();
      int spSize = m_softwarePackages->size();
      for (int i = 0; i < spSize; i++)
      {
         SoftwarePackage *pkg = m_softwarePackages->get(i);
         if ((filter == nullptr) || (wcsistr(pkg->getName(), filter) != nullptr) || (wcsistr(pkg->getDescription(), filter) != nullptr))
            json_array_append_new(packagesArray, pkg->toJson());
      }
   }
   unlockProperties();
   return packagesArray;
}

/**
 * Get list of parent objects for NXSL script
 */
NXSL_Value *Node::getParentsForNXSL(NXSL_VM *vm)
{
   NXSL_Array *parents = new NXSL_Array(vm);
   int index = 0;

   unique_ptr<SharedObjectArray<NetObj>> parentList = getParents();
   for(const shared_ptr<NetObj>& object : *parentList)
   {
      if ((object->getObjectClass() != OBJECT_TEMPLATE) && object->isTrustedObject(m_id) && vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, object.get()))
      {
         parents->set(index++, object->createNXSLObject(vm));
      }
   }

   return vm->createValue(parents);
}

/**
 * Get list of interface objects for NXSL script
 */
NXSL_Value *Node::getInterfacesForNXSL(NXSL_VM *vm)
{
   NXSL_Array *ifaces = new NXSL_Array(vm);
   int index = 0;

   unique_ptr<SharedObjectArray<NetObj>> interfaces = getChildren(OBJECT_INTERFACE);
   for(const shared_ptr<NetObj>& iface : *interfaces)
   {
      if (vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, iface.get()))
      {
         ifaces->set(index++, iface->createNXSLObject(vm));
      }
   }

   return vm->createValue(ifaces);
}

/**
 * Get list of firmware for NXSL script
 */
NXSL_Value *Node::getFirmwareForNXSL(NXSL_VM *vm)
{
   NXSL_Array *a = new NXSL_Array(vm);
   lockProperties();
   for(int i = 0; i < m_firmware.size(); i++)
      a->append(vm->createValue(vm->createObject(&g_nxslFirmwareClass, MemCopyBlock(m_firmware.get(i), sizeof(FirmwareInfo)))));
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Get list of hardware components for NXSL script
 */
NXSL_Value *Node::getHardwareComponentsForNXSL(NXSL_VM* vm)
{
   NXSL_Array* a = new NXSL_Array(vm);
   lockProperties();
   if (m_hardwareComponents != nullptr)
   {
      int hcSize = m_hardwareComponents->size();
      for (int i = 0; i < hcSize; i++)
      {
         a->append(vm->createValue(vm->createObject(&g_nxslHardwareComponent, new HardwareComponent(*m_hardwareComponents->get(i)))));
      }
   }
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Collect serial numbers of components in ENTITY-MIB tree
 */
static void CollectComponentSerialNumbers(const Component *component, StringSet *serials)
{
   const TCHAR *serial = component->getSerial();
   if ((serial != nullptr) && (*serial != 0))
      serials->add(serial);
   for(const Component *child : component->getChildren())
      CollectComponentSerialNumbers(child, serials);
}

/**
 * Get serial numbers of all inventoried components of this node (ENTITY-MIB component tree and agent hardware inventory),
 * excluding node's own serial number. Returns nullptr if node has no component inventory at all.
 */
unique_ptr<StringSet> Node::getComponentSerialNumbers() const
{
   lockProperties();
   if ((m_components == nullptr) && (m_hardwareComponents == nullptr))
   {
      unlockProperties();
      return unique_ptr<StringSet>();
   }

   auto serials = make_unique<StringSet>();
   if ((m_components != nullptr) && (m_components->getRoot() != nullptr))
      CollectComponentSerialNumbers(m_components->getRoot(), serials.get());
   if (m_hardwareComponents != nullptr)
   {
      for(const HardwareComponent *c : *m_hardwareComponents)
      {
         if (*c->getSerialNumber() != 0)
            serials->add(c->getSerialNumber());
      }
   }
   if ((m_serialNumber != nullptr) && (*m_serialNumber != 0))
      serials->remove(m_serialNumber);
   unlockProperties();
   return serials;
}

/**
 * Find component in ENTITY-MIB tree by serial number
 */
static const Component *FindComponentBySerialNumber(const Component *component, const wchar_t *serial)
{
   const TCHAR *componentSerial = component->getSerial();
   if ((componentSerial != nullptr) && !wcscmp(componentSerial, serial))
      return component;
   for(const Component *child : component->getChildren())
   {
      const Component *match = FindComponentBySerialNumber(child, serial);
      if (match != nullptr)
         return match;
   }
   return nullptr;
}

/**
 * Get vendor and model of inventoried component identified by serial number. Returns false if component not found.
 */
bool Node::getComponentIdentification(const wchar_t *serial, MutableString *vendor, MutableString *model) const
{
   bool found = false;
   lockProperties();
   if ((m_components != nullptr) && (m_components->getRoot() != nullptr))
   {
      const Component *c = FindComponentBySerialNumber(m_components->getRoot(), serial);
      if (c != nullptr)
      {
         *vendor = CHECK_NULL_EX(c->getVendor());
         *model = CHECK_NULL_EX(c->getModel());
         found = true;
      }
   }
   if (!found && (m_hardwareComponents != nullptr))
   {
      for(const HardwareComponent *c : *m_hardwareComponents)
      {
         if (!wcscmp(c->getSerialNumber(), serial))
         {
            *vendor = c->getVendor();
            *model = c->getModel();
            found = true;
            break;
         }
      }
   }
   unlockProperties();
   return found;
}

/**
 * Get assets linked to components of this node for NXSL script
 */
NXSL_Value *Node::getComponentAssetsForNXSL(NXSL_VM *vm)
{
   NXSL_Array *a = new NXSL_Array(vm);
   unique_ptr<SharedObjectArray<NetObj>> assets = GetComponentAssets(m_id);
   for(int i = 0; i < assets->size(); i++)
   {
      NetObj *asset = assets->get(i);
      if (vm->validateAccess(NXSL_AC_OBJECT, OBJECT_ACCESS_READ, asset))
         a->append(asset->createNXSLObject(vm));
   }
   return vm->createValue(a);
}

/**
 * Get list of software packages for NXSL script
 */
NXSL_Value* Node::getSoftwarePackagesForNXSL(NXSL_VM* vm)
{
   NXSL_Array *a = new NXSL_Array(vm);
   lockProperties();
   if (m_softwarePackages != nullptr)
   {
      int hcSize = m_softwarePackages->size();
      for (int i = 0; i < hcSize; i++)
      {
         a->append(vm->createValue(vm->createObject(&g_nxslSoftwarePackage, new SoftwarePackage(*m_softwarePackages->get(i)))));
      }
   }
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Get list of installed packages for NXSL script with optional filtering
 */
NXSL_Value* Node::getInstalledPackagesForNXSL(NXSL_VM* vm, const wchar_t *filter, bool useRegex)
{
   if ((filter == nullptr) || (filter[0] == 0))
      return getSoftwarePackagesForNXSL(vm);

   NXSL_Array *a = new NXSL_Array(vm);

   PCRE *compiledRegex = nullptr;
   if (useRegex && (filter != nullptr) && (filter[0] != 0))
   {
      const char *eptr;
      int eoffset;
      compiledRegex = _pcre_compile_t(reinterpret_cast<const PCRE_TCHAR*>(filter), PCRE_COMMON_FLAGS | PCRE_CASELESS, &eptr, &eoffset, nullptr);
      if (compiledRegex == nullptr)
      {
         nxlog_debug_tag(L"nxsl.packages", 6, L"Node::getInstalledPackagesForNXSL: invalid regular expression \"%s\"", filter);
         return vm->createValue(a);  // Return empty array on invalid regex
      }
   }

   bool useGlob = !useRegex && ((filter != nullptr) && ((wcschr(filter, L'*') != nullptr) || (wcschr(filter, L'?') != nullptr)));

   lockProperties();
   if (m_softwarePackages != nullptr)
   {
      for (int i = 0; i < m_softwarePackages->size(); i++)
      {
         SoftwarePackage *pkg = m_softwarePackages->get(i);
         bool match = true;

         if ((filter != nullptr) && (filter[0] != 0))
         {
            if (compiledRegex != nullptr)
            {
               int pmatch[30];
               int rc = _pcre_exec_t(compiledRegex, nullptr, reinterpret_cast<const PCRE_TCHAR*>(pkg->getName()), static_cast<int>(wcslen(pkg->getName())), 0, 0, pmatch, 30);
               match = (rc >= 0);

               if (!match && (pkg->getDescription() != nullptr))
               {
                  rc = _pcre_exec_t(compiledRegex, nullptr,
                     reinterpret_cast<const PCRE_TCHAR*>(pkg->getDescription()),
                     static_cast<int>(_tcslen(pkg->getDescription())), 0, 0, pmatch, 30);
                  match = (rc >= 0);
               }
            }
            else if (useGlob)
            {
               match = MatchStringW(filter, pkg->getName(), false);
               if (!match && (pkg->getDescription() != nullptr))
                  match = MatchStringW(filter, pkg->getDescription(), false);
            }
            else
            {
               match = (wcsistr(pkg->getName(), filter) != nullptr);
               if (!match && (pkg->getDescription() != nullptr))
                  match = (wcsistr(pkg->getDescription(), filter) != nullptr);
            }
         }

         if (match)
         {
            a->append(vm->createValue(vm->createObject(&g_nxslSoftwarePackage, new SoftwarePackage(*pkg))));
         }
      }
   }
   unlockProperties();

   if (compiledRegex != nullptr)
      _pcre_free_t(compiledRegex);

   return vm->createValue(a);
}

/**
 * Get list of OSPF areas for use within NXSL
 */
NXSL_Value *Node::getOSPFAreasForNXSL(NXSL_VM *vm)
{
   NXSL_Array *a = new NXSL_Array(vm);
   lockProperties();
   for (int i = 0; i < m_ospfAreas.size(); i++)
   {
      a->append(vm->createValue(vm->createObject(&g_nxslOSPFAreaClass, new OSPFArea(*m_ospfAreas.get(i)))));
   }
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Get list of OSPF neighbors for use within NXSL
 */
NXSL_Value *Node::getOSPFNeighborsForNXSL(NXSL_VM *vm)
{
   NXSL_Array *a = new NXSL_Array(vm);
   lockProperties();
   for (int i = 0; i < m_ospfNeighbors.size(); i++)
   {
      a->append(vm->createValue(vm->createObject(&g_nxslOSPFNeighborClass, new OSPFNeighbor(*m_ospfNeighbors.get(i)))));
   }
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Check if message ID received from agent is not a duplicate of already received one. Upper 32 bits of
 * agent event, syslog message, and data push request IDs identify run of the process that generated the
 * message (agent or external subagent) and are compared only for equality; lower 32 bits are message
 * counter within that run. Zero ID is never valid.
 */
static inline bool IsNewAgentMessageId(uint64_t id, uint64_t lastId)
{
   return (id > lastId) || ((id != 0) && ((id >> 32) != (lastId >> 32)));
}

/**
 * Check and update last agent trap ID
 */
bool Node::checkAgentTrapId(uint64_t trapId)
{
   lockProperties();
   bool valid = IsNewAgentMessageId(trapId, m_lastAgentTrapId);
   if (valid)
      m_lastAgentTrapId = trapId;
   unlockProperties();
   return valid;
}

/**
 * Check and update last agent SNMP trap ID
 */
bool Node::checkSNMPTrapId(uint32_t id)
{
   lockProperties();
   bool valid = (id > m_lastSNMPTrapId);
   if (valid)
      m_lastSNMPTrapId = id;
   unlockProperties();
   return valid;
}

/**
 * Check and update last syslog message ID
 */
bool Node::checkSyslogMessageId(uint64_t id)
{
   lockProperties();
   bool valid = IsNewAgentMessageId(id, m_lastSyslogMessageId);
   if (valid)
      m_lastSyslogMessageId = id;
   unlockProperties();
   return valid;
}

/**
 * Check and update last windows log message ID
 */
bool Node::checkWindowsEventId(uint64_t id)
{
   lockProperties();
   bool valid = (id > m_lastWindowsEventId);
   if (valid)
      m_lastWindowsEventId = id;
   unlockProperties();
   return valid;
}

/**
 * Check and update last agent data push request ID
 */
bool Node::checkAgentPushRequestId(uint64_t requestId)
{
   lockProperties();
   bool valid = IsNewAgentMessageId(requestId, m_lastAgentPushRequestId);
   if (valid)
      m_lastAgentPushRequestId = requestId;
   unlockProperties();
   return valid;
}

/**
 * Check if data collection is disabled
 */
bool Node::isDataCollectionDisabled()
{
   return (m_flags & DCF_DISABLE_DATA_COLLECT) != 0;
}

/**
 * Get LLDP local port info by LLDP local ID
 *
 * @param idType port ID type (value of lldpLocPortIdSubtype)
 * @param id port ID
 * @param idLen port ID length in bytes
 * @param buffer buffer for storing port information
 */
bool Node::getLldpLocalPortInfo(uint32_t idType, BYTE *id, size_t idLen, LLDP_LOCAL_PORT_INFO *port) const
{
   bool result = false;
   lockProperties();
   if (m_lldpLocalPortInfo != nullptr)
   {
      for(int i = 0; i < m_lldpLocalPortInfo->size(); i++)
      {
         LLDP_LOCAL_PORT_INFO *p = m_lldpLocalPortInfo->get(i);
         if ((idType == p->localIdSubtype) && (idLen == p->localIdLen) && !memcmp(id, p->localId, idLen))
         {
            memcpy(port, p, sizeof(LLDP_LOCAL_PORT_INFO));
            result = true;
            break;
         }
      }
   }
   unlockProperties();
   return result;
}

/**
 * Get LLDP local port info by lldpLocPortNum
 *
 * @param localPortNumber port number (value of lldpLocPortNum)
 * @param port buffer for storing port information
 */
bool Node::getLldpLocalPortInfo(uint32_t localPortNumber, LLDP_LOCAL_PORT_INFO *port) const
{
   bool result = false;
   lockProperties();
   if (m_lldpLocalPortInfo != nullptr)
   {
      for(int i = 0; i < m_lldpLocalPortInfo->size(); i++)
      {
         LLDP_LOCAL_PORT_INFO *p = m_lldpLocalPortInfo->get(i);
         if (localPortNumber == p->portNumber)
         {
            memcpy(port, p, sizeof(LLDP_LOCAL_PORT_INFO));
            result = true;
            break;
         }
      }
   }
   unlockProperties();
   return result;
}

/**
 * Show node LLDP information
 */
void Node::showLLDPInfo(ServerConsole *console) const
{
   TCHAR buffer[LLDP_ID_TEXT_BUFFER_SIZE];

   lockProperties();
   console->printf(_T("\x1b[1m*\x1b[0m Node LLDP ID: %s\n\n"), m_lldpNodeId);
   console->print(_T("\x1b[1m*\x1b[0m Local LLDP ports\n"));
   if (m_lldpLocalPortInfo != nullptr)
   {
      console->print(_T("   Port | ifIndex | ST | Len | Local ID                 | Description\n")
                     _T("   -----+---------+----+-----+--------------------------+--------------------------------------\n"));
      for(int i = 0; i < m_lldpLocalPortInfo->size(); i++)
      {
         LLDP_LOCAL_PORT_INFO *port = m_lldpLocalPortInfo->get(i);
         console->printf(_T("   %4u | %7u | %2u | %3d | %-24s | %s\n"), port->portNumber, port->ifIndex,
                  port->localIdSubtype, (int)port->localIdLen, BinToStr(port->localId, MIN(port->localIdLen, MAX_LLDP_ID_TEXT_LEN), buffer), port->ifDescr);
      }
   }
   else
   {
      console->print(_T("   No local LLDP port info\n"));
   }
   unlockProperties();
}

/**
 * Fill NXCP message with software package list
 */
void Node::writePackageListToMessage(NXCPMessage *msg)
{
   lockProperties();
   if (m_softwarePackages != nullptr)
   {
      msg->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(m_softwarePackages->size()));
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < m_softwarePackages->size(); i++)
      {
         m_softwarePackages->get(i)->fillMessage(msg, fieldId);
         fieldId += 10;
      }
      msg->setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      msg->setField(VID_RCC, RCC_NO_SOFTWARE_PACKAGE_DATA);
   }
   unlockProperties();
}

/**
 * Fill NXCP message with hardware component list
 */
void Node::writeHardwareListToMessage(NXCPMessage *msg)
{
   lockProperties();
   if (m_hardwareComponents != nullptr)
   {
      msg->setField(VID_NUM_ELEMENTS, m_hardwareComponents->size());
      UINT32 varId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < m_hardwareComponents->size(); i++)
      {
         m_hardwareComponents->get(i)->fillMessage(msg, varId);
         varId += 64;
      }
      msg->setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      msg->setField(VID_RCC, RCC_NO_HARDWARE_DATA);
   }
   unlockProperties();
}

/**
 * Create DCI Table form list of registered wireless stations
 */
shared_ptr<Table> Node::wsListAsTable()
{
   shared_ptr<Table> result;
   lockProperties();
   if (m_wirelessStations != nullptr)
   {
      result = make_shared<Table>();
      result->addColumn(_T("MAC_ADDRESS"), DCI_DT_STRING, _T("Mac address"), true);
      result->addColumn(_T("IP_ADDRESS"), DCI_DT_STRING, _T("IP address"));
      result->addColumn(_T("NODE_ID"), DCI_DT_UINT, _T("Node id"));
      result->addColumn(_T("NODE_NAME"), DCI_DT_STRING, _T("Node name"));
      result->addColumn(_T("ZONE_UIN"), DCI_DT_INT, _T("Zone UIN"));
      result->addColumn(_T("ZONE_NAME"), DCI_DT_STRING, _T("Zone name"));
      result->addColumn(_T("AP_ID"), DCI_DT_STRING, _T("Access point id"));
      result->addColumn(_T("AP"), DCI_DT_STRING, _T("Access point"));
      result->addColumn(_T("RADIO"), DCI_DT_STRING, _T("Radio"));
      result->addColumn(_T("RADIO_INDEX"), DCI_DT_UINT, _T("Radio index"));
      result->addColumn(_T("SSID"), DCI_DT_STRING, _T("SSID"));
      result->addColumn(_T("VLAN"), DCI_DT_UINT, _T("VLAN"));

      for(int i = 0; i < m_wirelessStations->size(); i++)
      {
         result->addRow();
         WirelessStationInfo *ws = m_wirelessStations->get(i);

         TCHAR mac[64];
         result->set(0, MACToStr(ws->macAddr, mac));
         result->set(1, ws->ipAddr.toString());
         result->set(2, ws->nodeId);
         shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(ws->nodeId, OBJECT_NODE));
         if (node != nullptr)
         {
            result->set(3, node->getName());
            result->set(4, node->getZoneUIN());
            shared_ptr<Zone> zone = FindZoneByUIN(node->getZoneUIN());
            if (zone != nullptr)
            {
               result->set(5, zone->getName());
            }
            else
            {
               result->set(5, _T(""));
            }
         }
         else
         {
            result->set(3, _T(""));
            result->set(4, _T(""));
            result->set(5, _T(""));
         }
         result->set(6, ws->apObjectId);
         shared_ptr<NetObj> accessPoint = FindObjectById(ws->apObjectId, OBJECT_ACCESSPOINT);
         if (accessPoint != nullptr)
         {
            result->set(7, accessPoint->getName());
         }
         else
         {
            result->set(7, _T(""));
         }
         result->set(8, ws->rfName);
         result->set(9, (UINT32)ws->rfIndex);
         result->set(10, ws->ssid);
         result->set(11, (WORD)ws->vlan);
      }
   }
   unlockProperties();
   return result;
}

/**
 * Write list of registered wireless stations to NXCP message
 */
void Node::writeWsListToMessage(NXCPMessage *msg, uint32_t apId)
{
   lockProperties();
   if (m_wirelessStations != nullptr)
   {
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      uint32_t count = 0;
      for(int i = 0; i < m_wirelessStations->size(); i++)
      {
         WirelessStationInfo *ws = m_wirelessStations->get(i);
         if ((apId == 0) || (apId == ws->apObjectId))
         {
            ws->fillMessage(msg, fieldId);
            fieldId += 10;
            count++;
         }
      }
      msg->setField(VID_NUM_ELEMENTS, count);
   }
   else
   {
      msg->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(0));
   }
   unlockProperties();
}

/**
 * Get wireless stations registered on this AP/controller.
 * Returned list must be destroyed by caller.
 */
ObjectArray<WirelessStationInfo> *Node::getWirelessStations(uint32_t apId) const
{
   ObjectArray<WirelessStationInfo> *wsList = nullptr;

   lockProperties();
   if ((m_wirelessStations != nullptr) && !m_wirelessStations->isEmpty())
   {
      wsList = new ObjectArray<WirelessStationInfo>((apId == 0) ? m_wirelessStations->size() : 0, 32, Ownership::True);
      for(int i = 0; i < m_wirelessStations->size(); i++)
      {
         WirelessStationInfo *ws = m_wirelessStations->get(i);
         if ((apId == 0) || (apId == ws->apObjectId))
         {
            wsList->add(new WirelessStationInfo(*ws));
         }
      }
   }
   unlockProperties();
   return wsList;
}

/**
 * Get wireless stations registered on this AP/controller as NXSL objects.
 */
NXSL_Value *Node::getWirelessStationsForNXSL(NXSL_VM *vm, uint32_t apId) const
{
   NXSL_Array *wsList = new NXSL_Array(vm);

   lockProperties();
   if ((m_wirelessStations != nullptr) && !m_wirelessStations->isEmpty())
   {
      for(int i = 0; i < m_wirelessStations->size(); i++)
      {
         WirelessStationInfo *ws = m_wirelessStations->get(i);
         if ((apId == 0) || (apId == ws->apObjectId))
         {
            wsList->append(vm->createValue(vm->createObject(&g_nxslWirelessStationClass, new WirelessStationInfo(*ws))));
         }
      }
   }
   unlockProperties();

   return vm->createValue(wsList);
}

/**
 * Get state of interface via network device driver that does not require SNMP (drivers that require SNMP are
 * called by getInterfaceStateFromSNMP). Returns false if there is no such driver or transports it requires
 * are marked as unreachable.
 */
bool Node::getInterfaceStateFromDriver(const Interface& iface, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed)
{
   // Required transports are checked before device context is used, so that no transport is created for driver that will not be called
   auto driver = getDriverWithData();
   uint32_t required = driver.first->getRequiredTransports();
   if ((required & NDD_TRANSPORT_SNMP) ||
       ((required & (NDD_TRANSPORT_SSH_COMMAND | NDD_TRANSPORT_SSH_INTERACTIVE)) && (m_state & NSF_SSH_UNREACHABLE)) ||
       ((required & NDD_TRANSPORT_NETCONF) && (m_state & NSF_NETCONF_UNREACHABLE)))
      return false;

   NodeDeviceContext context(self());
   if (!IsDriverUsable(driver.first, context.getAvailableTransports()))
      return false;

   driver.first->getInterfaceState(&context, this, driver.second.get(), iface.getIfIndex(), iface.getIfName(), iface.getIfType(),
      iface.getIfTableSuffixLen(), iface.getIfTableSuffix(), adminState, operState, speed);
   return true;
}

/**
 * Get state of interface from SNMP-capable device via network device driver
 */
void Node::getInterfaceStateFromSNMP(SNMP_Transport *pTransport, const Interface& iface, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed)
{
   NodeDeviceContext context(self(), pTransport);
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_UNKNOWN;
      return;
   }
   driver.first->getInterfaceState(&context, this, driver.second.get(), iface.getIfIndex(), iface.getIfName(), iface.getIfType(),
      iface.getIfTableSuffixLen(), iface.getIfTableSuffix(), adminState, operState, speed);
}

/**
 * Get state of given access point via network device driver
 */
AccessPointState Node::getAccessPointState(AccessPoint *ap, SNMP_Transport *snmpTransport, const StructArray<RadioInterfaceInfo>& radioInterfaces)
{
   NodeDeviceContext context(self(), snmpTransport);
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return AP_UNKNOWN;
   return driver.first->getAccessPointState(&context, this, driver.second.get(), ap->getIndex(), ap->getMacAddress(), ap->getIpAddress(), radioInterfaces);
}

/**
 * Get access points from wireless controller
 */
ObjectArray<AccessPointInfo> *Node::getAccessPoints()
{
   NodeDeviceContext context(self());
   auto driver = getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return nullptr;
   ObjectArray<AccessPointInfo> *accessPoints = driver.first->getAccessPoints(&context, this, driver.second.get());
   if (accessPoints != nullptr)
   {
      for(AccessPointInfo *ap : *accessPoints)
         ap->setControllerId(m_id);
   }
   return accessPoints;
}

/**
 * Get number of access points managed by this controller
 */
uint32_t Node::getAccessPointCount() const
{
   shared_ptr<WirelessDomain> wirelessDomain = getWirelessDomain();
   if (wirelessDomain == nullptr)
      return 0;

   return wirelessDomain->getChildrenCount(
      [this] (const NetObj& object) -> bool
      {
         return (object.getObjectClass() == OBJECT_ACCESSPOINT) &&
            (static_cast<const AccessPoint&>(object).getControllerId() == m_id);
      });
}

/**
 * Get number of access points managed by this controller in given state
 */
uint32_t Node::getAccessPointCount(AccessPointState state) const
{
   shared_ptr<WirelessDomain> wirelessDomain = getWirelessDomain();
   if (wirelessDomain == nullptr)
      return 0;

   return wirelessDomain->getChildrenCount(
      [state, this] (const NetObj& object) -> bool
      {
         return (object.getObjectClass() == OBJECT_ACCESSPOINT) &&
            (static_cast<const AccessPoint&>(object).getControllerId() == m_id) &&
            (static_cast<const AccessPoint&>(object).getApState() == state);
      });
}

/**
 * Get radio name
 */
void Node::getRadioName(uint32_t rfIndex, TCHAR *buffer, size_t bufSize) const
{
   buffer[0] = 0;
   lockProperties();
   if (m_radioInterfaces != nullptr)
   {
      for(int i = 0; i < m_radioInterfaces->size(); i++)
      {
         RadioInterfaceInfo *rif = m_radioInterfaces->get(i);
         if (rif->index == rfIndex)
         {
            _tcslcpy(buffer, rif->name, bufSize);
            break;
         }
      }
   }
   unlockProperties();
}

/**
 * Get radio interfaces as JSON array
 */
json_t *Node::getRadioInterfacesAsJson() const
{
   lockProperties();
   json_t *radios = json_struct_array(m_radioInterfaces);
   unlockProperties();
   return radios;
}

/**
 * Synchronize data collection settings with agent
 */
void Node::syncDataCollectionWithAgent(AgentConnectionEx *conn)
{
   NXCPMessage msg(CMD_DATA_COLLECTION_CONFIG, conn->generateRequestId(), conn->getProtocolVersion());
   msg.setField(VID_EXTENDED_DCI_DATA, true);

   if (IsZoningEnabled())
   {
      shared_ptr<Zone> zone = FindZoneByProxyId(m_id);
      if (zone != nullptr)
      {
         msg.setField(VID_THIS_PROXY_ID, m_id);
         zone->fillAgentConfigurationMessage(&msg);
      }
   }

   if (m_status != STATUS_UNMANAGED)
   {
      uint32_t count = 0;
      uint32_t baseInfoFieldId = VID_ELEMENT_LIST_BASE;
      uint32_t extraInfoFieldId = VID_EXTRA_DCI_INFO_BASE;
      readLockDciAccess();
      for(int i = 0; i < m_dcObjects.size(); i++)
      {
         DCObject *dco = m_dcObjects.get(i);
         if ((dco->getStatus() != ITEM_STATUS_DISABLED) &&
             dco->hasValue() &&
             (dco->getAgentCacheMode() == AGENT_CACHE_ON) &&
             (dco->getSourceNode() == 0))
         {
            msg.setField(baseInfoFieldId++, dco->getId());
            msg.setField(baseInfoFieldId++, static_cast<int16_t>(dco->getType()));
            msg.setField(baseInfoFieldId++, static_cast<int16_t>(dco->getDataSource()));
            msg.setField(baseInfoFieldId++, dco->getName());
            msg.setField(baseInfoFieldId++, dco->getEffectivePollingInterval());
            msg.setFieldFromTime(baseInfoFieldId++, dco->getLastPollTime().asTime()); // convert to seconds for compatibility with older agents
            baseInfoFieldId += 4;
            msg.setField(extraInfoFieldId + 1, dco->getLastPollTime());
            extraInfoFieldId += 1000;
            if (dco->isAdvancedSchedule())
            {
               dco->fillSchedulingDataMessage(&msg, extraInfoFieldId);
            }
            extraInfoFieldId += 100;
            count++;
         }
      }
      unlockDciAccess();

      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 6, _T("Node::syncDataCollectionWithAgent(%s [%u]): %d local metrics"), m_name, m_id, count);

      ProxyInfo data;
      data.proxyId = m_id;
      data.count = count;
      data.msg = &msg;
      data.baseInfoFieldId = baseInfoFieldId;
      data.extraInfoFieldId = extraInfoFieldId;
      data.nodeInfoCount = 0;
      data.nodeInfoFieldId = VID_NODE_INFO_LIST_BASE;

      g_idxAccessPointById.forEach(super::collectProxyInfoCallback, &data);
      g_idxChassisById.forEach(super::collectProxyInfoCallback, &data);
      g_idxNodeById.forEach(super::collectProxyInfoCallback, &data);

      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 6, _T("Node::syncDataCollectionWithAgent(%s [%u]): %d proxied metrics"), m_name, m_id, data.count - count);

      msg.setField(VID_NUM_ELEMENTS, data.count);
      msg.setField(VID_NUM_NODES, data.nodeInfoCount);
      m_agentCacheElementCount = data.count;
   }
   else
   {
      msg.setField(VID_NUM_ELEMENTS, 0);
      msg.setField(VID_NUM_NODES, 0);
      m_agentCacheElementCount = 0;
   }

   uint32_t rcc;
   NXCPMessage *response = conn->customRequest(&msg);
   if (response != nullptr)
   {
      rcc = response->getFieldAsUInt32(VID_RCC);
      delete response;
   }
   else
   {
      rcc = ERR_REQUEST_TIMEOUT;
   }

   if (rcc == ERR_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 4, _T("Node::syncDataCollectionWithAgent: node %s [%u] synchronized"), m_name, m_id);
      m_state &= ~NSF_CACHE_MODE_NOT_SUPPORTED;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 4, _T("Node::syncDataCollectionWithAgent: node %s [%u] not synchronized (%s)"), m_name, m_id, AgentErrorCodeToText(rcc));
      if ((rcc == ERR_UNKNOWN_COMMAND) || (rcc == ERR_NOT_IMPLEMENTED))
      {
         m_state |= NSF_CACHE_MODE_NOT_SUPPORTED;
      }
   }

   m_lastDataCollectionSyncTime = time(nullptr);
}

/**
 * Synchronize environment variables from custom attributes with agent
 */
void Node::syncEnvironmentWithAgent(AgentConnectionEx *conn)
{
   StringMap envVars;
   forEachCustomAttribute(
      [&envVars] (const wchar_t *name, const CustomAttribute *attr) -> EnumerationCallbackResult
      {
         if (!wcsncmp(name, L"AgentEnv:", 9) && name[9] != 0)
         {
            envVars.set(&name[9], attr->value);
         }
         return _CONTINUE;
      });

   if (envVars.isEmpty())
      return;

   uint32_t rcc = conn->setEnvironmentVariables(envVars);
   if (rcc == ERR_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::syncEnvironmentWithAgent(%s [%u]): %d environment variables sent to agent", m_name, m_id, envVars.size());
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_AGENT, 5, L"Node::syncEnvironmentWithAgent(%s [%u]): failed to send environment variables (%s)", m_name, m_id, AgentErrorCodeToText(rcc));
   }
}

/**
 * Called when custom attribute changes - sync AgentEnv: attributes with agent
 */
void Node::onCustomAttributeChange(const TCHAR *name, const TCHAR *value)
{
   super::onCustomAttributeChange(name, value);
   if (!wcsncmp(name, L"AgentEnv:", 9) && name[9] != 0)
   {
      shared_ptr<Node> node = self();
      ThreadPoolExecute(g_mainThreadPool,
         [node] () -> void
         {
            shared_ptr<AgentConnectionEx> conn = node->getAgentConnection();
            if (conn != nullptr)
            {
               node->syncEnvironmentWithAgent(conn.get());
            }
         });
   }
}

/**
 * Fully removes all DCI configuration from node
 */
void Node::clearDataCollectionConfigFromAgent(AgentConnectionEx *conn)
{
   NXCPMessage msg(CMD_CLEAN_AGENT_DCI_CONF, conn->generateRequestId(), conn->getProtocolVersion());
   NXCPMessage *response = conn->customRequest(&msg);
   if (response != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 4, L"Node::clearDataCollectionConfigFromAgent: DCI configuration successfully removed from node %s [%u]", m_name, m_id);
      delete response;
   }
}

/**
 * Callback for async data collection synchronization with agent
 */
void Node::dataCollectionSyncCallback()
{
   InterlockedDecrement(&m_pendingDataConfigurationSync);

   agentLock();
   bool newConnection;
   if (connectToAgent(nullptr, nullptr, &newConnection))
   {
      if (!newConnection)
         syncDataCollectionWithAgent(m_agentConnection.get());
   }
   else
   {
      // Agent is unreachable, but attempt still counts for synchronization rate limiting
      m_lastDataCollectionSyncTime = time(nullptr);
   }
   agentUnlock();
}

/**
 * Delay before sending data collection configuration to agent after first change. Short delay is needed
 * to combine multiple changes caused by single user action into one configuration upload.
 */
#define DC_SYNC_INITIAL_DELAY  2000

/**
 * Minimal interval between two consecutive data collection configuration uploads to agent
 */
#define DC_SYNC_MIN_INTERVAL   30

/**
 * Schedule data collection synchronization with agent. Configuration is sent to agent almost immediately
 * after first change, and all subsequent changes are accumulated and sent not more often than once per
 * DC_SYNC_MIN_INTERVAL seconds, so that active editing of data collection configuration will not cause
 * repetitive agent reconfiguration.
 */
void Node::scheduleDataCollectionSyncWithAgent()
{
   if (!(m_capabilities & NC_IS_NATIVE_AGENT))
      return;

   if (InterlockedIncrement(&m_pendingDataConfigurationSync) != 1)
   {
      // Data collection configuration upload already scheduled, it will pick up this change as well
      InterlockedDecrement(&m_pendingDataConfigurationSync);
      nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 7, _T("Node::scheduleDataCollectionSyncWithAgent(%s [%u]): configuration upload already scheduled"), m_name, m_id);
      return;
   }

   time_t elapsed = time(nullptr) - m_lastDataCollectionSyncTime;
   uint32_t delay = (elapsed >= DC_SYNC_MIN_INTERVAL) ? DC_SYNC_INITIAL_DELAY : static_cast<uint32_t>((DC_SYNC_MIN_INTERVAL - elapsed) * 1000);
   nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 5, _T("Node::scheduleDataCollectionSyncWithAgent(%s [%u]): data collection sync scheduled in %u milliseconds"), m_name, m_id, delay);
   ThreadPoolScheduleRelative(g_pollerThreadPool, delay, self(), &Node::dataCollectionSyncCallback);
}

/**
 * Update data collection configuration on node that collects metrics on behalf of this node
 * (SNMP or Modbus proxy, or source node for metrics with source node override)
 */
void Node::updateProxyDataCollectionConfiguration(uint32_t proxyId, const TCHAR *proxyRole)
{
   if ((proxyId == 0) || (proxyId == m_id))
      return;

   shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   if (proxy == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 5, _T("Node::updateProxyDataCollectionConfiguration(%s [%u]): scheduling data collection sync for %s %s [%u]"),
         m_name, m_id, proxyRole, proxy->getName(), proxy->getId());
   proxy->scheduleDataCollectionSyncWithAgent();
}

/**
 * Called when data collection configuration changed
 */
void Node::onDataCollectionChange()
{
   super::onDataCollectionChange();

   scheduleDataCollectionSyncWithAgent();

   updateProxyDataCollectionConfiguration(getEffectiveSnmpProxy(ProxySelection::PRIMARY), _T("SNMP proxy"));
   updateProxyDataCollectionConfiguration(getEffectiveSnmpProxy(ProxySelection::BACKUP), _T("backup SNMP proxy"));
   updateProxyDataCollectionConfiguration(getEffectiveModbusProxy(ProxySelection::PRIMARY), _T("Modbus proxy"));
   updateProxyDataCollectionConfiguration(getEffectiveModbusProxy(ProxySelection::BACKUP), _T("backup Modbus proxy"));
   updateProxyDataCollectionConfiguration(getEffectiveBACnetProxy(ProxySelection::PRIMARY), L"BACnet proxy");
   updateProxyDataCollectionConfiguration(getEffectiveBACnetProxy(ProxySelection::BACKUP), L"backup BACnet proxy");

   // Metrics with source node override are collected by agent on source node, so its configuration
   // has to be updated as well. Source nodes referenced before this change are picked up too, so that
   // configuration will be updated on source node of deleted metric or on previously used source node.
   IntegerArray<uint32_t> sourceNodes;
   readLockDciAccess();
   for(int i = 0; i < m_dcObjects.size(); i++)
   {
      DCObject *dco = m_dcObjects.get(i);
      uint32_t sourceNode = dco->getSourceNode();
      if ((sourceNode != 0) && (dco->getDataSource() == DS_NATIVE_AGENT) && !sourceNodes.contains(sourceNode))
         sourceNodes.add(sourceNode);
   }
   unlockDciAccess();

   lockProperties();
   IntegerArray<uint32_t> updateList(m_dciSourceNodes);
   m_dciSourceNodes.clear();
   m_dciSourceNodes.addAll(sourceNodes);
   unlockProperties();

   for(int i = 0; i < sourceNodes.size(); i++)
      if (!updateList.contains(sourceNodes.get(i)))
         updateList.add(sourceNodes.get(i));

   for(int i = 0; i < updateList.size(); i++)
      updateProxyDataCollectionConfiguration(updateList.get(i), _T("source node"));
}

/**
 * Update physical container (rack or chassis) binding. Reconciles the parent list against the
 * current value of m_physicalContainer, not a value captured when the task was queued, so that
 * queued tasks all converge on the latest committed container regardless of the order they run in.
 * Runtime callers queue this task with PHYSICAL_BINDING_TASK_KEY so that no two runs overlap.
 */
void Node::updatePhysicalContainerBinding()
{
   lockProperties();
   uint32_t containerId = m_physicalContainer;
   unlockProperties();

   bool containerFound = false;
   SharedObjectArray<NetObj> deleteList;

   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
   {
      NetObj *object = getParentList().get(i);
      if ((object->getObjectClass() != OBJECT_RACK) && (object->getObjectClass() != OBJECT_CHASSIS))
         continue;
      if (object->getId() == containerId)
      {
         containerFound = true;
         continue;
      }
      deleteList.add(getParentList().getShared(i));
   }
   unlockParentList();

   for(int n = 0; n < deleteList.size(); n++)
   {
      NetObj *container = deleteList.get(n);
      nxlog_debug(5, _T("Node::updatePhysicalContainerBinding(%s [%d]): delete incorrect binding %s [%d]"), m_name, m_id, container->getName(), container->getId());
      unlinkObjects(container, this);
   }

   if (containerId == 0)
      return;

   if (!containerFound)
   {
      shared_ptr<NetObj> container = FindObjectById(containerId);
      if (container == nullptr)
      {
         nxlog_debug(5, _T("Node::updatePhysicalContainerBinding(%s [%d]): object [%d] not found"),
                     m_name, m_id, containerId);
      }
      else if ((container->getObjectClass() != OBJECT_RACK) && (container->getObjectClass() != OBJECT_CHASSIS))
      {
         nxlog_debug(5, _T("Node::updatePhysicalContainerBinding(%s [%d]): incorrect object %s [%d] class"),
                     m_name, m_id, container->getName(), containerId);
      }
      else if (isChild(containerId))
      {
         // Re-checked here because the front door check runs when the container id is accepted,
         // while this task runs later on the main pool: a controller binding request accepted in
         // between can make this node a parent of the container, and linking it now would close a
         // cycle that clearInheritedAccessCache walks until the stack is gone. ChangeObjectBinding
         // guards the generic bind path the same way.
         nxlog_debug(5, _T("Node::updatePhysicalContainerBinding(%s [%d]): container %s [%d] is a descendant, binding skipped"),
                     m_name, m_id, container->getName(), containerId);
      }
      else
      {
         nxlog_debug(5, _T("Node::updatePhysicalContainerBinding(%s [%d]): add binding %s [%d]"), m_name, m_id, container->getName(), container->getId());
         linkObjects(container, self());
      }
   }
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Node::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslNodeClass, new shared_ptr<Node>(self())));
}

/**
 * Increase number of received syslog messages
 */
void Node::incSyslogMessageCount()
{
   lockProperties();
   m_syslogMessageCount++;
   unlockProperties();
}

/**
 * Increase number of received SNMP traps
 */
void Node::incSnmpTrapCount()
{
   lockProperties();
   m_snmpTrapCount++;
   unlockProperties();
}

/**
 * Increase number of received SNMP traps
 */
bool Node::checkTrapShouldBeProcessed()
{
   lockProperties();
   bool dropSNMPTrap = m_state & NSF_SNMP_TRAP_FLOOD;
   unlockProperties();
   time_t now = time(nullptr);
   if ((g_snmpTrapStormCountThreshold != 0) && (now > m_snmpTrapStormLastCheckTime)) // If last check was more than second ago
   {
      m_snmpTrapStormLastCheckTime = time(nullptr);
      auto newDiff = static_cast<uint32_t>(m_snmpTrapCount - m_snmpTrapLastTotal);
      m_snmpTrapLastTotal = m_snmpTrapCount;
      if (newDiff > g_snmpTrapStormCountThreshold)
      {
         if (m_snmpTrapStormActualDuration >= g_snmpTrapStormDurationThreshold)
         {
            if (!dropSNMPTrap)
            {
               nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_SNMP_TRAP_FLOOD, _T("SNMP trap flood detected for node %s [%u]: threshold=%u eventsPerSecond=%d"), m_name, m_id, g_snmpTrapStormCountThreshold, newDiff);
               EventBuilder(EVENT_SNMP_TRAP_FLOOD_DETECTED, m_id)
                  .param(_T("snmpTrapsPerSecond"), newDiff)
                  .param(_T("duration"), g_snmpTrapStormDurationThreshold)
                  .param(_T("threshold"), g_snmpTrapStormCountThreshold)
                  .post();

               lockProperties();
               m_state |= NSF_SNMP_TRAP_FLOOD;
               setModified(MODIFY_NODE_PROPERTIES);
               unlockProperties();
            }
            dropSNMPTrap = true;
         }
         m_snmpTrapStormActualDuration++;
      }
      else if (m_snmpTrapStormActualDuration != 0)
      {
         m_snmpTrapStormActualDuration = 0;
         if (dropSNMPTrap)
         {
            nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_SNMP_TRAP_FLOOD, _T("SNMP trap flood condition cleared for node %s [%u]"), m_name, m_id);
            EventBuilder(EVENT_SNMP_TRAP_FLOOD_ENDED, m_id)
               .param(_T("snmpTrapsPerSecond"), newDiff)
               .param(_T("duration"), g_snmpTrapStormDurationThreshold)
               .param(_T("threshold"), g_snmpTrapStormCountThreshold)
               .post();
            lockProperties();
            m_state &= ~NSF_SNMP_TRAP_FLOOD;
            setModified(MODIFY_NODE_PROPERTIES);
            unlockProperties();
            dropSNMPTrap = false;
         }
      }
   }

   return !dropSNMPTrap;
}

/**
 * Collect info for SNMP proxy and DCI source (proxy) nodes
 */
void Node::collectProxyInfo(ProxyInfo *info)
{
   if ((m_status == STATUS_UNMANAGED) || (m_state & DCSF_UNREACHABLE))
      return;

   uint32_t primarySnmpProxy = getEffectiveSnmpProxy(ProxySelection::PRIMARY);
   bool snmpProxy = (primarySnmpProxy == info->proxyId);
   bool backupSnmpProxy = (getEffectiveSnmpProxy(ProxySelection::BACKUP) == info->proxyId);
   bool isTarget = false;

   uint32_t primaryModbusProxy = getEffectiveModbusProxy(ProxySelection::PRIMARY);
   bool modbusProxy = (primaryModbusProxy == info->proxyId);
   bool backupModbusProxy = (getEffectiveModbusProxy(ProxySelection::BACKUP) == info->proxyId);

   uint32_t primaryBACnetProxy = getEffectiveBACnetProxy(ProxySelection::PRIMARY);
   bool bacnetProxy = (primaryBACnetProxy == info->proxyId);
   bool backupBACnetProxy = (getEffectiveBACnetProxy(ProxySelection::BACKUP) == info->proxyId);

   nxlog_debug_tag(DEBUG_TAG_DC_AGENT_CACHE, 5, _T("Node::collectProxyInfo(%s [%u]): proxyId=%u snmp=%s backup-snmp=%s modbus=%s backup-modbus=%s bacnet=%s backup-bacnet=%s"),
      m_name, m_id, info->proxyId, BooleanToString(snmpProxy), BooleanToString(backupSnmpProxy), BooleanToString(modbusProxy), BooleanToString(backupModbusProxy),
      BooleanToString(bacnetProxy), BooleanToString(backupBACnetProxy));

   readLockDciAccess();
   for(int i = 0; i < m_dcObjects.size(); i++)
   {
      DCObject *dco = m_dcObjects.get(i);
      if (dco->getStatus() == ITEM_STATUS_DISABLED)
         continue;

      if ((((snmpProxy || backupSnmpProxy) && (dco->getDataSource() == DS_SNMP_AGENT) && (dco->getSourceNode() == 0)) ||
           ((modbusProxy || backupModbusProxy) && (dco->getDataSource() == DS_MODBUS) && (dco->getSourceNode() == 0)) ||
           ((bacnetProxy || backupBACnetProxy) && (dco->getDataSource() == DS_BACNET) && (dco->getSourceNode() == 0)) ||
           ((dco->getDataSource() == DS_NATIVE_AGENT) && (dco->getSourceNode() == info->proxyId))) &&
          dco->hasValue() && (dco->getAgentCacheMode() == AGENT_CACHE_ON))
      {
         switch(dco->getDataSource())
         {
            case DS_NATIVE_AGENT:
               addProxyDataCollectionElement(info, dco, 0);
               break;
            case DS_SNMP_AGENT:
               addProxyDataCollectionElement(info, dco, backupSnmpProxy ? primarySnmpProxy : 0);
               isTarget = true;
               break;
            case DS_MODBUS:
               addProxyDataCollectionElement(info, dco, backupModbusProxy ? primaryModbusProxy : 0);
               break;
            case DS_BACNET:
               addProxyDataCollectionElement(info, dco, backupBACnetProxy ? primaryBACnetProxy : 0);
               break;
         }
      }
   }
   unlockDciAccess();

   if (isTarget)
      addProxySnmpTarget(info, this);
}

/**
 * Get node type name from type
 */
const TCHAR *Node::typeName(NodeType type)
{
   static const TCHAR *names[] = { _T("Unknown"), _T("Physical"), _T("Virtual"), _T("Controller"), _T("Container") };
   return (((int)type >= 0) && ((int)type < sizeof(names) / sizeof(const TCHAR *))) ? names[type] : names[0];
}

/**
 * Set SSH credentials for node
 */
void Node::setSshCredentials(const TCHAR *login, const TCHAR *password)
{
   lockProperties();
   m_sshLogin = login;
   m_sshPassword = password;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set password used for VNC connections
 */
void Node::setVncPassword(const TCHAR *password)
{
   lockProperties();
   m_vncPassword = password;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set SNMP protocol version. Enforces the configured minimum SNMP version and
 * switches the security model to match the version (USM for v3, community-based
 * otherwise).
 */
void Node::setSnmpVersion(SNMP_Version version)
{
   lockProperties();
   SNMP_Version minVersion = SNMP_VersionFromInt(
            getCustomAttributeAsUInt32(L"SysConfig:SNMP.MinVersion", static_cast<uint32_t>(g_snmpMinVersion)));
   if (version < minVersion)
      version = minVersion;
   m_snmpVersion = version;
   m_snmpSecurity.setSecurityModel((version == SNMP_VERSION_3) ? SNMP_SECURITY_MODEL_USM : SNMP_SECURITY_MODEL_V2C);
   m_lastSnmpTrapAuthFailureEventTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set SNMP community string for polling (SNMP v1/v2c). If the node is currently
 * configured for SNMP v3, it is switched to v2c because a community string is not
 * applicable to the USM security model.
 */
void Node::setSnmpCommunity(const char *community)
{
   lockProperties();
   if (m_snmpVersion == SNMP_VERSION_3)
   {
      m_snmpVersion = SNMP_VERSION_2C;
      m_snmpSecurity.setSecurityModel(SNMP_SECURITY_MODEL_V2C);
   }
   m_snmpSecurity.setCommunity(CHECK_NULL_EX_A(community));
   m_lastSnmpTrapAuthFailureEventTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set SNMP USM credentials for polling and switch the node to SNMP v3. Derived
 * authentication/privacy keys are recalculated from the supplied passwords.
 */
void Node::setSnmpUSMCredentials(const char *userName, const char *authPassword, const char *privPassword,
         SNMP_AuthMethod authMethod, SNMP_EncryptionMethod privMethod)
{
   lockProperties();
   m_snmpVersion = SNMP_VERSION_3;
   m_snmpSecurity.setSecurityModel(SNMP_SECURITY_MODEL_USM);
   m_snmpSecurity.setUserName(CHECK_NULL_EX_A(userName));
   m_snmpSecurity.setAuthPassword(CHECK_NULL_EX_A(authPassword));
   m_snmpSecurity.setPrivPassword(CHECK_NULL_EX_A(privPassword));
   m_snmpSecurity.setAuthMethod(authMethod);
   m_snmpSecurity.setPrivMethod(privMethod);
   m_snmpSecurity.recalculateKeys();
   m_lastSnmpTrapAuthFailureEventTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set separate community string for SNMP trap reception (SNMP v1/v2c).
 */
void Node::setSnmpTrapCommunity(const char *community)
{
   lockProperties();
   delete m_snmpTrapSecurity;
   m_snmpTrapSecurity = new SNMP_SecurityContext(CHECK_NULL_EX_A(community));
   m_snmpTrapVersion = SNMP_VERSION_2C;
   m_lastSnmpTrapAuthFailureEventTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Set separate SNMP v3 USM credentials for trap reception. Derived
 * authentication/privacy keys are recalculated from the supplied passwords.
 */
void Node::setSnmpTrapUSMCredentials(const char *userName, const char *authPassword, const char *privPassword,
         SNMP_AuthMethod authMethod, SNMP_EncryptionMethod privMethod)
{
   lockProperties();
   delete m_snmpTrapSecurity;
   m_snmpTrapSecurity = new SNMP_SecurityContext(CHECK_NULL_EX_A(userName), CHECK_NULL_EX_A(authPassword),
            CHECK_NULL_EX_A(privPassword), authMethod, privMethod);
   m_snmpTrapSecurity->recalculateKeys();
   m_snmpTrapVersion = SNMP_VERSION_3;
   m_lastSnmpTrapAuthFailureEventTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
}

/**
 * Clear separate credentials for SNMP trap reception (revert to using polling credentials).
 */
void Node::clearSnmpTrapCredentials()
{
   lockProperties();
   if (m_snmpTrapSecurity != nullptr)
   {
      delete m_snmpTrapSecurity;
      m_snmpTrapSecurity = nullptr;
      m_lastSnmpTrapAuthFailureEventTime = 0;
      setModified(MODIFY_NODE_PROPERTIES);
   }
   unlockProperties();
}

/**
 * Check if compression allowed for agent
 */
bool Node::isAgentCompressionAllowed()
{
   if (m_agentCompressionMode == NODE_AGENT_COMPRESSION_DEFAULT)
      return ConfigReadInt(_T("Agent.DefaultProtocolCompressionMode"), NODE_AGENT_COMPRESSION_ENABLED) == NODE_AGENT_COMPRESSION_ENABLED;
   return m_agentCompressionMode == NODE_AGENT_COMPRESSION_ENABLED;
}

/**
 * Set routing loop event information
 */
void Node::setRoutingLoopEvent(const InetAddress& address, uint32_t nodeId, uint64_t eventId)
{
   for(int i = 0; i < m_routingLoopEvents->size(); i++)
   {
      RoutingLoopEvent *e = m_routingLoopEvents->get(i);
      if ((e->getNodeId() == nodeId) || e->getAddress().equals(address))
      {
         m_routingLoopEvents->remove(i);
         break;
      }
   }
   m_routingLoopEvents->add(new RoutingLoopEvent(address, nodeId, eventId));
}

/**
 * Set tunnel ID
 */
/**
 * Update agent certificate mapping and mapping index. Properties must be locked by caller.
 * Mapping data is normalized according to given method; returns RCC_INVALID_ARGUMENT if data is not valid for the method.
 */
uint32_t Node::updateAgentCertificateMapping(CertificateMappingMethod method, const wchar_t *data)
{
   wchar_t *mappingData;
   if (!NormalizeCertificateMappingData(method, data, &mappingData))
      return RCC_INVALID_ARGUMENT;

   UpdateAgentCertificateMappingIndex(self(), m_agentCertMappingMethod, m_agentCertMappingData, method, mappingData);
   m_agentCertMappingMethod = method;
   MemFree(m_agentCertMappingData);
   m_agentCertMappingData = mappingData;
   return RCC_SUCCESS;
}

/**
 * Set agent certificate mapping (used when binding tunnel with externally provisioned certificate)
 */
uint32_t Node::setAgentCertificateMapping(CertificateMappingMethod method, const wchar_t *data)
{
   lockProperties();
   uint32_t rcc = updateAgentCertificateMapping(method, data);
   if (rcc == RCC_SUCCESS)
      setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();
   return rcc;
}

/**
 * Set tunnel ID and agent certificate subject
 */
void Node::setTunnelId(const uuid& tunnelId, const TCHAR *certSubject)
{
   bool updated = false;

   lockProperties();
   if (!m_tunnelId.equals(tunnelId) || _tcscmp(CHECK_NULL_EX(certSubject), CHECK_NULL_EX(m_agentCertSubject)))
   {
      m_tunnelId = tunnelId;
      MemFree(m_agentCertSubject);
      m_agentCertSubject = MemCopyString(certSubject);
      setModified(MODIFY_NODE_PROPERTIES, false);
      updated = true;
   }
   unlockProperties();

   if (updated)
   {
      if (!tunnelId.isNull())
      {
         TCHAR buffer[128];
         nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Tunnel ID for node %s [%d] set to %s"), m_name, m_id, tunnelId.toString(buffer));
      }
      if (certSubject != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_AGENT, 4, _T("Agent certificate subject for node %s [%d] set to %s"), m_name, m_id, certSubject);
      }
   }
}

/**
 * Checks if proxy has been set and links objects, if not set, creates new server link or edits existing
 */
bool Node::checkProxyAndLink(NetworkMapObjectList *map, uint32_t seedNode, uint32_t proxyId, uint32_t linkType, const TCHAR *linkName, bool checkAllProxies)
{
   if ((proxyId == 0) || (proxyId == g_dwMgmtNode))
      return false;

   if (IsZoningEnabled() && (m_zoneUIN != 0) && (linkType != LINK_TYPE_ZONE_PROXY))
   {
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if ((zone != nullptr) && zone->isProxyNode(proxyId))
         return false;
   }

   shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   if (proxy != nullptr && proxy->getId() != m_id)
   {
      ObjLink *link = map->getLink(m_id, proxyId, linkType);
      if (link != nullptr)
         return true;

      map->addObject(proxyId);
      map->linkObjects(m_id, proxyId, linkType, linkName);
      proxy->populateInternalCommunicationTopologyMap(map, seedNode, !checkAllProxies, checkAllProxies);
   }
   return true;
}

/**
 * Build internal connection topology - internal function
 */
void Node::populateInternalCommunicationTopologyMap(NetworkMapObjectList *map, uint32_t currentObjectId, bool agentConnectionOnly, bool checkAllProxies)
{
   if ((map->getNumObjects() != 0) && (currentObjectId == m_id))
      return;

   map->addObject(m_id);

   if (IsZoningEnabled() && (m_zoneUIN != 0))
   {
      shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
      if (zone != nullptr)
      {
         IntegerArray<uint32_t> proxies = zone->getAllProxyNodes();
         for(int i = 0; i < proxies.size(); i++)
         {
            checkProxyAndLink(map, currentObjectId, proxies.get(i), LINK_TYPE_ZONE_PROXY, _T("Zone proxy"), checkAllProxies);
         }
      }
   }

   StringBuffer protocols;
	if (!m_tunnelId.equals(uuid::NULL_UUID))
	{
	   map->addObject(FindLocalMgmtNode());
	   map->linkObjects(m_id, FindLocalMgmtNode(), LINK_TYPE_AGENT_TUNNEL, _T("Agent tunnel"));
	}
	else if (!checkProxyAndLink(map, currentObjectId, getEffectiveAgentProxy(), LINK_TYPE_AGENT_PROXY, _T("Agent proxy"), checkAllProxies))
	{
	   protocols.append(_T("Agent "));
	}

	// Only agent connection necessary for proxy nodes
	// Only if IP is set while using agent tunnel
	if (!agentConnectionOnly && _tcscmp(m_primaryHostName, _T("0.0.0.0")))
	{
      if (!checkProxyAndLink(map, currentObjectId, getEffectiveIcmpProxy(), LINK_TYPE_ICMP_PROXY, _T("ICMP proxy"), checkAllProxies))
         protocols.append(_T("ICMP "));
      if (!checkProxyAndLink(map, currentObjectId, getEffectiveSnmpProxy(), LINK_TYPE_SNMP_PROXY, _T("SNMP proxy"), checkAllProxies))
         protocols.append(_T("SNMP "));
      if (!checkProxyAndLink(map, currentObjectId, getEffectiveSshProxy(), LINK_TYPE_SSH_PROXY, _T("SSH proxy"), checkAllProxies))
         protocols.append(_T("SSH"));
	}

	if (!protocols.isEmpty() || agentConnectionOnly)
	{
	   bool inSameZone = true;
      if (IsZoningEnabled())
      {
         shared_ptr<Node> server = static_pointer_cast<Node>(FindObjectById(FindLocalMgmtNode(), OBJECT_NODE));
         if ((server != nullptr) && (server->getZoneUIN() != m_zoneUIN))
            inSameZone = false;
      }
      if (inSameZone)
      {
         map->addObject(FindLocalMgmtNode());
         map->linkObjects(m_id, FindLocalMgmtNode(), LINK_TYPE_NORMAL, (agentConnectionOnly ? _T("Direct") : (const TCHAR *)protocols));
      }
	}
}

/**
 * Node type names
 */
static const char *s_nodeTypeNames[] =
{
   "Unknown",
   "Physical",
   "Virtual",
   "Controller",
   "Container"
};

/**
 * Network path check failure reason names (indexed by NetworkPathFailureReason)
 */
static const char *s_networkPathFailureReasonNames[] =
{
   "none",
   "routerDown",
   "switchDown",
   "wirelessApDown",
   "proxyNodeDown",
   "proxyAgentUnreachable",
   "vpnTunnelDown",
   "routingLoop",
   "interfaceDisabled",
   "agentTunnelDown"
};

/**
 * Device configuration backup job status names (indexed by DeviceBackupJobStatus)
 */
static const char *s_deviceBackupJobStatusNames[] =
{
   "successful",
   "failed",
   "unknown"
};

/**
 * Node capability flag to JSON field name mapping
 */
static FlagNameMapping s_capabilityMapping[] =
{
   { NC_IS_SNMP, "isSnmp" },
   { NC_IS_NATIVE_AGENT, "isNativeAgent" },
   { NC_IS_BRIDGE, "isBridge" },
   { NC_IS_ROUTER, "isRouter" },
   { NC_IS_LOCAL_MGMT, "isLocalMgmt" },
   { NC_IS_PRINTER, "isPrinter" },
   { NC_IS_OSPF, "isOspf" },
   { NC_IS_SSH, "isSsh" },
   { NC_IS_NETCONF, "isNetconf" },
   { NC_IS_CDP, "isCdp" },
   { NC_IS_NDP, "isNdp" },
   { NC_IS_LLDP, "isLldp" },
   { NC_IS_VRRP, "isVrrp" },
   { NC_HAS_VLANS, "hasVlans" },
   { NC_IS_8021X, "is8021x" },
   { NC_IS_STP, "isStp" },
   { NC_HAS_ENTITY_MIB, "hasEntityMib" },
   { NC_HAS_IFXTABLE, "hasIfxTable" },
   { NC_HAS_AGENT_IFXCOUNTERS, "hasAgentIfxCounters" },
   { NC_HAS_WINPDH, "hasWinPdh" },
   { NC_IS_WIFI_CONTROLLER, "isWifiController" },
   { NC_IS_SMCLP, "isSmclp" },
   { NC_IS_NEW_POLICY_TYPES, "isNewPolicyTypes" },
   { NC_HAS_USER_AGENT, "hasUserAgent" },
   { NC_IS_ETHERNET_IP, "isEthernetIp" },
   { NC_IS_MODBUS_TCP, "isModbusTcp" },
   { NC_IS_PROFINET, "isProfinet" },
   { NC_HAS_FILE_MANAGER, "hasFileManager" },
   { NC_LLDP_V2_MIB, "lldpV2Mib" },
   { NC_EMULATED_ENTITY_MIB, "emulatedEntityMib" },
   { NC_DEVICE_VIEW, "deviceView" },
   { NC_IS_WIFI_AP, "isWifiAp" },
   { NC_IS_VNC, "isVnc" },
   { NC_IS_LOCAL_VNC, "isLocalVnc" },
   { NC_REGISTERED_FOR_BACKUP, "registeredForBackup" },
   { NC_HAS_SERVICE_MANAGER, "hasServiceManager" },
   { NC_SSH_INTERACTIVE_CHANNEL, "sshInteractiveChannel" },
   { NC_SSH_COMMAND_CHANNEL, "sshCommandChannel" },
   { NC_HAS_AGENT_LLDP, "hasAgentLldp" },
   { NC_IS_DHCP_SERVER, "isDhcpServer" },
   { NC_SNMP_GETBULK, "snmpGetBulk" },
   { NC_IS_BACNET, "isBACnet" },
   { 0, nullptr }
};

/**
 * Get node capability flag by its name in JSON representation of the node. Returns 0 if name is not known.
 */
uint64_t NXCORE_EXPORTABLE NodeCapabilityFromName(const char *name)
{
   for(int i = 0; s_capabilityMapping[i].name != nullptr; i++)
   {
      if (!strcmp(s_capabilityMapping[i].name, name))
         return s_capabilityMapping[i].bit;
   }
   return 0;
}

/**
 * Node state flag to JSON field name mapping
 */
static FlagNameMapping s_stateMapping[] =
{
   { DCSF_UNREACHABLE, "unreachable" },
   { DCSF_NETWORK_PATH_PROBLEM, "networkPathProblem" },
   { NSF_AGENT_UNREACHABLE, "agentUnreachable" },
   { NSF_SNMP_UNREACHABLE, "snmpUnreachable" },
   { NSF_ETHERNET_IP_UNREACHABLE, "ethernetIpUnreachable" },
   { NSF_CACHE_MODE_NOT_SUPPORTED, "cacheModeNotSupported" },
   { NSF_SNMP_TRAP_FLOOD, "snmpTrapFlood" },
   { NSF_ICMP_UNREACHABLE, "icmpUnreachable" },
   { NSF_SSH_UNREACHABLE, "sshUnreachable" },
   { NSF_NETCONF_UNREACHABLE, "netconfUnreachable" },
   { NSF_MODBUS_UNREACHABLE, "modbusUnreachable" },
   { NSF_BACNET_UNREACHABLE, "bacnetUnreachable" },
   { NSF_AGENT_RESTART_PENDING, "agentRestartPending" },
   { 0, nullptr }
};

/**
 * Serialize the node polling property group as a JSON object. This is the shape
 * returned by GET /v1/objects/:id/polling, accepted by PATCH /v1/objects/:id/polling,
 * and embedded as the "polling" key by toJson(). Locks object properties internally.
 */
json_t *Node::pollingConfigToJson()
{
   json_t *polling = json_object();
   lockProperties();
   json_object_set_new(polling, "pollerNode", json_integer(m_pollerNode));
   json_object_set_new(polling, "requiredPollCount", json_integer(m_requiredPollCount));
   json_object_set_new(polling, "expectedCapabilities", json_integer(m_expectedCapabilities));
   json_object_set_new(polling, "useIfXTable", json_integer(m_nUseIfXTable));
   json_t *pollFlags = json_object();
   for(const auto& f : s_nodePollFlags)
      json_object_set_new(pollFlags, f.key, json_boolean((m_flags & f.bit) != 0));
   json_object_set_new(polling, "flags", pollFlags);
   unlockProperties();
   return polling;
}

/**
 * Serialize the node SNMP communication property group as a JSON object. This is the
 * shape returned by GET /v1/objects/:id/snmp, accepted by PATCH /v1/objects/:id/snmp,
 * and embedded as the "snmp" key by toJson(). Credential passwords and community strings
 * (authName for SNMP v1/v2c) are included only when includeSensitiveData is set.
 * Locks object properties internally.
 */
json_t *Node::snmpConfigToJson(bool includeSensitiveData)
{
   json_t *snmp = json_object();
   lockProperties();
   json_object_set_new(snmp, "version", json_string(SnmpVersionToName(m_snmpVersion)));
   json_object_set_new(snmp, "port", json_integer(m_snmpPort));
   json_object_set_new(snmp, "proxy", json_integer(m_snmpProxy));
   json_object_set_new(snmp, "codepage", json_string_a(m_snmpCodepage));
   json_object_set_new(snmp, "settingsLocked", json_boolean((m_flags & NF_SNMP_SETTINGS_LOCKED) != 0));
   if (includeSensitiveData || (m_snmpSecurity.getSecurityModel() == SNMP_SECURITY_MODEL_USM))
      json_object_set_new(snmp, "authName", json_string(m_snmpSecurity.getAuthName()));
   json_object_set_new(snmp, "authMethod", json_string(SnmpAuthMethodToName(m_snmpSecurity.getAuthMethod())));
   json_object_set_new(snmp, "privMethod", json_string(SnmpPrivMethodToName(m_snmpSecurity.getPrivMethod())));
   json_object_set_new(snmp, "contextName", json_string(m_snmpSecurity.getContextName()));
   if (includeSensitiveData)
   {
      json_object_set_new(snmp, "authPassword", json_string(m_snmpSecurity.getAuthPassword()));
      json_object_set_new(snmp, "privPassword", json_string(m_snmpSecurity.getPrivPassword()));
   }
   if (m_snmpTrapSecurity != nullptr)
   {
      json_t *trap = json_object();
      json_object_set_new(trap, "version", json_string(SnmpVersionToName(m_snmpTrapVersion)));
      if (includeSensitiveData || (m_snmpTrapSecurity->getSecurityModel() == SNMP_SECURITY_MODEL_USM))
         json_object_set_new(trap, "authName", json_string_a(m_snmpTrapSecurity->getAuthName()));
      json_object_set_new(trap, "authMethod", json_string(SnmpAuthMethodToName(m_snmpTrapSecurity->getAuthMethod())));
      json_object_set_new(trap, "privMethod", json_string(SnmpPrivMethodToName(m_snmpTrapSecurity->getPrivMethod())));
      if (includeSensitiveData)
      {
         json_object_set_new(trap, "authPassword", json_string_a(m_snmpTrapSecurity->getAuthPassword()));
         json_object_set_new(trap, "privPassword", json_string_a(m_snmpTrapSecurity->getPrivPassword()));
      }
      json_object_set_new(snmp, "trap", trap);
   }
   else
   {
      json_object_set_new(snmp, "trap", json_null());
   }
   json_t *agents = json_array();
   for(int i = 0; i < m_additionalSnmpAgents.size(); i++)
      json_array_append_new(agents, m_additionalSnmpAgents.get(i)->toJson(includeSensitiveData));
   json_object_set_new(snmp, "agents", agents);
   unlockProperties();
   return snmp;
}

/**
 * Serialize the node agent communication property group as a JSON object. This is the
 * shape returned by GET /v1/objects/:id/agent, accepted by PATCH /v1/objects/:id/agent,
 * and embedded as the "agent" key by toJson(). The shared secret is included only when
 * includeSensitiveData is set. Locks object properties internally.
 */
json_t *Node::agentConfigToJson(bool includeSensitiveData)
{
   json_t *agent = json_object();
   lockProperties();
   json_object_set_new(agent, "port", json_integer(m_agentPort));
   json_object_set_new(agent, "proxy", json_integer(m_agentProxy));
   json_object_set_new(agent, "cacheMode", json_string(AgentCacheModeToName(m_agentCacheMode)));
   json_object_set_new(agent, "compressionMode", json_string(AgentCompressionModeToName(m_agentCompressionMode)));
   json_object_set_new(agent, "tunnelOnly", json_boolean((m_flags & NF_AGENT_OVER_TUNNEL_ONLY) != 0));
   json_object_set_new(agent, "certificateMappingMethod", json_string(CertificateMappingMethodToName(m_agentCertMappingMethod)));
   json_object_set_new(agent, "certificateMappingData", json_string_t(m_agentCertMappingData));
   json_object_set_new(agent, "tlsMode", json_string(AgentTlsModeToName(m_agentTlsMode)));
   if (m_agentCertFingerprintSet)
   {
      char fingerprint[SHA256_DIGEST_SIZE * 2 + 1];
      json_object_set_new(agent, "certificateFingerprint", json_string(BinToStrA(m_agentCertFingerprint, SHA256_DIGEST_SIZE, fingerprint)));
   }
   else
   {
      json_object_set_new(agent, "certificateFingerprint", json_string(""));
   }
   if (includeSensitiveData)
      json_object_set_new(agent, "sharedSecret", json_string_t(m_agentSecret));
   unlockProperties();
   return agent;
}

/**
 * Serialize object to JSON
 */
json_t *Node::toJson(uint32_t flags)
{
   bool includeSensitiveData = (flags & OBJECT_JSON_SENSITIVE_DATA) != 0;
   json_t *root = super::toJson(flags);

   lockProperties();
   json_object_set_new(root, "ipAddress", m_ipAddress.toJson());
   json_object_set_new(root, "primaryName", json_string_t(m_primaryHostName));
   json_object_set_new(root, "tunnelId", m_tunnelId.toJson());

   json_object_set_new(root, "capabilities", json_boolean_object(m_capabilities, s_capabilityMapping));
   json_t *state = json_boolean_object(m_state, s_stateMapping);
   json_object_set_new(state, "decommissioned", json_boolean(isDecommissioned()));
   json_object_set_new(root, "state", state);
   json_object_set_new(root, "decommissionTime", json_time_string(m_decommissionTime));

   json_object_set_new(root, "capabilityFlags", json_integer(m_capabilities));
   json_object_set_new(root, "stateFlags", json_integer(m_state));
   json_object_set_new(root, "type", json_string(s_nodeTypeNames[(int)m_type]));
   json_object_set_new(root, "subType", json_string_t(m_subType));
   json_object_set_new(root, "zoneUIN", json_integer(m_zoneUIN));
   json_object_set_new(root, "agentVersion", json_string_t(m_agentVersion));
   json_object_set_new(root, "platformName", json_string_t(m_platformName));
   json_object_set_new(root, "agentPlatformName", json_string_t(m_agentPlatformName));
   json_object_set_new(root, "snmpObjectId", json_string_t(m_snmpObjectId.toString()));
   json_object_set_new(root, "sysDescription", json_string_t(m_sysDescription));
   json_object_set_new(root, "sysName", json_string_t(m_sysName));
   json_object_set_new(root, "sysLocation", json_string_t(m_sysLocation));
   json_object_set_new(root, "sysContact", json_string_t(m_sysContact));
   json_object_set_new(root, "lldpNodeId", json_string_t(m_lldpNodeId));
   json_object_set_new(root, "driverName", json_string_t(m_driver->getName()));
   json_object_set_new(root, "vendor", json_string_t(m_vendor));
   json_object_set_new(root, "productName", json_string_t(m_productName));
   json_object_set_new(root, "productCode", json_string_t(m_productCode));
   json_object_set_new(root, "productVersion", json_string_t(m_productVersion));
   json_object_set_new(root, "serialNumber", json_string_t(m_serialNumber));
   json_object_set_new(root, "hypervisorType", json_string_t(m_hypervisorType));
   json_object_set_new(root, "hypervisorInfo", json_string_t(m_hypervisorInfo));
   json_object_set_new(root, "agentId", m_agentId.isNull() ? json_null() : m_agentId.toJson());
   json_object_set_new(root, "hardwareId", m_hardwareId.isNull() ? json_null() : json_string_t(m_hardwareId.toString()));
   if (isOSPFSupported() && (m_ospfRouterId != 0))
   {
      char routerId[16];
      json_object_set_new(root, "ospfRouterId", json_string(IpToStrA(m_ospfRouterId, routerId)));
   }
   else
   {
      json_object_set_new(root, "ospfRouterId", json_null());
   }

   json_object_set_new(root, "baseBridgeAddress", m_baseBridgeAddress.toJson());
   json_object_set_new(root, "rackHeight", json_integer(m_rackHeight));
   json_object_set_new(root, "rackPosition", json_integer(m_rackPosition));
   json_object_set_new(root, "rackOrientation", json_integer(m_rackOrientation));
   json_object_set_new(root, "physicalContainerId", json_integer(m_physicalContainer));
   json_object_set_new(root, "rackImageFront", m_rackImageFront.toJson());
   json_object_set_new(root, "rackImageRear", m_rackImageRear.toJson());

   // Physical placement property group. Same shape as the group accepted on the write path,
   // and always emitted so a client never has to tell "absent" from "unplaced".
   PhysicalPlacementRef placementRef = { &m_physicalContainer, &m_rackPosition, &m_rackHeight, &m_rackOrientation, &m_rackImageFront, &m_rackImageRear };
   json_t *physicalPlacement = PhysicalPlacementToJson(placementRef);
   json_t *chassisPlacement = chassisPlacementToJsonLocked();
   json_object_set_new(physicalPlacement, "chassisPlacement", (chassisPlacement != nullptr) ? json_incref(chassisPlacement) : json_null());
   json_object_set_new(root, "physicalPlacement", physicalPlacement);
   // Per-protocol property groups. Same shape as accepted on the write path
   // (see modifyJsonProtocolGroups); credentials are included only for privileged callers.
   json_t *ssh = json_object();
   json_object_set_new(ssh, "port", json_integer(m_sshPort));
   json_object_set_new(ssh, "proxy", json_integer(m_sshProxy));
   json_object_set_new(ssh, "keyId", json_integer(m_sshKeyId));
   if (includeSensitiveData)
   {
      json_object_set_new(ssh, "login", json_string_t(m_sshLogin));
      json_object_set_new(ssh, "password", json_string_t(m_sshPassword));
   }
   json_object_set_new(root, "ssh", ssh);

   json_t *vnc = json_object();
   json_object_set_new(vnc, "port", json_integer(m_vncPort));
   json_object_set_new(vnc, "proxy", json_integer(m_vncProxy));
   if (includeSensitiveData)
      json_object_set_new(vnc, "password", json_string_t(m_vncPassword));
   json_object_set_new(root, "vnc", vnc);

   json_t *modbus = json_object();
   json_object_set_new(modbus, "tcpPort", json_integer(m_modbusTcpPort));
   json_object_set_new(modbus, "unitId", json_integer(m_modbusUnitId));
   json_object_set_new(modbus, "proxy", json_integer(m_modbusProxy));
   json_object_set_new(root, "modbus", modbus);

   json_t *bacnet = json_object();
   json_object_set_new(bacnet, "port", json_integer(m_bacnetPort));
   json_object_set_new(bacnet, "proxy", json_integer(m_bacnetProxy));
   if (m_bacnetDeviceInstance != BACNET_WILDCARD_INSTANCE)
      json_object_set_new(bacnet, "deviceInstance", json_integer(m_bacnetDeviceInstance));
   json_object_set_new(root, "bacnet", bacnet);

   json_t *eip = json_object();
   json_object_set_new(eip, "address", m_eipAddress.isValidUnicast() ? json_string_t(m_eipAddress.toString()) : json_null());
   json_object_set_new(eip, "port", json_integer(m_eipPort));
   json_object_set_new(eip, "proxy", json_integer(m_eipProxy));
   json_object_set_new(root, "etherNetIp", eip);

   json_t *netconf = json_object();
   json_object_set_new(netconf, "port", json_integer(m_netconfPort));
   json_object_set_new(netconf, "proxy", json_integer(m_netconfProxy));
   json_object_set_new(root, "netconf", netconf);

   json_t *icmp = json_object();
   json_object_set_new(icmp, "proxy", json_integer(m_icmpProxy));
   json_object_set_new(icmp, "statCollectionMode", json_string(IcmpStatCollectionModeToName(m_icmpStatCollectionMode)));
   json_t *icmpTargets = json_array();
   for(int i = 0; i < m_icmpTargets.size(); i++)
      json_array_append_new(icmpTargets, json_string_t(m_icmpTargets.get(i).toString()));
   json_object_set_new(icmp, "targets", icmpTargets);
   json_object_set_new(root, "icmp", icmp);

   json_object_set_new(root, "mqttProxy", json_integer(m_mqttProxy));
   json_object_set_new(root, "syslogCodepage", json_string_a(m_syslogCodepage));
   json_object_set_new(root, "externalGateway", json_boolean((m_flags & NF_EXTERNAL_GATEWAY) != 0));
   json_object_set_new(root, "portNumberingScheme", json_integer(m_portNumberingScheme));
   json_object_set_new(root, "portRowCount", json_integer(m_portRowCount));
   json_object_set_new(root, "cipDeviceType", json_integer(m_cipDeviceType));
   json_object_set_new(root, "cipVendorCode", json_integer(m_cipVendorCode));
   json_object_set_new(root, "radioInterfaces", json_struct_array(m_radioInterfaces));
   json_object_set_new(root, "firmware", json_struct_array(m_firmware));

   bool includeRuntimeData = (flags & OBJECT_JSON_RUNTIME_DATA) != 0;
   NetworkPathCheckResult pathCheckResult;
   if (includeRuntimeData)
   {
      json_object_set_new(root, "pendingState", json_integer(m_pendingState));
      json_object_set_new(root, "pollCountSNMP", json_integer(m_pollCountSNMP));
      json_object_set_new(root, "pollCountAgent", json_integer(m_pollCountAgent));
      json_object_set_new(root, "downSince", json_time_string(m_downSince));
      json_object_set_new(root, "bootTime", json_time_string(m_bootTime));
      json_object_set_new(root, "lastAgentCommTime", json_time_string(m_lastAgentCommTime));
      json_object_set_new(root, "lastEvents", json_integer_array(m_lastEvents, MAX_LAST_EVENTS));
      json_object_set_new(root, "syslogMessageCount", json_integer(m_syslogMessageCount));
      json_object_set_new(root, "snmpTrapCount", json_integer(m_snmpTrapCount));
      json_object_set_new(root, "lastConfigBackupJobStatus", json_string(s_deviceBackupJobStatusNames[static_cast<int>(m_lastConfigBackupJobStatus)]));
      json_object_set_new(root, "lastConfigBackupJobTime", json_time_string(m_lastConfigBackupJobTime));
      json_object_set_new(root, "lastConfigBackupJobMessage", json_string_t(m_lastConfigBackupJobMessage));

      // Statistics of the primary address; null until at least one ICMP poll result is recorded
      IcmpStatCollector *collector = (isIcmpStatCollectionEnabled() && (m_icmpStatCollectors != nullptr) && m_ipAddress.isValidUnicast()) ?
               m_icmpStatCollectors->get(L"PRI") : nullptr;
      if ((collector != nullptr) && !collector->empty())
      {
         json_t *icmpStatistics = json_object();
         json_object_set_new(icmpStatistics, "last", json_integer(collector->last()));
         json_object_set_new(icmpStatistics, "min", json_integer(collector->min()));
         json_object_set_new(icmpStatistics, "max", json_integer(collector->max()));
         json_object_set_new(icmpStatistics, "average", json_integer(collector->average()));
         json_object_set_new(icmpStatistics, "packetLoss", json_integer(collector->packetLoss()));
         json_object_set_new(icmpStatistics, "jitter", json_integer(collector->jitter()));
         json_object_set_new(root, "icmpStatistics", icmpStatistics);
      }
      else
      {
         json_object_set_new(root, "icmpStatistics", json_null());
      }

      json_object_set_new(root, "cipStatus", json_integer(m_cipStatus));
      json_object_set_new(root, "cipState", json_integer(m_cipState));
      if (m_capabilities & NC_IS_ETHERNET_IP)
      {
         json_object_set_new(root, "cipStatusText", json_string_t(CIP_DecodeDeviceStatus(m_cipStatus)));
         json_object_set_new(root, "cipExtendedStatusText", json_string_t(CIP_DecodeExtendedDeviceStatus(m_cipStatus)));
         json_object_set_new(root, "cipStateText", json_string_t(CIP_DeviceStateTextFromCode(m_cipState)));
      }
      else
      {
         json_object_set_new(root, "cipStatusText", json_null());
         json_object_set_new(root, "cipExtendedStatusText", json_null());
         json_object_set_new(root, "cipStateText", json_null());
      }

      pathCheckResult = m_pathCheckResult;
   }
   unlockProperties();

   // Description resolves object names, so it is built outside of object properties lock
   if (includeRuntimeData)
   {
      if (pathCheckResult.rootCauseFound)
      {
         json_t *pathCheck = json_object();
         json_object_set_new(pathCheck, "reason", json_string(s_networkPathFailureReasonNames[static_cast<int>(pathCheckResult.reason)]));
         json_object_set_new(pathCheck, "description", json_string_t(pathCheckResult.buildDescription()));
         json_object_set_new(pathCheck, "rootCauseNodeId", json_integer(pathCheckResult.rootCauseNodeId));
         json_object_set_new(pathCheck, "rootCauseInterfaceId", json_integer(pathCheckResult.rootCauseInterfaceId));
         json_object_set_new(root, "networkPathCheck", pathCheck);
      }
      else
      {
         json_object_set_new(root, "networkPathCheck", json_null());
      }

      IntegerArray<uint32_t> observationPoints;
      GetObservationPointIdsForNode(m_id, &observationPoints);
      json_object_set_new(root, "observationPoints", json_integer_array(observationPoints));
   }

   json_object_set_new(root, "polling", pollingConfigToJson());
   json_object_set_new(root, "snmp", snmpConfigToJson(includeSensitiveData));
   json_object_set_new(root, "agent", agentConfigToJson(includeSensitiveData));

   // chassisPlacement was decoded once above; hand that same reference to the legacy
   // top-level key rather than parsing the XML a second time
   if (chassisPlacement != nullptr)
      json_object_set_new(root, "chassisPlacementConfig", chassisPlacement);

   m_topologyMutex.lock();
   shared_ptr<VlanList> vlans = m_vlans;
   m_topologyMutex.unlock();

   if (vlans != nullptr)
   {
      json_t *vlanList = json_array();
      for(int i = 0; i < vlans->size(); i++)
         json_array_append_new(vlanList, vlans->get(i)->toJson());
      json_object_set_new(root, "vlans", vlanList);
   }
   else
   {
      json_object_set_new(root, "vlans", json_null());
   }

   return root;
}

/**
 * Fill rack placement information into provided JSON object.
 * Returns rack position (>= 1 if placed in a rack), 0 otherwise.
 */
int Node::getRackPlacement(json_t *element) const
{
   lockProperties();
   int position = m_rackPosition;
   json_object_set_new(element, "rackPosition", json_integer(m_rackPosition));
   json_object_set_new(element, "rackHeight", json_integer(m_rackHeight));
   json_object_set_new(element, "rackOrientation", json_integer(m_rackOrientation));
   json_object_set_new(element, "rackImageFront", m_rackImageFront.toJson());
   json_object_set_new(element, "rackImageRear", m_rackImageRear.toJson());
   unlockProperties();
   return position;
}

/**
 * Parse chassis placement configuration into JSON object. Must be called with object
 * properties locked. Returns nullptr if this node is not placed in a chassis (no placement
 * configuration).
 */
json_t *Node::chassisPlacementToJsonLocked() const
{
   if ((m_chassisPlacementConf == nullptr) || (*m_chassisPlacementConf == 0))
      return nullptr;

   Config config;
   if (!config.loadXmlConfigFromMemory(m_chassisPlacementConf, strlen(m_chassisPlacementConf), nullptr, "placement", false))
      return nullptr;

   json_t *placement = json_object();
   json_object_set_new(placement, "image", config.getValueAsUUID(L"/image").toJson());
   json_object_set_new(placement, "height", json_integer(config.getValueAsInt(L"/height", 0)));
   json_object_set_new(placement, "heightUnits", json_integer(config.getValueAsInt(L"/heightUnits", 0)));
   json_object_set_new(placement, "width", json_integer(config.getValueAsInt(L"/width", 0)));
   json_object_set_new(placement, "widthUnits", json_integer(config.getValueAsInt(L"/widthUnits", 0)));
   json_object_set_new(placement, "positionHeight", json_integer(config.getValueAsInt(L"/positionHeight", 0)));
   json_object_set_new(placement, "positionHeightUnits", json_integer(config.getValueAsInt(L"/positionHeightUnits", 0)));
   json_object_set_new(placement, "positionWidth", json_integer(config.getValueAsInt(L"/positionWidth", 0)));
   json_object_set_new(placement, "positionWidthUnits", json_integer(config.getValueAsInt(L"/positionWidthUnits", 0)));
   json_object_set_new(placement, "orientation", json_integer(config.getValueAsInt(L"/oritentaiton", 0)));
   return placement;
}

/**
 * Parse chassis placement configuration into JSON object.
 * Returns nullptr if this node is not placed in a chassis (no placement configuration).
 */
json_t *Node::getChassisPlacement() const
{
   lockProperties();
   json_t *placement = chassisPlacementToJsonLocked();
   unlockProperties();
   return placement;
}

/**
 * ICMP poll target
 */
struct IcmpPollTarget
{
   wchar_t name[MAX_OBJECT_NAME];
   InetAddress address;

   IcmpPollTarget(const wchar_t *category, const wchar_t *_name, const InetAddress& _address)
   {
      if (category != nullptr)
      {
         wcslcpy(name, category, MAX_OBJECT_NAME);
         wcslcat(name, L":", MAX_OBJECT_NAME);
         if (_name != nullptr)
            wcslcat(name, _name, MAX_OBJECT_NAME);
         else
            _address.toString(&name[wcslen(name)]);
      }
      else
      {
         if (_name != nullptr)
            wcslcpy(name, _name, MAX_OBJECT_NAME);
         else
            _address.toString(name);
      }
      address = _address;
   }
};

/**
 * ICMP poll
 */
void Node::icmpPoll(PollerInfo *poller)
{
   int64_t startTime = GetCurrentTimeMs();

   // Prepare poll list
   StructArray<IcmpPollTarget> targets;

   lockProperties();
   if (m_ipAddress.isValidUnicast())
      targets.add(IcmpPollTarget(nullptr, _T("PRI"), m_ipAddress));
   for(int i = 0; i < m_icmpTargets.size(); i++)
      targets.add(IcmpPollTarget(_T("A"), nullptr, m_icmpTargets.get(i)));
   unlockProperties();

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if (curr->getStatus() == STATUS_UNMANAGED)
         continue;

      if (((curr->getObjectClass() == OBJECT_INTERFACE) && static_cast<Interface*>(curr)->isIncludedInIcmpPoll()) ||
          ((curr->getObjectClass() == OBJECT_ACCESSPOINT) && static_cast<AccessPoint*>(curr)->isIncludedInIcmpPoll()))
      {
         InetAddress addr = curr->getPrimaryIpAddress();
         if (addr.isValidUnicast())
            targets.add(IcmpPollTarget(_T("N"), curr->getName(), addr));
      }
   }
   unlockChildList();

   shared_ptr<Node> proxyNode;
   shared_ptr<AgentConnection> conn;
   uint32_t icmpProxy = getEffectiveIcmpProxy();
   if (icmpProxy != 0)
   {
      nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("Node::icmpPoll(%s [%u]): ping via proxy [%u]"), m_name, m_id, icmpProxy);
      proxyNode = static_pointer_cast<Node>(g_idxNodeById.get(icmpProxy));
      if ((proxyNode == nullptr) || !proxyNode->isNativeAgent() || proxyNode->isDown())
      {
         nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("Node::icmpPoll(%s [%u]): proxy node not available"), m_name, m_id);
         proxyNode.reset();
         goto end_poll;
      }
      nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("Node::icmpPoll(%s [%u]): proxy node found: \"%s\" [%u]"), m_name, m_id, proxyNode->getName(), proxyNode->getId());
      conn = proxyNode->acquireProxyConnection(ProxyType::ICMP_PROXY);
      if (conn == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("Node::icmpPoll(%s [%u]): cannot acquire connection to agent on proxy node \"%s\" [%u]"), m_name, m_id, proxyNode->getName(), proxyNode->getId());
         goto end_poll;
      }
   }

   for(int i = 0; i < targets.size(); i++)
   {
      const IcmpPollTarget *t = targets.get(i);
      icmpPollAddress(conn.get(), t->name, t->address);
   }

end_poll:
   m_icmpPollState.complete(GetCurrentTimeMs() - startTime);
}

/**
 * Poll specific address with ICMP
 */
void Node::icmpPollAddress(AgentConnection *conn, const TCHAR *target, const InetAddress& addr)
{
   TCHAR debugPrefix[256], buffer[64];
   _sntprintf(debugPrefix, 256, _T("Node::icmpPollAddress(%s [%u], %s, %s):"), m_name, m_id, target, addr.toString(buffer));

   uint32_t status = ICMP_SEND_FAILED, rtt = 0;
   if (conn != nullptr)
   {
      uint32_t rcc;
      status = PingViaProxy(conn, addr, &rtt, &rcc, DEBUG_TAG_ICMP_POLL);
      if ((rcc == ERR_UNKNOWN_METRIC) || (rcc == ERR_UNSUPPORTED_METRIC))
         nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 5, L"%s ICMP ping metric is not supported by proxy agent (PING subagent may not be loaded)", debugPrefix);
      nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, L"%s: ping via proxy status=%u RTT=%u", debugPrefix, status, rtt);
   }
   else  // not using ICMP proxy
   {
      nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("%s: calling IcmpPing(%s,3,%d,%d)"),
               debugPrefix, addr.toString(buffer), g_icmpPingTimeout, g_icmpPingSize);
      status = IcmpPing(addr, 1, g_icmpPingTimeout, &rtt, g_icmpPingSize, false);
      nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("%s: ping status=%u RTT=%u"), debugPrefix, status, rtt);
   }

   if ((status == ICMP_SUCCESS) || (status == ICMP_TIMEOUT) || (status == ICMP_UNREACHABLE))
   {
      lockProperties();

      if (m_icmpStatCollectors == nullptr)
         m_icmpStatCollectors = new StringObjectMap<IcmpStatCollector>(Ownership::True);

      IcmpStatCollector *collector = m_icmpStatCollectors->get(target);
      if (collector == nullptr)
      {
         collector = new IcmpStatCollector(ConfigReadInt(_T("ICMP.StatisticPeriod"), 60));
         m_icmpStatCollectors->set(target, collector);
         nxlog_debug_tag(DEBUG_TAG_ICMP_POLL, 7, _T("%s: new collector object created"), debugPrefix);
      }

      if (!_tcscmp(target, _T("PRI")))
      {
         uint32_t requiredPolls = (m_requiredPollCount > 0) ? m_requiredPollCount : g_requiredPolls;
         if (status != ICMP_SUCCESS)
         {
            if (!(m_state & NSF_ICMP_UNREACHABLE))
            {
               m_pollCountICMP++;
               if (m_pollCountICMP >= requiredPolls)
               {
                  m_state |= NSF_ICMP_UNREACHABLE;
                  m_pollCountICMP = 0;
                  PostSystemEvent(EVENT_ICMP_UNREACHABLE, m_id);
                  setModified(MODIFY_NODE_PROPERTIES);
                  m_pollCountICMP = 0;
               }
            }
            else
            {
               m_pollCountICMP = 0;
            }
         }
         else
         {
            if (m_state & NSF_ICMP_UNREACHABLE)
            {
               m_pollCountICMP++;
               if (m_pollCountICMP >= requiredPolls)
               {
                  m_state &= ~NSF_ICMP_UNREACHABLE;
                  m_pollCountICMP = 0;
                  PostSystemEvent(EVENT_ICMP_OK, m_id);
                  setModified(MODIFY_NODE_PROPERTIES);
               }
            }
            else
            {
               m_pollCountICMP = 0;
            }
         }
      }

      collector->update((status == ICMP_SUCCESS) ? rtt : 10000);

      unlockProperties();
   }
}

/**
 * Get all ICMP statistics for given target
 */
bool Node::getIcmpStatistics(const TCHAR *target, uint32_t *last, uint32_t *min, uint32_t *max, uint32_t *avg, uint32_t *loss, uint32_t *jitter) const
{
   lockProperties();
   IcmpStatCollector *collector = (m_icmpStatCollectors != nullptr) ? m_icmpStatCollectors->get(target) : nullptr;
   if ((collector != nullptr) && collector->empty())
      collector = nullptr;
   if (last != nullptr)
      *last = (collector != nullptr) ? collector->last() : 0;
   if (min != nullptr)
      *min = (collector != nullptr) ? collector->min() : 0;
   if (max != nullptr)
      *max = (collector != nullptr) ? collector->max() : 0;
   if (avg != nullptr)
      *avg = (collector != nullptr) ? collector->average() : 0;
   if (loss != nullptr)
      *loss = (collector != nullptr) ? collector->packetLoss() : 0;
   if (jitter != nullptr)
      *jitter = (collector != nullptr) ? collector->jitter() : 0;
   unlockProperties();
   return collector != nullptr;
}

/**
 * Get all ICMP statistic collectors
 */
StringList *Node::getIcmpStatCollectors() const
{
   lockProperties();
   StringList *collectors = (m_icmpStatCollectors != nullptr) ? new StringList(m_icmpStatCollectors->keys()) : new StringList();
   unlockProperties();
   return collectors;
}

/**
 * Get ICMP poll statistic for given target and function
 */
DataCollectionError Node::getIcmpStatistic(const wchar_t *param, IcmpStatFunction function, wchar_t *value) const
{
   wchar_t key[MAX_OBJECT_NAME + 2];
   if (param != nullptr)
   {
      wchar_t target[MAX_OBJECT_NAME];
      if (!AgentGetParameterArgW(param, 1, target, MAX_OBJECT_NAME))
         return DataCollectionError::DCE_NOT_SUPPORTED;

      if ((wcslen(target) >= 2) && (target[1] == ':'))
      {
         wcslcpy(key, target, MAX_OBJECT_NAME + 2);
      }
      else
      {
         InetAddress a = InetAddress::parse(target);
         if (a.isValid())
         {
            key[0] = 'A';
            key[1] = ':';
            a.toString(&key[2]);
         }
         else
         {
            shared_ptr<NetObj> object = objectFromParameter(param);
            if ((object == nullptr) || ((object->getObjectClass() != OBJECT_INTERFACE) && (object->getObjectClass() != OBJECT_ACCESSPOINT)))
               return DataCollectionError::DCE_NO_SUCH_INSTANCE;

            key[0] = 'N';
            key[1] = ':';
            wcslcpy(&key[2], object->getName(), MAX_OBJECT_NAME);
         }
      }
   }
   else
   {
      wcscpy(key, L"PRI");
   }

   lockProperties();
   DataCollectionError rc;
   IcmpStatCollector *collector = (m_icmpStatCollectors != nullptr) ? m_icmpStatCollectors->get(key) : nullptr;
   if (collector != nullptr)
   {
      if (!collector->empty())
      {
         switch(function)
         {
            case IcmpStatFunction::AVERAGE:
               ret_uint(value, collector->average());
               break;
            case IcmpStatFunction::JITTER:
               ret_uint(value, collector->jitter());
               break;
            case IcmpStatFunction::LAST:
               ret_uint(value, collector->last());
               break;
            case IcmpStatFunction::LOSS:
               ret_uint(value, collector->packetLoss());
               break;
            case IcmpStatFunction::MAX:
               ret_uint(value, collector->max());
               break;
            case IcmpStatFunction::MIN:
               ret_uint(value, collector->min());
               break;
         }
         rc = DataCollectionError::DCE_SUCCESS;
      }
      else
      {
         rc = DataCollectionError::DCE_COLLECTION_ERROR;
      }
   }
   else
   {
      rc = DataCollectionError::DCE_NO_SUCH_INSTANCE;
   }
   unlockProperties();
   return rc;
}

/**
 * Update ICMP statistic period for already configured ICMP collectors
 */
void Node::updateIcmpStatisticPeriod(uint32_t period)
{
   lockProperties();
   if (m_icmpStatCollectors != nullptr)
   {
      m_icmpStatCollectors->forEach(
         [period](const TCHAR *key, const IcmpStatCollector *collector) -> EnumerationCallbackResult
         {
            const_cast<IcmpStatCollector*>(collector)->resize(period);
            return _CONTINUE;
         });
   }
   unlockProperties();
}

/**
 * Get values for virtual attributes
 */
bool Node::getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const
{
   if (super::getObjectAttribute(name, value, isAllocated))
      return true;

   if (!_tcscmp(name, _T("ssh.login")))
   {
      lockProperties();
      *value = MemCopyString(m_sshLogin);
      *isAllocated = true;
      unlockProperties();
      return true;
   }
   else if (!_tcscmp(name, _T("ssh.password")))
   {
      lockProperties();
      *value = MemCopyString(m_sshPassword);
      *isAllocated = true;
      unlockProperties();
      return true;
   }
   else if (!_tcscmp(name, _T("ssh.port")))
   {
      lockProperties();
      TCHAR *port = MemAllocString(8);
      _sntprintf(port, 8, _T("%d"), m_sshPort);
      *value = port;
      *isAllocated = true;
      unlockProperties();
      return true;
   }
   return false;
}

/**
 * Update cluster membership
 */
void Node::updateClusterMembership()
{
   if (IsShutdownInProgress() || !(g_flags & AF_AUTOBIND_ON_CONF_POLL))
      return;

   sendPollerMsg(_T("Processing cluster autobind rules"));
   unique_ptr<SharedObjectArray<NetObj>> clusters = g_idxObjectById.getObjects(
      [] (NetObj *object, void *context)
      {
         return (object->getObjectClass() == OBJECT_CLUSTER) && !object->isDeleted() && static_cast<Cluster*>(object)->isAutoBindEnabled();
      });
   for(int i = 0; i < clusters->size(); i++)
   {
      Cluster *cluster = static_cast<Cluster*>(clusters->get(i));
      NXSL_VM *cachedFilterVM = nullptr;
      AutoBindDecision decision = cluster->isApplicable(&cachedFilterVM, self());
      if (decision == AutoBindDecision_Bind)
      {
         if (!cluster->isDirectChild(m_id))
         {
            sendPollerMsg(_T("   Binding to cluster %s"), cluster->getName());
            nxlog_debug_tag(_T("obj.bind"), 4, _T("Node::updateClusterMembership(): binding node %s [%u] to cluster %s [%u]"),
                      m_name, m_id, cluster->getName(), cluster->getId());
            linkObjects(cluster->self(), self());
            EventBuilder(EVENT_CLUSTER_AUTOADD, GetServerEventSourceId())
               .param(_T("nodeId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("nodeName"), m_name)
               .param(_T("clusterId"), cluster->getId(), EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("clusterName"), cluster->getName())
               .post();
            cluster->calculateCompoundStatus();
         }
      }
      else if (decision == AutoBindDecision_Unbind)
      {
         if (cluster->isAutoUnbindEnabled() && cluster->isDirectChild(m_id))
         {
            sendPollerMsg(_T("   Removing from cluster %s"), cluster->getName());
            nxlog_debug_tag(_T("obj.bind"), 4, _T("Node::updateClusterMembership(): removing node %s [%u] from cluster %s [%u]"),
                      m_name, m_id, cluster->getName(), cluster->getId());
            unlinkObjects(cluster, this);
            EventBuilder(EVENT_CLUSTER_AUTOREMOVE, GetServerEventSourceId())
               .param(_T("nodeId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("nodeName"), m_name)
               .param(_T("clusterId"), cluster->getId(), EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("clusterName"), cluster->getName())
               .post();
            cluster->calculateCompoundStatus();
         }
      }
      delete cachedFilterVM;
   }
}

/**
 * Create MODBUS transport for given unit ID
 */
ModbusTransport *Node::createModbusTransport(uint16_t unitId, uint32_t *proxyNodeId, bool *proxyConnectionFailed)
{
   if (proxyNodeId != nullptr)
      *proxyNodeId = 0;
   if (proxyConnectionFailed != nullptr)
      *proxyConnectionFailed = false;

#if WITH_MODBUS
   if (isPortBlocked(m_modbusTcpPort, true))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_MODBUS, 5, _T("Node::createModbusTransport(%s [%u]): port %u blocked by port stop list"), m_name, m_id, m_modbusTcpPort);
      return nullptr;
   }

   ModbusTransport *transport = nullptr;
   uint32_t modbusProxy = getEffectiveModbusProxy();
   if (proxyNodeId != nullptr)
      *proxyNodeId = modbusProxy;
   if (modbusProxy == 0)
   {
      transport = new ModbusDirectTransport(m_ipAddress, m_modbusTcpPort, unitId);
   }
   else
   {
      shared_ptr<Node> proxyNode = (modbusProxy == m_id) ? self() : static_pointer_cast<Node>(g_idxNodeById.get(modbusProxy));
      if (proxyNode != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxyNode->acquireProxyConnection(MODBUS_PROXY);
         if (conn != nullptr)
         {
            // Use loopback address if node is MODBUS proxy for itself
            transport = new ModbusProxyTransport(conn, (modbusProxy == m_id) ? InetAddress::LOOPBACK : m_ipAddress, m_modbusTcpPort, unitId);
         }
         else if (proxyConnectionFailed != nullptr)
         {
            *proxyConnectionFailed = true;
         }
      }
      else if (proxyConnectionFailed != nullptr)
      {
         *proxyConnectionFailed = true;
      }
   }
   return transport;
#else
   return nullptr;
#endif
}

/**
 * Update cached config backup status from backup provider
 */
void Node::updateConfigBackupStatus()
{
   auto result = DevBackupGetLastJobStatus(*this);
   if (result.first != DeviceBackupApiStatus::SUCCESS)
      return;

   const DeviceBackupJobInfo& info = result.second;

   lockProperties();
   bool changed = false;
   if (m_lastConfigBackupJobStatus != info.status)
   {
      m_lastConfigBackupJobStatus = info.status;
      changed = true;
   }
   if (m_lastConfigBackupJobTime != info.timestamp)
   {
      m_lastConfigBackupJobTime = info.timestamp;
      changed = true;
   }
   if (_tcscmp(m_lastConfigBackupJobMessage.cstr(), info.message))
   {
      m_lastConfigBackupJobMessage = info.message;
      changed = true;
   }
   if (changed)
      setModified(MODIFY_RUNTIME);
   unlockProperties();
}

/**
 * Update agent data reconciliation status. Called when agent reports cached (offline) data along with the number
 * of data points still pending and the timestamp of the oldest cached data point. Drain rate is calculated here
 * from consecutive samples so that the client can show reconciliation speed and ETA.
 */
void Node::updateDataReconciliationStatus(int64_t queueSize, int64_t oldestDataTimestamp)
{
   int64_t now = GetCurrentTimeMs();

   lockProperties();

   if (m_reconciliation == nullptr)
   {
      m_reconciliation = new ReconciliationStatus();
      m_reconciliation->active = false;
      m_reconciliation->rate = 0;
      m_reconciliation->rateAnchorQueueSize = queueSize;
      m_reconciliation->rateAnchorTime = now;
   }

   // Recalculate drain rate against an anchor sample taken at least 5 seconds ago to smooth out noise
   if (now - m_reconciliation->rateAnchorTime >= 5000)
   {
      int64_t drained = m_reconciliation->rateAnchorQueueSize - queueSize;
      if (drained > 0)
      {
         double instantRate = static_cast<double>(drained) / (static_cast<double>(now - m_reconciliation->rateAnchorTime) / 1000.0);
         m_reconciliation->rate = (m_reconciliation->rate > 0) ? (m_reconciliation->rate * 0.6 + instantRate * 0.4) : instantRate;
      }
      m_reconciliation->rateAnchorQueueSize = queueSize;
      m_reconciliation->rateAnchorTime = now;
   }

   m_reconciliation->queueSize = queueSize;
   m_reconciliation->oldestDataTimestamp = oldestDataTimestamp;
   m_reconciliation->lastReport = now;

   bool active = (queueSize > 0);
   bool transition = (active != m_reconciliation->active);
   m_reconciliation->active = active;

   unlockProperties();

   // Notify clients only when reconciliation starts or completes so that the overview section appears/disappears;
   // live progress numbers are delivered on demand via CMD_GET_RECONCILIATION_STATUS.
   if (transition)
      setModified(MODIFY_RUNTIME);
}

/**
 * Fill message with current agent data reconciliation status. Returns true if reconciliation status is available.
 */
bool Node::fillReconciliationStatusMessage(NXCPMessage *msg)
{
   lockProperties();
   bool available = (m_reconciliation != nullptr);
   if (available)
   {
      msg->setField(VID_RECONCILIATION_ACTIVE, m_reconciliation->active);
      msg->setField(VID_RECONCILIATION_QUEUE_SIZE, static_cast<uint32_t>(m_reconciliation->queueSize));
      msg->setField(VID_RECONCILIATION_OLDEST_DATA, m_reconciliation->oldestDataTimestamp);
      msg->setField(VID_RECONCILIATION_RATE, m_reconciliation->rate);
      msg->setField(VID_RECONCILIATION_LAST_REPORT, m_reconciliation->lastReport);
   }
   unlockProperties();
   return available;
}

/**
 * Decommission node - mark for deletion by housekeeper
 */
void Node::decommission(time_t expirationTime, bool clearIpAddresses)
{
   lockProperties();
   m_decommissionTime = expirationTime;
   setModified(MODIFY_NODE_PROPERTIES);

   if (clearIpAddresses)
   {
      if (IsZoningEnabled())
      {
         shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
         if (zone != nullptr)
            zone->removeFromNodeIndex(m_ipAddress);
      }
      else
      {
         g_idxNodeByAddr.remove(m_ipAddress);
      }
      m_ipAddress = InetAddress();
   }
   unlockProperties();

   setMgmtStatus(false);

   if (clearIpAddresses)
   {
      readLockChildList();
      for (int i = 0; i < getChildList().size(); i++)
      {
         NetObj *child = getChildList().get(i);
         if (child->getObjectClass() == OBJECT_INTERFACE)
         {
            static_cast<Interface*>(child)->clearIpAddresses();
         }
      }
      unlockChildList();
   }

   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("Node %s [%u] decommissioned, expiration time %u"),
      m_name, m_id, static_cast<uint32_t>(expirationTime));
}

/**
 * Recommission node - clear decommissioned state; node stays unmanaged
 */
void Node::recommission()
{
   lockProperties();
   m_decommissionTime = 0;
   setModified(MODIFY_NODE_PROPERTIES);
   unlockProperties();

   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 4, _T("Node %s [%u] recommissioned"), m_name, m_id);
}

/**
 * Get agent's certificate fingerprint
 */
String Node::getAgentCertificateFingerprint() const
{
   LockGuard lockGuard(m_mutexProperties);
   if (!m_agentCertFingerprintSet)
      return String();

   TCHAR buffer[SHA256_DIGEST_SIZE * 2 + 1];
   return String(BinToStr(m_agentCertFingerprint, SHA256_DIGEST_SIZE, buffer));
}
