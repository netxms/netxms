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
** File: nxcore_agent_tunnel.h
**
**/

#ifndef _nxcore_agent_tunnel_h_
#define _nxcore_agent_tunnel_h_

#include <agent_tunnel.h>

#define UNBOUND_TUNNEL_PROCESSOR_TASK_ID _T("AgentTunnels.ProcessUnbound")
#define RENEW_AGENT_CERTIFICATES_TASK_ID _T("AgentTunnels.RenewCertificates")

/**
 * Inbound (agent to server) tunnel with bind/unbind workflow and certificate issuance.
 * Session core is implemented by AgentTunnel base class in libnxsrv.
 */
/**
 * Agent certificate information collected during tunnel setup
 */
struct AgentCertificateInfo
{
   StringBuffer subject;
   StringBuffer issuer;
   StringBuffer commonName;
   StringBuffer templateId;
   StringBuffer publicKeyFingerprint;
   StringBuffer identityHostname;
   GenericId<HARDWARE_ID_LENGTH> identityHardwareId;
   time_t expirationTime;
   time_t issueTime;

   AgentCertificateInfo() : expirationTime(0), issueTime(0) { }
};

/**
 * Method used to attach inbound tunnel to node during setup
 */
enum class TunnelAttachMethod
{
   NONE,
   ISSUED_CERTIFICATE,   // Certificate issued by server for the node
   CERTIFICATE_MAPPING,  // Externally provisioned certificate mapped to the node
   IP_ADDRESS            // Source address of the tunnel (AgentTunnels.BindByIPAddress)
};

class InboundAgentTunnel : public AgentTunnel
{
protected:
   uint32_t m_bindRequestId;
   uuid m_bindGuid;
   uint32_t m_bindUserId;
   bool m_resetPending;
   bool m_identityMismatch;   // Identity attributes in certificate do not match agent data
   TunnelAttachMethod m_attachMethod;
   bool m_addressMismatch;    // Source address does not match primary IP address of node found by certificate
   shared_ptr<AgentTunnel> m_replacedTunnel; // Tunnel that was replaced by this tunnel

   void processCertificateRequest(NXCPMessage *request);

   uint32_t initiateCertificateRequest(const uuid& nodeGuid, uint32_t userId);
   uint32_t bindWithCertificateMapping(Node& node, uint32_t userId, CertificateMappingMethod mappingMethod);
   void checkCertificateIdentity();
   void checkSourceAddress();
   void updateAttachedNode();

   virtual bool processCustomMessage(NXCPMessage *msg) override;
   virtual void onSetupDataReceived() override;
   virtual void onSetupComplete() override;
   virtual void onTunnelClose() override;

public:
   static shared_ptr<InboundAgentTunnel> create(SSL_CTX *context, SSL *ssl, SOCKET sock, const InetAddress& addr, uint32_t nodeId,
            int32_t zoneUIN, const AgentCertificateInfo& certificate, TunnelAttachMethod attachMethod, BackgroundSocketPollerHandle *socketPoller);

   InboundAgentTunnel(SSL_CTX *context, SSL *ssl, SOCKET sock, const InetAddress& addr, uint32_t nodeId, int32_t zoneUIN,
            const AgentCertificateInfo& certificate, TunnelAttachMethod attachMethod, BackgroundSocketPollerHandle *socketPoller);

   shared_ptr<InboundAgentTunnel> self() { return static_pointer_cast<InboundAgentTunnel>(m_self.lock()); }

   virtual bool isInbound() const override { return true; }

   uint32_t bind(uint32_t nodeId, uint32_t userId, CertificateMappingMethod mappingMethod);
   uint32_t renewCertificate();
   void setReplacedTunnel(const shared_ptr<AgentTunnel>& tunnel) { m_replacedTunnel = tunnel; }

   bool isResetPending() const { return m_resetPending; }
   bool isIdentityMismatch() const { return m_identityMismatch; }
   bool isAddressMismatch() const { return m_addressMismatch; }
};

/**
 * Get list of agent tunnels (bound and unbound)
 */
void NXCORE_EXPORTABLE GetAgentTunnels(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetAgentTunnelsAsJson();

/**
 * Bind unbound agent tunnel to node
 */
uint32_t NXCORE_EXPORTABLE BindAgentTunnel(uint32_t tunnelId, uint32_t nodeId, uint32_t userId, CertificateMappingMethod mappingMethod = MAP_CERTIFICATE_BY_SUBJECT);

/**
 * Unbind agent tunnel from node
 */
uint32_t NXCORE_EXPORTABLE UnbindAgentTunnel(uint32_t nodeId, uint32_t userId);

/**
 * Reissue certificate for agent tunnel bound to given node
 */
uint32_t NXCORE_EXPORTABLE ReissueAgentCertificate(uint32_t nodeId);

/**
 * Reissue certificates for all agent tunnels with server-issued certificates (in background)
 */
int NXCORE_EXPORTABLE ReissueAgentCertificates();

/**
 * Get tunnel for node
 */
shared_ptr<AgentTunnel> NXCORE_EXPORTABLE GetTunnelForNode(uint32_t nodeId);

/**
 * Register outbound tunnel established by node. Returns effective tunnel for the node - either
 * given tunnel or already registered one (in that case given tunnel is shut down).
 */
shared_ptr<AgentTunnel> RegisterOutboundTunnel(const shared_ptr<OutboundAgentTunnel>& tunnel);

/**
 * Unregister outbound tunnel (used as tunnel close callback)
 */
void UnregisterOutboundTunnel(OutboundAgentTunnel *tunnel);

/**
 * Setup TLS context for outbound agent tunnel (presents server certificate to agent if available)
 */
bool SetupAgentTunnelTlsContext(SSL_CTX *context);

/**
 * Tunnel capability filter
 */
enum class TunnelCapabilityFilter
{
   ANY = 0,
   AGENT_PROXY = 1,
   SNMP_PROXY = 2,
   SNMP_TRAP_PROXY = 3,
   SYSLOG_PROXY = 4,
   USER_AGENT = 5
};

/**
 * Get tunnel type by type
 */
int NXCORE_EXPORTABLE GetTunnelCount(TunnelCapabilityFilter filter, bool boundTunnels);

/**
 * Update agent certificate mapping index for externally provisioned certificates
 */
void UpdateAgentCertificateMappingIndex(const shared_ptr<Node>& node, CertificateMappingMethod oldMethod, const TCHAR *oldValue, CertificateMappingMethod newMethod, const TCHAR *newValue);

#endif
