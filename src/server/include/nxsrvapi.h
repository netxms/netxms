/*
** NetXMS - Network Management System
** Server Library
** Copyright (C) 2003-2026 Reden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: nxsrvapi.h
**
**/

#ifndef _nxsrvapi_h_
#define _nxsrvapi_h_

#ifdef LIBNXSRV_EXPORTS
#define LIBNXSRV_EXPORTABLE __EXPORT
#else
#define LIBNXSRV_EXPORTABLE __IMPORT
#endif

#include <nxcpapi.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <nxsnmp.h>
#include <netxms_isc.h>
#include <nxcldefs.h>
#include <nxsl.h>
#include <interface_types.h>

/**
 * Built-in object IDs
 */
#define BUILTIN_OID_NETWORK               1
#define BUILTIN_OID_SERVICEROOT           2
#define BUILTIN_OID_TEMPLATEROOT          3
#define BUILTIN_OID_ZONE0                 4
#define BUILTIN_OID_ASSETROOT             5
#define BUILTIN_OID_NETWORKMAPROOT        6
#define BUILTIN_OID_DASHBOARDROOT         7
#define BUILTIN_OID_BUSINESSSERVICEROOT   9

/**
 * Default files
 */
#ifdef _WIN32

#define DEFAULT_LOG_FILE      _T("C:\\netxmsd.log")
#define DEFAULT_DUMP_DIR      _T("C:\\")

#define LDIR_NCD              _T("\\ncdrv")
#define LDIR_NDD              _T("\\ndd")
#define LDIR_PDSDRV           _T("\\pdsdrv")

#define DDIR_PACKAGES         _T("\\packages")
#define DDIR_BACKGROUNDS      _T("\\backgrounds")
#define DFILE_KEYS            _T("\\server_key")
#define DFILE_COMPILED_MIB    _T("\\netxms.cmib")
#define DDIR_HOUSEKEEPER      _T("\\housekeeper")
#define DDIR_IMAGES           _T("\\images")
#define DDIR_FILES            _T("\\files")
#define DDIR_CRL              _T("\\crl")
#define DDIR_MIBS             _T("\\mibs")
#define DDIR_CERT             _T("\\cert")
#define DFILE_AUTO_CA_CERT    _T("\\cert\\ca_cert.pem")
#define DFILE_AUTO_CA_KEY     _T("\\cert\\ca_key.pem")
#define DFILE_AUTO_SERVER_CERT _T("\\cert\\server_cert.pem")
#define DFILE_AUTO_SERVER_KEY _T("\\cert\\server_key.pem")

#define SDIR_SCRIPTS          _T("\\scripts")
#define SDIR_TEMPLATES        _T("\\templates")
#define SFILE_OPENAPI_SPEC    _T("\\openapi.yaml")
#define SFILE_RADDICT         _T("\\radius.dict")

#else    /* _WIN32 */

#ifndef DATADIR
#define DATADIR              _T("/usr/share/netxms")
#endif

#ifndef STATEDIR
#define STATEDIR             _T("/var/lib/netxms")
#endif

#ifndef LIBDIR
#define LIBDIR               _T("/usr/lib")
#endif

#ifndef PKGLIBDIR
#define PKGLIBDIR            _T("/usr/lib/netxms")
#endif

#define DEFAULT_LOG_FILE      _T("/var/log/netxmsd.log")
#define DEFAULT_DUMP_DIR      _T("/var/tmp")

#define LDIR_NCD              _T("/ncdrv")
#define LDIR_NDD              _T("/ndd")
#define LDIR_PDSDRV           _T("/pdsdrv")

#define DDIR_PACKAGES         _T("/packages")
#define DDIR_BACKGROUNDS      _T("/backgrounds")
#define DFILE_KEYS            _T("/.server_key")
#define DFILE_COMPILED_MIB    _T("/netxms.cmib")
#define DDIR_HOUSEKEEPER      _T("/housekeeper")
#define DDIR_IMAGES           _T("/images")
#define DDIR_FILES            _T("/files")
#define DDIR_CRL              _T("/crl")
#define DDIR_MIBS             _T("/mibs")
#define DDIR_CERT             _T("/cert")
#define DFILE_AUTO_CA_CERT    _T("/cert/ca_cert.pem")
#define DFILE_AUTO_CA_KEY     _T("/cert/ca_key.pem")
#define DFILE_AUTO_SERVER_CERT _T("/cert/server_cert.pem")
#define DFILE_AUTO_SERVER_KEY _T("/cert/server_key.pem")

#define SDIR_SCRIPTS          _T("/scripts")
#define SDIR_TEMPLATES        _T("/templates")
#define SFILE_OPENAPI_SPEC    _T("/openapi.yaml")
#define SFILE_RADDICT         _T("/radius.dict")

#endif   /* _WIN32 */

/**
 * Debug tags
 */
#define DEBUG_TAG_TOPO_ARP    _T("topology.arp")
#define DEBUG_TAG_TOPO_CDP    _T("topology.cdp")
#define DEBUG_TAG_TOPO_DRIVER _T("topology.driver")
#define DEBUG_TAG_TOPO_FDB    _T("topology.fdb")
#define DEBUG_TAG_TOPO_LINK   _T("topology.link")
#define DEBUG_TAG_TOPO_LLDP   _T("topology.lldp")
#define DEBUG_TAG_TOPO_NDP    _T("topology.ndp")

/**
 * Application flags
 */
#define AF_DAEMON                              _LL(0x0000000000000001)
#define AF_USE_SYSLOG                          _LL(0x0000000000000002)
#define AF_PASSIVE_NETWORK_DISCOVERY           _LL(0x0000000000000004)
#define AF_ACTIVE_NETWORK_DISCOVERY            _LL(0x0000000000000008)
#define AF_ENABLE_8021X_STATUS_POLL            _LL(0x0000000000000010)
#define AF_DELETE_EMPTY_SUBNETS                _LL(0x0000000000000020)
#define AF_ENABLE_SNMP_TRAPD                   _LL(0x0000000000000040)
#define AF_ENABLE_ZONING                       _LL(0x0000000000000080)
#define AF_SYNC_NODE_NAMES_WITH_DNS            _LL(0x0000000000000100)
#define AF_CHECK_TRUSTED_OBJECTS               _LL(0x0000000000000200)
#define AF_UNLIMITED_NODES                     _LL(0x0000000000000400)
#define AF_ENABLE_NXSL_CONTAINER_FUNCTIONS     _LL(0x0000000000000800)
#define AF_USE_FQDN_FOR_NODE_NAMES             _LL(0x0000000000001000)
#define AF_APPLY_TO_DISABLED_DCI_FROM_TEMPLATE _LL(0x0000000000002000)
#define AF_DEBUG_CONSOLE_DISABLED              _LL(0x0000000000004000)
#define AF_AUTOBIND_ON_CONF_POLL               _LL(0x0000000000008000)
#define AF_WRITE_FULL_DUMP                     _LL(0x0000000000010000)
#define AF_RESOLVE_NODE_NAMES                  _LL(0x0000000000020000)
#define AF_CATCH_EXCEPTIONS                    _LL(0x0000000000040000)
#define AF_HELPDESK_LINK_ACTIVE                _LL(0x0000000000080000)
#define AF_DB_LOCKED                           _LL(0x0000000000100000)
#define AF_DB_CONNECTION_LOST                  _LL(0x0000000000200000)
#define AF_NO_NETWORK_CONNECTIVITY             _LL(0x0000000000400000)
#define AF_EVENT_STORM_DETECTED                _LL(0x0000000000800000)
#define AF_SNMP_TRAP_DISCOVERY                 _LL(0x0000000001000000)
#define AF_TRAPS_FROM_UNMANAGED_NODES          _LL(0x0000000002000000)
#define AF_PERFDATA_STORAGE_DRIVER_LOADED      _LL(0x0000000004000000)
#define AF_BACKGROUND_LOG_WRITER               _LL(0x0000000008000000)
#define AF_CASE_INSENSITIVE_LOGINS             _LL(0x0000000010000000)
#define AF_TRAP_SOURCES_IN_ALL_ZONES           _LL(0x0000000020000000)
#define AF_SYSLOG_DISCOVERY                    _LL(0x0000000040000000)
#define AF_CACHE_DB_ON_STARTUP                 _LL(0x0000000080000000)
#define AF_ENABLE_NXSL_FILE_IO_FUNCTIONS       _LL(0x0000000100000000)
#define AF_DB_SUPPORTS_MERGE                   _LL(0x0000000200000000)
#define AF_SINGLE_TABLE_PERF_DATA              _LL(0x0000000800000000)
#define AF_MERGE_DUPLICATE_NODES               _LL(0x0000001000000000)
#define AF_SYSTEMD_DAEMON                      _LL(0x0000002000000000)
#define AF_USE_SYSTEMD_JOURNAL                 _LL(0x0000004000000000)
#define AF_COLLECT_ICMP_STATISTICS             _LL(0x0000008000000000)
#define AF_LOG_IN_JSON_FORMAT                  _LL(0x0000010000000000)
#define AF_LOG_TO_STDOUT                       _LL(0x0000020000000000)
#define AF_DBWRITER_HK_INTERLOCK               _LL(0x0000040000000000)
#define AF_LOG_ALL_SNMP_TRAPS                  _LL(0x0000080000000000)
#define AF_ALLOW_TRAP_VARBIND_CONVERSION       _LL(0x0000100000000000)
#define AF_RECORD_EVENT_PROCESSING_METADATA    _LL(0x0000200000000000)
#define AF_DISABLE_AGENT_PROBE                 _LL(0x0000400000000000)
#define AF_DISABLE_ETHERNETIP_PROBE            _LL(0x0000800000000000)
#define AF_DISABLE_SNMP_V1_PROBE               _LL(0x0001000000000000)
#define AF_DISABLE_SNMP_V2_PROBE               _LL(0x0002000000000000)
#define AF_DISABLE_SNMP_V3_PROBE               _LL(0x0004000000000000)
#define AF_DISABLE_SSH_PROBE                   _LL(0x0008000000000000)
#define AF_ENABLE_UNMATCHED_TRAP_EVENT         _LL(0x0010000000000000)
#define AF_ENTERPRISE_EDITION                  _LL(0x0020000000000000)
#define AF_DEVICE_BACKUP_API_ENABLED           _LL(0x0040000000000000)
#define AF_DC_SCHEDULER_REQUIRES_CONNECTIVITY  _LL(0x0080000000000000)
#define AF_CLOUD_CONNECTOR_ENABLED             _LL(0x0100000000000000)
#define AF_RESTRICT_SCRIPT_WRITES              _LL(0x0200000000000000)
#define AF_SYNC_NODE_NAMES_WITH_SNMP_SYSNAME   _LL(0x0400000000000000)
#define AF_ENABLE_LOCAL_ADMIN_INTERFACE        _LL(0x0800000000000000)
#define AF_SERVER_INITIALIZED                  _LL(0x4000000000000000)
#define AF_SHUTDOWN                            _LL(0x8000000000000000)

