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
** File: tunnel.cpp
**/

#include "nxcore.h"
#include <socket_listener.h>
#include <nxcore_agent_tunnel.h>
#include <nms_users.h>
#include <tls_conn.h>

#define REQUEST_TIMEOUT 10000

#define DEBUG_TAG       _T("agent.tunnel")

/**
 * Externally provisioned certificate mappings, indexed by mapping method (array index) and mapping data (map key)
 */
static SharedStringObjectMap<Node> s_certificateMappings[4];
static Mutex s_certificateMappingsLock;

/**
 * Check that certificate mapping method is within range of known methods
 */
static inline bool IsValidCertificateMappingMethod(CertificateMappingMethod method)
{
   return (method >= MAP_CERTIFICATE_BY_SUBJECT) && (method <= MAP_CERTIFICATE_BY_TEMPLATE_ID);
}

/**
 * Tunnel registration
 */
static SharedHashMap<uint32_t, AgentTunnel> s_tunnels;   // All registered tunnels indexed by tunnel ID
static SharedHashMap<uint32_t, InboundAgentTunnel> s_pendingTunnels;   // Inbound tunnels waiting for setup request from agent, indexed by tunnel ID
static SharedHashMap<uint32_t, AgentTunnel> s_boundTunnels;   // Bound tunnels (inbound and outbound) indexed by node ID
static SharedObjectArray<InboundAgentTunnel> s_unboundTunnels(16, 16);
static Mutex s_tunnelListLock(MutexType::FAST);
static VolatileCounter s_activeSetupCalls = 0;  // Number of tunnel setup calls currently running

/**
 * Socket pollers
 */
static ObjectArray<BackgroundSocketPollerHandle> s_pollers(64, 64, Ownership::True);
static uint32_t s_maxTunnelsPerPoller = MIN(SOCKET_POLLER_MAX_SOCKETS - 1, 256);
static Mutex s_pollerListLock(MutexType::FAST);

/**
 * Execute tunnel establishing hook script in the separate thread
 */
static void ExecuteScriptInBackground(NXSL_VM *vm, const TCHAR *scriptName)
{
   if (!vm->run())
   {
      ReportScriptError(SCRIPT_CONTEXT_TUNNEL, nullptr, 0, vm->getErrorText(), scriptName);
   }
   delete vm;
}

/**
 * Execute hook script when bound tunnel established
 */
static void ExecuteTunnelHookScript(const shared_ptr<AgentTunnel>& tunnel)
{
   const TCHAR *scriptName = tunnel->isBound() ? _T("Hook::OpenBoundTunnel") : _T("Hook::OpenUnboundTunnel");
   shared_ptr<NetObj> node = tunnel->isBound() ? FindObjectById(tunnel->getNodeId(), OBJECT_NODE) : shared_ptr<NetObj>();
   ScriptVMHandle vm = CreateServerScriptVM(scriptName, node);
   if (!vm.isValid())
   {
      tunnel->debugPrintf(5, _T("Hook script %s"), (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY) ? _T("is empty") : _T("not found"));
      return;
   }

   vm->setGlobalVariable("$tunnel", vm->createValue(vm->createObject(&g_nxslTunnelClass, new shared_ptr<AgentTunnel>(tunnel))));
   ThreadPoolExecute(g_mainThreadPool, ExecuteScriptInBackground, vm.vm(), scriptName);
}

/**
 * Add inbound tunnel waiting for setup request from agent. Such tunnel is not visible through
 * bound and unbound tunnel lists until agent provides setup data and tunnel is registered.
 */
static void AddPendingTunnel(const shared_ptr<InboundAgentTunnel>& tunnel)
{
   s_tunnelListLock.lock();
   s_pendingTunnels.set(tunnel->getId(), tunnel);
   s_tunnelListLock.unlock();
}

/**
 * Register tunnel after successful setup
 */
static void RegisterTunnel(const shared_ptr<InboundAgentTunnel>& tunnel)
{
   shared_ptr<AgentTunnel> replacedTunnel;
   s_tunnelListLock.lock();
   s_pendingTunnels.remove(tunnel->getId());
   s_tunnels.set(tunnel->getId(), tunnel);
   if (tunnel->isBound())
   {
      replacedTunnel = s_boundTunnels.getShared(tunnel->getNodeId());
      tunnel->setReplacedTunnel(replacedTunnel);
      s_boundTunnels.set(tunnel->getNodeId(), tunnel);
   }
   else
   {
      s_unboundTunnels.add(tunnel);
   }
   s_tunnelListLock.unlock();

   // Agent-initiated tunnel takes precedence over server-initiated one
   if ((replacedTunnel != nullptr) && !replacedTunnel->isInbound())
      replacedTunnel->shutdown();
}

/**
 * Post tunnel setup error event
 */
static inline void PostTunnelSetupErrorEvent(const InetAddress& origin, const wchar_t *text)
{
   EventBuilder(EVENT_TUNNEL_SETUP_ERROR, GetServerEventSourceId())
      .param(L"ipAddress", origin)
      .param(L"error", text)
      .post();
}

/**
 * Unregister tunnel
 */
static void UnregisterTunnel(AgentTunnel *tunnel)
{
   s_tunnelListLock.lock();
   if (s_tunnels.get(tunnel->getId()) == nullptr)
   {
      // Tunnel is already unregistered or was closed before setup completion
      bool pending = s_pendingTunnels.contains(tunnel->getId());
      s_pendingTunnels.remove(tunnel->getId());
      s_tunnelListLock.unlock();

      // Pending tunnels are closed by the server itself during shutdown, that is not an error
      if (pending && !IsShutdownInProgress())
      {
         tunnel->debugPrintf(4, L"Connection from %s closed before tunnel setup was completed", tunnel->getAddress().toString().cstr());
         PostTunnelSetupErrorEvent(tunnel->getAddress(), L"Connection closed before tunnel setup was completed");
      }
      return;
   }
   tunnel->debugPrintf(4, _T("Tunnel unregistered"));
   if (tunnel->isBound())
   {
      EventBuilder(EVENT_TUNNEL_CLOSED, tunnel->getNodeId())
         .param(_T("tunnelId"), tunnel->getId())
         .param(_T("ipAddress"), tunnel->getAddress())
         .param(_T("systemName"), tunnel->getSystemName())
         .param(_T("hostName"), tunnel->getHostname())
         .param(_T("platformName"), tunnel->getPlatformName())
         .param(_T("systemInfo"), tunnel->getSystemInfo())
         .param(_T("agentVersion"), tunnel->getAgentVersion())
         .param(_T("agentId"), tunnel->getAgentId())
         .post();

      // Check that current tunnel for node is tunnel being unregistered
      // New tunnel could be established while old one still finishing
      // outstanding requests
      AgentTunnel *registeredTunnel = s_boundTunnels.get(tunnel->getNodeId());
      if ((registeredTunnel != nullptr) && (registeredTunnel->getId() == tunnel->getId()))
         s_boundTunnels.remove(tunnel->getNodeId());
   }
   else
   {
      for(int i = 0; i < s_unboundTunnels.size(); i++)
         if (s_unboundTunnels.get(i)->getId() == tunnel->getId())
         {
            s_unboundTunnels.remove(i);
            break;
         }
   }
   s_tunnels.remove(tunnel->getId());
   s_tunnelListLock.unlock();
   NotifyClientSessions(NX_NOTIFY_AGENT_TUNNEL_CLOSED, tunnel->getId(), NXC_CHANNEL_AGENT_TUNNELS);
}

/**
 * Get tunnel for node. Caller must decrease reference counter on tunnel.
 */
shared_ptr<AgentTunnel> NXCORE_EXPORTABLE GetTunnelForNode(uint32_t nodeId)
{
   s_tunnelListLock.lock();
   shared_ptr<AgentTunnel> tunnel = s_boundTunnels.getShared(nodeId);
   s_tunnelListLock.unlock();
   return tunnel;
}

/**
 * Unregister outbound tunnel (used as tunnel close callback)
 */
void UnregisterOutboundTunnel(OutboundAgentTunnel *tunnel)
{
   UnregisterTunnel(tunnel);
}

/**
 * Register outbound tunnel established by node. Returns effective tunnel for the node - either
 * given tunnel or already registered one (in that case given tunnel is shut down).
 */
shared_ptr<AgentTunnel> RegisterOutboundTunnel(const shared_ptr<OutboundAgentTunnel>& tunnel)
{
   s_tunnelListLock.lock();
   shared_ptr<AgentTunnel> existing = s_boundTunnels.getShared(tunnel->getNodeId());
   if (existing == nullptr)
   {
      s_tunnels.set(tunnel->getId(), tunnel);
      s_boundTunnels.set(tunnel->getNodeId(), tunnel);
   }
   s_tunnelListLock.unlock();

   if (existing != nullptr)
   {
      // Another tunnel (likely agent-initiated) was registered for this node while establishing - keep it
      tunnel->debugPrintf(4, _T("Tunnel for node %u already registered, dropping new outbound tunnel"), tunnel->getNodeId());
      tunnel->shutdown();
      return existing;
   }

   if (tunnel->getState() == AGENT_TUNNEL_SHUTDOWN)
   {
      // Tunnel was closed between establishment and registration
      UnregisterTunnel(tunnel.get());
      return shared_ptr<AgentTunnel>();
   }

   tunnel->debugPrintf(3, _T("Outbound tunnel registered for node %u"), tunnel->getNodeId());

   EventBuilder(EVENT_TUNNEL_OPEN, tunnel->getNodeId())
      .param(_T("tunnelId"), tunnel->getId())
      .param(_T("ipAddress"), tunnel->getAddress())
      .param(_T("systemName"), tunnel->getSystemName())
      .param(_T("hostName"), tunnel->getHostname())
      .param(_T("platformName"), tunnel->getPlatformName())
      .param(_T("systemInfo"), tunnel->getSystemInfo())
      .param(_T("agentVersion"), tunnel->getAgentVersion())
      .param(_T("agentId"), tunnel->getAgentId())
      .post();

   auto msg = new NXCPMessage(CMD_AGENT_TUNNEL_UPDATE, 0);
   tunnel->fillMessage(msg, VID_ELEMENT_LIST_BASE);
   msg->setField(VID_NOTIFICATION_CODE, NX_NOTIFY_AGENT_TUNNEL_OPEN);
   ThreadPoolExecute(g_clientThreadPool,
      [msg] () -> void
      {
         NotifyClientSessions(*msg, NXC_CHANNEL_AGENT_TUNNELS);
         delete msg;
      });

   return tunnel;
}

