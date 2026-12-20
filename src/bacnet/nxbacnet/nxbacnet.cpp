/*
** nxbacnet - command line tool for BACnet/IP
** Copyright (C) 2004-2026 Victor Kirhenshtein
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
** File: nxbacnet.cpp
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <netxms-version.h>
#include <netxms_getopt.h>
#include <nxbacnet.h>

NETXMS_EXECUTABLE_HEADER(nxbacnet)

/**
 * Options
 */
static uint16_t s_remotePort = BACNET_DEFAULT_PORT;
static int32_t s_localPort = -1;   // -1 = default for command
static uint32_t s_deviceInstance = BACNET_WILDCARD_INSTANCE;
static bool s_deviceInstanceSet = false;
static uint16_t s_network = 0;
static uint8_t s_mac[BACNET_MAX_MAC_LENGTH];
static size_t s_macLength = 0;
static uint32_t s_timeout = 3000;
static int s_retries = 3;
static uint32_t s_waitTime = 3000;
static uint32_t s_lowLimit = 0;
static uint32_t s_highLimit = BACNET_WILDCARD_INSTANCE;
static const char *s_broadcastAddress = "255.255.255.255";

/**
 * Debug writer
 */
static void DebugWriter(const TCHAR *tag, const TCHAR *format, va_list args)
{
   if (tag != nullptr)
      _tprintf(_T("[%s] "), tag);
   _vtprintf(format, args);
   _fputtc(_T('\n'), stdout);
}

/**
 * Build device address from host name and routing options
 */
static bool BuildAddress(const char *host, BACnetAddress *address)
{
   InetAddress ip = InetAddress::resolveHostName(host);
   if (ip.getFamily() != AF_INET)
   {
      _tprintf(_T("Cannot resolve host name %hs to IPv4 address\n"), host);
      return false;
   }
   address->ip = ip;
   address->port = s_remotePort;
   if (s_network != 0)
      address->setRemote(s_network, s_mac, s_macLength);
   return true;
}

/**
 * Parse MAC address on remote network: decimal number 0..255 (MS/TP) or hex string
 */
static bool ParseMacAddress(const char *text)
{
   char *eptr;
   unsigned long n = strtoul(text, &eptr, 10);
   if ((*eptr == 0) && (n <= 255) && (strlen(text) <= 3))
   {
      s_mac[0] = static_cast<uint8_t>(n);
      s_macLength = 1;
      return true;
   }

   size_t len = strlen(text);
   if ((len == 0) || (len % 2 != 0) || (len / 2 > BACNET_MAX_MAC_LENGTH))
      return false;
   for(size_t i = 0; i < len; i++)
      if (!isxdigit(static_cast<unsigned char>(text[i])))
         return false;
   s_macLength = StrToBinA(text, s_mac, BACNET_MAX_MAC_LENGTH);
   return s_macLength == len / 2;
}

/**
 * Get device instance: from command line or by wildcard read
 */
static bool GetDeviceInstance(BACnetClient *client, const BACnetAddress& address, uint32_t *instance)
{
   if (s_deviceInstanceSet)
   {
      *instance = s_deviceInstance;
      return true;
   }
   BACnetResult result = client->identifyDevice(address, instance);
   if (!result.isSuccess())
   {
      _tprintf(_T("Cannot identify device at %s (%s)\n"), address.toString().cstr(), result.toString().cstr());
      return false;
   }
   return true;
}

/**
 * Print value with type information
 */
static void PrintValue(const BACnetValue *value)
{
   static const TCHAR *typeNames[] =
   {
      _T("Null"), _T("Boolean"), _T("Unsigned"), _T("Signed"), _T("Real"), _T("Double"), _T("OctetString"),
      _T("CharacterString"), _T("BitString"), _T("Enumerated"), _T("Date"), _T("Time"), _T("ObjectIdentifier"),
      _T("Context"), _T("Constructed"), _T("List")
   };
   _tprintf(_T("%s (%s)\n"), value->toString().cstr(), typeNames[static_cast<int>(value->getType())]);
}