/**
 * Data collection errors
 */
enum DataCollectionError
{
   DCE_SUCCESS           = 0,
   DCE_COMM_ERROR        = 1,
   DCE_NOT_SUPPORTED     = 2,
   DCE_IGNORE            = 3,
   DCE_NO_SUCH_INSTANCE  = 4,
   DCE_COLLECTION_ERROR  = 5,
   DCE_ACCESS_DENIED     = 6,
   DCE_INVALID_DATA      = 7
};

/**
 * Get stable symbolic name of DataCollectionError value for use in external APIs
 */
static inline const char *DataCollectionErrorName(DataCollectionError e)
{
   switch(e)
   {
      case DCE_SUCCESS: return "SUCCESS";
      case DCE_COMM_ERROR: return "COMM_ERROR";
      case DCE_NOT_SUPPORTED: return "NOT_SUPPORTED";
      case DCE_IGNORE: return "IGNORE";
      case DCE_NO_SUCH_INSTANCE: return "NO_SUCH_INSTANCE";
      case DCE_COLLECTION_ERROR: return "COLLECTION_ERROR";
      case DCE_ACCESS_DENIED: return "ACCESS_DENIED";
      case DCE_INVALID_DATA: return "INVALID_DATA";
      default: return "UNKNOWN";
   }
}

/**
 * Agent action output callback events
 */
enum ActionCallbackEvent
{
   ACE_CONNECTED = 0,
   ACE_DATA = 1,
   ACE_DISCONNECTED = 2
};

/**
 * Win32 service and syslog constants
 */
#ifdef _WIN32

#define CORE_SERVICE_NAME     _T("NetXMSCore")
#define CORE_EVENT_SOURCE     _T("NetXMSCore")
#define NETXMSD_SYSLOG_NAME   CORE_EVENT_SOURCE

#else

#define NETXMSD_SYSLOG_NAME   _T("netxmsd")

#endif   /* _WIN32 */

/**
 * Single ARP cache entry
 */
struct ArpEntry
{
   uint32_t ifIndex;       // Interface index, 0 if unknown
   InetAddress ipAddr;
   MacAddress macAddr;

   ArpEntry(const InetAddress& _ipAddr, const MacAddress& _macAddr, uint32_t _ifIndex) : ipAddr(_ipAddr), macAddr(_macAddr) { ifIndex = _ifIndex; }
};

/**
 * ARP cache structure used by discovery functions and AgentConnection class
 */
class LIBNXSRV_EXPORTABLE ArpCache
{
private:
   ObjectArray<ArpEntry> m_entries;
   HashMap<InetAddress, ArpEntry> m_ipIndex;
   time_t m_timestamp;

public:
   ArpCache();

   void addEntry(ArpEntry *entry);
   void addEntry(const InetAddress& ipAddr, const MacAddress& macAddr, uint32_t ifIndex = 0) { addEntry(new ArpEntry(ipAddr, macAddr, ifIndex)); }

   int size() const { return m_entries.size(); }
   time_t timestamp() const { return m_timestamp; }
   const ArpEntry *get(int index) const { return m_entries.get(index); }
   const ArpEntry *findByIP(const InetAddress& addr);

   void dumpToLog() const;
};

/**
 * Lane number indicating that port is not split into lanes (breakout is not configured)
 */
#define INTERFACE_LANE_NONE   (-1)

/**
 * Interface physical location. Coordinates are ordered from outermost to innermost: chassis, module, PIC, port, lane.
 * Lane identifies individual interface on a split (breakout) port and is INTERFACE_LANE_NONE for port that is not split;
 * lane numbers are stored as reported by device, so 0 is a valid lane number. Location with "valid" flag not set means
 * that location is not known, and values of all coordinates should be ignored.
 */
struct LIBNXSRV_EXPORTABLE InterfacePhysicalLocation
{
   uint32_t chassis;
   uint32_t module;
   uint32_t pic;
   uint32_t port;
   int8_t lane;
   bool valid;

   InterfacePhysicalLocation()
   {
      chassis = 0;
      module = 0;
      pic = 0;
      port = 0;
      lane = INTERFACE_LANE_NONE;
      valid = false;
   }

   InterfacePhysicalLocation(uint32_t _chassis, uint32_t _module, uint32_t _pic, uint32_t _port, int8_t _lane = INTERFACE_LANE_NONE)
   {
      chassis = _chassis;
      module = _module;
      pic = _pic;
      port = _port;
      lane = _lane;
      valid = true;
   }

   bool isSplit() const
   {
      return lane != INTERFACE_LANE_NONE;
   }

   bool equals(const InterfacePhysicalLocation& l) const
   {
      if (!valid || !l.valid)
         return valid == l.valid;
      return (port == l.port) && (lane == l.lane) && (pic == l.pic) && (module == l.module) && (chassis == l.chassis);
   }

   /**
    * Get text representation of location (chassis/module/pic/port or chassis/module/pic/port:lane for split port).
    * Returns empty string if location is not valid.
    */
   wchar_t *toString(wchar_t *buffer, size_t size) const
   {
      if (!valid)
         buffer[0] = 0;
      else if (isSplit())
         nx_swprintf(buffer, size, L"%u/%u/%u/%u:%d", chassis, module, pic, port, static_cast<int>(lane));
      else
         nx_swprintf(buffer, size, L"%u/%u/%u/%u", chassis, module, pic, port);
      return buffer;
   }

   json_t *toJson() const
   {
      json_t *root = json_object();
      json_object_set_new(root, "chassis", json_integer(chassis));
      json_object_set_new(root, "module", json_integer(module));
      json_object_set_new(root, "pic", json_integer(pic));
      json_object_set_new(root, "port", json_integer(port));
      if (isSplit())
         json_object_set_new(root, "lane", json_integer(lane));
      return root;
   }
};

/**
 * Value for InterfaceInfo::aggregateIndex indicating that link aggregation membership could not be determined
 * (existing membership information should be kept)
 */
#define AGGREGATE_INDEX_UNKNOWN  0xFFFFFFFF

/**
 * Interface information structure used by discovery functions and AgentConnection class
 */
class InterfaceInfo
{
private:
   void init()
   {
      name[0] = 0;
      description[0] = 0;
      alias[0] = 0;
      type = IFTYPE_OTHER;
      mtu = 0;
      speed = 0;
      maxSpeed = 0;
      bridgePort = 0;
      memset(macAddr, 0, sizeof(macAddr));
      isPhysicalPort = false;
      excludeFromTopology = false;
      parentIndex = 0;
      aggregateIndex = 0;
   }

public:
   uint32_t index;
   TCHAR name[MAX_DB_STRING];			// Interface display name
   TCHAR description[MAX_DB_STRING];	// Value of ifDescr MIB variable for SNMP agents
   TCHAR alias[MAX_DB_STRING];	// Value of ifAlias MIB variable for SNMP agents
   uint32_t type;
   uint32_t mtu;
   uint64_t speed;  // interface speed in bits/sec
   uint64_t maxSpeed;
   uint32_t bridgePort;
   InterfacePhysicalLocation location;
   InetAddressList ipAddrList;
   BYTE macAddr[MAC_ADDR_LENGTH];
   bool isPhysicalPort;
   bool excludeFromTopology;
   uint32_t ifTableSuffix[16];   // actual ifTable suffix
   int ifTableSuffixLength;
   uint32_t parentIndex;
   uint32_t aggregateIndex;   // Index of link aggregation interface this interface is member of, 0 if none, AGGREGATE_INDEX_UNKNOWN if cannot be determined

   InterfaceInfo(uint32_t ifIndex)
   {
      index = ifIndex;
      ifTableSuffixLength = 0;
      init();
   }

   InterfaceInfo(uint32_t ifIndex, int suffixLen, const uint32_t *suffix)
   {
      index = ifIndex;
      ifTableSuffixLength = ((suffixLen >= 0) && (suffixLen < 16)) ? suffixLen : 0;
      memcpy(ifTableSuffix, suffix, ifTableSuffixLength * sizeof(uint32_t));
      init();
   }

   bool hasAddress(const InetAddress& addr) { return ipAddrList.hasAddress(addr); }

   /**
    * Mark interface as physical port with known location
    */
   void setPhysicalLocation(uint32_t chassis, uint32_t module, uint32_t pic, uint32_t port, int8_t lane = INTERFACE_LANE_NONE)
   {
      isPhysicalPort = true;
      location = InterfacePhysicalLocation(chassis, module, pic, port, lane);
   }
};

/**
 * Interface list used by discovery functions and AgentConnection class
 */
class LIBNXSRV_EXPORTABLE InterfaceList
{
private:
   ObjectArray<InterfaceInfo> m_interfaces;
   void *m_data;                  // Can be used by custom enumeration handlers
   bool m_needPrefixWalk;

public:
	InterfaceList(int initialAlloc = 8) : m_interfaces(initialAlloc, 32, Ownership::True)
	{
	   m_data = nullptr;
	   m_needPrefixWalk = false;
	}

   void add(InterfaceInfo *iface) { m_interfaces.add(iface); }
   void remove(int index) { m_interfaces.remove(index); }

	int size() const { return m_interfaces.size(); }
	InterfaceInfo *get(int index) const { return m_interfaces.get(index); }
	InterfaceInfo *findByIfIndex(uint32_t ifIndex) const;
   InterfaceInfo *findByPhysicalLocation(const InterfacePhysicalLocation &loc) const;
   InterfaceInfo *findByPhysicalLocation(uint32_t chassis, uint32_t module, uint32_t pic, uint32_t port, int8_t lane = INTERFACE_LANE_NONE) const
   {
      return findByPhysicalLocation(InterfacePhysicalLocation(chassis, module, pic, port, lane));
   }
   InterfaceInfo *findByIpAddress(const InetAddress& addr) const;