/**
 * Bind agent tunnel
 */
uint32_t NXCORE_EXPORTABLE BindAgentTunnel(uint32_t tunnelId, uint32_t nodeId, uint32_t userId, CertificateMappingMethod mappingMethod)
{
   shared_ptr<InboundAgentTunnel> tunnel;
   s_tunnelListLock.lock();
   for(int i = 0; i < s_unboundTunnels.size(); i++)
   {
      if (s_unboundTunnels.get(i)->getId() == tunnelId)
      {
         tunnel = s_unboundTunnels.getShared(i);
         break;
      }
   }
   s_tunnelListLock.unlock();

   if (tunnel == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("BindAgentTunnel: unbound tunnel with ID %u not found"), tunnelId);
      return RCC_INVALID_TUNNEL_ID;
   }

   TCHAR userName[MAX_USER_NAME];
   nxlog_debug_tag(DEBUG_TAG, 4, _T("BindAgentTunnel: processing bind request %u -> %u by user %s"),
            tunnelId, nodeId, ResolveUserId(userId, userName, true));
   return tunnel->bind(nodeId, userId, mappingMethod);
}

/**
 * Unbind agent tunnel from node
 */
uint32_t NXCORE_EXPORTABLE UnbindAgentTunnel(uint32_t nodeId, uint32_t userId)
{
   shared_ptr<NetObj> node = FindObjectById(nodeId, OBJECT_NODE);
   if (node == nullptr)
      return RCC_INVALID_OBJECT_ID;

   wchar_t userName[MAX_USER_NAME];
   nxlog_debug_tag(DEBUG_TAG, 4, L"UnbindAgentTunnel: processing unbind request for node %s [%u] by user %s",
            node->getName(), nodeId, ResolveUserId(userId, userName, true));

   // Clear certificate mapping, otherwise tunnel with externally provisioned certificate will re-attach to the node on reconnect
   if (static_cast<Node&>(*node).getAgentCertificateMappingData() != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"UnbindAgentTunnel(%s): clearing agent certificate mapping", node->getName());
      static_cast<Node&>(*node).setAgentCertificateMapping(static_cast<Node&>(*node).getAgentCertificateMappingMethod(), nullptr);
   }

   if (static_cast<Node&>(*node).getTunnelId().isNull())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"UnbindAgentTunnel: node %s [%u] does not have assigned tunnel ID", node->getName(), nodeId);

      // Node still can have active tunnel if it was attached by IP address
      shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(nodeId);
      if (tunnel != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"UnbindAgentTunnel(%s): shutting down existing tunnel", node->getName());
         tunnel->shutdown();
      }
      return RCC_SUCCESS;  // tunnel is not set
   }

   wchar_t subject[256];
   _sntprintf(subject, 256, _T("OU=%s,CN=%s"), node->getGuid().toString().cstr(), static_cast<Node&>(*node).getTunnelId().toString().cstr());
   LogCertificateAction(REVOKE_CERTIFICATE, userId, nodeId, node->getGuid(), CERT_TYPE_AGENT,
            (static_cast<Node&>(*node).getAgentCertificateSubject() != nullptr) ? static_cast<Node&>(*node).getAgentCertificateSubject() : subject, 0);

   static_cast<Node&>(*node).setTunnelId(uuid::NULL_UUID, nullptr);

   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(nodeId);
   if (tunnel != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"UnbindAgentTunnel(%s): shutting down existing tunnel", node->getName());
      tunnel->shutdown();
   }

   return RCC_SUCCESS;
}

/**
 * Get list of agent tunnels into NXCP message
 */
void NXCORE_EXPORTABLE GetAgentTunnels(NXCPMessage *msg)
{
   s_tunnelListLock.lock();

   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < s_unboundTunnels.size(); i++)
   {
      s_unboundTunnels.get(i)->fillMessage(msg, fieldId);
      fieldId += 64;
   }

   auto it = s_boundTunnels.begin();
   while(it.hasNext())
   {
      it.next()->fillMessage(msg, fieldId);
      fieldId += 64;
   }

   msg->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(s_unboundTunnels.size() + s_boundTunnels.size()));
   s_tunnelListLock.unlock();
}

/**
 * Get list of agent tunnels as JSON array
 */
json_t NXCORE_EXPORTABLE *GetAgentTunnelsAsJson()
{
   json_t *tunnels = json_array();
   s_tunnelListLock.lock();
   for(const shared_ptr<InboundAgentTunnel>& t : s_unboundTunnels)
      json_array_append_new(tunnels, t->toJson());
   for(const shared_ptr<AgentTunnel>& t : s_boundTunnels)
      json_array_append_new(tunnels, t->toJson());
   s_tunnelListLock.unlock();
   return tunnels;
}

/**
 * Split tunnel filter into tokens. Same rules as TokenizedFilter in the management console:
 * space and tab separate tokens, text in double quotes is added to the current token as is,
 * unmatched double quote is a literal character.
 */
static void TokenizeTunnelFilter(const wchar_t *text, StringList *tokens)
{
   StringBuffer token;
   for(const wchar_t *p = text; *p != 0; p++)
   {
      if (*p == L'"')
      {
         const wchar_t *end = wcschr(p + 1, L'"');
         if (end != nullptr)
         {
            token.append(p + 1, static_cast<size_t>(end - p - 1));
            p = end;
         }
         else
         {
            token.append(L'"');
         }
      }
      else if ((*p == L' ') || (*p == L'\t'))
      {
         if (!token.isEmpty())
         {
            tokens->add(token);
            token.clear();
         }
      }
      else
      {
         token.append(*p);
      }
   }
   if (!token.isEmpty())
      tokens->add(token);
}

/**
 * Check if every token is a case-insensitive substring of at least one tunnel field
 */
static bool MatchTunnel(const AgentTunnel& tunnel, const StringList& tokens)
{
   if (tokens.isEmpty())
      return true;

   wchar_t id[16], nodeId[16], address[64], hardwareId[HARDWARE_ID_LENGTH * 2 + 1];
   const wchar_t *fields[13];
   int count = 0;
   fields[count++] = IntegerToString(tunnel.getId(), id);
   fields[count++] = tunnel.getAddress().toString(address);
   fields[count++] = tunnel.getSystemName();
   fields[count++] = tunnel.getHostname();
   fields[count++] = tunnel.getOSHostname();
   fields[count++] = tunnel.getPlatformName();
   fields[count++] = tunnel.getAgentVersion();
   fields[count++] = tunnel.getAgentBuildTag();
   fields[count++] = tunnel.getSystemInfo();
   if (!tunnel.getHardwareId().isNull())
      fields[count++] = BinToStr(tunnel.getHardwareId().value(), HARDWARE_ID_LENGTH, hardwareId);

   shared_ptr<NetObj> node;
   if (tunnel.getNodeId() != 0)
   {
      fields[count++] = IntegerToString(tunnel.getNodeId(), nodeId);
      node = FindObjectById(tunnel.getNodeId(), OBJECT_NODE);
      if (node != nullptr)
         fields[count++] = node->getName();
   }

   for(int i = 0; i < tokens.size(); i++)
   {
      const wchar_t *token = tokens.get(i);
      int j = 0;
      while((j < count) && (wcsistr(fields[j], token) == nullptr))
         j++;
      if (j == count)
         return false;
   }
   return true;
}

/**
 * Show tunnels in console. Arguments: [bound|unbound|all] [<filter>]
 */
void ShowAgentTunnels(CONSOLE_CTX console, const wchar_t *args)
{
   while((*args == L' ') || (*args == L'\t'))
      args++;
   const wchar_t *wordEnd = args;
   while((*wordEnd != 0) && (*wordEnd != L' ') && (*wordEnd != L'\t'))
      wordEnd++;
   size_t wordLen = static_cast<size_t>(wordEnd - args);

   bool showBound = true, showUnbound = true;
   if ((wordLen == 5) && !wcsnicmp(args, L"bound", 5))
   {
      showUnbound = false;
      args = wordEnd;
   }
   else if ((wordLen == 7) && !wcsnicmp(args, L"unbound", 7))
   {
      showBound = false;
      args = wordEnd;
   }
   else if ((wordLen == 3) && !wcsnicmp(args, L"all", 3))
   {
      args = wordEnd;
   }

   StringList tokens;
   TokenizeTunnelFilter(args, &tokens);

   // Rows are formatted under the lock so tunnel objects do not outlive their registration (tunnel destructor
   // touches the socket poller freed at shutdown), and written after unlocking so slow console does not block registration
   StringList output;
   wchar_t row[16384];   // same limit as ConsolePrintf
   s_tunnelListLock.lock();
   if (showBound)
   {
      output.add(
               L"\n\x1b[1mBOUND TUNNELS\x1b[0m\n"
               L" ID  | Node ID | Dir | EP  | Chan. | Peer IP Address          | System Name              | Hostname                 | Platform Name    | Agent Version | Agent Build Tag\n"
               L"-----+---------+-----+-----+-------+--------------------------+--------------------------+--------------------------+------------------+---------------+--------------------------\n");
      for(const shared_ptr<AgentTunnel>& t : s_boundTunnels)
      {
         if (!MatchTunnel(*t, tokens))
            continue;
         wchar_t ipAddrBuffer[64];
         nx_swprintf(row, 16384, L"%4d | %7u | %-3s | %-3s | %5d | %-24s | %-24s | %-24s | %-16s | %-13s | %s\n", t->getId(), t->getNodeId(),
                  t->isInbound() ? L"IN" : L"OUT", t->isExtProvCertificate() ? L"YES" : L"NO", t->getChannelCount(),
                  t->getAddress().toString(ipAddrBuffer), t->getSystemName(), t->getHostname(), t->getPlatformName(), t->getAgentVersion(), t->getAgentBuildTag());
         row[16383] = 0;
         output.add(row);
      }
   }
   if (showUnbound)
   {
      output.add(
               L"\n\x1b[1mUNBOUND TUNNELS\x1b[0m\n"
               L" ID  | EP  | Mismatch | Peer IP Address          | System Name              | Hostname                 | Platform Name    | Agent Version | Agent Build Tag\n"
               L"-----+-----+----------+--------------------------+--------------------------+--------------------------+------------------+---------------+------------------------------------\n");
      for(const shared_ptr<InboundAgentTunnel>& t : s_unboundTunnels)
      {
         if (!MatchTunnel(*t, tokens))
            continue;
         wchar_t ipAddrBuffer[64];
         nx_swprintf(row, 16384, L"%4d | %-3s | %-8s | %-24s | %-24s | %-24s | %-16s | %-13s | %s\n", t->getId(), t->isExtProvCertificate() ? L"YES" : L"NO",
                  (t->getMismatch() == AgentTunnelMismatch::IDENTITY) ? L"IDENTITY" : ((t->getMismatch() == AgentTunnelMismatch::ADDRESS) ? L"ADDRESS" : L""),
                  t->getAddress().toString(ipAddrBuffer), t->getSystemName(), t->getHostname(), t->getPlatformName(), t->getAgentVersion(), t->getAgentBuildTag());
         row[16383] = 0;
         output.add(row);
      }
   }
   s_tunnelListLock.unlock();

   for(int i = 0; i < output.size(); i++)
      ConsoleWrite(console, output.get(i));
}

