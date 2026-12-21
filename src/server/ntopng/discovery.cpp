/*
** NetXMS ntopng traffic connector module
** Copyright (C) 2026 Victor Kirhenshtein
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
** File: discovery.cpp
**/

#include "ntopng.h"

/**
 * Test connection to ntopng instance and fill backend information
 */
TrafficConnectorStatus NtopngTestConnection(json_t *credentials, TrafficBackendInfo *info)
{
   TrafficConnectorStatus status;
   json_t *response = NtopngApiGet(credentials, "/lua/rest/v2/get/ntopng/about.lua", &status);
   if (response == nullptr)
      return status;

   json_t *about = json_object_get(response, "rsp");
   strlcpy(info->product, json_object_get_string_utf8(about, "product", "ntopng"), sizeof(info->product));
   strlcpy(info->version, json_object_get_string_utf8(about, "version", ""), sizeof(info->version));
   strlcpy(info->edition, json_object_get_string_utf8(about, "release", ""), sizeof(info->edition));
   json_decref(response);
   return TrafficConnectorStatus::SUCCESS;
}

/**
 * ntopng REST return code for refused access
 */
#define NTOPNG_RC_NOT_GRANTED (-3)

/**
 * Check if endpoint exists and accepts the token. An error answer (for example to a
 * request without arguments) proves that as long as it is not an access refusal.
 * Returns false when the instance did not answer, so availability is unknown.
 */
static bool ProbeEndpoint(json_t *credentials, const char *path, json_t *body, bool *available)
{
   int32_t rc;
   NtopngProbeResult result = NtopngApiProbe(credentials, path, body, &rc);
   if (result == NtopngProbeResult::NO_ANSWER)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"ProbeEndpoint(%hs): no answer, capability set cannot be determined", path);
      return false;
   }
   *available = (result == NtopngProbeResult::ENVELOPE) && (rc != NTOPNG_RC_NOT_GRANTED);
   return true;
}

/**
 * Point level capabilities and endpoints serving them. Availability depends on the
 * ntopng version, not the edition (interface/top/hosts.lua appeared in 6.0,
 * interface/l7/data.lua in 6.4). Without "ifid" these endpoints answer with an
 * "invalid interface" error and do no work, so probing them is cheap.
 */
static const struct
{
   uint64_t capability;
   const char *path;
} s_pointCapabilityProbes[] =
{
   { TRAFFIC_CAPABILITY_POINT_L7, "/lua/rest/v2/get/interface/l7/data.lua" },
   { TRAFFIC_CAPABILITY_POINT_TOP_TALKERS, "/lua/rest/v2/get/interface/top/hosts.lua" },
   { TRAFFIC_CAPABILITY_POINT_DSCP, "/lua/rest/v2/get/interface/dscp/stats.lua" }
};

/**
 * Get capability set of ntopng instance. A probe without answer fails the whole call: reporting
 * the endpoint as missing would drop a capability the instance has.
 */
TrafficConnectorStatus NtopngGetCapabilities(json_t *credentials, uint64_t *capabilities)
{
   // Host level data comes from host/data.lua and the built-in "client"/"server" criteria of
   // flow/aggregated_live_flows.lua, available in every edition of all supported releases.
   // ntopng maintains an authoritative live active-host table (idle age-out, not a top-N
   // approximation), hence HOST_SET_AUTHORITATIVE.
   uint64_t result = TRAFFIC_CAPABILITY_HOST_L7 | TRAFFIC_CAPABILITY_HOST_PEERS | TRAFFIC_CAPABILITY_HOST_SET_AUTHORITATIVE;

   bool available;
   for (size_t i = 0; i < sizeof(s_pointCapabilityProbes) / sizeof(s_pointCapabilityProbes[0]); i++)
   {
      if (!ProbeEndpoint(credentials, s_pointCapabilityProbes[i].path, nullptr, &available))
         return TrafficConnectorStatus::API_ERROR;
      if (available)
         result |= s_pointCapabilityProbes[i].capability;
   }

   // set/host/alias.lua checks administrator rights before the arguments, so an empty request
   // changes nothing: an admin token gets "invalid arguments", any other token an access refusal
   json_t *body = json_object();
   bool answered = ProbeEndpoint(credentials, "/lua/rest/v2/set/host/alias.lua", body, &available);
   json_decref(body);
   if (!answered)
      return TrafficConnectorStatus::API_ERROR;
   if (available)
      result |= TRAFFIC_CAPABILITY_SYNC_HOST_ALIASES;

   // Without arguments timeseries/ts.lua answers "invalid arguments" without querying the timeseries store.
   // The endpoint is present whatever timeseries driver is configured; with timeseries disabled in ntopng
   // queries return no series and history is reported as not available.
   if (!ProbeEndpoint(credentials, "/lua/rest/v2/get/timeseries/ts.lua", nullptr, &available))
      return TrafficConnectorStatus::API_ERROR;
   if (available)
      result |= TRAFFIC_CAPABILITY_HISTORICAL_TIMESERIES;

   // flow/active_list.lua without "ifid" serves the default interface; one flow keeps the probe cheap
   if (!ProbeEndpoint(credentials, "/lua/rest/v2/get/flow/active_list.lua?start=0&length=1", nullptr, &available))
      return TrafficConnectorStatus::API_ERROR;
   if (available)
      result |= TRAFFIC_CAPABILITY_POINT_CONVERSATIONS;

   nxlog_debug_tag(DEBUG_TAG, 6, L"NtopngGetCapabilities: capability set 0x%08X", static_cast<uint32_t>(result));
   *capabilities = result;
   return TrafficConnectorStatus::SUCCESS;
}