	void setData(void *data) { m_data = data; }
	void *getData() const { return m_data; }

   bool isPrefixWalkNeeded() const { return m_needPrefixWalk; }
   void setPrefixWalkNeeded() { m_needPrefixWalk = true; }
};

#define VLAN_PRM_IFINDEX   0
#define VLAN_PRM_PHYLOC    1
#define VLAN_PRM_BPORT     2

/**
 * VLAN port reference
 */
struct VlanPortInfo
{
   uint32_t portId;    // device or driver specific port ID
   uint32_t objectId;
   uint32_t ifIndex;
   InterfacePhysicalLocation location;
   bool tagged;
};

/**
 * Vlan information
 */
class LIBNXSRV_EXPORTABLE VlanInfo
{
private:
	int m_vlanId;
	MutableString m_name;
	StructArray<VlanPortInfo> m_ports;	// member ports (slot/port pairs or ifIndex)
   int m_portRefMode;   // Port reference mode - (by ifIndex, physical location, or bridge port number)
   uint32_t m_nodeId;

public:
	VlanInfo(int vlanId, int prm, const TCHAR *name = _T("")) : m_name(name), m_ports(0, 16)
	{
	   m_vlanId = vlanId;
	   m_portRefMode = prm;
	   m_nodeId = 0;
	}
	VlanInfo(const VlanInfo *src, uint32_t nodeId) : m_name(src->m_name), m_ports(src->m_ports)
	{
      m_vlanId = src->m_vlanId;
      m_portRefMode = src->m_portRefMode;
      m_nodeId = nodeId;
	}

	int getVlanId() const { return m_vlanId; }
	int getPortReferenceMode() const { return m_portRefMode; }
	const TCHAR *getName() const { return m_name.cstr(); }
	int getNumPorts() const { return m_ports.size(); }
	const VlanPortInfo *getPort(int index) const { return m_ports.get(index); }
	uint32_t getNodeId() const { return m_nodeId; }

	json_t *toJson() const;

	void add(const InterfacePhysicalLocation& location, bool tagged = false);
	void add(uint32_t chassis, uint32_t module, uint32_t pic, uint32_t port, bool tagged = false)
	{
	   add(InterfacePhysicalLocation(chassis, module, pic, port), tagged);
	}
	void add(uint32_t portId, bool tagged = false);

	void setName(const TCHAR *name)
	{
	   m_name = name;
	}

	void resolvePort(int index, const InterfacePhysicalLocation& location, uint32_t ifIndex, uint32_t id);
};

/**
 * Vlan list
 */
class LIBNXSRV_EXPORTABLE VlanList
{
private:
   int m_size;          // Number of valid entries
	int m_allocated;     // Number of allocated entries
   void *m_data;        // Can be used by custom enumeration handlers
   VlanInfo **m_vlans;  // VLAN entries

public:
	VlanList(int initialAlloc = 8);
	~VlanList();

	void add(VlanInfo *vlan);
	void addMemberPort(int vlanId, uint32_t portId, bool tagged = false);
   void addMemberPort(int vlanId, const InterfacePhysicalLocation& location, bool tagged = false);

	int size() { return m_size; }
	VlanInfo *get(int index) { return ((index >= 0) && (index < m_size)) ? m_vlans[index] : nullptr; }
	VlanInfo *findById(int id);
	VlanInfo *findByName(const TCHAR *name);

	void setData(void *data) { m_data = data; }
	void *getData() { return m_data; }

	void fillMessage(NXCPMessage *msg);
};

/**
 * Custom attribute flags
 */
#define CAF_INHERITABLE 0x01
#define CAF_REDEFINED   0x02
#define CAF_CONFLICT    0x04
#define CAF_JSON        0x08  /* value is a JSON object or array serialized to text */

/**
 * Reserved custom attribute name prefixes:
 *    "$"  - server-side attribute: not sent to clients and not editable through custom attribute interfaces,
 *           but visible to NXSL scripts and AI tools as per-object storage, and recorded in audit log;
 *    "$$" - server-internal attribute: storage for object properties managed by server code (for example
 *           object time zone); hidden from users, scripts, AI tools and APIs alike and never readable or
 *           writable through custom attribute interfaces (only by explicit name from server code).
 */
static inline bool IsInternalCustomAttribute(const wchar_t *name)
{
   return (name[0] == L'$') && (name[1] == L'$');
}

/**
 * Custom attribute
 */
struct LIBNXSRV_EXPORTABLE CustomAttribute
{
   SharedString value;
   uint32_t sourceObject; // source object ID for inherited attribute
   uint32_t flags;

   CustomAttribute() : sourceObject(0), flags(0)
   {
   }

   CustomAttribute(SharedString value, uint32_t flags, uint32_t sourceObject = 0)
   {
      this->value = value;
      this->flags = flags;
      this->sourceObject = sourceObject;
   }

   /**
    * Copy value and value type flag (CAF_JSON) from another attribute, keeping all other flags
    */
   void copyValue(const CustomAttribute& src)
   {
      value = src.value;
      flags = (flags & ~CAF_JSON) | (src.flags & CAF_JSON);
   }

   /**
    * Cancel redefinition of inherited attribute. Until inherited value is restored, attribute is marked as provided by
    * its owner, so NObject::updateInheritedCustomAttribute() will always see it as outdated.
    */
   void cancelRedefinition(uint32_t ownerId)
   {
      flags &= ~CAF_REDEFINED;
      sourceObject = ownerId;
   }

   bool isInheritable() const
   {
      return (flags & CAF_INHERITABLE) > 0;
   }

   bool isRedefined() const
   {
      return (flags & CAF_REDEFINED) > 0;
   }

   bool isConflict() const
   {
      return (flags & CAF_CONFLICT) > 0;
   }


   bool isInherited() const
   {
      return sourceObject != 0;
   }

   bool isJson() const
   {
      return (flags & CAF_JSON) > 0;
   }

   json_t *valueToJson() const;
   json_t *toJson(const TCHAR *name) const;
};

/**
 * Base class for all monitoring objects
 */
class LIBNXSRV_EXPORTABLE NObject : public enable_shared_from_this<NObject>
{
private:
   SharedObjectArray<NObject> m_childList;     // Array of pointers to child objects
   SharedObjectArray<NObject> m_parentList;    // Array of pointers to parent objects

   StringObjectMap<CustomAttribute> m_customAttributes;
   Mutex m_customAttributeLock;

   CustomAttribute getCustomAttributeFromParents(const wchar_t *name, uint32_t preferredSource, bool *conflict) const;
   void setCustomAttribute(const wchar_t *name, const SharedString& value, uint32_t valueFlags, StateChange inheritable);
   void setInheritedCustomAttribute(const wchar_t *name, const SharedString& value, uint32_t valueFlags, uint32_t parent, uint32_t directParent = 0);
   void updateInheritedCustomAttribute(const wchar_t *name);
   void propagateCustomAttributeChange(const TCHAR *name, const SharedString& value, uint32_t valueFlags, uint32_t parentId);
   void propagateCustomAttributeRemove(const wchar_t *name);
   bool checkCustomAttributeInConflict(const TCHAR *name, uint32_t newParent);
   SharedObjectArray<NObject> copyChildList() const;

protected:
   uint32_t m_id;
   uuid m_guid;
   TCHAR m_name[MAX_OBJECT_NAME];

   RWLock m_rwlockParentList; // Lock for parent list
   RWLock m_rwlockChildList;  // Lock for child list

   const SharedObjectArray<NObject>& getChildList() const { return m_childList; }
   const SharedObjectArray<NObject>& getParentList() const { return m_parentList; }

   void clearChildList();
   void clearParentList();

   void addChildReference(const shared_ptr<NObject>& object);     // Add reference to child object
   void addParentReference(const shared_ptr<NObject>& object);    // Add reference to parent object

   void deleteChildReference(uint32_t objectId);  // Delete reference to child object
   void deleteParentReference(uint32_t objectId); // Delete reference to parent object

   bool isDirectChildInternal(uint32_t id) const
   {
      for(int i = 0; i < m_childList.size(); i++)
         if (m_childList.get(i)->getId() == id)
            return true;
      return false;
   }
   bool isDirectParentInternal(uint32_t id) const
   {
      for(int i = 0; i < m_parentList.size(); i++)
         if (m_parentList.get(i)->getId() == id)
            return true;
      return false;
   }

   void lockCustomAttributes() const { m_customAttributeLock.lock(); }
   void unlockCustomAttributes() const { m_customAttributeLock.unlock(); }

   void readLockParentList() const { m_rwlockParentList.readLock(); }
   void writeLockParentList() { m_rwlockParentList.writeLock(); }
   void unlockParentList() const { m_rwlockParentList.unlock(); }

   void readLockChildList() const { m_rwlockChildList.readLock(); }
   void writeLockChildList() { m_rwlockChildList.writeLock(); }
   void unlockChildList() const { m_rwlockChildList.unlock(); }

   virtual void onCustomAttributeChange(const TCHAR *name, const TCHAR *value);
   virtual bool getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const;

public:
   NObject();
   NObject(const NObject& src) = delete;
   virtual ~NObject();

   shared_ptr<NObject> self() { return shared_from_this(); }
   shared_ptr<const NObject> self() const { return shared_from_this(); }

   uint32_t getId() const { return m_id; }
   const uuid& getGuid() const { return m_guid; }
   const TCHAR *getName() const { return m_name; }

   static uint32_t getParentListChangeCount();

   bool isChild(uint32_t id) const;
   bool isDirectChild(uint32_t id) const;
   bool isParent(uint32_t id) const;
   bool isDirectParent(uint32_t id) const;

   int getChildCount() const { return m_childList.size(); }
   int getParentCount() const { return m_parentList.size(); }