/**
 * Check if tunnel source address conflicts with primary IP address of the node. Always false when server configuration
 * variable AgentTunnels.CheckSourceAddress is off. Connections from loopback address (agent on server host) and nodes
 * without valid unicast primary IP address are not checked.
 */
static bool IsTunnelAddressMismatch(const Node& node, const InetAddress& tunnelAddress)
{
   if (!ConfigReadBoolean(L"AgentTunnels.CheckSourceAddress", false))
      return false;

   InetAddress nodeAddress = node.getIpAddress();
   if (tunnelAddress.isLoopback())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"Tunnel source address check skipped for node %s [%u] (tunnel address %s is loopback)",
               node.getName(), node.getId(), tunnelAddress.toString().cstr());
      return false;
   }

   if (!nodeAddress.isValidUnicast())
   {
      // Host name that does not resolve leaves node without address (Objects.Nodes.ClearIPAddressOnDNSFailure)
      SharedString hostName = node.getPrimaryHostName();
      if (!hostName.isEmpty() && !InetAddress::parse(hostName).isValid())
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Tunnel source address check skipped for node %s [%u]: primary host name %s has no valid IP address",
                  node.getName(), node.getId(), hostName.cstr());
      else
         nxlog_debug_tag(DEBUG_TAG, 6, L"Tunnel source address check skipped for node %s [%u] (no valid primary IP address)", node.getName(), node.getId());
      return false;
   }

   return !nodeAddress.equals(tunnelAddress);
}

/**
 * Create shared tunnel object
 */
shared_ptr<InboundAgentTunnel> InboundAgentTunnel::create(SSL_CTX *context, SSL *ssl, SOCKET sock, const InetAddress& addr, uint32_t nodeId,
         int32_t zoneUIN, const AgentCertificateInfo& certificate, TunnelAttachMethod attachMethod, BackgroundSocketPollerHandle *socketPoller)
{
   shared_ptr<InboundAgentTunnel> tunnel = make_shared<InboundAgentTunnel>(context, ssl, sock, addr, nodeId, zoneUIN, certificate, attachMethod, socketPoller);
   tunnel->m_self = tunnel;
   return tunnel;
}

/**
 * Inbound agent tunnel constructor
 */
InboundAgentTunnel::InboundAgentTunnel(SSL_CTX *context, SSL *ssl, SOCKET sock, const InetAddress& addr,
         uint32_t nodeId, int32_t zoneUIN, const AgentCertificateInfo& certificate, TunnelAttachMethod attachMethod, BackgroundSocketPollerHandle *socketPoller)
         : AgentTunnel(context, ssl, sock, addr, nodeId, zoneUIN, socketPoller)
{
   m_certificateSubject = certificate.subject.isEmpty() ? nullptr : MemCopyString(certificate.subject.cstr());
   m_certificateIssuer = certificate.issuer.isEmpty() ? nullptr : MemCopyString(certificate.issuer.cstr());
   m_certificateCN = certificate.commonName.isEmpty() ? nullptr : MemCopyString(certificate.commonName.cstr());
   m_certificateTemplateId = certificate.templateId.isEmpty() ? nullptr : MemCopyString(certificate.templateId.cstr());
   m_certificatePublicKeyFingerprint = certificate.publicKeyFingerprint.isEmpty() ? nullptr : MemCopyString(certificate.publicKeyFingerprint.cstr());
   m_certificateExpirationTime = certificate.expirationTime;
   m_certificateIssueTime = certificate.issueTime;
   m_certificateHostname = certificate.identityHostname.isEmpty() ? nullptr : MemCopyString(certificate.identityHostname.cstr());
   m_certificateHardwareId = certificate.identityHardwareId;
   m_bindRequestId = 0;
   m_bindUserId = 0;
   m_resetPending = false;
   m_attachMethod = attachMethod;
   setCommandTimeout(g_agentCommandTimeout);
}

/**
 * Process tunnel messages specific to inbound tunnels
 */
bool InboundAgentTunnel::processCustomMessage(NXCPMessage *msg)
{
   switch(msg->getCode())
   {
      case CMD_KEEPALIVE:
         {
            NXCPMessage response(CMD_KEEPALIVE, msg->getId());
            sendMessage(response);
         }
         delete msg;
         return true;
      case CMD_REQUEST_CERTIFICATE:
         processCertificateRequest(msg);
         delete msg;
         return true;
   }
   return false;
}

/**
 * Close handler for inbound tunnels
 */
void InboundAgentTunnel::onTunnelClose()
{
   UnregisterTunnel(this);
}

/**
 * Renew certificate for given tunnel and log result
 */
static uint32_t RenewTunnelCertificate(InboundAgentTunnel *tunnel)
{
   uint32_t rcc = tunnel->renewCertificate();
   if (rcc == RCC_SUCCESS)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"Agent certificate successfully renewed for %s (%s)",
               tunnel->getDisplayName(), tunnel->getAddress().toString().cstr());
   else
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Agent certificate renewal failed for %s (%s) with error %u",
               tunnel->getDisplayName(), tunnel->getAddress().toString().cstr(), rcc);
   return rcc;
}

/**
 * Background certificate renewal
 */
static void BackgroundRenewCertificate(const shared_ptr<InboundAgentTunnel>& tunnel)
{
   RenewTunnelCertificate(tunnel.get());
}

/**
 * Validate tunnel attached to node before it is registered. On failed validation tunnel is not attached
 * to the node and stays unbound.
 */
void InboundAgentTunnel::onSetupDataReceived()
{
   if (m_nodeId != 0)
      checkCertificateIdentity();
   if (m_nodeId != 0)
      checkSourceAddress();
}

/**
 * Validate agent identity attributes embedded into certificate against data provided by agent
 */
void InboundAgentTunnel::checkCertificateIdentity()
{
   if ((m_certificateHostname == nullptr) && m_certificateHardwareId.isNull())
      return;

   bool hardwareIdMismatch = !m_certificateHardwareId.isNull() && !m_certificateHardwareId.equals(m_hardwareId);
   bool hostnameMismatch = (m_certificateHostname != nullptr) && _tcsicmp(m_certificateHostname, getIdentityHostname());
   if (!hardwareIdMismatch && !hostnameMismatch)
   {
      debugPrintf(5, L"Agent identity attributes in certificate match agent data");
      return;
   }

   wchar_t certificateHardwareId[HARDWARE_ID_LENGTH * 2 + 1], agentHardwareId[HARDWARE_ID_LENGTH * 2 + 1];
   if (!m_certificateHardwareId.isNull())
      BinToStr(m_certificateHardwareId.value(), HARDWARE_ID_LENGTH, certificateHardwareId);
   else
      certificateHardwareId[0] = 0;
   if (!m_hardwareId.isNull())
      BinToStr(m_hardwareId.value(), HARDWARE_ID_LENGTH, agentHardwareId);
   else
      agentHardwareId[0] = 0;

   shared_ptr<NetObj> node = FindObjectById(m_nodeId, OBJECT_NODE);
   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
            L"Agent identity in certificate does not match agent data on tunnel from %s for node %s [%u] (host name: \"%s\" / \"%s\", hardware ID: %s / %s), tunnel will not be bound to node",
            m_address.toString().cstr(), (node != nullptr) ? node->getName() : L"<unknown>", m_nodeId,
            CHECK_NULL_EX(m_certificateHostname), getIdentityHostname(),
            (certificateHardwareId[0] != 0) ? certificateHardwareId : L"none", (agentHardwareId[0] != 0) ? agentHardwareId : L"none");

   EventBuilder(EVENT_TUNNEL_IDENTITY_MISMATCH, m_nodeId)
      .param(L"tunnelId", m_id)
      .param(L"ipAddress", m_address)
      .param(L"systemName", m_systemName)
      .param(L"hostName", m_hostname)
      .param(L"certificateHostName", CHECK_NULL_EX(m_certificateHostname))
      .param(L"agentHostName", getIdentityHostname())
      .param(L"certificateHardwareId", certificateHardwareId)
      .param(L"agentHardwareId", agentHardwareId)
      .param(L"agentId", m_agentId)
      .post();

   m_mismatch = AgentTunnelMismatch::IDENTITY;
   m_nodeId = 0;
}

/**
 * Validate source address of tunnel attached to node by certificate against primary IP address of the node
 */
void InboundAgentTunnel::checkSourceAddress()
{
   if ((m_attachMethod != TunnelAttachMethod::ISSUED_CERTIFICATE) && (m_attachMethod != TunnelAttachMethod::CERTIFICATE_MAPPING))
      return;

   shared_ptr<NetObj> node = FindObjectById(m_nodeId, OBJECT_NODE);
   if (node == nullptr)
      return;

   if (!IsTunnelAddressMismatch(static_cast<Node&>(*node), m_address))
      return;

   InetAddress nodeAddress = static_cast<Node&>(*node).getIpAddress();

   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
            L"Source address %s of tunnel from %s does not match primary IP address %s of node %s [%u], tunnel will not be bound to node",
            m_address.toString().cstr(), getDisplayName(), nodeAddress.toString().cstr(), node->getName(), m_nodeId);

   EventBuilder(EVENT_TUNNEL_ADDRESS_MISMATCH, m_nodeId)
      .param(L"tunnelId", m_id)
      .param(L"ipAddress", m_address)
      .param(L"systemName", m_systemName)
      .param(L"hostName", m_hostname)
      .param(L"nodeIPAddress", nodeAddress)
      .param(L"agentId", m_agentId)
      .post();

   m_mismatch = AgentTunnelMismatch::ADDRESS;
   m_nodeId = 0;
}