/**
 * Parse property references from command line
 */
static bool ParseReferences(int count, char **args, ObjectArray<BACnetPropertyAccess> *requests)
{
   for(int i = 0; i < count; i++)
   {
      String text(args[i], "UTF-8");
      BACnetObjectId object;
      uint32_t property, index;
      if (!BACnetParsePropertyReference(text, nullptr, &object, &property, &index))
      {
         _tprintf(_T("Invalid property reference \"%s\"\n"), text.cstr());
         return false;
      }
      requests->add(new BACnetPropertyAccess(object, property, index));
   }
   return true;
}

/**
 * Text form of property reference
 */
static String ReferenceToString(const BACnetPropertyAccess *r)
{
   StringBuffer sb(r->object.toString());
   sb.append(_T('.'));
   const TCHAR *name = BACnetPropertyName(r->property);
   if (name != nullptr)
      sb.append(name);
   else
      sb.append(r->property);
   if (r->index != BACNET_NO_INDEX)
   {
      sb.append(_T('['));
      sb.append(r->index);
      sb.append(_T(']'));
   }
   return sb;
}

/**
 * Command: whois [host]
 */
static int WhoIs(BACnetClient *client, const char *host)
{
   BACnetAddress target;
   if (host != nullptr)
   {
      if (!BuildAddress(host, &target))
         return 2;
   }
   else
   {
      target.ip = InetAddress::parse(s_broadcastAddress);
      if (target.ip.getFamily() != AF_INET)
      {
         _tprintf(_T("Invalid broadcast address %hs\n"), s_broadcastAddress);
         return 2;
      }
      target.port = s_remotePort;
      target.ipBroadcast = true;
      if (s_network != 0)
         target.setRemote(s_network, s_mac, s_macLength);
   }

   _tprintf(_T("Sending Who-Is to %s, waiting %u ms for responses\n"), target.toString().cstr(), s_waitTime);
   StructArray<BACnetDeviceBinding> *devices = client->whoIs(target, s_lowLimit, s_highLimit, s_waitTime);
   _tprintf(_T("%d device%s found\n"), devices->size(), devices->size() == 1 ? _T("") : _T("s"));
   if (!devices->isEmpty())
   {
      _tprintf(_T("\n Instance | Address                          | Max APDU | Segmentation       | Vendor\n"));
      _tprintf(_T("----------+----------------------------------+----------+--------------------+-------\n"));
      for(int i = 0; i < devices->size(); i++)
      {
         BACnetDeviceBinding *d = devices->get(i);
         _tprintf(_T(" %8u | %-32s | %8u | %-18s | %u\n"), d->instance, d->address.toString().cstr(), d->maxApdu,
            BACnetSegmentationName(d->segmentation), d->vendorId);
      }
   }
   delete devices;
   return 0;
}

/**
 * Command: info <host>
 */
static int DeviceInfo(BACnetClient *client, const char *host)
{
   BACnetAddress address;
   if (!BuildAddress(host, &address))
      return 2;

   uint32_t instance;
   if (!GetDeviceInstance(client, address, &instance))
      return 3;

   BACnetDeviceInfo info;
   BACnetResult result = client->readDeviceInfo(address, instance, &info);
   if (!result.isSuccess())
   {
      _tprintf(_T("Cannot read device information (%s)\n"), result.toString().cstr());
      return 3;
   }

   _tprintf(_T("Device instance..............: %u\n"), info.instance);
   _tprintf(_T("Object name..................: %s\n"), info.objectName.cstr());
   _tprintf(_T("Vendor.......................: %s (%u)\n"), info.vendorName.cstr(), info.vendorId);
   _tprintf(_T("Model........................: %s\n"), info.modelName.cstr());
   _tprintf(_T("Firmware revision............: %s\n"), info.firmwareRevision.cstr());
   _tprintf(_T("Application software version.: %s\n"), info.applicationSoftwareVersion.cstr());
   _tprintf(_T("Serial number................: %s\n"), info.serialNumber.cstr());
   _tprintf(_T("Location.....................: %s\n"), info.location.cstr());
   _tprintf(_T("Description..................: %s\n"), info.description.cstr());
   if (info.systemStatus >= 0)
      _tprintf(_T("System status................: %s (%d)\n"), BACnetSystemStatusName(info.systemStatus), info.systemStatus);
   if (info.protocolVersion >= 0)
      _tprintf(_T("Protocol.....................: version %d revision %d\n"), info.protocolVersion, info.protocolRevision);
   if (info.maxApdu > 0)
      _tprintf(_T("Max APDU length..............: %u\n"), info.maxApdu);
   if (info.segmentation >= 0)
      _tprintf(_T("Segmentation.................: %s\n"), BACnetSegmentationName(info.segmentation));
   return 0;
}