   TCHAR *getCustomAttribute(const TCHAR *name, TCHAR *buffer, size_t size) const;
   CustomAttribute getInheritableCustomAttribute(const TCHAR *name) const;
   uint32_t getInheritableCustomAttributeParent(const TCHAR *name) const;
   SharedString getCustomAttribute(const TCHAR *name) const;
   TCHAR *getCustomAttributeCopy(const TCHAR *name) const;
   int32_t getCustomAttributeAsInt32(const TCHAR *key, int32_t defaultValue) const;
   uint32_t getCustomAttributeAsUInt32(const TCHAR *key, uint32_t defaultValue) const;
   int64_t getCustomAttributeAsInt64(const TCHAR *key, int64_t defaultValue) const;
   uint64_t getCustomAttributeAsUInt64(const TCHAR *key, uint64_t defaultValue) const;
   double getCustomAttributeAsDouble(const TCHAR *key, double defaultValue) const;
   bool getCustomAttributeAsBoolean(const TCHAR *key, bool defaultValue) const;

   StringMap *getCustomAttributes(bool (*filter)(const wchar_t *, const CustomAttribute *, void *) = nullptr, void *context = nullptr) const;
   StringMap *getCustomAttributes(const wchar_t *regexp) const;

   json_t *getCustomAttributesAsJson(bool (*filter)(const wchar_t *, const CustomAttribute *, void *) = nullptr, void *context = nullptr) const;

   void setCustomAttribute(const wchar_t *name, const SharedString& value, StateChange inheritable)
   {
      setCustomAttribute(name, value, 0, inheritable);
   }
   void setCustomAttribute(const wchar_t *name, const json_t *value, StateChange inheritable);
   void setCustomAttribute(const wchar_t *key, const wchar_t *value)
   {
      setCustomAttribute(key, SharedString(value), StateChange::IGNORE);
   }
   void setCustomAttribute(const wchar_t *key, int32_t value)
   {
      wchar_t buffer[32];
      setCustomAttribute(key, IntegerToString(value, buffer), StateChange::IGNORE);
   }
   void setCustomAttribute(const wchar_t *key, uint32_t value)
   {
      wchar_t buffer[32];
      setCustomAttribute(key, IntegerToString(value, buffer), StateChange::IGNORE);
   }
   void setCustomAttribute(const wchar_t *key, int64_t value)
   {
      wchar_t buffer[32];
      setCustomAttribute(key, IntegerToString(value, buffer), StateChange::IGNORE);
   }
   void setCustomAttribute(const wchar_t *key, uint64_t value)
   {
      wchar_t buffer[32];
      setCustomAttribute(key, IntegerToString(value, buffer), StateChange::IGNORE);
   }

   uint32_t setCustomAttributesFromMessage(const NXCPMessage& msg);
   void setCustomAttributesFromDatabase(DB_RESULT hResult);
   void deleteCustomAttribute(const TCHAR *name);
   NXSL_Value *getCustomAttributeForNXSL(NXSL_VM *vm, const TCHAR *name) const;
   NXSL_Value *getCustomAttributesForNXSL(NXSL_VM *vm) const;
   int getCustomAttributeSize() const { return m_customAttributes.size(); }

   template <typename C>
   EnumerationCallbackResult forEachCustomAttribute(EnumerationCallbackResult (*cb)(const TCHAR*, const CustomAttribute*, C*), C *context) const
   {
      lockCustomAttributes();
      EnumerationCallbackResult result = m_customAttributes.forEach(cb, context);
      unlockCustomAttributes();
      return result;
   }

   EnumerationCallbackResult forEachCustomAttribute(std::function<EnumerationCallbackResult (const TCHAR*, const CustomAttribute*)> cb) const
   {
      lockCustomAttributes();
      EnumerationCallbackResult result = m_customAttributes.forEach(cb);
      unlockCustomAttributes();
      return result;
   }

   StringBuffer dbgGetParentList() const;
   StringBuffer dbgGetChildList() const;

   void pruneCustomAttributes();
};

/**
 * IP routing protocols (from RFC1213-MIB)
 */
enum RoutingProtocol
{
   ROUTING_PROTOCOL_UNKNOWN = 0,
   ROUTING_PROTOCOL_OTHER = 1,
   ROUTING_PROTOCOL_LOCAL = 2,
   ROUTING_PROTOCOL_NETMGMT = 3,
   ROUTING_PROTOCOL_ICMP = 4,
   ROUTING_PROTOCOL_EGP = 5,
   ROUTING_PROTOCOL_GGP = 6,
   ROUTING_PROTOCOL_HELLO = 7,
   ROUTING_PROTOCOL_RIP = 8,
   ROUTING_PROTOCOL_IS_IS = 9,
   ROUTING_PROTOCOL_ES_IS = 10,
   ROUTING_PROTOCOL_IGRP = 11,
   ROUTING_PROTOCOL_BBN_SPF_IGP = 12,
   ROUTING_PROTOCOL_OSPF = 13,
   ROUTING_PROTOCOL_BGP = 14,
   ROUTING_PROTOCOL_IDPR = 15,
   ROUTING_PROTOCOL_EIGRP = 16,
   ROUTING_PROTOCOL_DVMRP = 17,
   ROUTING_PROTOCOL_RPL = 18,
   ROUTING_PROTOCOL_DHCP = 19
};

/**
 * IP route information
 */
struct ROUTE
{
   InetAddress destination;
   InetAddress nextHop;
   uint32_t ifIndex;
   uint32_t routeType;
   uint32_t metric;
   RoutingProtocol protocol;
};

/**
 * Routing table
 */
class LIBNXSRV_EXPORTABLE RoutingTable
{
private:
   StructArray<ROUTE> m_routes;
   time_t m_timestamp;

public:
   RoutingTable(int initialSize = 0) : m_routes(initialSize, 64)
   {
      m_timestamp = time(nullptr);
   }

   int size() const { return m_routes.size(); }
   bool isEmpty() const { return m_routes.isEmpty(); }
   const ROUTE *get(int index) const { return m_routes.get(index); }
   time_t timestamp() const { return m_timestamp; }
   void updateTimestamp() { m_timestamp = time(nullptr); }

   void add(const ROUTE& r)
   {
      m_routes.add(r);
   }

   void shrinkTo(int size)
   {
      m_routes.shrinkTo(size);
   }

   void sort()
   {
      m_routes.sort(
         [] (const void *p1, const void *p2) -> int
         {
            return -(COMPARE_NUMBERS(static_cast<const ROUTE*>(p1)->destination.getMaskBits(), static_cast<const ROUTE*>(p2)->destination.getMaskBits()));
         });
   }
};

/**
 * Information about policies installed on agent
 */
class LIBNXSRV_EXPORTABLE AgentPolicyInfo
{
private:
   bool m_newTypeFormat;
	int m_size;
	uint8_t *m_guidList;
	TCHAR **m_typeList;
   TCHAR **m_serverInfoList;
	uint64_t *m_serverIdList;
	uint8_t *m_hashList;
	int *m_version;

public:
	AgentPolicyInfo(NXCPMessage *msg);
	~AgentPolicyInfo();

	int size() { return m_size; }
	uuid getGuid(int index);
   const uint8_t *getHash(int index);
	const TCHAR *getType(int index) { return ((index >= 0) && (index < m_size)) ? m_typeList[index] : NULL; }
	const TCHAR *getServerInfo(int index) { return ((index >= 0) && (index < m_size)) ? m_serverInfoList[index] : NULL; }
	uint64_t getServerId(int index) { return ((index >= 0) && (index < m_size)) ? m_serverIdList[index] : 0; }
	int getVersion(int index) { return ((index >= 0) && (index < m_size)) ? m_version[index] : -1; }
	bool isNewTypeFormat() { return m_newTypeFormat; }
};

/**
 * Agent parameter definition
 */
class LIBNXSRV_EXPORTABLE AgentParameterDefinition
{
private:
   TCHAR *m_name;
   TCHAR *m_description;
   int m_dataType;

public:
   AgentParameterDefinition(const NXCPMessage *msg, uint32_t baseId);
   AgentParameterDefinition(const AgentParameterDefinition *src);
   AgentParameterDefinition(const TCHAR *name, const TCHAR *description, int dataType);
   ~AgentParameterDefinition();

   uint32_t fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;

   const TCHAR *getName() const { return m_name; }
   const TCHAR *getDescription() const { return m_description; }
   int getDataType() const { return m_dataType; }
};

/**
 * Agent table column definition
 */
struct AgentTableColumnDefinition
{
   TCHAR m_name[MAX_COLUMN_NAME];
   int m_dataType;

   AgentTableColumnDefinition(const AgentTableColumnDefinition *src)
   {
      _tcslcpy(m_name, src->m_name, MAX_COLUMN_NAME);
      m_dataType = src->m_dataType;
   }
};

/**
 * Agent table definition
 */
class LIBNXSRV_EXPORTABLE AgentTableDefinition
{
private:
   TCHAR *m_name;
   TCHAR *m_description;
   StringList *m_instanceColumns;
   ObjectArray<AgentTableColumnDefinition> *m_columns;

public:
   AgentTableDefinition(const NXCPMessage *msg, uint32_t baseId);
   AgentTableDefinition(const AgentTableDefinition *src);
   ~AgentTableDefinition();

   uint32_t fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;

   const TCHAR *getName() const { return m_name; }
   const TCHAR *getDescription() const { return m_description; }
};

/**
 * Agent list definition
 */
class LIBNXSRV_EXPORTABLE AgentListDefinition
{
private:
   String m_name;
   String m_description;

public:
   AgentListDefinition(const NXCPMessage& msg, uint32_t baseId) :
      m_name(msg.getFieldAsString(baseId, MAX_PARAM_NAME)), m_description(msg.getFieldAsString(baseId + 1, 512)) {}
   AgentListDefinition(const AgentListDefinition& src) : m_name(src.m_name), m_description(src.m_description) {}
   AgentListDefinition(const wchar_t *name, const wchar_t *description) : m_name(name), m_description(description) {}

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const
   {
      msg->setField(baseId, m_name);
      msg->setField(baseId + 1, m_description);
   }

   json_t *toJson() const
   {
      json_t *json = json_object();
      json_object_set_new(json, "name", json_string_t(m_name));
      json_object_set_new(json, "description", json_string_t(m_description));
      return json;
   }

   const wchar_t *getName() const { return m_name.cstr(); }
   const wchar_t *getDescription() const { return m_description.cstr(); }
};

/**
 * Agent action definition
 */