/**
 * Update node that passed validation and is bound to this tunnel
 */
void InboundAgentTunnel::updateAttachedNode()
{
   shared_ptr<NetObj> node = FindObjectById(m_nodeId, OBJECT_NODE);
   if (node == nullptr)
      return;

   if ((m_attachMethod != TunnelAttachMethod::IP_ADDRESS) && (node->getRuntimeFlags() & NDF_NEW_TUNNEL_BIND))
   {
      static_cast<Node&>(*node).clearNewTunnelBindFlag();
      static_cast<Node&>(*node).setRecheckCapsFlag();
      static_cast<Node&>(*node).forceConfigurationPoll();
   }

   if (m_attachMethod == TunnelAttachMethod::CERTIFICATE_MAPPING)
      static_cast<Node&>(*node).setTunnelId(uuid::NULL_UUID, m_certificateSubject);
   else if (m_attachMethod == TunnelAttachMethod::IP_ADDRESS)
      static_cast<Node&>(*node).setTunnelId(uuid::NULL_UUID, nullptr);
}

/**
 * Setup completion handler for inbound tunnels
 */
void InboundAgentTunnel::onSetupComplete()
{
   if (m_nodeId != 0)
      updateAttachedNode();

   RegisterTunnel(self());
   ExecuteTunnelHookScript(self());

   auto msg = new NXCPMessage(CMD_AGENT_TUNNEL_UPDATE, 0);
   fillMessage(msg, VID_ELEMENT_LIST_BASE);
   msg->setField(VID_NOTIFICATION_CODE, NX_NOTIFY_AGENT_TUNNEL_OPEN);
   ThreadPoolExecute(g_clientThreadPool,
      [msg] () -> void
      {
         NotifyClientSessions(*msg, NXC_CHANNEL_AGENT_TUNNELS);
         delete msg;
      });

   if (m_state == AGENT_TUNNEL_BOUND)
   {
      EventBuilder(EVENT_TUNNEL_OPEN, m_nodeId)
         .param(_T("tunnelId"), m_id)
         .param(_T("ipAddress"), m_address)
         .param(_T("systemName"), m_systemName)
         .param(_T("hostName"), m_hostname)
         .param(_T("platformName"), m_platformName)
         .param(_T("systemInfo"), m_systemInfo)
         .param(_T("agentVersion"), m_agentVersion)
         .param(_T("agentId"), m_agentId)
         .post();

      int32_t reissueInterval = ConfigReadInt(_T("AgentTunnels.Certificates.ReissueInterval"), 30) * 86400;
      time_t now = time(nullptr);
      if (!m_extProvCertificate && (m_certificateExpirationTime > 0) &&
          ((m_certificateExpirationTime - now <= 2592000) || (now - m_certificateIssueTime >= reissueInterval))) // 30 days
      {
         debugPrintf(4, _T("Certificate will expire soon, requesting renewal"));
         ThreadPoolExecute(g_mainThreadPool, BackgroundRenewCertificate, self());
      }

      if (m_replacedTunnel != nullptr)
      {
         if (!m_replacedTunnel->getHardwareId().equals(m_hardwareId) ||
             !m_replacedTunnel->getAgentId().equals(m_agentId) ||
             _tcscmp(m_replacedTunnel->getHostname(), m_hostname) ||
             _tcscmp(m_replacedTunnel->getSystemName(), m_systemName))
         {
            // Old and new tunnels seems to be from different machines but binding to same node
            debugPrintf(3, _T("Host data mismatch with existing tunnel (IP address: %s -> %s, Hostname: \"%s\" -> \"%s\", System name: \"%s\" -> \"%s\")"),
                     m_replacedTunnel->getAddress().toString().cstr(), m_address.toString().cstr(),
                     m_replacedTunnel->getHostname(), m_hostname, m_replacedTunnel->getSystemName(), m_systemName);
            EventBuilder(EVENT_TUNNEL_HOST_DATA_MISMATCH, m_nodeId)
               .param(_T("tunnelId"), m_id)
               .param(_T("oldIPAddress"), m_replacedTunnel->getAddress())
               .param(_T("newIPAddress"), m_address)
               .param(_T("oldSystemName"), m_replacedTunnel->getSystemName())
               .param(_T("newSystemName"), m_systemName)
               .param(_T("oldHostName"), m_replacedTunnel->getHostname())
               .param(_T("newHostName"), m_hostname)
               .param(_T("oldHardwareId"), NodeHardwareId(m_replacedTunnel->getHardwareId().value()).toString())
               .param(_T("newHardwareId"), NodeHardwareId(m_hardwareId.value()).toString())
               .post();
         }
         m_replacedTunnel.reset();
      }
   }
}

/**
 * Bind tunnel to node
 */
uint32_t InboundAgentTunnel::bind(uint32_t nodeId, uint32_t userId, CertificateMappingMethod mappingMethod)
{
   if (m_state != AGENT_TUNNEL_UNBOUND)
   {
      debugPrintf(4, _T("Bind request rejected: tunnel is not in unbound state"));
      return RCC_OUT_OF_STATE_REQUEST;
   }
   if (m_bindRequestId != 0)
   {
      debugPrintf(4, _T("Bind request rejected: another bind request is in progress"));
      return RCC_OUT_OF_STATE_REQUEST;
   }

   shared_ptr<NetObj> node = FindObjectById(nodeId, OBJECT_NODE);
   if (node == nullptr)
   {
      debugPrintf(4, _T("Bind request rejected: node [%u] not found"), nodeId);
      return RCC_INVALID_OBJECT_ID;
   }

   // Tunnel bound to such node would be rejected on reconnect
   if (IsTunnelAddressMismatch(static_cast<Node&>(*node), m_address))
   {
      debugPrintf(4, L"Bind request rejected: tunnel source address %s does not match primary IP address %s of node %s [%u]",
               m_address.toString().cstr(), static_cast<Node&>(*node).getIpAddress().toString().cstr(), node->getName(), nodeId);
      return RCC_TUNNEL_ADDRESS_MISMATCH;
   }

   if (!static_cast<Node&>(*node).getAgentId().isNull() && !static_cast<Node&>(*node).getAgentId().equals(m_agentId))
   {
      debugPrintf(3, _T("Node agent ID (%s) do not match tunnel agent ID (%s) on bind"),
               static_cast<Node&>(*node).getAgentId().toString().cstr(), m_agentId.toString().cstr());
      EventBuilder(EVENT_TUNNEL_AGENT_ID_MISMATCH, nodeId)
         .param(_T("tunnelId"), m_id)
         .param(_T("ipAddress"), m_address)
         .param(_T("systemName"), m_systemName)
         .param(_T("hostName"), m_hostname)
         .param(_T("platformName"), m_platformName)
         .param(_T("systemInfo"), m_systemInfo)
         .param(_T("agentVersion"), m_agentVersion)
         .param(_T("tunnelAgentId"), m_agentId)
         .param(_T("nodeAgentId"), static_cast<Node&>(*node).getAgentId())
         .post();
   }

   if (m_extProvCertificate)
      return bindWithCertificateMapping(static_cast<Node&>(*node), userId, mappingMethod);

   uint32_t rcc = initiateCertificateRequest(node->getGuid(), userId);
   if (rcc == RCC_SUCCESS)
   {
      debugPrintf(4, _T("Bind successful, resetting tunnel"));
      m_resetPending = true;
      static_cast<Node&>(*node).setNewTunnelBindFlag();
      NXCPMessage msg(CMD_RESET_TUNNEL, InterlockedIncrement(&m_requestId));
      sendMessage(msg);
   }
   return rcc;
}

/**
 * Bind tunnel with externally provisioned certificate to node by setting certificate mapping on the node.
 * Agent cannot be issued a new certificate in this case, so the tunnel is reset and expected to re-attach
 * to the node through the certificate mapping lookup on reconnect.
 */
uint32_t InboundAgentTunnel::bindWithCertificateMapping(Node& node, uint32_t userId, CertificateMappingMethod mappingMethod)
{
   const TCHAR *mappingData;
   switch(mappingMethod)
   {
      case MAP_CERTIFICATE_BY_CN:
         mappingData = m_certificateCN;
         break;
      case MAP_CERTIFICATE_BY_SUBJECT:
         mappingData = m_certificateSubject;
         break;
      case MAP_CERTIFICATE_BY_TEMPLATE_ID:
         mappingData = m_certificateTemplateId;
         break;
      case MAP_CERTIFICATE_BY_PUBKEY:
         mappingData = m_certificatePublicKeyFingerprint;
         break;
      default:
         debugPrintf(4, _T("Bind request rejected: invalid certificate mapping method %d"), static_cast<int>(mappingMethod));
         return RCC_INVALID_ARGUMENT;
   }
   if ((mappingData == nullptr) || (*mappingData == 0))
   {
      debugPrintf(4, _T("Bind request rejected: agent certificate does not provide data for mapping method %d"), static_cast<int>(mappingMethod));
      return RCC_INVALID_ARGUMENT;
   }

   s_certificateMappingsLock.lock();
   shared_ptr<Node> mappedNode = s_certificateMappings[mappingMethod].getShared(mappingData);
   s_certificateMappingsLock.unlock();
   if ((mappedNode != nullptr) && (mappedNode->getId() != node.getId()))
   {
      debugPrintf(4, _T("Bind request rejected: certificate mapping data \"%s\" already used by node %s [%u]"), mappingData, mappedNode->getName(), mappedNode->getId());
      return RCC_CERT_MAPPING_CONFLICT;
   }

   // Release node from existing tunnel binding (server-issued certificate, previous certificate mapping, or tunnel attached by IP address), if any
   UnbindAgentTunnel(node.getId(), userId);

   uint32_t rcc = node.setAgentCertificateMapping(mappingMethod, mappingData);
   if (rcc != RCC_SUCCESS)
   {
      debugPrintf(4, _T("Bind request rejected: cannot set certificate mapping on node %s [%u] (RCC = %u)"), node.getName(), node.getId(), rcc);
      return rcc;
   }

   debugPrintf(4, _T("Certificate mapping (method %d, data \"%s\") set on node %s [%u], resetting tunnel"), static_cast<int>(mappingMethod), mappingData, node.getName(), node.getId());
   m_resetPending = true;
   node.setNewTunnelBindFlag();
   NXCPMessage msg(CMD_RESET_TUNNEL, InterlockedIncrement(&m_requestId));
   sendMessage(msg);
   return RCC_SUCCESS;
}

