/*
** NetXMS multiplatform core agent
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
** File: bacnet.cpp
**
**/

#include "nxagentd.h"
#include <nxbacnet.h>

#define DEBUG_TAG _T("bacnet")

/**
 * Request timeout and number of retries for proxied requests. Server waits 4 seconds for agent response by default,
 * so request with all retries should complete within that time.
 */
#define PROXY_REQUEST_TIMEOUT    1000
#define PROXY_REQUEST_RETRIES    2

/**
 * BACnet client
 */
static BACnetClient s_client;

/**
 * Start BACnet proxy
 */
void StartBACnetProxy()
{
   s_client.setTimeout(PROXY_REQUEST_TIMEOUT);
   s_client.setRetries(PROXY_REQUEST_RETRIES);

   // Local UDP port (0 to use any free port). Standard port allows reception of broadcast I-Am messages.
   uint16_t listenPort = static_cast<uint16_t>(g_config->getValueAsUInt(_T("/CORE/BACnetListenPort"), BACNET_DEFAULT_PORT));
   if (listenPort != 0)
   {
      if (s_client.start(InetAddress(), listenPort))
      {
         nxlog_debug_tag(DEBUG_TAG, 2, _T("BACnet proxy started on UDP port %u"), listenPort);
         return;
      }
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Cannot open UDP port %u for BACnet proxy, broadcast I-Am messages will not be received"), listenPort);
   }
   if (s_client.start())
      nxlog_debug_tag(DEBUG_TAG, 2, _T("BACnet proxy started on UDP port %u"), s_client.getLocalPort());
   else
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot open UDP socket for BACnet proxy"));
}

/**
 * Stop BACnet proxy
 */
void StopBACnetProxy()
{
   s_client.stop();
}

/**
 * Get device address from metric arguments (IP address and port)
 */
static bool GetDeviceAddress(const TCHAR *metric, BACnetAddress *address)
{
   InetAddress ip = AgentGetMetricArgAsInetAddress(metric, 1);
   if ((ip.getFamily() != AF_INET) || (!ip.isValidUnicast() && !ip.isLoopback()))
      return false;
   uint16_t port;
   if (!AgentGetMetricArgAsUInt16(metric, 2, &port, BACNET_DEFAULT_PORT) || (port == 0))
      return false;
   address->ip = ip;
   address->port = port;
   return true;
}

/**
 * Handler for BACnet.Property(address, port, device, reference) metric. Reference has the same form as
 * BACnet DCI name on server: [device:]object-type:instance[.property][[index]].
 */
LONG H_BACnetProperty(const TCHAR *metric, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (!(g_dwFlags & AF_ENABLE_BACNET_PROXY))
      return SYSINFO_RC_ACCESS_DENIED;

   BACnetAddress address;
   uint32_t device;
   TCHAR reference[256];
   if (!GetDeviceAddress(metric, &address) ||
       !AgentGetMetricArgAsUInt32(metric, 3, &device, BACNET_WILDCARD_INSTANCE) ||
       !AgentGetMetricArg(metric, 4, reference, 256) || (reference[0] == 0))
      return SYSINFO_RC_UNSUPPORTED;

   BACnetValue *v;
   BACnetResult result = s_client.readPropertyReference(address, device, reference, &v);
   if (!result.isSuccess())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("H_BACnetProperty(%s): %s"), metric, result.toString().cstr());
      return (result.deviceResponded() || (result.status == BACnetStatus::INVALID_ARGUMENT)) ? SYSINFO_RC_UNSUPPORTED : SYSINFO_RC_ERROR;
   }

   LONG rc;
   if (v->isNull())
   {
      rc = SYSINFO_RC_NO_SUCH_INSTANCE;
   }
   else
   {
      ret_string(value, v->toString());
      rc = SYSINFO_RC_SUCCESS;
   }
   delete v;
   return rc;
}

/**
 * Handler for BACnet.DeviceInstance(address, port[, timeout]) metric. If timeout is given, single attempt is made
 * with that timeout (used by server to probe nodes not yet known as BACnet devices).
 */
LONG H_BACnetDeviceInstance(const TCHAR *metric, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (!(g_dwFlags & AF_ENABLE_BACNET_PROXY))
      return SYSINFO_RC_ACCESS_DENIED;

   BACnetAddress address;
   uint32_t timeout;
   if (!GetDeviceAddress(metric, &address) || !AgentGetMetricArgAsUInt32(metric, 3, &timeout, 0) || (timeout > 60000))
      return SYSINFO_RC_UNSUPPORTED;

   uint32_t instance;
   BACnetResult result = (timeout != 0) ? s_client.identifyDevice(address, &instance, timeout, 0) : s_client.identifyDevice(address, &instance);
   if (!result.isSuccess())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("H_BACnetDeviceInstance(%s): %s"), metric, result.toString().cstr());
      return SYSINFO_RC_ERROR;
   }
   ret_uint(value, instance);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Add name=value pair to list if value is not empty
 */
static void AddInfoElement(StringList *list, const TCHAR *name, const MutableString& value)
{
   if (value.isEmpty())
      return;
   StringBuffer sb(name);
   sb.append(_T('='));
   sb.append(value);
   list->add(sb);
}

/**
 * Handler for BACnet.DeviceInfo(address, port, device[, target]) list. Device is the instance of device at given
 * address; target, if given and different, is another device located behind that address (for example a device
 * behind BACnet router). Each element is name=value pair.
 */