class LIBNXSRV_EXPORTABLE AgentActionDefinition
{
private:
   String m_name;
   String m_description;
   String m_command;
   bool m_isExternal;

public:
   AgentActionDefinition(const NXCPMessage& msg, uint32_t baseId) :
      m_name(msg.getFieldAsString(baseId, MAX_PARAM_NAME)), m_description(msg.getFieldAsString(baseId + 1, 512)),
      m_command(msg.getFieldAsString(baseId + 3, 1024))
   {
      m_isExternal = msg.getFieldAsBoolean(baseId + 2);
   }
   AgentActionDefinition(const wchar_t *name, const wchar_t *description, bool isExternal, const wchar_t *command) :
      m_name(name), m_description(description), m_command(command)
   {
      m_isExternal = isExternal;
   }

   const wchar_t *getName() const { return m_name.cstr(); }
   const wchar_t *getDescription() const { return m_description.cstr(); }
   const wchar_t *getCommand() const { return m_command.cstr(); }
   bool isExternal() const { return m_isExternal; }
};

/**
 * Remote file information
 */
class LIBNXSRV_EXPORTABLE RemoteFileInfo
{
private:
   TCHAR *m_name;
   uint64_t m_size;
   time_t m_mtime;
   BYTE m_hash[MD5_DIGEST_SIZE];
   uint32_t m_status;
   uint32_t m_permissions;
   TCHAR *m_ownerUser;
   TCHAR *m_ownerGroup;

public:
   RemoteFileInfo(NXCPMessage *msg, uint32_t baseId, const TCHAR *name);
   ~RemoteFileInfo();

   const TCHAR *name() const { return m_name; }
   uint32_t status() const { return m_status; }
   bool isValid() const { return m_status == ERR_SUCCESS; }
   uint64_t size() const { return m_size; }
   time_t modificationTime() const { return m_mtime; }
   const BYTE *hash() const { return m_hash; }
   const uint32_t permissions() const { return m_permissions; }
   const TCHAR *ownerUser() const { return m_ownerUser; }
   const TCHAR *ownerGroup() const { return m_ownerGroup; }
};

/**
 * Fingerprint of remote file
 */
struct RemoteFileFingerprint
{
   uint64_t size;
   uint32_t crc32;
   BYTE md5[MD5_DIGEST_SIZE];
   BYTE sha256[SHA256_DIGEST_SIZE];
   size_t dataLength;
   BYTE data[64];
};

/**
 * Information about file part
 */
struct FilePartInfo
{
   TCHAR *m_name;
   uint64_t m_offset;
   uint32_t m_size;
   BYTE m_hash[MD5_DIGEST_SIZE];

   FilePartInfo()
   {
      m_name = nullptr;
      m_size = 0;
      m_offset = 0;
      memset(m_hash, 0, sizeof(m_hash));
   }

   ~FilePartInfo()
   {
      MemFree(m_name);
   }

   bool isFoundInRemoteFiles(ObjectArray<RemoteFileInfo> *remoteFiles)
   {
      if (remoteFiles != nullptr)
      {
         for (int i = 0; i < remoteFiles->size(); i++)
         {
            RemoteFileInfo* remoteFilePart = remoteFiles->get(i);
            if (!_tcscmp(m_name, remoteFilePart->name()))
            {
               if ((m_size == static_cast<uint32_t>(remoteFilePart->size())) && !memcmp(m_hash, remoteFilePart->hash(), MD5_DIGEST_SIZE))
               {
                  return true;
               }
            }
         }
      }
      return false;
   }
};

/**
 * User session information
 */
struct LIBNXSRV_EXPORTABLE UserSession
{
   uint32_t id;
   MutableString loginName;
   MutableString sessionName;
   MutableString terminal;
   MutableString state;    // session state as reported by agent (empty if not provided)
   MutableString clientName;
   InetAddress clientAddress;
   bool connected;
   int32_t displayWidth;
   int32_t displayHeight;
   int32_t displayColorDepth;
   time_t connectTime;
   time_t loginTime;
   time_t idleTime;
   uint64_t agentPID;
   int32_t agentType;

   UserSession()
   {
      id = 0;
      connected = true;
      displayWidth = 0;
      displayHeight = 0;
      displayColorDepth = 0;
      connectTime = 0;
      loginTime = 0;
      idleTime = 0;
      agentPID = 0;
      agentType = -1;
   }

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const
   {
      msg->setField(baseId++, id);
      msg->setField(baseId++, loginName);
      msg->setField(baseId++, terminal);
      msg->setField(baseId++, connected);
      msg->setField(baseId++, clientName);
      msg->setField(baseId++, clientAddress);
      msg->setField(baseId++, displayWidth);
      msg->setField(baseId++, displayHeight);
      msg->setField(baseId++, displayColorDepth);
      msg->setFieldFromTime(baseId++, connectTime);
      msg->setFieldFromTime(baseId++, loginTime);
      msg->setFieldFromTime(baseId++, idleTime);
      msg->setField(baseId++, agentPID);
      msg->setField(baseId++, agentType);
      msg->setField(baseId++, sessionName);
   }
};

/**
 * Receiver for agent connection
 */
class AgentConnectionReceiver;

/**
 * SSH channel data callback type
 */
typedef std::function<void(const BYTE*, size_t, bool)> SSHChannelDataCallback;

struct SSHChannelCallbackIndexEntry;

/**
 * SSH channel callback index
 */
class LIBNXSRV_EXPORTABLE SSHChannelCallbackIndex
{
private:
   SSHChannelCallbackIndexEntry *m_data;

public:
   SSHChannelCallbackIndex()
   {
      m_data = nullptr;
   }
   ~SSHChannelCallbackIndex();

   void add(uint32_t id, SSHChannelDataCallback handler);
   void remove(uint32_t id);
   SSHChannelDataCallback get(uint32_t id);
};

/**
 * Agent connection
 */
class LIBNXSRV_EXPORTABLE AgentConnection : public enable_shared_from_this<AgentConnection>
{
   friend class AgentConnectionReceiver;

private:
   shared_ptr<AgentConnectionReceiver> m_receiver;
   uint32_t m_debugId;
   InetAddress m_addr;
   int m_nProtocolVersion;
   uint32_t m_peerCapabilities;
   bool m_controlServer;
   bool m_masterServer;
   char m_secret[MAX_SECRET_LENGTH];
   time_t m_tLastCommandTime;
   shared_ptr<AbstractCommChannel> m_channel;
   VolatileCounter m_requestId;
   uint32_t m_commandTimeout;
   uint32_t m_connectionTimeout;
   uint32_t m_connectionRetries;
	uint32_t m_recvTimeout;
   MsgWaitQueue m_messageWaitQueue;
   bool m_isConnected;
   Mutex m_mutexDataLock;
   Mutex m_mutexSocketWrite;
   bool m_useProxy;
   InetAddress m_proxyAddr;
   uint16_t m_port;
   uint16_t m_proxyPort;
   char m_proxySecret[MAX_SECRET_LENGTH];
	int m_hCurrFile;
	StreamCompressor *m_fileDecompressor;
	TCHAR m_currentFileName[MAX_PATH];
	uint32_t m_downloadRequestId;
	time_t m_downloadActivityTimestamp;
	uint32_t m_downloadInactivityTimeout;
	Condition m_condFileDownload;
	bool m_fileDownloadSucceeded;
	std::function<void (size_t)> m_downloadProgressCallback;
	bool m_deleteFileOnDownloadFailure;
   std::function<void (NXCPMessage*)> m_sendToClientMessageCallback;
	bool m_fileUploadInProgress;
	bool m_fileUpdateConnection;
	bool m_agentSupportsTrapAck;
	bool m_allowCompression;
	VolatileCounter m_bulkDataProcessing;
	SSHChannelCallbackIndex m_sshChannelHandlers;
   RWLock m_sshChannelLock;   // held for read while a handler is being invoked, so removal waits for in-flight calls

   uint32_t setupEncryption(RSA_KEY serverKey);
   uint32_t authenticate(BOOL bProxyData);
   uint32_t setupProxyConnection();
   uint32_t prepareFileDownload(const TCHAR *fileName, uint32_t rqId, bool append, std::function<void (size_t)> downloadProgressCallback, std::function<void (NXCPMessage*)> fileResendCallback);
   void resetFileDownload();
   void processFileData(NXCPMessage *msg);
   void processFileTransferAbort(NXCPMessage *msg);

   void processCollectedDataCallback(NXCPMessage *msg);
   void onDataPushCallback(NXCPMessage *msg);
   void onFileMonitoringDataCallback(NXCPMessage *msg);
   void onSnmpTrapCallback(NXCPMessage *msg);
   void onTrapCallback(NXCPMessage *msg);
   void onSyslogMessageCallback(NXCPMessage *msg);
   void onWindowsEventCallback(NXCPMessage *msg);
   void onNotifyCallback(NXCPMessage *msg);
   void postMessageCallback(NXCPMessage *msg);
   void postRawMessageCallback(NXCP_MESSAGE *msg);
   void getSshKeysCallback(NXCPMessage *msg);

   InterfaceList *parseInterfaceTable(Table *data);
   InterfaceList *parseInterfaceList(StringList *data);

protected:
   virtual shared_ptr<AbstractCommChannel> createChannel();
   virtual void onTrap(NXCPMessage *pMsg);
   virtual void onSyslogMessage(const NXCPMessage& msg);
   virtual void onWindowsEvent(const NXCPMessage& msg);
   virtual void onDataPush(NXCPMessage *msg);
   virtual void onFileMonitoringData(NXCPMessage *msg);
   virtual void onSnmpTrap(NXCPMessage *pMsg);
   virtual void onNotify(NXCPMessage *msg);
   virtual void onFileDownload(bool success);
   virtual void onDisconnect();
   virtual uint32_t processCollectedData(NXCPMessage *msg);
   virtual uint32_t processBulkCollectedData(NXCPMessage *request, NXCPMessage *response);
   virtual bool processCustomMessage(NXCPMessage *pMsg);
   virtual void processTcpProxyData(uint32_t channelId, const void *data, size_t size, bool errorIndicator);
   virtual void processSSHChannelData(uint32_t channelId, const void *data, size_t size, bool errorIndicator);
   virtual void getSshKeys(NXCPMessage *msg, NXCPMessage *response);

   const InetAddress& getIpAddr() const { return m_addr; }

	void debugPrintf(int level, const TCHAR *format, ...);