/**
 * Get local networks configured for given ntopng interface
 */
static StringList *GetLocalNetworks(json_t *credentials, int32_t ifid)
{
   char path[256];
   snprintf(path, sizeof(path), "/lua/rest/v2/get/network/networks.lua?ifid=%d", ifid);
   json_t *response = NtopngApiGet(credentials, path);
   if (response == nullptr)
      return nullptr;

   StringList *networks = nullptr;
   json_t *list = json_object_get(response, "rsp");
   if (json_is_array(list) && (json_array_size(list) > 0))
   {
      networks = new StringList();
      size_t i;
      json_t *network;
      json_array_foreach(list, i, network)
      {
         const char *id = json_object_get_string_utf8(network, "id", nullptr);
         if (id != nullptr)
            networks->addUTF8String(id);
      }
   }
   json_decref(response);
   return networks;
}

/**
 * Discover observation points (ntopng interfaces)
 */
TrafficConnectorStatus NtopngDiscoverPoints(json_t *credentials, ObservationPointDescriptor **points)
{
   *points = nullptr;

   TrafficConnectorStatus status;
   json_t *response = NtopngApiGet(credentials, "/lua/rest/v2/get/ntopng/interfaces.lua", &status);
   if (response == nullptr)
      return status;

   json_t *interfaces = json_object_get(response, "rsp");
   if (!json_is_array(interfaces))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"NtopngDiscoverPoints: response does not contain interface list");
      json_decref(response);
      return TrafficConnectorStatus::API_ERROR;
   }

   ObservationPointDescriptor *head = nullptr, *tail = nullptr;
   size_t i;
   json_t *iface;
   json_array_foreach(interfaces, i, iface)
   {
      // Interface ID is numeric on 6.7 but some ntopng endpoints emit numeric IDs as strings
      json_t *ifid = json_object_get(iface, "ifid");
      if (!json_is_integer(ifid) && !json_is_string(ifid))
         continue;
      int32_t id = static_cast<int32_t>(json_integer_value_ex(ifid, 0));

      auto d = new ObservationPointDescriptor();
      snprintf(d->externalId, sizeof(d->externalId), "%d", id);

      const char *name = json_object_get_string_utf8(iface, "name", nullptr);
      if (name == nullptr)
         name = json_object_get_string_utf8(iface, "ifname", d->externalId);
      strlcpy(d->name, name, sizeof(d->name));

      if (json_object_get_boolean(iface, "is_pcap_interface", false))
         strcpy(d->type, "pcap");
      else if (json_object_get_boolean(iface, "is_zmq_interface", false))
         strcpy(d->type, "zmq");
      else if (json_object_get_boolean(iface, "is_packet_interface", false))
         strcpy(d->type, "packet");
      else
         strcpy(d->type, "other");

      // Packet capture sees every frame; for flow-fed interfaces (ZMQ/other) the
      // effective sampling rate depends on the exporter and is not reported by ntopng
      d->samplingRate = (!strcmp(d->type, "packet") || !strcmp(d->type, "pcap")) ? 1 : 0;

      // ntopng reports only currently existing interfaces - all discovered points are active
      d->state = OBSERVATION_POINT_STATE_ACTIVE;
      strcpy(d->providerState, "active");

      d->localNetworks = GetLocalNetworks(credentials, id);

      if (tail != nullptr)
         tail->next = d;
      else
         head = d;
      tail = d;

      nxlog_debug_tag(DEBUG_TAG, 6, L"NtopngDiscoverPoints: discovered interface %hs (%hs, type %hs)", d->externalId, d->name, d->type);
   }

   // Entries present but none usable means a changed response format, not an empty inventory -
   // reporting it as success would let the removal policy drop every existing point
   bool unusable = (head == nullptr) && (json_array_size(interfaces) > 0);
   json_decref(response);
   if (unusable)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"NtopngDiscoverPoints: interface list contains no usable entries");
      return TrafficConnectorStatus::API_ERROR;
   }

   *points = head;
   return TrafficConnectorStatus::SUCCESS;
}