/**
 * Renew agent certificate
 */
uint32_t InboundAgentTunnel::renewCertificate()
{
   shared_ptr<NetObj> node = FindObjectById(m_nodeId, OBJECT_NODE);
   if (node == nullptr)
      return RCC_INTERNAL_ERROR;  // Cannot reissue certificate because node object is not found
   return initiateCertificateRequest(node->getGuid(), 0);
}

/**
 * Initiate certificate request by agent. This method will return when certificate issuing process is completed.
 */
uint32_t InboundAgentTunnel::initiateCertificateRequest(const uuid& nodeGuid, uint32_t userId)
{
   NXCPMessage request(CMD_BIND_AGENT_TUNNEL, InterlockedIncrement(&m_requestId));
   request.setField(VID_SERVER_ID, g_serverId);
   request.setField(VID_GUID, nodeGuid);
   m_guid = uuid::generate();
   request.setField(VID_TUNNEL_GUID, m_guid);

   TCHAR buffer[256];
   if (GetServerCertificateCountry(buffer, 256))
      request.setField(VID_COUNTRY, buffer);
   if (GetServerCertificateOrganization(buffer, 256))
      request.setField(VID_ORGANIZATION, buffer);

   m_bindRequestId = request.getId();
   m_bindGuid = nodeGuid;
   m_bindUserId = userId;
   sendMessage(request);

   NXCPMessage *response = waitForMessage(CMD_REQUEST_COMPLETED, request.getId(), 60000);  // 60 seconds timeout on certificate operations
   if (response == nullptr)
   {
      debugPrintf(4, _T("Certificate cannot be issued: request timeout"));
      m_bindRequestId = 0;
      return RCC_TIMEOUT;
   }

   uint32_t rcc = response->getFieldAsUInt32(VID_RCC);
   delete response;
   if (rcc == ERR_SUCCESS)
   {
      debugPrintf(4, _T("Certificate successfully issued and transferred to agent"));
   }
   else
   {
      debugPrintf(4, _T("Certificate cannot be issued: agent error %u (%s)"), rcc, AgentErrorCodeToText(rcc));
      m_bindRequestId = 0;
   }
   return AgentErrorToRCC(rcc);
}

/**
 * Process certificate request
 */
void InboundAgentTunnel::processCertificateRequest(NXCPMessage *request)
{
   NXCPMessage response(CMD_NEW_CERTIFICATE, request->getId());

   if ((request->getId() == m_bindRequestId) && (m_bindRequestId != 0))
   {
      size_t certRequestLen;
      const BYTE *certRequestData = request->getBinaryFieldPtr(VID_CERTIFICATE, &certRequestLen);
      if (certRequestData != nullptr)
      {
         X509_REQ *certRequest = d2i_X509_REQ(nullptr, &certRequestData, (long)certRequestLen);
         if (certRequest != nullptr)
         {
            std::string ou = m_bindGuid.toString().getUTF8StdString();
            std::string cn = m_guid.toString().getUTF8StdString();
            int32_t days = ConfigReadInt(_T("AgentTunnels.Certificates.ValidityPeriod"), 90);

            // Agents up to and including 6.1.2 set PKCS#10 version field to 1 instead of the
            // RFC 2986 mandated 0. OpenSSL 3.5+ enforces the spec, so for those legacy agents
            // we ask IssueCertificate to verify the signature without the version check.
            bool acceptLegacyVersion = false;
            if (m_agentVersion != nullptr)
            {
               uint32_t major = 0, minor = 0, release = 0;
               if (_stscanf(m_agentVersion, _T("%u.%u.%u"), &major, &minor, &release) >= 2)
               {
                  uint32_t encoded = (major << 16) | (minor << 8) | release;
                  acceptLegacyVersion = (encoded <= ((6u << 16) | (1u << 8) | 2u));
               }
            }

            // Identity attributes are taken from the agent requesting certificate
            int32_t identityAttributes = ConfigReadInt(L"AgentTunnels.Certificates.IdentityAttributes", 0);
            const wchar_t *identityHostname = (identityAttributes & 1) ? getIdentityHostname() : nullptr;
            const BYTE *identityHardwareId = ((identityAttributes & 2) && !m_hardwareId.isNull()) ? m_hardwareId.value() : nullptr;

            X509 *cert = IssueCertificate(certRequest, ou.c_str(), cn.c_str(), days, identityHostname, identityHardwareId, acceptLegacyVersion);
            if (cert != nullptr)
            {
               LogCertificateAction(ISSUE_CERTIFICATE, m_bindUserId, m_nodeId, m_bindGuid, CERT_TYPE_AGENT, cert);

               BYTE *buffer = nullptr;
               int len = i2d_X509(cert, &buffer);
               if (len > 0)
               {
                  response.setField(VID_RCC, ERR_SUCCESS);
                  response.setField(VID_CERTIFICATE, buffer, len);
                  OPENSSL_free(buffer);
                  debugPrintf(4, _T("New certificate issued"));

                  shared_ptr<NetObj> node = FindObjectByGUID(m_bindGuid, OBJECT_NODE);
                  if (node != nullptr)
                  {
                     static_cast<Node&>(*node).setTunnelId(m_guid, GetCertificateSubjectString(cert));
                  }
               }
               else
               {
                  debugPrintf(4, _T("Cannot encode certificate"));
                  response.setField(VID_RCC, ERR_ENCRYPTION_ERROR);
               }
               X509_free(cert);
            }
            else
            {
               debugPrintf(4, _T("Cannot issue certificate"));
               response.setField(VID_RCC, ERR_ENCRYPTION_ERROR);
            }
            X509_REQ_free(certRequest);
         }
         else
         {
            debugPrintf(4, _T("Cannot decode certificate request data"));
            response.setField(VID_RCC, ERR_BAD_ARGUMENTS);
         }
      }
      else
      {
         debugPrintf(4, _T("Missing certificate request data"));
         response.setField(VID_RCC, ERR_BAD_ARGUMENTS);
      }
   }
   else
   {
      response.setField(VID_RCC, ERR_OUT_OF_STATE_REQUEST);
   }

   sendMessage(response);
}

/**
 * Incoming connection data
 */
struct ConnectionRequest
{
   SOCKET sock;
   InetAddress addr;
};

/**
 * Convert internal TLS version code to OpenSSL version code
 */
static long DecodeTLSVersion(int version)
{
   long protoVersion = 0;
   switch(version)
   {
      case 0:
         protoVersion = TLS1_VERSION;
         break;
      case 1:
         protoVersion = TLS1_1_VERSION;
         break;
      case 2:
         protoVersion = TLS1_2_VERSION;
         break;
      case 3:
         protoVersion = TLS1_3_VERSION;
         break;
   }
   return protoVersion;
}

/**
 * Report tunnel error
 */
static inline void ReportError(const TCHAR *debugPrefix, const InetAddress& origin, const TCHAR *format, ...)
{
   TCHAR text[4096];
   va_list args;
   va_start(args, format);
   _vsntprintf(text, 4096, format, args);
   va_end(args);

   nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): %s"), debugPrefix, text);
   PostTunnelSetupErrorEvent(origin, text);
}

/**
 * Setup tunnel
 */
static void SetupTunnel(ConnectionRequest *request)
{
   SSL_CTX *context = nullptr;
   SSL *ssl = nullptr;
   BackgroundSocketPollerHandle *sp = nullptr;
   shared_ptr<InboundAgentTunnel> tunnel;
   uint32_t nodeId = 0;
   int32_t zoneUIN = 0;
   TunnelAttachMethod attachMethod = TunnelAttachMethod::NONE;
   X509 *cert = nullptr;
   AgentCertificateInfo certInfo;
   int version;

   //Debugging variables
   TCHAR debugPrefix[128];
   request->addr.toString(debugPrefix);

   // Setup secure connection
   const SSL_METHOD *method = TLS_method();
   if (method == nullptr)
   {
      ReportError(debugPrefix, request->addr, _T("Cannot obtain TLS method"));
      goto failure;
   }

   context = SSL_CTX_new(method);
   if (context == nullptr)
   {
      ReportError(debugPrefix, request->addr, _T("Cannot create TLS context"));
      goto failure;
   }
#ifdef SSL_OP_NO_COMPRESSION
   SSL_CTX_set_options(context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_COMPRESSION);
#else
   SSL_CTX_set_options(context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3);
#endif

   version = ConfigReadInt(_T("AgentTunnels.TLS.MinVersion"), 2);
   if (!SSL_CTX_set_min_proto_version(context, static_cast<int>(DecodeTLSVersion(version))))
   {
      ReportError(debugPrefix, request->addr, _T("Cannot set minimal TLS version to 1.%d"), version);
      goto failure;
   }
   nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): minimal TLS version set to 1.%d"), debugPrefix, version);

   if (!SetupServerTlsContext(context))
   {
      ReportError(debugPrefix, request->addr, _T("Cannot configure TLS context"));
      goto failure;
   }

   ssl = SSL_new(context);
   if (ssl == nullptr)
   {
      ReportError(debugPrefix, request->addr, _T("Cannot configure TLS context"));
      goto failure;
   }

   SSL_set_accept_state(ssl);
   SSL_set_fd(ssl, (int)request->sock);

   {
      wchar_t logContext[160], errorText[512];
      nx_swprintf(logContext, 160, L"SetupTunnel(%s)", debugPrefix);
      if (PerformTLSHandshake(ssl, request->sock, REQUEST_TIMEOUT, DEBUG_TAG, 4, logContext, errorText, 512) != TLSHandshakeResult::SUCCESS)
      {
         PostTunnelSetupErrorEvent(request->addr, errorText);
         goto failure;
      }
   }

   cert = SSL_get_peer_certificate(ssl);
   if (cert != nullptr)
   {
      String dp = GetCertificateCRLDistributionPoint(cert);
      if (!dp.isEmpty())
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): certificate CRL DP: %s"), request->addr.toString().cstr(), dp.cstr());
         AddRemoteCRL(dp.getUTF8StdString().c_str(), true);
      }