   void lock() { m_mutexDataLock.lock(); }
   void unlock() { m_mutexDataLock.unlock(); }
	shared_ptr<NXCPEncryptionContext> acquireEncryptionContext();
   shared_ptr<AbstractCommChannel> acquireChannel();

public:
   AgentConnection(const InetAddress& addr, uint16_t port = AGENT_LISTEN_PORT, const TCHAR *secret = nullptr, bool allowCompression = true);
   virtual ~AgentConnection();

   shared_ptr<AgentConnection> self() { return shared_from_this(); }
   shared_ptr<const AgentConnection> self() const { return shared_from_this(); }

   bool connect(RSA_KEY serverKey, uint32_t *error = nullptr, uint32_t *socketError = nullptr, uint64_t serverId = 0);
   void disconnect();

   bool isConnected() const { return m_isConnected; }
   time_t getLastCommandTime() const { return m_tLastCommandTime; }
   bool isProxyMode() { return m_useProxy; }
	int getProtocolVersion() const { return m_nProtocolVersion; }
	bool isTlsTunnelSupported() const { return (m_peerCapabilities & NXCP_CAP_TLS_TUNNEL) != 0; }
	bool isControlServer() const { return m_controlServer; }
	bool isMasterServer() const { return m_masterServer; }
	bool isCompressionAllowed() const { return m_allowCompression && (m_nProtocolVersion >= 4); }
	bool isFileUpdateConnection() const { return m_fileUpdateConnection; }
	bool isTrapAckSupported() const { return m_agentSupportsTrapAck; }

   bool sendMessage(NXCPMessage *msg);
   void postMessage(NXCPMessage *msg);
   bool sendRawMessage(NXCP_MESSAGE *msg);
   void postRawMessage(NXCP_MESSAGE *msg);

   // Traffic accounting hooks, called with number of bytes transferred over communication channel
   virtual void onBytesSent(size_t numBytes) { }
   virtual void onBytesReceived(size_t numBytes) { }

   NXCPMessage *waitForMessage(uint16_t code, uint32_t id, uint32_t timeout) { return m_messageWaitQueue.waitForMessage(code, id, timeout); }
   uint32_t waitForRCC(uint32_t requestId, uint32_t timeout);

   uint32_t setServerCapabilities();
   uint32_t setServerId(uint64_t serverId);
   uint32_t enableTraps();
   uint32_t enableFileUpdates();
   uint32_t setEnvironmentVariables(const StringMap& variables);
   uint32_t setComponentToken(const char *component, uint32_t expirationTime, const char *secret);

   shared_ptr<ArpCache> getArpCache();
   InterfaceList *getInterfaceList();
   shared_ptr<RoutingTable> getRoutingTable(size_t limit = 0);
   uint32_t getParameter(const TCHAR *param, TCHAR *buffer, size_t size);
   uint32_t getList(const TCHAR *param, StringList **list);
   uint32_t getTable(const TCHAR *param, Table **table);
   uint32_t queryWebService(WebServiceRequestType requestType, const TCHAR *url, HttpRequestMethod httpRequestMethod, const TCHAR *requestData,
         uint32_t requestTimeout, uint32_t retentionTime, const TCHAR *login, const TCHAR *password, WebServiceAuthType authType,
         const StringMap& headers, const StringList& pathList, bool verifyCert, bool verifyHost, bool followLocation, bool forcePlainTextParser, void *results);
   uint32_t queryWebServiceParameters(const TCHAR *url, HttpRequestMethod httpRequestMethod, const TCHAR *requestData, uint32_t requestTimeout,
         uint32_t retentionTime, const TCHAR *login, const TCHAR *password, WebServiceAuthType authType, const StringMap& headers,
         const StringList& parameters, bool verifyCert, bool verifyHost, bool followLocation, bool forcePlainTextParser, StringMap *results);
   uint32_t queryWebServiceList(const TCHAR *url, HttpRequestMethod httpRequestMethod, const TCHAR *requestData, uint32_t requestTimeout,
         uint32_t retentionTime, const TCHAR *login, const TCHAR *password, WebServiceAuthType authType, const StringMap& headers,
         const TCHAR *path, bool verifyCert, bool verifyHost, bool followLocation, bool forcePlainTextParser, StringList *results);
   uint32_t nop();
   bool suspendReceiver();
   void resumeReceiver();
   uint32_t getRemoteSystemTime(int64_t *remoteTime, int32_t *offset = nullptr, uint32_t *roundtripTime = nullptr, bool *allowSync = nullptr);
   uint32_t synchronizeTime();
   uint32_t executeCommand(const wchar_t *command, const StringList &args, bool withOutput = false,
         void (*outputCallback)(ActionCallbackEvent, const void*, void*) = nullptr, void *context = nullptr, bool utf8Output = false);
   uint32_t changeFileOwner(const TCHAR *file, bool allowPathExpansion, const TCHAR *newOwner, const TCHAR *newGroup);
   uint32_t changeFilePermissions(const TCHAR *file, bool allowPathExpansion, uint32_t permissions, const TCHAR *newOwner, const TCHAR *newGroup);
   uint32_t getFileSetInfo(const StringList &fileSet, bool allowPathExpansion, ObjectArray<RemoteFileInfo> **info);
   uint32_t getFileFingerprint(const TCHAR *file, RemoteFileFingerprint *fp);
   uint32_t uploadFile(const TCHAR *localFile, const TCHAR *destinationFile = nullptr, bool allowPathExpansion = false,
         std::function<void (size_t)> progressCallback = nullptr, NXCPStreamCompressionMethod compMethod = NXCP_STREAM_COMPRESSION_NONE,
         uint32_t bandwidthLimit = 0);
   uint32_t downloadFile(const TCHAR *localFile, const TCHAR *destinationFile = nullptr, bool allowPathExpansion = false,
         std::function<void (size_t)> progressCallback = nullptr, NXCPStreamCompressionMethod compMethod = NXCP_STREAM_COMPRESSION_NONE);
   uint32_t cancelFileMonitoring(const TCHAR *agentFileId);
   uint32_t startUpgrade(const TCHAR *pkgName, uint32_t transferId = 0, const TCHAR *localPackageFile = nullptr);
   uint32_t uploadAgentUpgradePackage(const TCHAR *localFile, uint32_t *transferId,
         std::function<void (size_t)> progressCallback = nullptr, uint32_t bandwidthLimit = 0);
   uint32_t installPackage(const TCHAR *pkgName, const TCHAR *pkgType, const TCHAR *command, uint32_t timeout, uint32_t *exitCode);
   uint32_t checkNetworkService(uint32_t *status, const InetAddress& addr, int serviceType, uint16_t port = 0, uint16_t proto = 0,
         const TCHAR *serviceRequest = nullptr, const TCHAR *serviceResponse = nullptr, uint32_t *responseTime = nullptr);
   uint32_t getSupportedParameters(ObjectArray<AgentParameterDefinition> **paramList, ObjectArray<AgentListDefinition> **listList, ObjectArray<AgentTableDefinition> **tableList);
   uint32_t getActionList(ObjectArray<AgentActionDefinition> **actionList);
   uint32_t readConfigFile(char **content);
   uint32_t readEffectiveConfig(char **content);
   uint32_t writeConfigFile(const char *content);
   uint32_t getPolicyInventory(AgentPolicyInfo **info);
   uint32_t uninstallPolicy(const uuid& guid);
   uint32_t getUserSessions(ObjectArray<UserSession> **sessions);
   uint32_t takeScreenshot(const TCHAR *sessionName, BYTE **data, size_t *size);
   uint32_t getAgentLogFile(const TCHAR *localFile, uint64_t sizeLimit);
   TCHAR *getHostByAddr(const InetAddress& ipAddr, TCHAR *buffer, size_t bufLen);
   uint32_t setupTcpProxy(const InetAddress& ipAddr, uint16_t port, uint32_t *channelId);
   uint32_t closeTcpProxy(uint32_t channelId);

   uint32_t openSSHChannel(const InetAddress& target, uint16_t port, const TCHAR *user, const TCHAR *password, uint32_t keyId, const char *terminalType, int columns, int rows, SSHChannelDataCallback dataHandler, uint32_t *channelId);
   uint32_t sendSSHChannelData(uint32_t channelId, const BYTE *data, size_t size);
   uint32_t resizeSSHChannel(uint32_t channelId, int columns, int rows);
   uint32_t closeSSHChannel(uint32_t channelId);
   void setSSHChannelDataHandler(uint32_t channelId, SSHChannelDataCallback handler);
   void removeSSHChannelDataHandler(uint32_t channelId);
   uint32_t executeSSHCommand(const InetAddress& addr, uint16_t port, const TCHAR *login, const TCHAR *password, uint32_t keyId, const char *command, ByteStream *output);

   uint32_t getAITools(char **schema);
   uint32_t executeAITool(const char *toolName, const char *jsonParams, char **jsonResult, uint32_t *executionTime = nullptr);

   uint32_t generateRequestId() { return (uint32_t)InterlockedIncrement(&m_requestId); }
	NXCPMessage *customRequest(NXCPMessage *request, const TCHAR *recvFile = nullptr, bool append = false,
	         std::function<void (size_t)> downloadProgressCallback = nullptr,
	         std::function<void (NXCPMessage*)> fileResendCallback = nullptr);

   void setConnectionTimeout(uint32_t timeout) { m_connectionTimeout = MAX(timeout, 100); }
	uint32_t getConnectionTimeout() const { return m_connectionTimeout; }
   void setConnectionRetries(uint32_t retries) { m_connectionRetries = MIN(retries, 100); }
   uint32_t getConnectionRetries() const { return m_connectionRetries; }
   void setCommandTimeout(uint32_t timeout) { m_commandTimeout = MAX(timeout, 500); }
   uint32_t getCommandTimeout() const { return m_commandTimeout; }
   void setRecvTimeout(uint32_t timeout) { m_recvTimeout = MAX(timeout, 1800000); }
   void setProxy(const InetAddress& addr, uint16_t port = AGENT_LISTEN_PORT, const TCHAR *secret = nullptr);
   void setPort(uint16_t port) { m_port = port; }
   void setSharedSecret(const TCHAR *secret);

   void setDeleteFileOnDownloadFailure(bool flag) { m_deleteFileOnDownloadFailure = flag; }
   void setFileDownloadInactivityTimeout(uint32_t timeout) { m_downloadInactivityTimeout = timeout; }
   uint32_t cancelFileDownload();
};