LONG H_BACnetDeviceInfo(const TCHAR *metric, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   if (!(g_dwFlags & AF_ENABLE_BACNET_PROXY))
      return SYSINFO_RC_ACCESS_DENIED;

   BACnetAddress address;
   uint32_t device, target;
   if (!GetDeviceAddress(metric, &address) || !AgentGetMetricArgAsUInt32(metric, 3, &device, BACNET_WILDCARD_INSTANCE) ||
       !AgentGetMetricArgAsUInt32(metric, 4, &target, device))
      return SYSINFO_RC_UNSUPPORTED;

   BACnetDeviceInfo info;
   BACnetResult result = s_client.readDeviceInfo(address, device, target, &info);
   if (!result.isSuccess())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("H_BACnetDeviceInfo(%s): %s"), metric, result.toString().cstr());
      return result.deviceResponded() ? SYSINFO_RC_UNSUPPORTED : SYSINFO_RC_ERROR;
   }

   AddInfoElement(value, _T("objectName"), info.objectName);
   AddInfoElement(value, _T("vendorName"), info.vendorName);
   AddInfoElement(value, _T("modelName"), info.modelName);
   AddInfoElement(value, _T("firmwareRevision"), info.firmwareRevision);
   AddInfoElement(value, _T("applicationSoftwareVersion"), info.applicationSoftwareVersion);
   AddInfoElement(value, _T("serialNumber"), info.serialNumber);
   AddInfoElement(value, _T("location"), info.location);
   AddInfoElement(value, _T("description"), info.description);
   TCHAR buffer[64];
   _sntprintf(buffer, 64, _T("vendorId=%u"), info.vendorId);
   value->add(buffer);
   if (info.systemStatus >= 0)
   {
      _sntprintf(buffer, 64, _T("systemStatus=%d"), info.systemStatus);
      value->add(buffer);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for BACnet.Objects(address, port, device[, target]) table. Device and target have the same meaning as for
 * BACnet.DeviceInfo. Lists objects of target device with their names, descriptions, units (-1 if object has no units),
 * and present values; OBJECT column holds object reference in DCI metric syntax (for example AI:3).
 */
LONG H_BACnetObjects(const TCHAR *metric, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   if (!(g_dwFlags & AF_ENABLE_BACNET_PROXY))
      return SYSINFO_RC_ACCESS_DENIED;

   BACnetAddress address;
   uint32_t device, target;
   if (!GetDeviceAddress(metric, &address) || !AgentGetMetricArgAsUInt32(metric, 3, &device, BACNET_WILDCARD_INSTANCE) ||
       !AgentGetMetricArgAsUInt32(metric, 4, &target, device))
      return SYSINFO_RC_UNSUPPORTED;

   ObjectArray<BACnetObjectInfo> objects(64, 64, Ownership::True);
   BACnetResult result = s_client.readDeviceObjects(address, device, target, &objects);
   if (!result.isSuccess())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("H_BACnetObjects(%s): %s"), metric, result.toString().cstr());
      return result.deviceResponded() ? SYSINFO_RC_UNSUPPORTED : SYSINFO_RC_ERROR;
   }

   value->addColumn(_T("OBJECT"), DCI_DT_STRING, _T("Object"), true);
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("UNITS"), DCI_DT_INT, _T("Units"));
   value->addColumn(_T("VALUE"), DCI_DT_STRING, _T("Present value"));
   for(int i = 0; i < objects.size(); i++)
   {
      BACnetObjectInfo *object = objects.get(i);
      value->addRow();
      value->set(0, object->id.toString());
      value->set(1, object->name);
      value->set(2, object->description);
      value->set(3, object->units);
      value->set(4, object->presentValue);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Default time to wait for I-Am responses when scanning address range
 */
#define SCAN_WAIT_TIME  3000

/**
 * Handler for BACnet.Devices(from, to[, port[, waitTime]]) list. Sends Who-Is to every address in range and returns
 * responding devices, one per element in form ip,port,instance,network,mac,vendorId (network and MAC are set for
 * devices behind BACnet router at given IP address).
 */
LONG H_BACnetDevices(const TCHAR *metric, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   if (!(g_dwFlags & AF_ENABLE_BACNET_PROXY))
      return SYSINFO_RC_ACCESS_DENIED;

   InetAddress from = AgentGetMetricArgAsInetAddress(metric, 1);
   InetAddress to = AgentGetMetricArgAsInetAddress(metric, 2);
   uint16_t port;
   uint32_t waitTime;
   if ((from.getFamily() != AF_INET) || (to.getFamily() != AF_INET) || (from.getAddressV4() > to.getAddressV4()) ||
       (to.getAddressV4() - from.getAddressV4() >= 65536) ||
       !AgentGetMetricArgAsUInt16(metric, 3, &port, BACNET_DEFAULT_PORT) || (port == 0) ||
       !AgentGetMetricArgAsUInt32(metric, 4, &waitTime, SCAN_WAIT_TIME) || (waitTime > 60000))
      return SYSINFO_RC_UNSUPPORTED;

   StructArray<BACnetDeviceBinding> *devices = s_client.scanRange(from, to, port, waitTime);
   for(int i = 0; i < devices->size(); i++)
   {
      const BACnetDeviceBinding *d = devices->get(i);
      StringBuffer sb(d->address.ip.toString());
      sb.append(_T(','));
      sb.append(static_cast<uint32_t>(d->address.port));
      sb.append(_T(','));
      sb.append(d->instance);
      sb.append(_T(','));
      sb.append(static_cast<uint32_t>(d->address.network));
      sb.append(_T(','));
      sb.appendAsHexString(d->address.mac, d->address.macLength);
      sb.append(_T(','));
      sb.append(static_cast<uint32_t>(d->vendorId));
      value->add(sb);
   }
   delete devices;
   return SYSINFO_RC_SUCCESS;
}