#ifndef LIBRESSL_VERSION_NUMBER
      STACK_OF(X509) *chain = SSL_get0_verified_chain(ssl);
      if ((chain != nullptr) && (sk_X509_num(chain) > 1))
      {
         X509 *issuer = sk_X509_value(chain, 1);
         if (CheckCertificateRevocation(cert, issuer))
         {
            ReportError(debugPrefix, request->addr,  _T("Certificate is revoked"));
            X509_free(cert);
            goto failure;
         }
      }
#else
      nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): CRL check is not implemented for this OpenSSL version"), debugPrefix);
#endif

      certInfo.expirationTime = GetCertificateExpirationTime(cert);
      certInfo.issueTime = GetCertificateIssueTime(cert);
      certInfo.subject = GetCertificateSubjectString(cert);
      certInfo.issuer = GetCertificateIssuerString(cert);
      certInfo.templateId = GetCertificateTemplateId(cert);
      GetAgentCertificateIdentity(cert, &certInfo.identityHostname, &certInfo.identityHardwareId);

      EVP_PKEY *pkey = X509_get0_pubkey(cert);
      if (pkey != nullptr)
      {
         wchar_t fingerprint[SHA256_DIGEST_SIZE * 2 + 1];
         if (GetPublicKeyFingerprint(pkey, fingerprint))
            certInfo.publicKeyFingerprint = fingerprint;
      }

      TCHAR ou[256], cn[256];
      if (!GetCertificateCN(cert, cn, 256))
         cn[0] = 0;
      certInfo.commonName = cn;
      if ((cn[0] != 0) && GetCertificateOU(cert, ou, 256))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): certificate OU=%s CN=%s"), debugPrefix, ou, cn);
         uuid nodeGuid = uuid::parse(ou);
         uuid tunnelGuid = uuid::parse(cn);
         if (!nodeGuid.isNull() && !tunnelGuid.isNull())
         {
            shared_ptr<NetObj> node = FindObjectByGUID(nodeGuid, OBJECT_NODE);
            if (node != nullptr)
            {
               if (tunnelGuid.equals(static_cast<Node&>(*node).getTunnelId()))
               {
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): Tunnel attached to node %s [%u]"),
                        debugPrefix, node->getName(), node->getId());
                  nodeId = node->getId();
                  zoneUIN = node->getZoneUIN();
                  attachMethod = TunnelAttachMethod::ISSUED_CERTIFICATE;
               }
               else
               {
                  ReportError(debugPrefix, request->addr,  _T("Tunnel ID %s is not valid for node %s [%u]"),
                        tunnelGuid.toString().cstr(), node->getName(), node->getId());
               }
            }
            else
            {
               ReportError(debugPrefix, request->addr,  _T("Node with GUID %s not found"),
                     nodeGuid.toString().cstr());
            }
         }
         else
         {
            ReportError(debugPrefix, request->addr,  _T("Certificate OU or CN is not a valid GUID"));
         }
      }
      else
      {
         ReportError(debugPrefix, request->addr,  _T("Cannot get certificate OU and CN"));
      }

      // Attempt to lookup externally provisioned certificates
      if (attachMethod == TunnelAttachMethod::NONE)
      {
         s_certificateMappingsLock.lock();

         shared_ptr<Node> node = (cn[0] != 0) ? s_certificateMappings[MAP_CERTIFICATE_BY_CN].getShared(cn) : shared_ptr<Node>();
         if (node == nullptr)
            node = s_certificateMappings[MAP_CERTIFICATE_BY_SUBJECT].getShared(certInfo.subject);
         if ((node == nullptr) && !certInfo.templateId.isEmpty())
            node = s_certificateMappings[MAP_CERTIFICATE_BY_TEMPLATE_ID].getShared(certInfo.templateId);
         if ((node == nullptr) && !certInfo.publicKeyFingerprint.isEmpty())
            node = s_certificateMappings[MAP_CERTIFICATE_BY_PUBKEY].getShared(certInfo.publicKeyFingerprint);

         s_certificateMappingsLock.unlock();

         if (node != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): Tunnel attached to node %s [%u] using externally provisioned certificate"),
                  debugPrefix, node->getName(), node->getId());
            nodeId = node->getId();
            zoneUIN = node->getZoneUIN();
            attachMethod = TunnelAttachMethod::CERTIFICATE_MAPPING;
         }
      }

      X509_free(cert);
   }

   if ((nodeId == 0) && ConfigReadBoolean(L"AgentTunnels.BindByIPAddress", false))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"SetupTunnel(%s): Attempt to find node by IP address", debugPrefix);
      shared_ptr<Node> node = FindNodeByIP(0, request->addr);
      if (node != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"SetupTunnel(%s): Tunnel attached to node %s [%u] using IP address",
               debugPrefix, node->getName(), node->getId());
         nodeId = node->getId();
         zoneUIN = node->getZoneUIN();
         attachMethod = TunnelAttachMethod::IP_ADDRESS;
      }
   }

   // Not an error: agent does not have certificate until its tunnel is bound for the first time
   if ((nodeId == 0) && (cert == nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"SetupTunnel(%s): Agent certificate not provided", debugPrefix);
   }

   // Select socket poller
   s_pollerListLock.lock();
   for(int i = 0; i < s_pollers.size(); i++)
   {
      BackgroundSocketPollerHandle *p = s_pollers.get(i);
      if (static_cast<uint32_t>(InterlockedIncrement(&p->usageCount)) < s_maxTunnelsPerPoller)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): assigned to poller #%d"), debugPrefix, i);
         sp = p;
         break;
      }
      InterlockedDecrement(&p->usageCount);
   }
   if (sp == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("SetupTunnel(%s): assigned to poller #%d"), debugPrefix, s_pollers.size());
      sp = new BackgroundSocketPollerHandle();
      sp->usageCount = 1;
      s_pollers.add(sp);
   }
   s_pollerListLock.unlock();

   tunnel = InboundAgentTunnel::create(context, ssl, request->sock, request->addr, nodeId, zoneUIN, certInfo, attachMethod, sp);
   AddPendingTunnel(tunnel);
   tunnel->start();

   delete request;
   InterlockedDecrement(&s_activeSetupCalls);
   return;

failure:
   if (ssl != nullptr)
      SSL_free(ssl);
   if (context != nullptr)
      SSL_CTX_free(context);
   shutdown(request->sock, SHUT_RDWR);
   closesocket(request->sock);
   delete request;
   InterlockedDecrement(&s_activeSetupCalls);
}

/**
 * Tunnel listener lock
 */
static Mutex s_tunnelListenerLock;

/**
 * Client listener class
 */
class TunnelListener : public StreamSocketListener
{
protected:
   virtual ConnectionProcessingResult processConnection(SOCKET s, const InetAddress& peer) override;
   virtual bool isStopConditionReached() override;

public:
   TunnelListener(UINT16 port) : StreamSocketListener(port) { setName(_T("AgentTunnels")); }
};

/**
 * Listener stop condition
 */
bool TunnelListener::isStopConditionReached()
{
   return IsShutdownInProgress();
}

/**
 * Process incoming connection
 */
ConnectionProcessingResult TunnelListener::processConnection(SOCKET s, const InetAddress& peer)
{
   if (InterlockedIncrement(&s_activeSetupCalls) > 64)
   {
      InterlockedDecrement(&s_activeSetupCalls);
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Rejecting incoming connection because too many tunnel setup calls already running"));
      return CPR_COMPLETED;
   }

   ConnectionRequest *request = new ConnectionRequest();
   request->sock = s;
   request->addr = peer;
   ThreadPoolExecute(g_agentConnectionThreadPool, SetupTunnel, request);
   return CPR_BACKGROUND;
}

/**
 * Tunnel listener
 */
void TunnelListenerThread()
{
   ThreadSetName("TunnelListener");

   if (!IsServerCertificateLoaded())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Tunnel listener cannot start because server certificate is not loaded"));
      return;
   }

   s_maxTunnelsPerPoller = ConfigReadULong(_T("AgentTunnels.MaxTunnelsPerPoller"), s_maxTunnelsPerPoller);
   if (s_maxTunnelsPerPoller > SOCKET_POLLER_MAX_SOCKETS - 1)
      s_maxTunnelsPerPoller = SOCKET_POLLER_MAX_SOCKETS - 1;

   s_tunnelListenerLock.lock();
   uint16_t listenPort = static_cast<uint16_t>(ConfigReadULong(_T("AgentTunnels.ListenPort"), 4703));
   TunnelListener listener(listenPort);
   listener.setListenAddress(g_szListenAddress);
   if (!listener.initialize())
   {
      s_tunnelListenerLock.unlock();
      return;
   }

   WaitForServerStartupCompletion();

   listener.mainLoop();
   listener.shutdown();

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Tunnel listener thread terminated"));
   s_tunnelListenerLock.unlock();
}

/**
 * Close all active agent tunnels
 */
void CloseAgentTunnels()
{
   nxlog_debug_tag(DEBUG_TAG, 2, _T("Closing active agent tunnels..."));

   // Wait for listener thread
   s_tunnelListenerLock.lock();
   s_tunnelListenerLock.unlock();

   s_tunnelListLock.lock();
   auto it = s_boundTunnels.begin();
   while(it.hasNext())
   {
      it.next()->shutdown();
   }
   for(int i = 0; i < s_unboundTunnels.size(); i++)
      s_unboundTunnels.get(i)->shutdown();
   for(const shared_ptr<InboundAgentTunnel>& t : s_pendingTunnels)
      t->shutdown();
   s_tunnelListLock.unlock();

   bool wait = true;
   while(wait)
   {
      ThreadSleepMs(500);
      s_tunnelListLock.lock();
      if ((s_boundTunnels.size() == 0) && (s_unboundTunnels.size() == 0) && (s_pendingTunnels.size() == 0))
         wait = false;
      s_tunnelListLock.unlock();
   }

   s_pollerListLock.lock();
   s_pollers.clear();
   s_pollerListLock.unlock();

   nxlog_debug_tag(DEBUG_TAG, 2, _T("All agent tunnels unregistered"));
}