/**
 * Proxy SNMP transport
 */
class LIBNXSRV_EXPORTABLE SNMP_ProxyTransport : public SNMP_Transport
{
protected:
	shared_ptr<AgentConnection> m_agentConnection;
	NXCPMessage *m_response;
	InetAddress m_ipAddr;
	uint16_t m_port;
	bool m_waitForResponse;
	TCHAR m_debugId[64];

public:
	SNMP_ProxyTransport(const shared_ptr<AgentConnection>& conn, const InetAddress& ipAddr, uint16_t port);
	virtual ~SNMP_ProxyTransport();

   virtual int readMessage(SNMP_PDU **pdu, uint32_t timeout = INFINITE, struct sockaddr *sender = nullptr,
            socklen_t *addrSize = nullptr, SNMP_SecurityContext (*contextFinder)(struct sockaddr *, socklen_t) = nullptr) override;
   virtual int sendMessage(SNMP_PDU *pdu, uint32_t timeout) override;
   virtual InetAddress getPeerIpAddress() override;
   virtual uint16_t getPort() override;
   virtual bool isProxyTransport() override;

   void setWaitForResponse(bool wait) { m_waitForResponse = wait; }
};

/**
 * Modbus device identification data
 */
struct ModbusDeviceIdentification
{
   TCHAR vendorName[256];
   TCHAR productCode[256];
   TCHAR revision[256];
   TCHAR vendorURL[256];
   TCHAR productName[256];
   TCHAR modelName[256];
   TCHAR userApplicationName[256];
};

/**
 * Modbus operation completion status codes
 */
enum ModbusOperationStatus
{
   MODBUS_STATUS_SUCCESS = 0,
   MODBUS_STATUS_COMM_FAILURE = 1,
   MODBUS_STATUS_PROTOCOL_ERROR = 2,
   MODBUS_STATUS_TIMEOUT = 3
};

/**
 * Get text message from MODBUS operation completion status
 */
const TCHAR LIBNXSRV_EXPORTABLE *GetModbusStatusText(ModbusOperationStatus status);

/**
 * Generic MODBUS transport (base class for actual implementation)
 */
class LIBNXSRV_EXPORTABLE ModbusTransport
{
protected:
   InetAddress m_ipAddress;
   uint16_t m_port;
   uint16_t m_unitId;

public:
   ModbusTransport(const InetAddress& address, uint16_t port, uint16_t unitId) : m_ipAddress(address)
   {
      m_port = port;
      m_unitId = unitId;
   }
   virtual ~ModbusTransport() = default;

   virtual ModbusOperationStatus checkConnection() = 0;
   virtual ModbusOperationStatus readDeviceIdentification(ModbusDeviceIdentification *deviceId) = 0;
   virtual ModbusOperationStatus readHoldingRegisters(int address, const TCHAR *conversion, TCHAR *value) = 0;
   virtual ModbusOperationStatus readInputRegisters(int address, const TCHAR *conversion, TCHAR *value) = 0;
   virtual ModbusOperationStatus readCoil(int address, TCHAR *value) = 0;
   virtual ModbusOperationStatus readDiscreteInput(int address, TCHAR *value) = 0;
};

#if WITH_MODBUS

/**
 * Direct (non-proxied) MODBUS transport
 */
class LIBNXSRV_EXPORTABLE ModbusDirectTransport : public ModbusTransport
{
public:
   ModbusDirectTransport(const InetAddress& ipAddress, uint16_t port, uint16_t unitId) : ModbusTransport(ipAddress, port, unitId) { }

   virtual ModbusOperationStatus checkConnection() override;
   virtual ModbusOperationStatus readDeviceIdentification(ModbusDeviceIdentification *deviceId) override;
   virtual ModbusOperationStatus readHoldingRegisters(int address, const TCHAR *conversion, TCHAR *value) override;
   virtual ModbusOperationStatus readInputRegisters(int address, const TCHAR *conversion, TCHAR *value) override;
   virtual ModbusOperationStatus readCoil(int address, TCHAR *value) override;
   virtual ModbusOperationStatus readDiscreteInput(int address, TCHAR *value) override;
};

/**
 * Proxy MODBUS transport
 */
class LIBNXSRV_EXPORTABLE ModbusProxyTransport : public ModbusTransport
{
private:
   shared_ptr<AgentConnection> m_agentConnection;

   ModbusOperationStatus readMetricFromAgent(const TCHAR *metric, TCHAR *value);

public:
   ModbusProxyTransport(const shared_ptr<AgentConnection>& agentConnection, const InetAddress& ipAddress, uint16_t port, uint16_t unitId) : ModbusTransport(ipAddress, port, unitId), m_agentConnection(agentConnection) { }

   virtual ModbusOperationStatus checkConnection() override;
   virtual ModbusOperationStatus readDeviceIdentification(ModbusDeviceIdentification *deviceId) override;
   virtual ModbusOperationStatus readHoldingRegisters(int address, const TCHAR *conversion, TCHAR *value) override;
   virtual ModbusOperationStatus readInputRegisters(int address, const TCHAR *conversion, TCHAR *value) override;
   virtual ModbusOperationStatus readCoil(int address, TCHAR *value) override;
   virtual ModbusOperationStatus readDiscreteInput(int address, TCHAR *value) override;
};

#endif   /* WITH_MODBUS */

/**
 * SSH driver hints for interactive CLI sessions
 */
struct LIBNXSRV_EXPORTABLE SSHDriverHints
{
   const char *promptPattern;           // Regex for command prompt
   const char *enabledPromptPattern;    // Regex for privileged prompt
   const char *enableCommand;           // "enable" or equivalent
   const char *enablePromptPattern;     // "Password:" pattern
   const char *paginationDisableCmd;    // "terminal length 0"
   const char *paginationPrompt;        // "--More--" pattern
   const char *paginationContinue;      // " " (space)
   const char *exitCommand;             // "exit"
   const char *testCommand;             // Command for testing command/exec mode
   const char *testCommandPattern;      // Expected pattern in test command output
   const char *terminalType;            // Terminal type for PTY (e.g., "xterm", "vt100", "dumb")
   const char *errorPattern;            // Regex matching device error responses (nullptr = no error detection)
   bool charByCharEcho;                 // Device echoes each character on a separate line (e.g., MikroTik)
   uint32_t commandTimeout;             // Default timeout (ms)
   uint32_t connectTimeout;             // Connection timeout (ms)

   SSHDriverHints()
   {
      promptPattern = "[>$]\\s*$";
      enabledPromptPattern = "#\\s*$";
      enableCommand = nullptr;
      enablePromptPattern = nullptr;
      paginationDisableCmd = nullptr;
      paginationPrompt = "-+[Mm][Oo][Rr][Ee]-+";
      paginationContinue = " ";
      exitCommand = "exit";
      testCommand = "echo netxms_test_12345";
      testCommandPattern = "netxms_test_12345";
      terminalType = "vt100";
      errorPattern = nullptr;
      charByCharEcho = false;
      commandTimeout = 30000;
      connectTimeout = 10000;
   }
};

class SSHInteractiveChannel;

/**
 * Interactive SSH channel with server-side parsing
 */
class LIBNXSRV_EXPORTABLE SSHInteractiveChannel : public enable_shared_from_this<SSHInteractiveChannel>
{
private:
   shared_ptr<AgentConnection> m_agentConn;
   uint32_t m_channelId;
   SSHDriverHints m_hints;

   // Prompt detection
   void *m_promptRegex;
   void *m_promptRegexW;
   void *m_enabledPromptRegex;
   void *m_enabledPromptRegexW;
   void *m_paginationRegex;
   void *m_errorRegex;

   // State
   bool m_connected;
   bool m_privileged;
   uint32_t m_lastError;
   MutableString m_lastErrorMessage;

   // Data buffer (receives async data from agent)
   ByteStream m_buffer;
   Mutex m_bufferLock;
   Condition m_dataReceived;

   // Internal methods
   bool execute(const char *command, uint32_t timeout);
   bool waitForPrompt(uint32_t timeout);
   bool checkPromptMatch();
   void processIncomingData();
   void respondToTerminalQueries(const BYTE *data, size_t size);
   void removeControlCharacters() { m_buffer.removeTerminalControlCharacters(); }
   void collapseCharacterByCharacterOutput();
   bool handlePagination();
   StringList *parseOutput(const char *sentCommand);
   void parseOutput(const char *sentCommand, ByteStream *output);
   bool isCommandEcho(const wchar_t *line, const char *command);
   bool scanForDeviceError(const char *sentCommand, MutableString *errorText);

public:
   SSHInteractiveChannel(const shared_ptr<AgentConnection>& conn, const SSHDriverHints& hints);
   ~SSHInteractiveChannel();

   /**
    * Open interactive channel to given target through the agent. Object must be owned by shared_ptr.
    * Returns agent error code.
    */
   uint32_t open(const InetAddress& target, uint16_t port, const TCHAR *login, const TCHAR *password, uint32_t keyId, int columns, int rows);

   /**
    * Callback for incoming data from agent
    */
   void onDataReceived(const BYTE *data, size_t size, bool errorIndicator);

   /**
    * Wait for initial prompt after connection
    */
   bool waitForInitialPrompt()
   {
      return waitForPrompt(m_hints.connectTimeout);
   }

   /**
    * Disable pagination (best effort)
    */
   void disablePagination()
   {
      if (m_hints.paginationDisableCmd != nullptr)
         execute(m_hints.paginationDisableCmd, 5000);
   }

   /**
    * Execute command and return output as string list
    */
   StringList *executeCommand(const char *command, uint32_t timeout = 0)
   {
      return execute(command, timeout) ? parseOutput(command) : nullptr;
   }

   /**
    * Execute command and write output into byte stream
    */
   bool executeCommand(const char *command, ByteStream *output, uint32_t timeout = 0)
   {
      if (!execute(command, timeout))
         return false;
      parseOutput(command, output);
      return true;
   }