/**
 * Command: read <host> <reference>...
 */
static int Read(BACnetClient *client, const char *host, int count, char **args)
{
   BACnetAddress address;
   if (!BuildAddress(host, &address))
      return 2;

   ObjectArray<BACnetPropertyAccess> requests(count, 16, Ownership::True);
   if (!ParseReferences(count, args, &requests))
      return 1;

   int rc = 0;
   for(int i = 0; i < requests.size(); i++)
   {
      BACnetPropertyAccess *r = requests.get(i);
      BACnetValue *value;
      BACnetResult result = client->readProperty(address, r->object, r->property, r->index, &value);
      _tprintf(_T("%s = "), ReferenceToString(r).cstr());
      if (result.isSuccess())
      {
         PrintValue(value);
         delete value;
      }
      else
      {
         _tprintf(_T("ERROR: %s\n"), result.toString().cstr());
         rc = 3;
      }
   }
   return rc;
}

/**
 * Command: readm <host> <reference>...
 */
static int ReadMultiple(BACnetClient *client, const char *host, int count, char **args)
{
   BACnetAddress address;
   if (!BuildAddress(host, &address))
      return 2;

   ObjectArray<BACnetPropertyAccess> requests(count, 16, Ownership::True);
   if (!ParseReferences(count, args, &requests))
      return 1;

   client->readPropertyMultiple(address, &requests);

   int rc = 0;
   for(int i = 0; i < requests.size(); i++)
   {
      BACnetPropertyAccess *r = requests.get(i);
      _tprintf(_T("%s = "), ReferenceToString(r).cstr());
      if (r->result.isSuccess() && (r->value != nullptr))
      {
         PrintValue(r->value);
      }
      else
      {
         _tprintf(_T("ERROR: %s\n"), r->result.toString().cstr());
         rc = 3;
      }
   }
   return rc;
}

/**
 * Command: objects <host>
 */
static int ListObjects(BACnetClient *client, const char *host)
{
   BACnetAddress address;
   if (!BuildAddress(host, &address))
      return 2;

   uint32_t instance;
   if (!GetDeviceInstance(client, address, &instance))
      return 3;

   StructArray<BACnetObjectId> objects(0, 64);
   BACnetResult result = client->readObjectList(address, instance, &objects);
   if (!result.isSuccess())
   {
      _tprintf(_T("Cannot read object list (%s)\n"), result.toString().cstr());
      return 3;
   }

   ObjectArray<BACnetPropertyAccess> requests(objects.size() * 2, 64, Ownership::True);
   for(int i = 0; i < objects.size(); i++)
   {
      requests.add(new BACnetPropertyAccess(*objects.get(i), BACNET_PROP_OBJECT_NAME));
      requests.add(new BACnetPropertyAccess(*objects.get(i), BACNET_PROP_PRESENT_VALUE));
   }
   client->readPropertyMultiple(address, &requests);

   _tprintf(_T("%d object%s\n\n"), objects.size(), objects.size() == 1 ? _T("") : _T("s"));
   _tprintf(_T(" Object       | Name                             | Present value\n"));
   _tprintf(_T("--------------+----------------------------------+--------------\n"));
   for(int i = 0; i < objects.size(); i++)
   {
      BACnetPropertyAccess *name = requests.get(i * 2);
      BACnetPropertyAccess *value = requests.get(i * 2 + 1);
      _tprintf(_T(" %-12s | %-32s | %s\n"), objects.get(i)->toString().cstr(),
         (name->value != nullptr) ? name->value->toString().cstr() : _T(""),
         (value->value != nullptr) ? value->value->toString().cstr() : _T(""));
   }
   return 0;
}