/**
 * Check if node matches tunnel by agent ID and hardware ID
 */
static bool MatchTunnelToNodeStage1(NetObj *object, AgentTunnel *tunnel)
{
   Node *node = static_cast<Node*>(object);
   return !node->getAgentId().isNull() && node->getAgentId().equals(tunnel->getAgentId()) && node->getHardwareId().equals(tunnel->getHardwareId());
}

/**
 * Check if node matches tunnel by hardware ID only
 */
static bool MatchTunnelToNodeStage2(NetObj *object, AgentTunnel *tunnel)
{
   return static_cast<Node*>(object)->getHardwareId().equals(tunnel->getHardwareId());
}

/**
 * Find matching node for tunnel using name or address
 */
static bool MatchTunnelToNodeStage3(NetObj *object, AgentTunnel *tunnel)
{
   Node *node = static_cast<Node*>(object);

   if (!node->getTunnelId().isNull())
      return false;

   if (IsZoningEnabled() && (tunnel->getZoneUIN() != node->getZoneUIN()))
      return false;  // Wrong zone

   if (node->getIpAddress().equals(tunnel->getAddress()) ||
       !_tcsicmp(tunnel->getHostname(), node->getPrimaryHostName()) ||
       !_tcsicmp(tunnel->getHostname(), node->getName()) ||
       !_tcsicmp(tunnel->getSystemName(), node->getPrimaryHostName()) ||
       !_tcsicmp(tunnel->getSystemName(), node->getName()))
   {
      if (node->isNativeAgent())
      {
         // Additional checks if agent already reachable on that node
         shared_ptr<AgentConnectionEx> conn = node->getAgentConnection();
         if (conn != nullptr)
         {
            TCHAR agentVersion[MAX_RESULT_LENGTH] = _T(""), hostName[MAX_RESULT_LENGTH] = _T(""), fqdn[MAX_RESULT_LENGTH] = _T("");
            conn->getParameter(_T("Agent.Version"), agentVersion, MAX_RESULT_LENGTH);
            conn->getParameter(_T("System.Hostname"), hostName, MAX_RESULT_LENGTH);
            conn->getParameter(_T("System.FQDN"), fqdn, MAX_RESULT_LENGTH);

            if (_tcscmp(agentVersion, tunnel->getAgentVersion()))
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Agent version mismatch (%s != %s) for node %s [%d] and unbound tunnel from %s (%s)"),
                        agentVersion, tunnel->getAgentVersion(), node->getName(), node->getId(),
                        tunnel->getDisplayName(), (const TCHAR *)tunnel->getAddress().toString());
               return false;
            }
            if (_tcscmp(hostName, tunnel->getSystemName()))
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("System name mismatch (%s != %s) for node %s [%d] and unbound tunnel from %s (%s)"),
                        hostName, tunnel->getSystemName(), node->getName(), node->getId(),
                        tunnel->getDisplayName(), (const TCHAR *)tunnel->getAddress().toString());
               return false;
            }
            if (_tcscmp(fqdn, tunnel->getHostname()))
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Host name mismatch (%s != %s) for node %s [%d] and unbound tunnel from %s (%s)"),
                        fqdn, tunnel->getHostname(), node->getName(), node->getId(),
                        tunnel->getDisplayName(), (const TCHAR *)tunnel->getAddress().toString());
               return false;
            }
         }
      }

      nxlog_debug_tag(DEBUG_TAG, 4, _T("Found matching node %s [%d] for unbound tunnel from %s (%s)"),
               node->getName(), node->getId(), tunnel->getDisplayName(), tunnel->getAddress().toString().cstr());
      return true;   // Match by IP address or name
   }

   return false;
}

/**
 * Select single node from candidates found by agent ID and/or hardware ID. Returns nullptr and sets conflict
 * flag if there are several candidates or the only candidate already has an agent-initiated tunnel.
 * Server-initiated tunnel does not block matching because agent-initiated tunnel replaces it on registration.
 */
static shared_ptr<Node> SelectMatchingNode(const SharedObjectArray<NetObj>& candidates, AgentTunnel *tunnel, const wchar_t *criteria, bool *conflict)
{
   if (candidates.size() > 1)
   {
      StringBuffer nodeList;
      for(int i = 0; i < candidates.size(); i++)
      {
         NetObj *node = candidates.get(i);
         if (i > 0)
            nodeList.append(L", ");
         nodeList.append(node->getName());
         nodeList.append(L" [");
         nodeList.append(node->getId());
         nodeList.append(L"]");
      }
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
               L"Unbound tunnel %u from %s (%s) with agent ID %s was not bound automatically: %d nodes match by %s (%s)",
               tunnel->getId(), tunnel->getDisplayName(), tunnel->getAddress().toString().cstr(), tunnel->getAgentId().toString().cstr(),
               candidates.size(), criteria, nodeList.cstr());
      *conflict = true;
      return shared_ptr<Node>();
   }

   shared_ptr<Node> node = static_pointer_cast<Node>(candidates.getShared(0));
   shared_ptr<AgentTunnel> activeTunnel = GetTunnelForNode(node->getId());
   if ((activeTunnel != nullptr) && activeTunnel->isInbound())
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
               L"Unbound tunnel %u from %s (%s) with agent ID %s was not bound automatically: matching node %s [%u] (by %s) already has active tunnel %u from %s",
               tunnel->getId(), tunnel->getDisplayName(), tunnel->getAddress().toString().cstr(), tunnel->getAgentId().toString().cstr(),
               node->getName(), node->getId(), criteria, activeTunnel->getId(), activeTunnel->getAddress().toString().cstr());
      *conflict = true;
      return shared_ptr<Node>();
   }

   nxlog_debug_tag(DEBUG_TAG, 4, L"Found matching node %s [%u] for unbound tunnel from %s (%s) using %s",
            node->getName(), node->getId(), tunnel->getDisplayName(), tunnel->getAddress().toString().cstr(), criteria);
   return node;
}

/**
 * Find matching node for tunnel. Returns nullptr if there is no unique match. Conflict flag is set when
 * matching by agent ID and/or hardware ID found candidates but none of them could be selected.
 */
static shared_ptr<Node> FindMatchingNode(AgentTunnel *tunnel, bool *conflict)
{
   *conflict = false;

   unique_ptr<SharedObjectArray<NetObj>> candidates = g_idxNodeById.findAll(MatchTunnelToNodeStage1, tunnel);
   if (!candidates->isEmpty())
      return SelectMatchingNode(*candidates, tunnel, L"agent ID and hardware ID", conflict);

   if (!tunnel->getHardwareId().isNull())
   {
      candidates = g_idxNodeById.findAll(MatchTunnelToNodeStage2, tunnel);
      if (!candidates->isEmpty())
         return SelectMatchingNode(*candidates, tunnel, L"hardware ID", conflict);
   }

   return static_pointer_cast<Node>(g_idxNodeById.find(MatchTunnelToNodeStage3, tunnel));
}

/**
 * Finish automatic node creation
 */
static void FinishNodeCreation(const shared_ptr<Node>& node)
{
   int retryCount = 36;
   while(node->getTunnelId().isNull() && (retryCount-- > 0))
      ThreadSleep(5);

   if (!node->getTunnelId().isNull())
   {
      node->setMgmtStatus(true);
      node->forceConfigurationPoll();
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Node creation completed (%s [%d])"), node->getName(), node->getId());
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Tunnel was not re-established after binding for new node %s [%d]"), node->getName(), node->getId());
   }
}

/**
 * Timeout action for unbound tunnels
 */
enum TimeoutAction
{
   RESET = 0,
   GENERATE_EVENT = 1,
   BIND_NODE = 2,
   BIND_OR_CREATE_NODE = 3
};

/**
 * Scheduled task for automatic binding of unbound tunnels
 */