   /**
    * Feed configuration command units to device one by one. Each unit (which may contain embedded
    * newlines for multi-line constructs such as banners) is sent as a whole, then the channel waits
    * for the next prompt and scans the device response against the error pattern from driver hints.
    * On failure appends 1-based unit number, command text, and failure details to error log.
    * Returns false on first device error, timeout, or connection loss.
    */
   bool feedConfigurationLines(const StringList& commands, StringBuffer *errorLog,
         const std::function<void (int, int)>& progressCallback = std::function<void (int, int)>(),
         uint32_t perLineTimeout = 0);

   /**
    * Apply configuration to device: enter configuration mode, feed command units one by one
    * (see feedConfigurationLines), leave configuration mode, and save running configuration.
    * Requires privileged mode. Configuration mode is always left, even after failure, but
    * configuration is never saved when any command was rejected. On failure appends details
    * to error log.
    */
   bool applyConfiguration(const StringList& commands, const char *enterConfigModeCommand, const char *exitConfigModeCommand,
         const char *saveCommand, StringBuffer *errorLog, const std::function<void (int, int)>& progressCallback);

   /**
    * Escalate to privileged mode
    */
   bool escalatePrivilege(const TCHAR *enablePassword);

   /**
    * Check if in privileged mode
    */
   bool isPrivileged() const { return m_privileged; }

   /**
    * Check if connected
    */
   bool isConnected() const { return m_connected; }

   /**
    * Get channel ID
    */
   uint32_t getChannelId() const { return m_channelId; }

   /**
    * Close channel
    */
   void close();

   /**
    * Error information
    */
   uint32_t getLastError() const { return m_lastError; }
   const wchar_t *getLastErrorMessage() const { return m_lastErrorMessage.cstr(); }
};

/**
 * Convert IOS-style configuration text into list of command units suitable for
 * SSHInteractiveChannel::feedConfigurationLines. Drops empty lines, comment lines (starting
 * with given comment character), and "show running-config" preamble lines. Multi-line banner
 * definitions are grouped into single units.
 */
void LIBNXSRV_EXPORTABLE PrepareConfigCommands(const ByteStream& config, char commentChar, StringList *commands);

/**
 * ISC flags
 */
#define ISCF_IS_CONNECTED        ((uint32_t)0x00000001)
#define ISCF_REQUIRE_ENCRYPTION  ((uint32_t)0x00000002)

/**
 * Inter-server connection (ISC)
 */
class LIBNXSRV_EXPORTABLE ISC
{
private:
	uint32_t m_flags;
   InetAddress m_addr;
	uint16_t m_port;
   SOCKET m_socket;
   int m_protocolVersion;
   SocketMessageReceiver *m_messageReceiver;
	VolatileCounter m_requestId;
	uint32_t m_recvTimeout;
   MsgWaitQueue *m_msgWaitQueue;
   Mutex m_mutexDataLock;
   Mutex m_socketLock;
   THREAD m_hReceiverThread;
   shared_ptr<NXCPEncryptionContext> m_ctx;
   uint32_t m_commandTimeout;

   void receiverThread();

protected:
   uint32_t setupEncryption(RSA_KEY serverKey);
   uint32_t connectToService(uint32_t service);

   void lock() { m_mutexDataLock.lock(); }
   void unlock() { m_mutexDataLock.unlock(); }

   virtual void printMessage(const TCHAR *format, ...);
   virtual bool onMessage(NXCPMessage *msg);

public:
   ISC();
   ISC(const InetAddress& addr, uint16_t port = NETXMS_ISC_PORT);
   virtual ~ISC();

   uint32_t connect(uint32_t service, RSA_KEY serverKey = nullptr, bool requireEncryption = false);
   void disconnect();
   bool connected() { return m_flags & ISCF_IS_CONNECTED; }

   bool sendMessage(NXCPMessage *msg);
   NXCPMessage *waitForMessage(uint16_t code, uint32_t id, uint32_t timeout) { return m_msgWaitQueue->waitForMessage(code, id, timeout); }
   uint32_t waitForRCC(uint32_t rqId, uint32_t timeOut);
   uint32_t generateMessageId() { return static_cast<uint32_t>(InterlockedIncrement(&m_requestId)); }

   uint32_t nop();
   bool sendFile(uint32_t requestId, const TCHAR *fileName);
};

/**
 * Server command line tool definition
 */
struct ServerCommandLineTool
{
#ifdef _WIN32
   wchar_t **argv;
#else
   char **argv;
#endif
   int argc;
   const wchar_t *displayName;
   const wchar_t *mainHelpText;
   const char *additionalOptions;
   bool (*parseAdditionalOptionCb)(const char, const wchar_t*);
   bool (*isArgMissingCb)(int);
   int (*executeCommandCb)(AgentConnection*, int, wchar_t**, int, RSA_KEY);
};

/**
 * Execute server command line tool
 */
int LIBNXSRV_EXPORTABLE ExecuteServerCommandLineTool(ServerCommandLineTool *tool);

const TCHAR LIBNXSRV_EXPORTABLE *AgentErrorCodeToText(uint32_t err);
uint32_t LIBNXSRV_EXPORTABLE AgentErrorToRCC(uint32_t err);

void LIBNXSRV_EXPORTABLE ApplyQueryRowLimit(StringBuffer& query, int limit);
void LIBNXSRV_EXPORTABLE DisableAgentConnections();

const wchar_t LIBNXSRV_EXPORTABLE *ISCErrorCodeToText(uint32_t code);

/**
 * Firmware version scheme: canonical form of version string and comparison rules
 */
enum class FirmwareVersionScheme
{
   EXACT = 0,     // Vendor's version string as is; equality only, no ordering
   INTDOT = 1,    // Dot-separated integers compared numerically
   SEMVER = 2,    // Semantic Versioning 2.0.0
   JUNOS = 3,     // Juniper Junos OS: <maj>.<min><T><n>[-S<s>|-D<d>][.<respin>]
   ROUTEROS = 4   // MikroTik RouterOS and RouterBOOT: dot-separated integers with optional beta<n> / rc<n>
};

/**
 * Result of firmware version comparison
 */
enum class FirmwareVersionOrder
{
   LESS = 0,
   EQUAL = 1,
   GREATER = 2,
   INCOMPARABLE = 3
};

/**
 * Configuration dialect: how stored device configuration text is split into lines and blocks
 */
enum class ConfigDialect
{
   NONE = 0,      // Structure of configuration is not known
   INDENT = 1,    // Hierarchy by indentation
   JUNOS = 2,     // Juniper Junos OS: brace-form configuration is converted to "set" lines
   ROUTEROS = 3,  // MikroTik RouterOS export: "/path" header lines open blocks
   FLAT = 4       // No hierarchy, every line is top level
};

/**
 * Firmware platform: firmware or operating system product line whose versions are comparable with one scheme
 */
struct FirmwarePlatform
{
   const wchar_t *id;      // Platform ID (lowercase ASCII letters, digits and hyphen)
   const wchar_t *vendor;  // Vendor ID, empty string if platform is not bound to single vendor
   const wchar_t *name;    // Display name
   FirmwareVersionScheme scheme;
   ConfigDialect configDialect;   // Dialect of device configuration on this platform
};

const FirmwarePlatform LIBNXSRV_EXPORTABLE *FindFirmwarePlatform(const wchar_t *id);
StructArray<FirmwarePlatform> LIBNXSRV_EXPORTABLE GetFirmwarePlatforms();
void LIBNXSRV_EXPORTABLE SetImportedFirmwarePlatforms(const StructArray<FirmwarePlatform>& platforms, StringSet *changed);
bool LIBNXSRV_EXPORTABLE ParseFirmwareVersionSchemeName(const wchar_t *name, FirmwareVersionScheme *scheme);
const wchar_t LIBNXSRV_EXPORTABLE *FirmwareVersionSchemeName(FirmwareVersionScheme scheme);
const wchar_t LIBNXSRV_EXPORTABLE *ConfigDialectName(ConfigDialect dialect);
bool LIBNXSRV_EXPORTABLE ParseConfigDialectName(const wchar_t *name, ConfigDialect *dialect);

bool LIBNXSRV_EXPORTABLE IsValidFirmwareVersion(FirmwareVersionScheme scheme, const wchar_t *version);
FirmwareVersionOrder LIBNXSRV_EXPORTABLE CompareFirmwareVersions(FirmwareVersionScheme scheme, const wchar_t *a, const wchar_t *b);

bool LIBNXSRV_EXPORTABLE NormalizeCiscoFirmwareVersion(const wchar_t *sysDescr, wchar_t *version, size_t size, const wchar_t **platform);
bool LIBNXSRV_EXPORTABLE NormalizeExactFirmwareVersion(const wchar_t *raw, wchar_t *version, size_t size);
bool LIBNXSRV_EXPORTABLE NormalizeIntDotFirmwareVersion(const wchar_t *raw, wchar_t *version, size_t size);
bool LIBNXSRV_EXPORTABLE NormalizeJunosFirmwareVersion(const wchar_t *raw, wchar_t *version, size_t size, bool *evolved);
bool LIBNXSRV_EXPORTABLE NormalizeRouterOSFirmwareVersion(const wchar_t *raw, wchar_t *version, size_t size);

/**
 * Size of Ed25519 key in raw form (private and public keys have the same size)
 */
#define ED25519_KEY_SIZE         32

/**
 * Size of Ed25519 signature
 */
#define ED25519_SIGNATURE_SIZE   64

bool LIBNXSRV_EXPORTABLE Ed25519GenerateKey(BYTE *privateKey, BYTE *publicKey);
bool LIBNXSRV_EXPORTABLE Ed25519Sign(const BYTE *privateKey, const void *data, size_t size, BYTE *signature);
bool LIBNXSRV_EXPORTABLE Ed25519Verify(const BYTE *publicKey, const void *data, size_t size, const BYTE *signature);

/**
 * Variables
 */
extern LIBNXSRV_EXPORTABLE VolatileCounter64 g_flags;
extern LIBNXSRV_EXPORTABLE CodeLookupElement g_dciDataTypeNames[];
extern LIBNXSRV_EXPORTABLE ThreadPool *g_agentConnectionThreadPool;
extern LIBNXSRV_EXPORTABLE int g_dbSyntax;

/**
 * Helper functions for checking server flags
 */
static inline bool IsStandalone()
{
	return !(g_flags & AF_DAEMON) ? true : false;
}

static inline bool IsZoningEnabled()
{
	return (g_flags & AF_ENABLE_ZONING) ? true : false;
}

#endif   /* _nxsrvapi_h_ */