/**
 * Parse numeric option value
 */
static bool ParseNumericOption(const char *text, uint32_t maxValue, uint32_t *value, const TCHAR *name)
{
   char *eptr;
   unsigned long n = strtoul(text, &eptr, 0);
   if ((*eptr != 0) || (n > maxValue))
   {
      _tprintf(_T("Invalid %s \"%hs\"\n"), name, text);
      return false;
   }
   *value = static_cast<uint32_t>(n);
   return true;
}

/**
 * Startup
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   uint32_t n;
   int ch;
   opterr = 1;
   while((ch = getopt(argc, argv, "b:d:D:hi:l:m:n:p:r:t:vw:")) != -1)
   {
      switch(ch)
      {
         case 'h':
            _tprintf(_T("Usage: nxbacnet [<options>] <command> [<arguments>]\n")
                     _T("Commands:\n")
                     _T("   whois [<host>]                Send Who-Is (broadcast, or to given host) and list responding devices\n")
                     _T("   info <host>                   Show device information\n")
                     _T("   read <host> <property>...     Read properties with ReadProperty\n")
                     _T("   readm <host> <property>...    Read properties with ReadPropertyMultiple\n")
                     _T("   objects <host>                List device objects\n")
                     _T("Property is given as object-type:instance[.property][[index]], for example\n")
                     _T("   AI:3   AV:12.units   BI:7.status-flags   DEV:1201.object-list[0]   analog-input:3.85\n")
                     _T("Options:\n")
                     _T("   -b <address>  Broadcast address for whois (default 255.255.255.255)\n")
                     _T("   -d <instance> Device instance (default: identified by reading device with wildcard instance)\n")
                     _T("   -D <level>    Set debug level\n")
                     _T("   -h            Display help and exit\n")
                     _T("   -i <lo>[-<hi>] Device instance range for whois\n")
                     _T("   -l <port>     Local UDP port (default: 47808 for whois, any free port otherwise)\n")
                     _T("   -m <address>  Device MAC address on remote network (decimal for MS/TP, hex otherwise)\n")
                     _T("   -n <network>  Remote network number (device behind BACnet router given as host)\n")
                     _T("   -p <port>     Remote UDP port (default 47808)\n")
                     _T("   -r <retries>  Number of retries (default 3)\n")
                     _T("   -t <timeout>  Request timeout in milliseconds (default 3000)\n")
                     _T("   -v            Display version and exit\n")
                     _T("   -w <time>     Time to wait for I-Am responses in milliseconds (default 3000)\n")
                     _T("\n"));
            return 0;
         case 'b':
            s_broadcastAddress = optarg;
            break;
         case 'd':
            if (!ParseNumericOption(optarg, BACNET_WILDCARD_INSTANCE, &s_deviceInstance, _T("device instance")))
               return 1;
            s_deviceInstanceSet = true;
            break;
         case 'D':
            if (!ParseNumericOption(optarg, 9, &n, _T("debug level")))
               return 1;
            nxlog_set_debug_writer(DebugWriter);
            nxlog_set_debug_level(n);
            break;
         case 'i':
         {
            char *eptr;
            s_lowLimit = strtoul(optarg, &eptr, 10);
            if (*eptr == '-')
               s_highLimit = strtoul(eptr + 1, &eptr, 10);
            else
               s_highLimit = s_lowLimit;
            if ((*eptr != 0) || (s_lowLimit > s_highLimit) || (s_highLimit > BACNET_WILDCARD_INSTANCE))
            {
               _tprintf(_T("Invalid instance range \"%hs\"\n"), optarg);
               return 1;
            }
            break;
         }
         case 'l':
            if (!ParseNumericOption(optarg, 65535, &n, _T("local port")))
               return 1;
            s_localPort = n;
            break;
         case 'm':
            if (!ParseMacAddress(optarg))
            {
               _tprintf(_T("Invalid MAC address \"%hs\"\n"), optarg);
               return 1;
            }
            break;
         case 'n':
            if (!ParseNumericOption(optarg, 65535, &n, _T("network number")))
               return 1;
            s_network = static_cast<uint16_t>(n);
            break;
         case 'p':
            if (!ParseNumericOption(optarg, 65535, &n, _T("port number")) || (n == 0))
               return 1;
            s_remotePort = static_cast<uint16_t>(n);
            break;
         case 'r':
            if (!ParseNumericOption(optarg, 100, &n, _T("number of retries")))
               return 1;
            s_retries = static_cast<int>(n);
            break;
         case 't':
            if (!ParseNumericOption(optarg, 600000, &s_timeout, _T("timeout")) || (s_timeout == 0))
               return 1;
            break;
         case 'v':
            _tprintf(_T("NetXMS BACnet command line tool Version ") NETXMS_VERSION_STRING _T("\n"));
            return 0;
         case 'w':
            if (!ParseNumericOption(optarg, 600000, &s_waitTime, _T("wait time")))
               return 1;
            break;
         case '?':
            return 1;
      }
   }

   if (argc - optind < 1)
   {
      _tprintf(_T("Required arguments missing. Use nxbacnet -h for help.\n"));
      return 1;
   }

   const char *command = argv[optind];
   bool isWhoIs = !stricmp(command, "whois");
   if (!isWhoIs && (argc - optind < 2))
   {
      _tprintf(_T("Host argument missing. Use nxbacnet -h for help.\n"));
      return 1;
   }

#ifdef _WIN32
   WSADATA wsaData;
   WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

   BACnetClient client;
   client.setTimeout(s_timeout);
   client.setRetries(s_retries);

   // I-Am is often sent as broadcast to standard port, so whois listens on it by default
   bool started = false;
   if (s_localPort >= 0)
   {
      started = client.start(InetAddress(), static_cast<uint16_t>(s_localPort));
      if (!started)
         _tprintf(_T("Cannot open UDP port %d\n"), s_localPort);
   }
   else if (isWhoIs)
   {
      started = client.start(InetAddress(), BACNET_DEFAULT_PORT);
      if (!started)
      {
         _tprintf(_T("WARNING: UDP port %u is not available, broadcast I-Am responses will not be received\n"), BACNET_DEFAULT_PORT);
         started = client.start();
      }
   }
   else
   {
      started = client.start();
   }
   if (!started)
   {
      _tprintf(_T("Cannot open UDP socket\n"));
      return 2;
   }

   int rc;
   if (isWhoIs)
   {
      rc = WhoIs(&client, (argc - optind >= 2) ? argv[optind + 1] : nullptr);
   }
   else if (!stricmp(command, "info"))
   {
      rc = DeviceInfo(&client, argv[optind + 1]);
   }
   else if (!stricmp(command, "read") || !stricmp(command, "readm"))
   {
      if (argc - optind < 3)
      {
         _tprintf(_T("Property argument missing. Use nxbacnet -h for help.\n"));
         return 1;
      }
      rc = !stricmp(command, "read") ?
            Read(&client, argv[optind + 1], argc - optind - 2, &argv[optind + 2]) :
            ReadMultiple(&client, argv[optind + 1], argc - optind - 2, &argv[optind + 2]);
   }
   else if (!stricmp(command, "objects"))
   {
      rc = ListObjects(&client, argv[optind + 1]);
   }
   else
   {
      _tprintf(_T("Unknown command \"%hs\". Use nxbacnet -h for help.\n"), command);
      rc = 1;
   }

   client.stop();
   return rc;
}