void ProcessUnboundTunnels(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   int timeout = ConfigReadInt(_T("AgentTunnels.UnboundTunnelTimeout"), 3600);
   if (timeout < 0)
      return;  // Auto bind disabled

   SharedObjectArray<InboundAgentTunnel> processingList(16, 16);

   s_tunnelListLock.lock();
   time_t now = time(nullptr);
   for(int i = 0; i < s_unboundTunnels.size(); i++)
   {
      shared_ptr<InboundAgentTunnel> t = s_unboundTunnels.getShared(i);
      nxlog_debug_tag(DEBUG_TAG, 9, _T("Checking tunnel from %s (%s): state=%d, startTime=%ld"),
               t->getDisplayName(), (const TCHAR *)t->getAddress().toString(), t->getState(), (long)t->getStartTime());
      if ((t->getState() == AGENT_TUNNEL_UNBOUND) && !t->isResetPending() && (t->getStartTime() + timeout <= now))
      {
         processingList.add(t);
      }
   }
   s_tunnelListLock.unlock();
   nxlog_debug_tag(DEBUG_TAG, 8, _T("%d unbound tunnels with expired idle timeout"), processingList.size());

   TimeoutAction action = static_cast<TimeoutAction>(ConfigReadInt(_T("AgentTunnels.UnboundTunnelTimeoutAction"), RESET));
   for(int i = 0; i < processingList.size(); i++)
   {
      InboundAgentTunnel *t = processingList.get(i);
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Processing timeout for unbound tunnel from %s (%s) - action=%d"),
               t->getDisplayName(), t->getAddress().toString().cstr(), action);
      switch(action)
      {
         case RESET:
            t->shutdown();
            break;
         case GENERATE_EVENT:
            EventBuilder(EVENT_UNBOUND_TUNNEL, GetServerEventSourceId())
               .param(_T("tunnelId"), t->getId())
               .param(_T("ipAddress"), t->getAddress())
               .param(_T("systemName"), t->getSystemName())
               .param(_T("hostName"), t->getHostname())
               .param(_T("platformName"), t->getPlatformName())
               .param(_T("systemInfo"), t->getSystemInfo())
               .param(_T("agentVersion"), t->getAgentVersion())
               .param(_T("agentId"), t->getAgentId())
               .param(_T("idleTimeout"), timeout)
               .post();

            t->resetStartTime();
            break;
         case BIND_NODE:
         case BIND_OR_CREATE_NODE:
            if (t->getMismatch() == AgentTunnelMismatch::IDENTITY)
            {
               nxlog_debug_tag(DEBUG_TAG, 4, L"Tunnel %u from %s (%s) failed agent identity validation and can only be bound manually",
                        t->getId(), t->getDisplayName(), t->getAddress().toString().cstr());
               t->resetStartTime();
               break;
            }
            if (t->getMismatch() == AgentTunnelMismatch::ADDRESS)
            {
               // Agent reconnects and new connection is checked against current primary IP address of the node
               nxlog_debug_tag(DEBUG_TAG, 4, L"Tunnel %u from %s (%s) failed source address validation, resetting tunnel",
                        t->getId(), t->getDisplayName(), t->getAddress().toString().cstr());
               t->shutdown();
               break;
            }
            bool conflict;
            shared_ptr<Node> node = FindMatchingNode(t, &conflict);
            if (conflict)
            {
               t->resetStartTime();
               break;
            }
            if ((node != nullptr) && IsTunnelAddressMismatch(*node, t->getAddress()))
            {
               nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
                        L"Unbound tunnel %u from %s (%s) was not bound automatically: source address does not match primary IP address %s of matching node %s [%u]",
                        t->getId(), t->getDisplayName(), t->getAddress().toString().cstr(), node->getIpAddress().toString().cstr(), node->getName(), node->getId());
               t->resetStartTime();
               break;
            }
            if (node != nullptr)
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Binding tunnel %u from %s (%s) to existing node %s [%d]"),
                        t->getId(), t->getDisplayName(), (const TCHAR *)t->getAddress().toString(), node->getName(), node->getId());
               uint32_t rcc = BindAgentTunnel(t->getId(), node->getId(), 0);
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Bind tunnel %u to existing node %s [%d]: RCC = %u"),
                        t->getId(), node->getName(), node->getId(), rcc);
               if (rcc != RCC_SUCCESS)
                  t->shutdown();
            }
            else if (action == BIND_OR_CREATE_NODE)
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Creating new node for tunnel %u from %s (%s)"),
                        t->getId(), t->getDisplayName(), (const TCHAR *)t->getAddress().toString());

               NewNodeData nd(InetAddress::NONE);  // use 0.0.0.0 to avoid direct communications by default
               _tcslcpy(nd.name, t->getSystemName(), MAX_OBJECT_NAME);
               nd.zoneUIN = t->getZoneUIN();
               nd.creationFlags = NXC_NCF_CREATE_UNMANAGED;
               nd.origin = NODE_ORIGIN_TUNNEL_AUTOBIND;
               nd.agentId = t->getAgentId();
               node = PollNewNode(&nd);
               if (node != nullptr)
               {
                  TCHAR containerName[MAX_OBJECT_NAME];
                  ConfigReadStr(_T("AgentTunnels.NewNodesContainer"), containerName, MAX_OBJECT_NAME, _T("New Tunnel Nodes"));
                  shared_ptr<NetObj> container = FindObjectByName(containerName, OBJECT_CONTAINER);
                  if ((container == nullptr) || !NetObj::linkObjects(container, node))
                     NetObj::linkObjects(g_infrastructureServiceRoot, node);

                  uint32_t rcc = BindAgentTunnel(t->getId(), node->getId(), 0);
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("Bind tunnel %u to new node %s [%d]: RCC = %u"),
                           t->getId(), node->getName(), node->getId(), rcc);
                  if (rcc == RCC_SUCCESS)
                  {
                     ThreadPoolScheduleRelative(g_mainThreadPool, 60000, FinishNodeCreation, node);
                  }
                  else
                  {
                     t->shutdown();
                     node->deleteObject();
                  }
               }
               else
               {
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot create new node for tunnel %u"), t->getId());
                  t->shutdown();
               }
            }
            break;
      }
   }
}

/**
 * Scheduled task for automatic renewal of agent certificates
 */
/**
 * Check if tunnel is an inbound tunnel authenticated with server-issued certificate
 */
static inline bool HasServerIssuedCertificate(const AgentTunnel& tunnel)
{
   return tunnel.isInbound() && !tunnel.isExtProvCertificate() && (tunnel.getCertificateExpirationTime() > 0);
}

/**
 * Select bound tunnels with server-issued certificates matching given filter
 */
static SharedObjectArray<InboundAgentTunnel> *SelectTunnelsForCertificateRenewal(const std::function<bool (const AgentTunnel&)>& filter)
{
   auto tunnels = new SharedObjectArray<InboundAgentTunnel>(16, 16);
   s_tunnelListLock.lock();
   auto it = s_boundTunnels.begin();
   while(it.hasNext())
   {
      shared_ptr<AgentTunnel> t = it.next();
      if (HasServerIssuedCertificate(*t) && filter(*t))
         tunnels->add(static_pointer_cast<InboundAgentTunnel>(t));
   }
   s_tunnelListLock.unlock();
   return tunnels;
}

/**
 * Renew certificates for tunnels in given list. List is destroyed after processing.
 */
static void RenewTunnelCertificates(SharedObjectArray<InboundAgentTunnel> *tunnels)
{
   for(int i = 0; i < tunnels->size(); i++)
   {
      InboundAgentTunnel *t = tunnels->get(i);
      nxlog_debug_tag(DEBUG_TAG, 4, L"Renewing certificate for tunnel from %s (%s)", t->getDisplayName(), t->getAddress().toString().cstr());
      RenewTunnelCertificate(t);
   }
   delete tunnels;
}

/**
 * Scheduled task for agent certificate renewal
 */
void RenewAgentCertificates(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   time_t now = time(nullptr);
   int32_t reissueInterval = ConfigReadInt(L"AgentTunnels.Certificates.ReissueInterval", 30) * 86400;
   SharedObjectArray<InboundAgentTunnel> *tunnels = SelectTunnelsForCertificateRenewal(
      [now, reissueInterval] (const AgentTunnel& t) -> bool
      {
         return (t.getCertificateExpirationTime() - now <= 2592000) || (now - t.getCertificateIssueTime() >= reissueInterval); // 30 days
      });

   if (tunnels->isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"No tunnel requires certificate renewal");
      delete tunnels;
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 4, L"%d tunnels selected for certificate renewal", tunnels->size());
   RenewTunnelCertificates(tunnels);
}

/**
 * Reissue certificate for agent tunnel bound to given node. Returns when certificate issuing process is completed.
 */
uint32_t NXCORE_EXPORTABLE ReissueAgentCertificate(uint32_t nodeId)
{
   shared_ptr<AgentTunnel> tunnel = GetTunnelForNode(nodeId);
   if (tunnel == nullptr)
      return RCC_NO_CONNECTION_TO_AGENT;
   if (!HasServerIssuedCertificate(*tunnel))
      return RCC_INCOMPATIBLE_OPERATION;
   nxlog_debug_tag(DEBUG_TAG, 4, L"Reissuing certificate for tunnel from %s (%s) on request", tunnel->getDisplayName(), tunnel->getAddress().toString().cstr());
   return RenewTunnelCertificate(static_cast<InboundAgentTunnel*>(tunnel.get()));
}

/**
 * Reissue certificates for all bound agent tunnels with server-issued certificates. Certificates are reissued
 * in background. Returns number of tunnels selected for certificate reissue.
 */
int NXCORE_EXPORTABLE ReissueAgentCertificates()
{
   SharedObjectArray<InboundAgentTunnel> *tunnels = SelectTunnelsForCertificateRenewal([] (const AgentTunnel& t) -> bool { return true; });
   int count = tunnels->size();
   if (count > 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"%d tunnels selected for certificate reissue", count);
      ThreadPoolExecute(g_mainThreadPool, RenewTunnelCertificates, tunnels);
   }
   else
   {
      delete tunnels;
   }
   return count;
}

/**
 * Get number of bound agent tunnels matching given filter
 */
int NXCORE_EXPORTABLE GetTunnelCount(TunnelCapabilityFilter filter, bool boundTunnels)
{
   int count = 0;

   if (filter == TunnelCapabilityFilter::ANY)
   {
      s_tunnelListLock.lock();
      count = boundTunnels ? s_boundTunnels.size() : s_unboundTunnels.size();
      s_tunnelListLock.unlock();
   }
   else
   {
      auto matchFilter = [filter] (const AgentTunnel& t) -> bool
      {
         return (filter == TunnelCapabilityFilter::AGENT_PROXY && t.isAgentProxy()) ||
                (filter == TunnelCapabilityFilter::SNMP_PROXY && t.isSnmpProxy()) ||
                (filter == TunnelCapabilityFilter::SNMP_TRAP_PROXY && t.isSnmpTrapProxy()) ||
                (filter == TunnelCapabilityFilter::SYSLOG_PROXY && t.isSyslogProxy()) ||
                (filter == TunnelCapabilityFilter::USER_AGENT && t.isUserAgentInstalled());
      };

      s_tunnelListLock.lock();
      if (boundTunnels)
      {
         auto it = s_boundTunnels.begin();
         while (it.hasNext())
         {
            if (matchFilter(*it.next()))
               count++;
         }
      }
      else
      {
         for (int i = 0; i < s_unboundTunnels.size(); i++)
         {
            if (matchFilter(*s_unboundTunnels.get(i)))
               count++;
         }
      }
      s_tunnelListLock.unlock();
   }

   return count;
}

/**
 * Update agent certificate mapping index for externally provisioned certificates
 */
void UpdateAgentCertificateMappingIndex(const shared_ptr<Node>& node, CertificateMappingMethod oldMethod, const TCHAR *oldValue, CertificateMappingMethod newMethod, const TCHAR *newValue)
{
   s_certificateMappingsLock.lock();
   if ((oldValue != nullptr) && IsValidCertificateMappingMethod(oldMethod))
      s_certificateMappings[oldMethod].remove(oldValue);
   if ((newValue != nullptr) && IsValidCertificateMappingMethod(newMethod))
      s_certificateMappings[newMethod].set(newValue, node);
   s_certificateMappingsLock.unlock();
}
