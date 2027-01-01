/*
** NetXMS - Network Management System
** Common defines for client library and server
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: nxcldefs.h
**
**/

#ifndef _nxcldefs_h_
#define _nxcldefs_h_

#include <nxlog.h>
#include <uuid.h>

/**
 * Some constants
 */
#define MAX_COMMUNITY_LENGTH        128
#define MAX_OID_LENGTH              1024
#define MAX_EVENT_MSG_LENGTH        2000
#define MAX_EVENT_NAME              64
#define MAX_USERTAG_LENGTH          64
#define MAX_SESSION_NAME            256
#define MAX_USER_NAME               64
#define MAX_USER_FULLNAME           128
#define MAX_USER_DESCR              256
#define MAX_ITEM_NAME               1024
#define MAX_DCI_TAG_LENGTH          64
#define MAX_INSTANCE_LEN            1024
#define MAX_STRING_VALUE            256
#define MAX_USERVAR_NAME_LENGTH     128
#define MAX_AGENT_VERSION_LEN       64
#define MAX_PLATFORM_NAME_LEN       64
#define MAX_PACKAGE_NAME_LEN        64
#define MAX_POLICY_TYPE_LEN         32
#define MAX_NODE_SUBTYPE_LENGTH     128
#define MAX_HYPERVISOR_TYPE_LENGTH  32
#define MAX_HYPERVISOR_INFO_LENGTH  256
#define GROUP_EVERYONE              ((uint32_t)0x40000000)
#define INVALID_UID                 ((uint32_t)0xFFFFFFFF)
#define OBJECT_STATUS_COUNT         9
#define MAX_RCPT_ADDR_LEN           256
#define MAX_EMAIL_SUBJECT_LEN       256
#define MAC_ADDR_LENGTH             6
#define CURRENT_USER                ((uint32_t)0xFFFFFFFF)
#define MAX_DCI_DATA_RECORDS        200000
#define MAX_POLICY_CONFIG_NAME      64
#define MAX_INT32                   0x7FFFFFFF
#define MAX_NC_DESCRIPTION          256
#define MAX_NC_ERROR_MESSAGE        1024
#define MAX_2FA_DESCRIPTION         256
#define MAX_OBJECT_ALIAS_LEN        256

/**
 * NetXMS agent authentication methods
 */
#define AUTH_NONE             0
#define AUTH_PLAINTEXT        1
#define AUTH_MD5_HASH         2
#define AUTH_SHA1_HASH        3

/**
 * Client-server authentication types
 */
#define NETXMS_AUTH_TYPE_PASSWORD       0
#define NETXMS_AUTH_TYPE_CERTIFICATE    1
#define NETXMS_AUTH_TYPE_SSO_TICKET     2
#define NETXMS_AUTH_TYPE_TOKEN          3

/**
 * Client type
 */
#define CLIENT_TYPE_DESKTOP      0
#define CLIENT_TYPE_WEB          1
#define CLIENT_TYPE_MOBILE       2
#define CLIENT_TYPE_TABLET       3
#define CLIENT_TYPE_APPLICATION  4

/**
 * Forced poll types
 */
#define POLL_STATUS                       1
#define POLL_CONFIGURATION_WITH_RESET     2
#define POLL_INTERFACE_NAMES              3
#define POLL_TOPOLOGY                     4
#define POLL_CONFIGURATION                5
#define POLL_INSTANCE_DISCOVERY     6
#define POLL_ROUTING_TABLE          7
#define POLL_DISCOVERY              8
#define POLL_AUTOBIND               9
#define POLL_MAP_UPDATE             10

/**
 * Object types
 */
#define OBJECT_GENERIC               0
#define OBJECT_SUBNET                1
#define OBJECT_NODE                  2
#define OBJECT_INTERFACE             3
#define OBJECT_NETWORK               4
#define OBJECT_CONTAINER             5
#define OBJECT_ZONE                  6
#define OBJECT_SERVICEROOT           7
#define OBJECT_TEMPLATE              8
#define OBJECT_TEMPLATEGROUP         9
#define OBJECT_TEMPLATEROOT          10
#define OBJECT_NETWORKSERVICE        11
#define OBJECT_VPNCONNECTOR          12
#define OBJECT_CONDITION             13
#define OBJECT_CLUSTER			       14
#define OBJECT_BUSINESSSERVICEPROTO  15
#define OBJECT_ASSET                 16
#define OBJECT_ASSETGROUP            17
#define OBJECT_ASSETROOT             18
#define OBJECT_NETWORKMAPROOT        19
#define OBJECT_NETWORKMAPGROUP       20
#define OBJECT_NETWORKMAP            21
#define OBJECT_DASHBOARDROOT         22
#define OBJECT_DASHBOARD             23
#define OBJECT_DASHBOARDTEMPLATE     24
#define OBJECT_BUSINESSSERVICEROOT   27
#define OBJECT_BUSINESSSERVICE       28
#define OBJECT_COLLECTOR             29
#define OBJECT_CIRCUIT               30
#define OBJECT_MOBILEDEVICE          31
#define OBJECT_RACK                  32
#define OBJECT_ACCESSPOINT           33
#define OBJECT_WIRELESSDOMAIN        34
#define OBJECT_CHASSIS               35
#define OBJECT_DASHBOARDGROUP        36
#define OBJECT_SENSOR                37
#define OBJECT_CLOUDDOMAIN           38
#define OBJECT_RESOURCE              39
#define OBJECT_TRAFFICOBSERVER       40
#define OBJECT_OBSERVATIONPOINT      41
#define OBJECT_FACILITY              42
#define OBJECT_POWERDOMAIN           43
#define OBJECT_COOLINGZONE           44
#define OBJECT_ROOM                  45

/**
 * Power domain types
 */
enum PowerDomainType
{
   POWER_DOMAIN_GRID_ENTRY = 0,
   POWER_DOMAIN_GENERATOR = 1,
   POWER_DOMAIN_UPS = 2,
   POWER_DOMAIN_PDU = 3,
   POWER_DOMAIN_BUSWAY = 4,
   POWER_DOMAIN_OTHER = 5
};

/**
 * Kind of energy source behind a power domain (meaningful for generator domains)
 */
enum PowerSourceKind
{
   POWER_SOURCE_UNDECLARED = 0,
   POWER_SOURCE_NON_LOW_EMISSION = 1,
   POWER_SOURCE_RENEWABLE = 2,
   POWER_SOURCE_NUCLEAR = 3
};

/**
 * Cooling zone types
 */
enum CoolingZoneType
{
   COOLING_ZONE_PLANT = 0,
   COOLING_ZONE_ZONE = 1,
   COOLING_ZONE_OTHER = 2
};

/**
 * Room types
 */
enum RoomType
{
   ROOM_COMPUTER_ROOM = 0,
   ROOM_ELECTRICAL = 1,
   ROOM_MECHANICAL = 2,
   ROOM_TELECOM = 3,
   ROOM_OTHER = 4
};

/**
 * Room floor tile grid label schemes
 */
enum RoomGridLabels
{
   ROOM_GRID_LABELS_NONE = 0,
   ROOM_GRID_LABELS_LETTERS_NUMBERS = 1,
   ROOM_GRID_LABELS_NUMBERS_NUMBERS = 2
};

/**
 * Room passive element types
 */
enum RoomElementType
{
   ROOM_ELEMENT_COLUMN = 0,
   ROOM_ELEMENT_WALL = 1,
   ROOM_ELEMENT_RAMP = 2,
   ROOM_ELEMENT_STAIRS = 3,
   ROOM_ELEMENT_DOOR = 4,
   ROOM_ELEMENT_OTHER = 5
};

/** Base value for custom object classes */
#define OBJECT_CUSTOM                10000

/**
 * Object's status
 */
#define STATUS_NORMAL         0
#define STATUS_WARNING        1
#define STATUS_MINOR          2
#define STATUS_MAJOR          3
#define STATUS_CRITICAL       4
#define STATUS_UNKNOWN        5
#define STATUS_UNMANAGED      6
#define STATUS_DISABLED       7

/**
 * Event and alarm severity
 */
#define SEVERITY_NORMAL       0
#define SEVERITY_WARNING      1
#define SEVERITY_MINOR        2
#define SEVERITY_MAJOR        3
#define SEVERITY_CRITICAL     4
#define SEVERITY_FROM_EVENT   5
#define SEVERITY_TERMINATE    6
#define SEVERITY_RESOLVE      7

/**
 * Alarm states
 */
#define ALARM_STATE_OUTSTANDING  0x00
#define ALARM_STATE_ACKNOWLEDGED 0x01
#define ALARM_STATE_RESOLVED     0x02
#define ALARM_STATE_TERMINATED   0x03
#define ALARM_STATE_MASK         0x0F		/* mask for selecting alarm state */
#define ALARM_STATE_STICKY       0x10		/* bit flag indicating sticky state */
#define ALARM_STATE_FLAPPING     0x20		/* bit flag indicating flapping alarm (stored in database only) */
#define ALARM_STATE_TERMINATION_PENDING 0x40 /* bit flag indicating deferred termination of flapping alarm (stored in database only) */

/**
 * Alarm state in help desk system
 */
#define ALARM_HELPDESK_IGNORED   0
#define ALARM_HELPDESK_OPEN      1
#define ALARM_HELPDESK_CLOSED    2

/**
 * Incident states
 */
#define INCIDENT_STATE_OPEN          0
#define INCIDENT_STATE_IN_PROGRESS   1
#define INCIDENT_STATE_BLOCKED       2
#define INCIDENT_STATE_RESOLVED      3
#define INCIDENT_STATE_CLOSED        4

/**
 * Incident activity types (for activity log)
 */
#define INCIDENT_ACTIVITY_CREATED        0
#define INCIDENT_ACTIVITY_STATE_CHANGE   1
#define INCIDENT_ACTIVITY_ASSIGNED       2
#define INCIDENT_ACTIVITY_ALARM_LINKED   3
#define INCIDENT_ACTIVITY_ALARM_UNLINKED 4
#define INCIDENT_ACTIVITY_COMMENT_ADDED  5
#define INCIDENT_ACTIVITY_UPDATED        6

/**
 * Node capabilities
 */
#define NC_IS_SNMP                 _ULL(0x0000000001)
#define NC_IS_NATIVE_AGENT         _ULL(0x0000000002)
#define NC_IS_BRIDGE               _ULL(0x0000000004)
#define NC_IS_ROUTER               _ULL(0x0000000008)
#define NC_IS_LOCAL_MGMT           _ULL(0x0000000010)
#define NC_IS_PRINTER              _ULL(0x0000000020)
#define NC_IS_OSPF                 _ULL(0x0000000040)
#define NC_IS_SSH                  _ULL(0x0000000080)
#define NC_IS_CDP                  _ULL(0x0000000100)
#define NC_IS_NDP                  _ULL(0x0000000200)  /* Supports Nortel (Synoptics/Bay Networks) topology discovery */ /* SONMP is an old name for NDP */
#define NC_IS_LLDP                 _ULL(0x0000000400)  /* Supports Link Layer Discovery Protocol */
#define NC_IS_VRRP                 _ULL(0x0000000800)  /* VRRP support */
#define NC_HAS_VLANS               _ULL(0x0000001000)  /* VLAN information available */
#define NC_IS_8021X                _ULL(0x0000002000)  /* 802.1x support enabled on node */
#define NC_IS_STP                  _ULL(0x0000004000)  /* Spanning Tree (IEEE 802.1d) enabled on node */
#define NC_HAS_ENTITY_MIB          _ULL(0x0000008000)  /* Supports ENTITY-MIB */
#define NC_HAS_IFXTABLE            _ULL(0x0000010000)  /* Supports ifXTable */
#define NC_HAS_AGENT_IFXCOUNTERS   _ULL(0x0000020000)  /* Agent supports 64-bit interface counters */
#define NC_HAS_WINPDH              _ULL(0x0000040000)  /* Node supports Windows PDH parameters */
#define NC_IS_WIFI_CONTROLLER      _ULL(0x0000080000)  /* Node is wireless network controller */
#define NC_IS_SMCLP                _ULL(0x0000100000)  /* Node supports SMCLP protocol */
#define NC_IS_NEW_POLICY_TYPES     _ULL(0x0000200000)  /* Defines if agent is already upgraded to new policy type */
#define NC_HAS_USER_AGENT          _ULL(0x0000400000)  /* User agent (desktop support app) is installed */
#define NC_IS_ETHERNET_IP          _ULL(0x0000800000)
#define NC_IS_MODBUS_TCP           _ULL(0x0001000000)
#define NC_IS_PROFINET             _ULL(0x0002000000)
#define NC_HAS_FILE_MANAGER        _ULL(0x0004000000)
#define NC_LLDP_V2_MIB             _ULL(0x0008000000)
#define NC_EMULATED_ENTITY_MIB     _ULL(0x0010000000)  /* ENTITY MIB support emulated by driver */
#define NC_DEVICE_VIEW             _ULL(0x0020000000)  /* Device view is supported */
#define NC_IS_WIFI_AP              _ULL(0x0040000000)  /* Node is wireless access point */
#define NC_IS_VNC                  _ULL(0x0080000000)  /* Node supports VNC connection from server or zone proxy */
#define NC_IS_LOCAL_VNC            _ULL(0x0100000000)  /* Node supports VNC connection via local agent */
#define NC_REGISTERED_FOR_BACKUP   _ULL(0x0200000000)  /* Node is registered for device configuration backup */
#define NC_HAS_SERVICE_MANAGER     _ULL(0x0400000000)  /* Node has service manager accessible via NetXMS agent */
#define NC_SSH_INTERACTIVE_CHANNEL _ULL(0x0800000000)  /* Set if interactive (shell) SSH channel can be established */
#define NC_SSH_COMMAND_CHANNEL     _ULL(0x1000000000)  /* Set if SSH command channel can be established */
#define NC_HAS_AGENT_LLDP          _ULL(0x2000000000)  /* Agent exposes LLDP.Neighbors table (lldpd) */
#define NC_IS_NETCONF              _ULL(0x4000000000)  /* Node supports NETCONF protocol */
#define NC_HAS_TLS_TUNNEL          _ULL(0x8000000000)  /* Agent supports inbound TLS tunnel connections */
#define NC_IS_DHCP_SERVER          _ULL(0x10000000000) /* Node is DHCP server and provides scope and lease information */
#define NC_SNMP_GETBULK            _ULL(0x20000000000) /* SNMP agent on node supports GETBULK requests */
#define NC_IS_BACNET               _ULL(0x40000000000) /* Node responds to BACnet/IP requests */

/**
 * DHCP lease types (TYPE column of DHCP.Leases agent table)
 */
#define DHCP_LEASE_TYPE_DYNAMIC     0
#define DHCP_LEASE_TYPE_RESERVATION 1

/**
 * DHCP lease states (STATE column of DHCP.Leases agent table)
 */
#define DHCP_LEASE_STATE_ACTIVE     0
#define DHCP_LEASE_STATE_EXPIRED    1
#define DHCP_LEASE_STATE_DECLINED   2
#define DHCP_LEASE_STATE_RELEASED   3
#define DHCP_LEASE_STATE_OFFERED    4
#define DHCP_LEASE_STATE_INACTIVE   5  /* Reservation without active lease */

/**
 * Agent TLS connection mode for node
 */
#define AGENT_TLS_MODE_DISABLED  0
#define AGENT_TLS_MODE_ALLOWED   1
#define AGENT_TLS_MODE_REQUIRED  2

/**
 * Node flags
 */
#define NF_DISABLE_NETCONF             0x00002000
#define NF_DISABLE_SMCLP_PROPERTIES    0x00004000
#define NF_DISABLE_VNC                 0x00008000
#define NF_EXTERNAL_GATEWAY            0x00010000
#define NF_DISABLE_DISCOVERY_POLL      0x00020000
#define NF_DISABLE_TOPOLOGY_POLL       0x00040000
#define NF_DISABLE_SNMP                0x00080000
#define NF_DISABLE_NXCP                0x00100000
#define NF_DISABLE_ICMP                0x00200000
#define NF_RESERVED_1                  0x00400000  /* was NF_FORCE_ENCRYPTION, kept to avoid reusing same bit */
#define NF_DISABLE_ROUTE_POLL          0x00800000
#define NF_AGENT_OVER_TUNNEL_ONLY      0x01000000
#define NF_SNMP_SETTINGS_LOCKED        0x02000000
#define NF_DISABLE_BACNET              0x04000000
#define NF_DISABLE_ETHERNET_IP         0x08000000
#define NF_DISABLE_PERF_COUNT          0x10000000
#define NF_DISABLE_8021X_STATUS_POLL   0x20000000
#define NF_DISABLE_SSH                 0x40000000
#define NF_DISABLE_MODBUS_TCP          0x80000000

/**
 * Subnet flags
 */
#define SF_SYNTETIC_MASK               0x00010000
#define SF_MANUALLY_CREATED            0x00020000

/**
 * Dashboard flags
 */
#define DBF_SHOW_AS_OBJECT_VIEW        0x00010000
#define DBF_SCROLLABLE                 0x00020000
#define DBF_SHOW_CONTEXT_SELECTOR      0x00040000

/**
 * Rack flags
 */
#define RCF_FRONT_ONLY                 0x00010000

/**
 * Data Collection Target flags (lower bits of flags field)
 */
#define DCF_DISABLE_STATUS_POLL        0x00000001
#define DCF_DISABLE_CONF_POLL          0x00000002
#define DCF_DISABLE_DATA_COLLECT       0x00000004
#define DCF_LOCATION_CHANGE_EVENT      0x00000008

/**
 * Common object runtime flags (can be used by all NetObj derived classes)
 */
#define ODF_FORCE_STATUS_POLL              0x0001
#define ODF_FORCE_CONFIGURATION_POLL       0x0002
#define ODF_CONFIGURATION_POLL_PASSED      0x0004
#define ODF_CONFIGURATION_POLL_PENDING     0x0008
#define ODF_HAS_IDATA_V5_TABLE             0x0010
#define ODF_HAS_TDATA_V5_TABLE             0x0020
#define ODF_HAS_IDATA_1H_TABLE             0x0040
#define ODF_HAS_IDATA_1D_TABLE             0x0080

/**
 * Node runtime (dynamic) flags
 */
#define NDF_RECHECK_CAPABILITIES       0x00010000
#define NDF_NEW_TUNNEL_BIND            0x00020000

/**
 * Data collection object state flags
 */
#define DCSF_UNREACHABLE               0x00000001
#define DCSF_NETWORK_PATH_PROBLEM      0x00000002

/**
 * Cluster state flags
 */
#define CLSF_DOWN                      0x00010000

/**
 * Node state flags
 */
#define NSF_AGENT_UNREACHABLE          0x00010000
#define NSF_SNMP_UNREACHABLE           0x00020000
#define NSF_ETHERNET_IP_UNREACHABLE    0x00040000
#define NSF_CACHE_MODE_NOT_SUPPORTED   0x00080000
#define NSF_SNMP_TRAP_FLOOD            0x00100000
#define NSF_ICMP_UNREACHABLE           0x00200000
#define NSF_SSH_UNREACHABLE            0x00400000
#define NSF_MODBUS_UNREACHABLE         0x00800000
#define NSF_BACNET_UNREACHABLE         0x01000000
#define NSF_AGENT_RESTART_PENDING      0x02000000
#define NSF_NETCONF_UNREACHABLE        0x04000000

/**
 * Sensor capabilities
 */
#define SC_IS_MODBUS                   0x00000001
#define SC_IS_BACNET                   0x00000002

/**
 * Sensor state flags
 */
#define SSF_MODBUS_UNREACHABLE         0x00800000
#define SSF_BACNET_UNREACHABLE         0x01000000

/**
 * Auto apply flags
 */
#define AAF_AUTO_APPLY_1            0x00000001
#define AAF_AUTO_REMOVE_1           0x00000002
#define AAF_AUTO_APPLY_2            0x00000004
#define AAF_AUTO_REMOVE_2           0x00000008

/**
 * Chassis flags
 */
#define CHF_BIND_UNDER_CONTROLLER   0x00010000

/**
 * Rack flags
 */
#define RKF_FRONT_SIDE_ONLY         0x00010000
#define RKF_PLACED_IN_ROOM          0x00020000

/**
 * Default rack footprint (external cabinet dimensions in millimetres)
 */
#define DEFAULT_RACK_WIDTH          600
#define DEFAULT_RACK_DEPTH          1000

/**
 * Access point flags
 */
#define APF_INCLUDE_IN_ICMP_POLL 0x00000001

/**
 * Interface flags
 */
#define IF_SYNTHETIC_MASK              0x00000001
#define IF_PHYSICAL_PORT               0x00000002
#define IF_EXCLUDE_FROM_TOPOLOGY       0x00000004
#define IF_LOOPBACK                    0x00000008
#define IF_CREATED_MANUALLY            0x00000010
#define IF_PEER_REFLECTION             0x00000020  /* topology information obtained by reflection */
#define IF_INCLUDE_IN_ICMP_POLL        0x00000040  /* interface should be included into node ICMP poll */
#define IF_DISABLE_SNMP_STATUS_POLL    0x00000080  /* do not use SNMP for reading interface status */
#define IF_DISABLE_ICMP_STATUS_POLL    0x00000100  /* do not use ICMP for reading interface status */
#define IF_DISABLE_AGENT_STATUS_POLL   0x00000200  /* do not use NetXMS agent for reading interface status */
#define IF_OSPF_INTERFACE              0x00000400  /* OSPF is enabled on this interface */
#define IF_PSEUDO                      0x00000800  /* pseudo-interface created for node without interface list, tracks node's primary IP address */
#define IF_EXPECTED_STATE_MASK         0x30000000	/* 2-bit field holding expected interface state */
#define IF_USER_FLAGS_MASK             /* flags that can be changed by user */ \
         ( \
            IF_EXCLUDE_FROM_TOPOLOGY | \
            IF_INCLUDE_IN_ICMP_POLL | \
            IF_DISABLE_SNMP_STATUS_POLL | \
            IF_DISABLE_ICMP_STATUS_POLL | \
            IF_DISABLE_AGENT_STATUS_POLL \
         )

/**
 * Expected interface states
 */
#define IF_EXPECTED_STATE_UP     0
#define IF_EXPECTED_STATE_DOWN   1
#define IF_EXPECTED_STATE_IGNORE 2
#define IF_EXPECTED_STATE_AUTO   3

/**
 * Default expected state for new interface creation
 */
#define IF_DEFAULT_EXPECTED_STATE_UP      0
#define IF_DEFAULT_EXPECTED_STATE_AUTO    1
#define IF_DEFAULT_EXPECTED_STATE_IGNORE  2

/**
 * Interface administrative states
 */
enum InterfaceAdminState
{
   IF_ADMIN_STATE_UNKNOWN = 0,
   IF_ADMIN_STATE_UP      = 1,
   IF_ADMIN_STATE_DOWN    = 2,
   IF_ADMIN_STATE_TESTING = 3
};

/**
 * Interface operational states
 */
enum InterfaceOperState
{
   IF_OPER_STATE_UNKNOWN     = 0,
   IF_OPER_STATE_UP          = 1,
   IF_OPER_STATE_DOWN        = 2,
   IF_OPER_STATE_TESTING     = 3,
   IF_OPER_STATE_DORMANT     = 4,
   IF_OPER_STATE_NOT_PRESENT = 5
};

/**
 * Node ifXTable usage mode
 */
#define IFXTABLE_DEFAULT			0
#define IFXTABLE_ENABLED			1
#define IFXTABLE_DISABLED			2

/**
 * Status calculation and propagation algorithms
 */
#define SA_CALCULATE_DEFAULT              0
#define SA_CALCULATE_MOST_CRITICAL        1
#define SA_CALCULATE_SINGLE_THRESHOLD     2
#define SA_CALCULATE_MULTIPLE_THRESHOLDS  3

#define SA_PROPAGATE_DEFAULT              0
#define SA_PROPAGATE_UNCHANGED            1
#define SA_PROPAGATE_FIXED                2
#define SA_PROPAGATE_RELATIVE             3
#define SA_PROPAGATE_TRANSLATED           4

/**
 * Components that can be locked by management pack installer
 */
#define NXMP_LC_EVENTDB    0
#define NXMP_LC_EPP        1
#define NXMP_LC_TRAPCFG    2

/**
 * Network service types
 */
enum
{
   NETSRV_CUSTOM,
   NETSRV_SSH,
   NETSRV_POP3,
   NETSRV_SMTP,
   NETSRV_FTP,
   NETSRV_HTTP,
   NETSRV_HTTPS,
   NETSRV_TELNET,
   NETSRV_TLS,
   NETSRV_POP3S,
   NETSRV_SMTPS
};

/**
 * Network service check result codes (returned by agent in VID_SERVICE_STATUS)
 */
enum
{
   PC_ERR_NONE,
   PC_ERR_BAD_PARAMS,
   PC_ERR_CONNECT,
   PC_ERR_NOMATCH,
   PC_ERR_INTERNAL,
   PC_ERR_HANDSHAKE
};

/**
 * Address list types
 */
#define ADDR_LIST_DISCOVERY_TARGETS          1
#define ADDR_LIST_DISCOVERY_FILTER           2
#define ADDR_LIST_TOPOLOGY_EXCLUDED_SUBNETS  3

/**
 * Discovery filter flags
 */
#define DFF_CHECK_PROTOCOLS            0x0001
#define DFF_CHECK_ADDRESS_RANGE        0x0002
#define DFF_PROTOCOL_AGENT             0x0100
#define DFF_PROTOCOL_SNMP              0x0200
#define DFF_PROTOCOL_SSH               0x0400

/**
 * Connection point types
 */
#define CP_TYPE_INDIRECT      0
#define CP_TYPE_DIRECT        1
#define CP_TYPE_WIRELESS      2
#define CP_TYPE_UNKNOWN       3

/**
 * Events
 */
#define NXC_EVENT_CONNECTION_BROKEN    1
#define NXC_EVENT_NEW_ELOG_RECORD      2
#define NXC_EVENT_USER_DB_CHANGED      3
#define NXC_EVENT_OBJECT_CHANGED       4
#define NXC_EVENT_NOTIFICATION         5
#define NXC_EVENT_DEPLOYMENT_STATUS    6
#define NXC_EVENT_NEW_SYSLOG_RECORD    7
#define NXC_EVENT_NEW_SNMP_TRAP        8
//#define NXC_EVENT_SITUATION_UPDATE     9
#define NXC_EVENT_JOB_CHANGE           10

/**
 * Session states (used both by client library and server)
 */
enum SessionState
{
   STATE_DISCONNECTED    = 0,
   STATE_CONNECTING      = 1,
   STATE_CONNECTED       = 2,
   STATE_AUTHENTICATED   = 3
};

/**
 * Notification codes
 */
#define NX_NOTIFY_SHUTDOWN                    1
#define NX_NOTIFY_RELOAD_EVENT_DB             2
#define NX_NOTIFY_ALARM_DELETED               3
#define NX_NOTIFY_NEW_ALARM                   4
#define NX_NOTIFY_ALARM_CHANGED               5
#define NX_NOTIFY_ACTION_CREATED              6
#define NX_NOTIFY_ACTION_MODIFIED             7
#define NX_NOTIFY_ACTION_DELETED              8
#define NX_NOTIFY_OBJTOOLS_CHANGED            9
#define NX_NOTIFY_DBCONN_STATUS               10
#define NX_NOTIFY_ALARM_TERMINATED            11
#define NX_NOTIFY_GRAPHS_CHANGED              12
#define NX_NOTIFY_ETMPL_CHANGED               13
#define NX_NOTIFY_ETMPL_DELETED               14
#define NX_NOTIFY_OBJTOOL_DELETED             15
#define NX_NOTIFY_TRAPCFG_CREATED             16
#define NX_NOTIFY_TRAPCFG_MODIFIED            17
#define NX_NOTIFY_TRAPCFG_DELETED             18
#define NX_NOTIFY_MAPTBL_CHANGED              19
#define NX_NOTIFY_MAPTBL_DELETED              20
#define NX_NOTIFY_DCISUMTBL_CHANGED           21
#define NX_NOTIFY_DCISUMTBL_DELETED           22
#define NX_NOTIFY_CERTIFICATE_CHANGED         23
#define NX_NOTIFY_ALARM_STATUS_FLOW_CHANGED   24
#define NX_NOTIFY_FILE_LIST_CHANGED           25
#define NX_NOTIFY_FILE_MONITORING_FAILED      26
#define NX_NOTIFY_SESSION_KILLED              27
#define NX_NOTIFY_GRAPHS_DELETED              28
#define NX_NOTIFY_SCHEDULE_UPDATE             29
#define NX_NOTIFY_ALARM_CATEGORY_UPDATED      30
#define NX_NOTIFY_ALARM_CATEGORY_DELETED      31
#define NX_NOTIFY_MULTIPLE_ALARMS_TERMINATED  32
#define NX_NOTIFY_MULTIPLE_ALARMS_RESOLVED    33
#define NX_NOTIFY_FORCE_DCI_POLL              34
#define NX_NOTIFY_DCI_UPDATE                  35
#define NX_NOTIFY_DCI_DELETE                  36
#define NX_NOTIFY_DCI_STATE_CHANGE            37
#define NX_NOTIFY_OBJECTS_OUT_OF_SYNC         38
#define NX_NOTIFY_DCI_STATE_CHANGE            37
#define NX_NOTIFY_POLICY_MODIFIED             39
#define NX_NOTIFY_POLICY_DELETED              40
#define NX_NOTIFY_USER_AGENT_MESSAGE_CHANGED  41
#define NX_NOTIFY_NC_CHANNEL_CHANGED          42
#define NX_NOTIFY_PHYSICAL_LINK_UPDATE        43
#define NX_NOTIFY_COMMUNITIES_CONFIG_CHANGED  44
#define NX_NOTIFY_USM_CONFIG_CHANGED          45
#define NX_NOTIFY_PORTS_CONFIG_CHANGED        46
#define NX_NOTIFY_SECRET_CONFIG_CHANGED       47
#define NX_NOTIFY_OBJECT_CATEGORY_UPDATED     48
#define NX_NOTIFY_OBJECT_CATEGORY_DELETED     49
#define NX_NOTIFY_GEO_AREA_UPDATED            50
#define NX_NOTIFY_GEO_AREA_DELETED            51
#define NX_NOTIFY_OBJECTS_IN_SYNC             52
#define NX_NOTIFY_SSH_KEY_DATA_CHAGED         53
#define NX_NOTIFY_OBJECT_QUERY_UPDATED        54
#define NX_NOTIFY_OBJECT_QUERY_DELETED        55
#define NX_NOTIFY_2FA_METHOD_CHANGED          56
#define NX_NOTIFY_BIZSVC_CHECK_MODIFIED       57
#define NX_NOTIFY_BIZSVC_CHECK_DELETED        58
#define NX_NOTIFY_MAINTENANCE_JOURNAL_UPDATED 59
#define NX_NOTIFY_SSH_CREDENTIALS_CHANGED     60
#define NX_NOTIFY_AGENT_TUNNEL_OPEN           61
#define NX_NOTIFY_AGENT_TUNNEL_CLOSED         62
#define NX_NOTIFY_AM_ATTRIBUTE_UPDATED        63
#define NX_NOTIFY_AM_ATTRIBUTE_DELETED        64
#define NX_NOTIFY_MIB_UPDATED                 65
#define NX_NOTIFY_EVENT_FORWARDER_CHANGED     66
#define NX_NOTIFY_CHATBOT_CHANGED             67
#define NX_NOTIFY_EPP_RULES_CHANGED           68
#define NX_NOTIFY_EPP_CHAIN_UPDATED           69
#define NX_NOTIFY_EPP_CHAIN_DELETED           70
#define NX_NOTIFY_OBJECT_RIGHTS_CHANGED       71
#define NX_NOTIFY_COMPLIANCE_POLICY_CHANGED   72
#define NX_NOTIFY_ASSESSMENT_FINDINGS_CHANGED 73
#define NX_NOTIFY_AI_CHAT_CHANGED             74
#define NX_NOTIFY_AI_CHAT_DELETED             75
#define NX_NOTIFY_ADVISORY_DATA_CHANGED       76
#define NX_NOTIFY_DCI_RETENTION_POLICY_CHANGED 77
#define NX_NOTIFY_DCI_RETENTION_POLICY_DELETED 78

/**
 * Request completion codes
 */
#define RCC_SUCCESS                       ((uint32_t)0)
#define RCC_COMPONENT_LOCKED              ((uint32_t)1)
#define RCC_ACCESS_DENIED                 ((uint32_t)2)
#define RCC_INVALID_REQUEST               ((uint32_t)3)
#define RCC_TIMEOUT                       ((uint32_t)4)
#define RCC_OUT_OF_STATE_REQUEST          ((uint32_t)5)
#define RCC_DB_FAILURE                    ((uint32_t)6)
#define RCC_INVALID_OBJECT_ID             ((uint32_t)7)
#define RCC_IP_ADDRESS_CONFLICT           ((uint32_t)8)
#define RCC_COMM_FAILURE                  ((uint32_t)9)
#define RCC_SYSTEM_FAILURE                ((uint32_t)10)
#define RCC_INVALID_USER_ID               ((uint32_t)11)
#define RCC_INVALID_ARGUMENT              ((uint32_t)12)
#define RCC_DUPLICATE_DCI                 ((uint32_t)13)
#define RCC_INVALID_DCI_ID                ((uint32_t)14)
#define RCC_OUT_OF_MEMORY                 ((uint32_t)15)
#define RCC_IO_ERROR                      ((uint32_t)16)
#define RCC_INCOMPATIBLE_OPERATION        ((uint32_t)17)
#define RCC_OBJECT_CREATION_FAILED        ((uint32_t)18)
#define RCC_OBJECT_LOOP                   ((uint32_t)19)
#define RCC_INVALID_OBJECT_NAME           ((uint32_t)20)
#define RCC_INVALID_ALARM_ID              ((uint32_t)21)
#define RCC_INVALID_ACTION_ID             ((uint32_t)22)
#define RCC_OPERATION_IN_PROGRESS         ((uint32_t)23)
#define RCC_DCI_COPY_ERRORS               ((uint32_t)24)
#define RCC_INVALID_EVENT_CODE            ((uint32_t)25)
#define RCC_NO_WOL_INTERFACES             ((uint32_t)26)
#define RCC_NO_MAC_ADDRESS                ((uint32_t)27)
#define RCC_NOT_IMPLEMENTED               ((uint32_t)28)
#define RCC_INVALID_TRAP_ID               ((uint32_t)29)
#define RCC_DCI_NOT_SUPPORTED             ((uint32_t)30)
#define RCC_VERSION_MISMATCH              ((uint32_t)31)
#define RCC_NPI_PARSE_ERROR               ((uint32_t)32)
#define RCC_DUPLICATE_PACKAGE             ((uint32_t)33)
#define RCC_PACKAGE_FILE_EXIST            ((uint32_t)34)
#define RCC_RESOURCE_BUSY                 ((uint32_t)35)
#define RCC_INVALID_PACKAGE_ID            ((uint32_t)36)
#define RCC_INVALID_IP_ADDR               ((uint32_t)37)
#define RCC_ACTION_IN_USE                 ((uint32_t)38)
#define RCC_VARIABLE_NOT_FOUND            ((uint32_t)39)
#define RCC_BAD_PROTOCOL                  ((uint32_t)40)
#define RCC_ADDRESS_IN_USE                ((uint32_t)41)
#define RCC_NO_CIPHERS                    ((uint32_t)42)
#define RCC_INVALID_PUBLIC_KEY            ((uint32_t)43)
#define RCC_INVALID_SESSION_KEY           ((uint32_t)44)
#define RCC_NO_ENCRYPTION_SUPPORT         ((uint32_t)45)
#define RCC_INTERNAL_ERROR                ((uint32_t)46)
#define RCC_EXEC_FAILED                   ((uint32_t)47)
#define RCC_INVALID_TOOL_ID               ((uint32_t)48)
#define RCC_SNMP_ERROR                    ((uint32_t)49)
#define RCC_BAD_REGEXP                    ((uint32_t)50)
#define RCC_UNKNOWN_METRIC                ((uint32_t)51)
#define RCC_FILE_IO_ERROR                 ((uint32_t)52)
#define RCC_CORRUPTED_MIB_FILE            ((uint32_t)53)
#define RCC_TRANSFER_IN_PROGRESS          ((uint32_t)54)
#define RCC_INVALID_JOB_ID                ((uint32_t)55)
#define RCC_INVALID_SCRIPT_ID             ((uint32_t)56)
#define RCC_INVALID_SCRIPT_NAME           ((uint32_t)57)
#define RCC_UNKNOWN_MAP_NAME              ((uint32_t)58)
#define RCC_INVALID_MAP_ID                ((uint32_t)59)
#define RCC_ACCOUNT_DISABLED              ((uint32_t)60)
#define RCC_NO_GRACE_LOGINS               ((uint32_t)61)
#define RCC_NO_CONNECTION_TO_AGENT        ((uint32_t)62)
#define RCC_INVALID_CONFIG_ID             ((uint32_t)63)
#define RCC_DB_CONNECTION_LOST            ((uint32_t)64)
#define RCC_ALARM_OPEN_IN_HELPDESK        ((uint32_t)65)
#define RCC_ALARM_NOT_OUTSTANDING         ((uint32_t)66)
#define RCC_NOT_PUSH_DCI                  ((uint32_t)67)
#define RCC_CONFIG_PARSE_ERROR            ((uint32_t)68)
#define RCC_CONFIG_VALIDATION_ERROR       ((uint32_t)69)
#define RCC_INVALID_GRAPH_ID              ((uint32_t)70)
#define RCC_LOCAL_CRYPTO_ERROR		      ((uint32_t)71)
#define RCC_UNSUPPORTED_AUTH_TYPE	      ((uint32_t)72)
#define RCC_BAD_CERTIFICATE               ((uint32_t)73)
#define RCC_INVALID_CERT_ID               ((uint32_t)74)
#define RCC_SNMP_FAILURE                  ((uint32_t)75)
#define RCC_NO_L2_TOPOLOGY_SUPPORT	      ((uint32_t)76)
#define RCC_INVALID_PSTORAGE_KEY          ((uint32_t)77)
#define RCC_NO_SUCH_INSTANCE              ((uint32_t)78)
#define RCC_INVALID_EVENT_ID              ((uint32_t)79)
#define RCC_AGENT_ERROR                   ((uint32_t)80)
#define RCC_UNKNOWN_VARIABLE              ((uint32_t)81)
#define RCC_RESOURCE_NOT_AVAILABLE        ((uint32_t)82)
#define RCC_JOB_CANCEL_FAILED             ((uint32_t)83)
#define RCC_INVALID_POLICY_ID             ((uint32_t)84)
#define RCC_UNKNOWN_LOG_NAME              ((uint32_t)85)
#define RCC_INVALID_LOG_HANDLE            ((uint32_t)86)
#define RCC_WEAK_PASSWORD                 ((uint32_t)87)
#define RCC_REUSED_PASSWORD               ((uint32_t)88)
#define RCC_INVALID_SESSION_HANDLE        ((uint32_t)89)
#define RCC_CLUSTER_MEMBER_ALREADY        ((uint32_t)90)
#define RCC_JOB_HOLD_FAILED               ((uint32_t)91)
#define RCC_JOB_UNHOLD_FAILED             ((uint32_t)92)
#define RCC_ZONE_ID_ALREADY_IN_USE        ((uint32_t)93)
#define RCC_INVALID_ZONE_ID               ((uint32_t)94)
#define RCC_ZONE_NOT_EMPTY                ((uint32_t)95)
#define RCC_NO_COMPONENT_DATA             ((uint32_t)96)
#define RCC_INVALID_ALARM_NOTE_ID         ((uint32_t)97)
#define RCC_ENCRYPTION_ERROR              ((uint32_t)98)
#define RCC_INVALID_MAPPING_TABLE_ID      ((uint32_t)99)
#define RCC_NO_SOFTWARE_PACKAGE_DATA      ((uint32_t)100)
#define RCC_INVALID_SUMMARY_TABLE_ID      ((uint32_t)101)
#define RCC_USER_LOGGED_IN                ((uint32_t)102)
#define RCC_XML_PARSE_ERROR               ((uint32_t)103)
#define RCC_HIGH_QUERY_COST               ((uint32_t)104)
#define RCC_LICENSE_VIOLATION             ((uint32_t)105)
#define RCC_CLIENT_LICENSE_EXCEEDED       ((uint32_t)106)
#define RCC_OBJECT_ALREADY_EXISTS         ((uint32_t)107)
#define RCC_NO_HDLINK                     ((uint32_t)108)
#define RCC_HDLINK_COMM_FAILURE           ((uint32_t)109)
#define RCC_HDLINK_ACCESS_DENIED          ((uint32_t)110)
#define RCC_HDLINK_INTERNAL_ERROR         ((uint32_t)111)
#define RCC_NO_LDAP_CONNECTION            ((uint32_t)112)
#define RCC_NO_ROUTING_TABLE              ((uint32_t)113)
#define RCC_NO_FDB                        ((uint32_t)114)
#define RCC_NO_LOCATION_HISTORY           ((uint32_t)115)
#define RCC_OBJECT_IN_USE                 ((uint32_t)116)
#define RCC_NXSL_COMPILATION_ERROR        ((uint32_t)117)
#define RCC_NXSL_EXECUTION_ERROR          ((uint32_t)118)
#define RCC_UNKNOWN_CONFIG_VARIABLE       ((uint32_t)119)
#define RCC_UNSUPPORTED_AUTH_METHOD       ((uint32_t)120)
#define RCC_NAME_ALEARDY_EXISTS           ((uint32_t)121)
#define RCC_CATEGORY_IN_USE               ((uint32_t)122)
#define RCC_CATEGORY_NAME_EMPTY           ((uint32_t)123)
#define RCC_AGENT_FILE_DOWNLOAD_ERROR     ((uint32_t)124)
#define RCC_INVALID_TUNNEL_ID             ((uint32_t)125)
#define RCC_FILE_ALREADY_EXISTS           ((uint32_t)126)
#define RCC_FOLDER_ALREADY_EXISTS         ((uint32_t)127)
#define RCC_NO_SUCH_POLICY                ((uint32_t)128)
#define RCC_NO_HARDWARE_DATA              ((uint32_t)129)
#define RCC_CHANNEL_ALREADY_EXIST         ((uint32_t)130)
#define RCC_NO_CHANNEL_NAME               ((uint32_t)131)
#define RCC_CHANNEL_IN_USE                ((uint32_t)132)
#define RCC_INVALID_CHANNEL_NAME          ((uint32_t)133)
#define RCC_ENDPOINT_ALREADY_IN_USE       ((uint32_t)134)
#define RCC_INVALID_DRIVER_NAME           ((uint32_t)135)
#define RCC_INVALID_WEB_SERVICE_ID        ((uint32_t)136)
#define RCC_NO_SUCH_RECORD                ((uint32_t)137)
#define RCC_RECORD_DETAILS_UNAVAILABLE    ((uint32_t)138)
#define RCC_INVALID_GEO_AREA_ID           ((uint32_t)139)
#define RCC_GEO_AREA_NAME_EMPTY           ((uint32_t)140)
#define RCC_GEO_AREA_IN_USE               ((uint32_t)141)
#define RCC_INVALID_SSH_KEY_ID            ((uint32_t)142)
#define RCC_SSH_KEY_IN_USE                ((uint32_t)143)
#define RCC_REMOTE_SOCKET_READ_ERROR      ((uint32_t)144)
#define RCC_INVALID_OBJECT_QUERY_ID       ((uint32_t)145)
#define RCC_SUBNET_OVERLAP                ((uint32_t)146)
#define RCC_NEED_2FA                      ((uint32_t)147)
#define RCC_FAILED_2FA_VALIDATION         ((uint32_t)148)
#define RCC_FAILED_2FA_PREPARATION        ((uint32_t)149)
#define RCC_NO_SUCH_2FA_METHOD            ((uint32_t)150)
#define RCC_NO_SUCH_2FA_DRIVER            ((uint32_t)151)
#define RCC_INVALID_2FA_BINDING_CONFIG    ((uint32_t)152)
#define RCC_NO_SUCH_2FA_BINDING           ((uint32_t)153)
#define RCC_INVALID_TIME_INTERVAL         ((uint32_t)154)
#define RCC_INVALID_BUSINESS_CHECK_ID     ((uint32_t)155)
#define RCC_PROTECTED_IMAGE               ((uint32_t)156)
#define RCC_INVALID_SSH_PROXY_ID          ((uint32_t)157)
#define RCC_FILE_APPEND_POSSIBLE          ((uint32_t)158)
#define RCC_VALIDATION_ERROR              ((uint32_t)159)
#define RCC_MANDATORY_ATTRIBUTE           ((uint32_t)160)
#define RCC_UNKNOWN_ATTRIBUTE             ((uint32_t)161)
#define RCC_ATTRIBUTE_ALREADY_EXISTS      ((uint32_t)162)
#define RCC_MANDATORY_ATTRIBUTE_MISSING   ((uint32_t)163)
#define RCC_OPERATION_CANCELLED           ((uint32_t)164)
#define RCC_ZONE_CHANGE_FORBIDDEN         ((uint32_t)165)
#define RCC_ZONE_MISMATCH                 ((uint32_t)166)
#define RCC_AUTO_CREATED_CHECK            ((uint32_t)167)
#define RCC_ASSET_IS_LINKED               ((uint32_t)168)
#define RCC_NO_ARP_CACHE                  ((uint32_t)169)
#define RCC_NO_DEVICE_VIEW                ((uint32_t)170)
#define RCC_INVALID_TOKEN_ID              ((uint32_t)171)
#define RCC_REMOTE_CONNECT_FAILED         ((uint32_t)172)
#define RCC_DOMAIN_MEMBER_ALREADY         ((uint32_t)173)
#define RCC_CONTROLLER_UNAVAILABLE        ((uint32_t)174)
#define RCC_PARTIAL_FAILURE               ((uint32_t)175)
#define RCC_AGENT_ACCESS_DENIED           ((uint32_t)176)
#define RCC_TCP_PROXY_DISABLED            ((uint32_t)177)
#define RCC_INVALID_TASK_ID               ((uint32_t)178)
#define RCC_INVALID_CHAT_ID               ((uint32_t)179)
#define RCC_INVALID_INCIDENT_ID           ((uint32_t)180)
#define RCC_INCIDENT_CLOSED               ((uint32_t)181)
#define RCC_ALARM_ALREADY_IN_INCIDENT     ((uint32_t)182)
#define RCC_INVALID_INCIDENT_STATE        ((uint32_t)183)
#define RCC_COMMENT_REQUIRED              ((uint32_t)184)
#define RCC_INVALID_MESSAGE_ID            ((uint32_t)185)
#define RCC_EPP_CONFLICT                  ((uint32_t)186)
#define RCC_2FA_SETUP_MANDATORY           ((uint32_t)187)
#define RCC_TEMPLATE_EXCLUSION_CONFLICT   ((uint32_t)188)
#define RCC_RADIUS_ACCESS_CHALLENGE       ((uint32_t)189)
#define RCC_ZONE_PROXY_NOT_AVAILABLE      ((uint32_t)190)
#define RCC_UNTRUSTED_PACKAGE             ((uint32_t)191)
#define RCC_DOWNGRADE_NOT_ALLOWED         ((uint32_t)192)
#define RCC_SERVER_IS_STANDBY             ((uint32_t)193)
#define RCC_DEVICE_DRIVER_MISMATCH        ((uint32_t)194)
#define RCC_CHANNEL_PROVIDED_BY_CHAT_BOT  ((uint32_t)195)
#define RCC_INVALID_DATA                  ((uint32_t)196)
#define RCC_EXEC_TIMEOUT                  ((uint32_t)197)
#define RCC_OBJECT_HIERARCHY_VIOLATION    ((uint32_t)198)
#define RCC_AI_ASSISTANT_NOT_AVAILABLE    ((uint32_t)199)
#define RCC_INVALID_TIME_ZONE             ((uint32_t)200)
#define RCC_CERT_MAPPING_CONFLICT         ((uint32_t)201)
#define RCC_POLICY_FILES_NOT_EXPORTABLE   ((uint32_t)202)
#define RCC_NO_AGENT_LOG_FILE             ((uint32_t)203)
#define RCC_OBJECT_TOOL_DISABLED          ((uint32_t)204)
#define RCC_ZONE_IN_USE                   ((uint32_t)205)
#define RCC_INVALID_POLICY_DEFINITION     ((uint32_t)206)
#define RCC_INVALID_ADVISORY_RULE         ((uint32_t)207)
#define RCC_KEY_ALREADY_EXISTS            ((uint32_t)208)
#define RCC_INVALID_RETENTION_POLICY_ID   ((uint32_t)209)
#define RCC_TUNNEL_ADDRESS_MISMATCH       ((uint32_t)210)

/**
 * Mask bits for NXCModifyEventTemplate()
 */
#define EM_SEVERITY        ((uint32_t)0x01)
#define EM_FLAGS           ((uint32_t)0x02)
#define EM_NAME            ((uint32_t)0x04)
#define EM_MESSAGE         ((uint32_t)0x08)
#define EM_DESCRIPTION     ((uint32_t)0x10)
#define EM_ALL             ((uint32_t)0x1F)

/**
 * Mask bits (flags) for NXCModifyObject()
 */
#define OBJ_UPDATE_NAME             _ULL(0x0000000001)
#define OBJ_UPDATE_AGENT_PORT       _ULL(0x0000000002)
#define OBJ_UPDATE_AGENT_AUTH       _ULL(0x0000000004)
#define OBJ_UPDATE_AGENT_SECRET     _ULL(0x0000000008)
#define OBJ_UPDATE_SNMP_VERSION     _ULL(0x0000000010)
#define OBJ_UPDATE_SNMP_AUTH        _ULL(0x0000000020)
#define OBJ_UPDATE_ACL              _ULL(0x0000000040)
#define OBJ_UPDATE_GEOLOCATION      _ULL(0x0000000080)
#define OBJ_UPDATE_SYNC_NETS        _ULL(0x0000000100)
#define OBJ_UPDATE_SERVICE_TYPE     _ULL(0x0000000200)
#define OBJ_UPDATE_IP_PROTO         _ULL(0x0000000400)
#define OBJ_UPDATE_IP_PORT          _ULL(0x0000000800)
#define OBJ_UPDATE_CHECK_REQUEST    _ULL(0x0000001000)
#define OBJ_UPDATE_CHECK_RESPONSE   _ULL(0x0000002000)
#define OBJ_UPDATE_POLLER_NODE      _ULL(0x0000004000)
#define OBJ_UPDATE_IP_ADDR          _ULL(0x0000008000)
#define OBJ_UPDATE_PEER_GATEWAY     _ULL(0x0000010000)
#define OBJ_UPDATE_NETWORK_LIST     _ULL(0x0000020000)
#define OBJ_UPDATE_STATUS_ALG       _ULL(0x0000040000)
#define OBJ_UPDATE_PROXY_NODE       _ULL(0x0000080000)
#define OBJ_UPDATE_FLAGS            _ULL(0x0000100000)
#define OBJ_UPDATE_ACT_EVENT        _ULL(0x0000200000)
#define OBJ_UPDATE_DEACT_EVENT      _ULL(0x0000400000)
#define OBJ_UPDATE_SOURCE_OBJECT    _ULL(0x0000800000)
#define OBJ_UPDATE_ACTIVE_STATUS    _ULL(0x0001000000)
#define OBJ_UPDATE_INACTIVE_STATUS  _ULL(0x0002000000)
#define OBJ_UPDATE_DCI_LIST         _ULL(0x0004000000)
#define OBJ_UPDATE_SCRIPT           _ULL(0x0008000000)
#define OBJ_UPDATE_CLUSTER_TYPE		_ULL(0x0010000000)
#define OBJ_UPDATE_RESOURCES			_ULL(0x0020000000)
#define OBJ_UPDATE_SNMP_PROXY			_ULL(0x0040000000)
#define OBJ_UPDATE_REQUIRED_POLLS   _ULL(0x0080000000)
#define OBJ_UPDATE_TRUSTED_NODES    _ULL(0x0100000000)
#define OBJ_UPDATE_CUSTOM_ATTRS     _ULL(0x0200000000)
#define OBJ_UPDATE_USE_IFXTABLE     _ULL(0x0400000000)
#define OBJ_UPDATE_AUTOBIND         _ULL(0x1000000000)
#define OBJ_UPDATE_SNMP_PORT        _ULL(0x2000000000)
#define OBJ_UPDATE_PRIMARY_NAME     _ULL(0x4000000000)

/**
 * Global user rights
 */
#ifndef NETXMS_CUSTOM_USER_RIGHTS

#define SYSTEM_ACCESS_MANAGE_USERS            MASK_BIT64(0)
#define SYSTEM_ACCESS_SERVER_CONFIG           MASK_BIT64(1)
#define SYSTEM_ACCESS_CONFIGURE_TRAPS         MASK_BIT64(2)
#define SYSTEM_ACCESS_MANAGE_SESSIONS         MASK_BIT64(3)
#define SYSTEM_ACCESS_VIEW_EVENT_DB           MASK_BIT64(4)
#define SYSTEM_ACCESS_EDIT_EVENT_DB           MASK_BIT64(5)
#define SYSTEM_ACCESS_EPP                     MASK_BIT64(6)
#define SYSTEM_ACCESS_MANAGE_ACTIONS          MASK_BIT64(7)
//#define SYSTEM_ACCESS_DELETE_ALARMS           MASK_BIT64(8)  // no longer used, cleared from all users and groups by DB upgrade 71.21; bit can be reused
#define SYSTEM_ACCESS_MANAGE_PACKAGES         MASK_BIT64(9)
#define SYSTEM_ACCESS_VIEW_EVENT_LOG          MASK_BIT64(10)
#define SYSTEM_ACCESS_MANAGE_TOOLS            MASK_BIT64(11)
#define SYSTEM_ACCESS_MANAGE_SCRIPTS          MASK_BIT64(12)
#define SYSTEM_ACCESS_VIEW_TRAP_LOG           MASK_BIT64(13)
#define SYSTEM_ACCESS_VIEW_AUDIT_LOG          MASK_BIT64(14)
#define SYSTEM_ACCESS_MANAGE_AGENT_CFG        MASK_BIT64(15)
#define SYSTEM_ACCESS_PERSISTENT_STORAGE      MASK_BIT64(16)
#define SYSTEM_ACCESS_SEND_NOTIFICATION       MASK_BIT64(17)
//#define SYSTEM_ACCESS_MOBILE_DEVICE_LOGIN     MASK_BIT64(18)  // no longer used, cleared from all users and groups by DB upgrade 72.4; bit can be reused
#define SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS    MASK_BIT64(19)
#define SYSTEM_ACCESS_READ_SERVER_FILES       MASK_BIT64(20)
#define SYSTEM_ACCESS_SERVER_CONSOLE          MASK_BIT64(21)
#define SYSTEM_ACCESS_MANAGE_SERVER_FILES     MASK_BIT64(22)
#define SYSTEM_ACCESS_MANAGE_MAPPING_TBLS     MASK_BIT64(23)
#define SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS     MASK_BIT64(24)
#define SYSTEM_ACCESS_REPORTING_SERVER        MASK_BIT64(25)
#define SYSTEM_ACCESS_MANAGE_AI_TASKS         MASK_BIT64(26)
#define SYSTEM_ACCESS_MANAGE_IMAGE_LIB        MASK_BIT64(27)
#define SYSTEM_ACCESS_UNLINK_ISSUES           MASK_BIT64(28)
#define SYSTEM_ACCESS_VIEW_SYSLOG             MASK_BIT64(29)
#define SYSTEM_ACCESS_USER_SCHEDULED_TASKS    MASK_BIT64(30)
#define SYSTEM_ACCESS_OWN_SCHEDULED_TASKS     MASK_BIT64(31)
#define SYSTEM_ACCESS_ALL_SCHEDULED_TASKS     MASK_BIT64(32)
#define SYSTEM_ACCESS_SCHEDULE_SCRIPT         MASK_BIT64(33)
#define SYSTEM_ACCESS_SCHEDULE_FILE_UPLOAD    MASK_BIT64(34)
#define SYSTEM_ACCESS_SCHEDULE_MAINTENANCE    MASK_BIT64(35)
#define SYSTEM_ACCESS_MANAGE_REPOSITORIES     MASK_BIT64(36)
#define SYSTEM_ACCESS_VIEW_REPOSITORIES       MASK_BIT64(37)
#define SYSTEM_ACCESS_VIEW_ALL_ALARMS         MASK_BIT64(38)
#define SYSTEM_ACCESS_EXTERNAL_INTEGRATION    MASK_BIT64(39)
#define SYSTEM_ACCESS_SETUP_TCP_PROXY         MASK_BIT64(40)
#define SYSTEM_ACCESS_IMPORT_CONFIGURATION    MASK_BIT64(41)
#define SYSTEM_ACCESS_UA_NOTIFICATIONS        MASK_BIT64(42)
#define SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS MASK_BIT64(43)
#define SYSTEM_ACCESS_OBJECT_CATEGORIES       MASK_BIT64(44)
#define SYSTEM_ACCESS_MANAGE_GEO_AREAS        MASK_BIT64(45)
#define SYSTEM_ACCESS_SSH_KEY_CONFIGURATION   MASK_BIT64(46)
#define SYSTEM_ACCESS_MANAGE_OBJECT_QUERIES   MASK_BIT64(47)
#define SYSTEM_ACCESS_MANAGE_2FA_METHODS      MASK_BIT64(48)
#define SYSTEM_ACCESS_MANAGE_AM_SCHEMA        MASK_BIT64(49)
#define SYSTEM_ACCESS_VIEW_ASSET_CHANGE_LOG   MASK_BIT64(50)
#define SYSTEM_ACCESS_VIEW_WELCOME_PAGE       MASK_BIT64(51)
#define SYSTEM_ACCESS_SEARCH_NETWORK          MASK_BIT64(52)
#define SYSTEM_ACCESS_USE_AI_ASSISTANT        MASK_BIT64(53)
#define SYSTEM_ACCESS_MANAGE_AI_SKILLS        MASK_BIT64(54)
#define SYSTEM_ACCESS_VIEW_NOTIFICATION_LOG   MASK_BIT64(55)
#define SYSTEM_ACCESS_VIEW_ACTION_LOG         MASK_BIT64(56)
#define SYSTEM_ACCESS_SCAN_NETWORK            MASK_BIT64(57)
#define SYSTEM_ACCESS_MANAGE_AI_OPERATORS     MASK_BIT64(58)
#define SYSTEM_ACCESS_HTTP_REQUESTS           MASK_BIT64(59)
#define SYSTEM_ACCESS_MANAGE_AI_MEMORY        MASK_BIT64(60)
#define SYSTEM_ACCESS_NXSL_FILE_IO            MASK_BIT64(61)
#define SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES MASK_BIT64(62)

#define SYSTEM_ACCESS_FULL                    _ULL(0x7FFFFFFFFFFBFEFF)  // all defined bits; bits 8 and 18 are currently unassigned

#endif	/* NETXMS_CUSTOM_USER_RIGHTS */

/**
 * Object access rights
 */
#define OBJECT_ACCESS_READ             _ULL(0x00000001)
#define OBJECT_ACCESS_MODIFY           _ULL(0x00000002)
#define OBJECT_ACCESS_CREATE           _ULL(0x00000004)
#define OBJECT_ACCESS_DELETE           _ULL(0x00000008)
#define OBJECT_ACCESS_READ_ALARMS      _ULL(0x00000010)
#define OBJECT_ACCESS_ACL              _ULL(0x00000020)
#define OBJECT_ACCESS_UPDATE_ALARMS    _ULL(0x00000040)
#define OBJECT_ACCESS_SEND_EVENTS      _ULL(0x00000080)
#define OBJECT_ACCESS_CONTROL          _ULL(0x00000100)
#define OBJECT_ACCESS_TERM_ALARMS      _ULL(0x00000200)
#define OBJECT_ACCESS_PUSH_DATA        _ULL(0x00000400)
#define OBJECT_ACCESS_CREATE_ISSUE     _ULL(0x00000800)
#define OBJECT_ACCESS_DOWNLOAD         _ULL(0x00001000)
#define OBJECT_ACCESS_UPLOAD           _ULL(0x00002000)
#define OBJECT_ACCESS_MANAGE_FILES     _ULL(0x00004000)
#define OBJECT_ACCESS_MAINTENANCE      _ULL(0x00008000)
#define OBJECT_ACCESS_READ_AGENT       _ULL(0x00010000)
#define OBJECT_ACCESS_READ_SNMP        _ULL(0x00020000)
#define OBJECT_ACCESS_SCREENSHOT       _ULL(0x00040000)
#define OBJECT_ACCESS_WRITE_MJOURNAL   _ULL(0x00080000)
#define OBJECT_ACCESS_CONFIGURE_AGENT  _ULL(0x00100000)
#define OBJECT_ACCESS_EDIT_COMMENTS    _ULL(0x00200000)
#define OBJECT_ACCESS_EDIT_RESP_USERS  _ULL(0x00400000)
#define OBJECT_ACCESS_DELEGATED_READ   _ULL(0x00800000)
#define OBJECT_ACCESS_MANAGE_POLICIES  _ULL(0x01000000)
#define OBJECT_ACCESS_MANAGE_INCIDENTS _ULL(0x02000000)
#define OBJECT_ACCESS_READ_CREDENTIALS _ULL(0x04000000)
#define OBJECT_ACCESS_QUERY_WEBSVC     _ULL(0x08000000)
#define OBJECT_ACCESS_UPLOAD_DEVICE_CONFIG _ULL(0x10000000)
#define OBJECT_ACCESS_READ_DEVICE_CONFIG   _ULL(0x20000000)
#define OBJECT_ACCESS_READ_DC_CONFIG       _ULL(0x40000000)
#define OBJECT_ACCESS_EXECUTE_SCRIPT       _ULL(0x80000000)
#define OBJECT_ACCESS_MANAGE_KPI           _ULL(0x100000000)

/**
 * Event processing policy chain access rights
 */
#define EPP_CHAIN_ACCESS_READ          0x00000001
#define EPP_CHAIN_ACCESS_EDIT          0x00000002

/**
 * Object sync flags
 */
#define OBJECT_SYNC_SEND_UPDATES    0x0001
#define OBJECT_SYNC_DUAL_CONFIRM    0x0002
#define OBJECT_SYNC_ALLOW_PARTIAL   0x0004

/**
 * User/group flags
 */
#define UF_MODIFIED                 0x0001
#define UF_DELETED                  0x0002
#define UF_DISABLED                 0x0004
#define UF_CHANGE_PASSWORD          0x0008
#define UF_CANNOT_CHANGE_PASSWORD   0x0010
#define UF_INTRUDER_LOCKOUT         0x0020
#define UF_PASSWORD_NEVER_EXPIRES   0x0040
#define UF_LDAP_USER                0x0080
#define UF_SYNC_EXCEPTION           0x0100
#define UF_CLOSE_OTHER_SESSIONS     0x0200
#define UF_TOKEN_AUTH_ONLY          0x0400
#define UF_2FA_EXEMPT               0x0800
#define UF_2FA_ENFORCE              0x1000
#define UF_SERVICE_ACCOUNT          0x2000

/**
 * Fields for NXCModifyUserEx
 */
#define USER_MODIFY_LOGIN_NAME         0x00000001
#define USER_MODIFY_DESCRIPTION        0x00000002
#define USER_MODIFY_FULL_NAME          0x00000004
#define USER_MODIFY_FLAGS              0x00000008
#define USER_MODIFY_ACCESS_RIGHTS      0x00000010
#define USER_MODIFY_MEMBERS            0x00000020
#define USER_MODIFY_CERT_MAPPING       0x00000040
#define USER_MODIFY_AUTH_METHOD        0x00000080
#define USER_MODIFY_PASSWD_LENGTH      0x00000100
#define USER_MODIFY_TEMP_DISABLE       0x00000200
#define USER_MODIFY_CUSTOM_ATTRIBUTES  0x00000400
#define USER_MODIFY_UI_ACCESS_RULES    0x00000800
#define USER_MODIFY_GROUP_MEMBERSHIP   0x00001000
#define USER_MODIFY_EMAIL              0x00002000
#define USER_MODIFY_PHONE_NUMBER       0x00004000
#define USER_MODIFY_2FA_BINDINGS       0x00008000

/**
 * Certificate mapping methods
 */
enum CertificateMappingMethod
{
   MAP_CERTIFICATE_BY_SUBJECT     = 0,
   MAP_CERTIFICATE_BY_PUBKEY      = 1,
   MAP_CERTIFICATE_BY_CN          = 2,
   MAP_CERTIFICATE_BY_TEMPLATE_ID = 3
};

/**
 * User database change notification types
 */
#define USER_DB_CREATE              0
#define USER_DB_DELETE              1
#define USER_DB_MODIFY              2

/**
 * Data collection object types
 */
#define DCO_TYPE_GENERIC   0
#define DCO_TYPE_ITEM      1
#define DCO_TYPE_TABLE     2

/**
 * Types of historical DCI data
 */
enum HistoricalDataType
{
   HDT_PROCESSED = 0,
   HDT_RAW = 1,
   HDT_RAW_AND_PROCESSED = 2,
   HDT_FULL_TABLE = 3
};

/**
 * DCI history export: request flags, output formats, and downloadable file types
 */
#define DATA_EXPORT_FLAG_ANONYMIZE        0x0001
#define DATA_EXPORT_FLAG_KEEP_MAPPING     0x0002
#define DATA_EXPORT_FLAG_INCLUDE_EVENTS   0x0004

#define DATA_EXPORT_FORMAT_CSV            0

#define DATA_EXPORT_FILE_ARCHIVE          0
#define DATA_EXPORT_FILE_MAPPING          1

/**
 * DCI flags
 */
#define DCF_DETECT_ANOMALIES         ((uint32_t)0x000001)  // anomaly detection is enabled
#define DCF_ALL_THRESHOLDS           ((uint32_t)0x000002)
#define DCF_RAW_VALUE_OCTET_STRING   ((uint32_t)0x000004)
#define DCF_SHOW_ON_OBJECT_TOOLTIP   ((uint32_t)0x000008)
#define DCF_AGGREGATE_FUNCTION_MASK  ((uint32_t)0x000070)
#define DCF_AGGREGATE_ON_CLUSTER     ((uint32_t)0x000080)
#define DCF_TRANSFORM_AGGREGATED     ((uint32_t)0x000100)
#define DCF_ANOMALY_LLM_TUNING       ((uint32_t)0x000200)  // LLM tuning of anomaly detection settings is enabled
#define DCF_CALCULATE_NODE_STATUS    ((uint32_t)0x000400)
#define DCF_SHOW_IN_OBJECT_OVERVIEW  ((uint32_t)0x000800)
#define DCF_CACHE_MODE_MASK          ((uint32_t)0x003000)
#define DCF_AGGREGATE_WITH_ERRORS    ((uint32_t)0x004000)
#define DCF_HIDE_ON_LAST_VALUES_PAGE ((uint32_t)0x008000)
#define DCF_MULTIPLIERS_MASK         ((uint32_t)0x030000)
#define DCF_STORE_CHANGES_ONLY       ((uint32_t)0x040000)
#define DCF_UNSUPPORTED_AS_ERROR     ((uint32_t)0x080000)
#define DCF_USE_SNMP_MIB_ENUM        ((uint32_t)0x100000)
#define DCF_ADD_INSTANCE_OID_COLUMN  ((uint32_t)0x200000)
#define DCF_TEMPLATE_OVERRIDE        ((uint32_t)0x400000)

/**
 * Problems with training of DCI anomaly detection model
 */
#define ANOMALY_TRAINING_NO_STORAGE       ((uint32_t)0x0001)   // collected values are not stored, model cannot be trained
#define ANOMALY_TRAINING_READ_ERROR       ((uint32_t)0x0002)   // collected values cannot be read from database, model was not trained
#define ANOMALY_TRAINING_SPARSE_SAMPLES   ((uint32_t)0x0004)   // not every collected value is stored, detection is less accurate
#define ANOMALY_TRAINING_SHORT_RETENTION  ((uint32_t)0x0008)   // retention time is shorter than training range, detection is less accurate
#define ANOMALY_TRAINING_CHANGES_ONLY     ((uint32_t)0x0010)   // only changed values are stored, model cannot be trained
#define ANOMALY_TRAINING_INSUFFICIENT_HISTORY ((uint32_t)0x0020) // available history has less days with data than minimum number of training days, model stays in learning state

/**
 * DCI state flags
 */
#define DCO_STATE_DISABLED_BY_USER   ((uint32_t)0x00001)

/**
 * Get cluster aggregation function from DCI flags
 */
#define DCF_GET_AGGREGATION_FUNCTION(flags) (((flags) & DCF_AGGREGATE_FUNCTION_MASK) >> 4)

/**
 * Set cluster aggregation function in DCI flags
 */
#define DCF_SET_AGGREGATION_FUNCTION(flags,func) (((flags) & ~DCF_AGGREGATE_FUNCTION_MASK) | (((func) & 0x07) << 4))

/**
 * Get cache mode from DCI flags
 */
#define DCF_GET_CACHE_MODE(flags) (((flags) & DCF_CACHE_MODE_MASK) >> 12)

/**
 * Set cache mode in DCI flags
 */
#define DCF_SET_CACHE_MODE(flags,mode) (((flags) & ~DCF_CACHE_MODE_MASK) | (((mode) & 0x03) << 12))

/**
 * DCTable column flags
 */
#define TCF_DATA_TYPE_MASK          ((uint16_t)0x000F)
#define TCF_AGGREGATE_FUNCTION_MASK ((uint16_t)0x0070)
#define TCF_INSTANCE_COLUMN         ((uint16_t)0x0100)
#define TCF_RESERVED_1              ((uint16_t)0x0200) /* was TCF_INSTANCE_LABEL_COLUMN, kept to avoid reusing same bit */
#define TCF_SNMP_HEX_STRING         ((uint16_t)0x0400)

/**
 * Get cluster aggregation function from column flags
 */
#define TCF_GET_AGGREGATION_FUNCTION(flags) (((flags) & TCF_AGGREGATE_FUNCTION_MASK) >> 4)
#define TCF_SET_AGGREGATION_FUNCTION(flags,func) (((flags) & ~DCF_AGGREGATE_FUNCTION_MASK) | (((func) & 0x07) << 4))

/**
 * Get data type from column flags
 */
#define TCF_GET_DATA_TYPE(flags) ((flags) & TCF_DATA_TYPE_MASK)
#define TCF_SET_DATA_TYPE(flags,dt) (((flags) & ~TCF_DATA_TYPE_MASK) | ((dt) & 0x0F))

/**
 * Aggregation functions
 */
#define DCF_FUNCTION_SUM 0
#define DCF_FUNCTION_AVG 1
#define DCF_FUNCTION_MIN 2
#define DCF_FUNCTION_MAX 3

/**
 * SNMP raw types
 */
#define SNMP_RAWTYPE_NONE           0
#define SNMP_RAWTYPE_INT32          1
#define SNMP_RAWTYPE_UINT32         2
#define SNMP_RAWTYPE_INT64          3
#define SNMP_RAWTYPE_UINT64         4
#define SNMP_RAWTYPE_DOUBLE         5
#define SNMP_RAWTYPE_IP_ADDR        6
#define SNMP_RAWTYPE_MAC_ADDR       7
#define SNMP_RAWTYPE_IP6_ADDR       8

/**
 * Data sources
 */
#define DS_INTERNAL           0
#define DS_NATIVE_AGENT       1
#define DS_SNMP_AGENT         2
#define DS_WEB_SERVICE        3
#define DS_PUSH_AGENT         4
#define DS_WINPERF            5
#define DS_SMCLP              6
#define DS_SCRIPT             7
#define DS_SSH                8
#define DS_MQTT               9
#define DS_DEVICE_DRIVER      10
#define DS_MODBUS             11
#define DS_ETHERNET_IP        12
#define DS_CLOUD_CONNECTOR    13
#define DS_OTLP               14
#define DS_TRAFFIC_OBSERVER   15
#define DS_NETCONF            16
#define DS_COMPUTED           17
#define DS_BACNET             18

/**
 * Resource state
 */
#define RESOURCE_STATE_UNKNOWN       0
#define RESOURCE_STATE_ACTIVE        1
#define RESOURCE_STATE_DEGRADED      2
#define RESOURCE_STATE_INACTIVE      3
#define RESOURCE_STATE_FAILED        4
#define RESOURCE_STATE_CREATING      5
#define RESOURCE_STATE_DELETING      6
#define RESOURCE_STATE_UNREACHABLE   7

/**
 * Observation point state
 */
#define OBSERVATION_POINT_STATE_UNKNOWN    0
#define OBSERVATION_POINT_STATE_ACTIVE     1
#define OBSERVATION_POINT_STATE_INACTIVE   2

/**
 * Traffic observer connection state
 */
#define TRAFFIC_OBSERVER_STATE_UNKNOWN      0
#define TRAFFIC_OBSERVER_STATE_CONNECTED    1
#define TRAFFIC_OBSERVER_STATE_UNREACHABLE  2
#define TRAFFIC_OBSERVER_STATE_AUTH_FAILURE 3

/**
 * Traffic data query types (CMD_QUERY_TRAFFIC_DATA)
 */
#define TRAFFIC_QUERY_ACTIVE_HOSTS          1
#define TRAFFIC_QUERY_HOST_PEERS            2
#define TRAFFIC_QUERY_TIMESERIES            3

/**
 * Metric aggregation types
 */
#define METRIC_AGGREGATION_AVERAGE   0
#define METRIC_AGGREGATION_MIN       1
#define METRIC_AGGREGATION_MAX       2
#define METRIC_AGGREGATION_TOTAL     3
#define METRIC_AGGREGATION_COUNT     4

/**
 * Item status
 */
#define ITEM_STATUS_ACTIVE          0
#define ITEM_STATUS_DISABLED        1
#define ITEM_STATUS_NOT_SUPPORTED   2

/**
 * Delta calculation methods for DCIs
 */
#define DCM_ORIGINAL_VALUE       0
#define DCM_SIMPLE               1
#define DCM_AVERAGE_PER_SECOND   2
#define DCM_AVERAGE_PER_MINUTE   3

/**
 * Threshold functions
 */
enum ThresholdFunction
{
   F_LAST           = 0,
   F_AVERAGE        = 1,
   F_MEAN_DEVIATION = 2,
   F_DIFF           = 3,
   F_ERROR          = 4,
   F_SUM            = 5,
   F_SCRIPT         = 6,
   F_ABS_DEVIATION  = 7,
   F_ANOMALY        = 8
};

/**
 * DCI aggregation functions
 */
enum AggregationFunction
{
   DCI_AGG_LAST = 0,
   DCI_AGG_MIN  = 1,
   DCI_AGG_MAX  = 2,
   DCI_AGG_AVG  = 3,
   DCI_AGG_SUM  = 4
};

/**
 * Threshold operations
 */
#define OP_LE        0
#define OP_LE_EQ     1
#define OP_EQ        2
#define OP_GT_EQ     3
#define OP_GT        4
#define OP_NE        5
#define OP_LIKE      6
#define OP_NOTLIKE   7
#define OP_ILIKE     8  /* case-insensitive "like" */
#define OP_INOTLIKE  9  /* case-insensitive "not like" */

/**
 * DCI base units
 */
#define DCI_BASEUNITS_OTHER             0
#define DCI_BASEUNITS_CUSTOM            1
#define DCI_BASEUNITS_BYTES             2
#define DCI_BASEUNITS_BITS              3
#define DCI_BASEUNITS_SECONDS           4
#define DCI_BASEUNITS_PERCENTS          5
#define DCI_BASEUNITS_BITS_PER_SECOND   6
#define DCI_BASEUNITS_BYTES_PER_SECOND  7

/**
 * DCI instance discovery methods
 */
#define IDM_NONE                        0
#define IDM_AGENT_LIST                  1
#define IDM_AGENT_TABLE                 2
#define IDM_SNMP_WALK_VALUES            3
#define IDM_SNMP_WALK_OIDS              4
#define IDM_SCRIPT                      5
#define IDM_WINPERF                     6
#define IDM_WEB_SERVICE                 7
#define IDM_INTERNAL_TABLE              8
#define IDM_SMCLP_TARGETS               9
#define IDM_SMCLP_PROPERTIES           10
#define IDM_PUSH                       11
#define IDM_OTLP                       12

/**
 * Event policy rule flags
 */
#define RF_STOP_PROCESSING       0x000001
#define RF_NEGATED_SOURCE        0x000002
#define RF_NEGATED_EVENTS        0x000004
#define RF_GENERATE_ALARM        0x000008
#define RF_DISABLED              0x000010
#define RF_TERMINATE_BY_REGEXP   0x000020
#define RF_SEVERITY_INFO         0x000100
#define RF_SEVERITY_WARNING      0x000200
#define RF_SEVERITY_MINOR        0x000400
#define RF_SEVERITY_MAJOR        0x000800
#define RF_SEVERITY_CRITICAL     0x001000
#define RF_CREATE_TICKET         0x002000
#define RF_ACCEPT_CORRELATED     0x004000
#define RF_NEGATED_TIME_FRAMES   0x008000
#define RF_START_DOWNTIME        0x010000
#define RF_END_DOWNTIME          0x020000
#define RF_REQUEST_AI_COMMENT    0x040000
#define RF_CREATE_INCIDENT       0x080000
#define RF_AI_ANALYZE_INCIDENT   0x100000
#define RF_AI_AUTO_ASSIGN        0x200000
#define RF_SET_LOG_FLAG          0x400000
#define RF_CLEAR_LOG_FLAG        0x800000

/**
 * Event policy rule error flags. Calculated by server when policy is sent to client, read-only for client.
 */
#define EPP_ERROR_MISSING_SOURCE_OBJECT      0x00000001
#define EPP_ERROR_MISSING_EVENT              0x00000002
#define EPP_ERROR_MISSING_ACTION             0x00000004
#define EPP_ERROR_MISSING_ALARM_CATEGORY     0x00000008
#define EPP_ERROR_FILTER_SCRIPT              0x00000010
#define EPP_ERROR_ACTION_SCRIPT              0x00000020

/**
 * Network map flags
 */
#define MF_SHOW_STATUS_ICON        0x00000001
#define MF_SHOW_STATUS_FRAME       0x00000002
#define MF_SHOW_STATUS_BKGND       0x00000004
#define MF_SHOW_END_NODES          0x00000008
#define MF_CALCULATE_STATUS        0x00000010
#define MF_FILTER_OBJECTS          0x00000020
#define MF_SHOW_LINK_DIRECTION     0x00000040
#define MF_USE_L1_TOPOLOGY         0x00000080
#define MF_CENTER_BKGND_IMAGE      0x00000100
#define MF_TRANSLUCENT_LABEL_BKGND 0x00000200
#define MF_DONT_UPDATE_LINK_TEXT   0x00000400
#define MF_FIT_BKGND_IMAGE         0x00000800
#define MF_FIT_TO_SCREEN           0x00001000
#define MF_SHOW_AS_OBJECT_VIEW     0x00002000
#define MF_SHOW_TRAFFIC            0x00004000
#define MF_SHOW_WIFI_CLIENTS       0x00008000

/**
 * Network map types
 */
#define MAP_TYPE_CUSTOM                      0
#define MAP_TYPE_LAYER2_TOPOLOGY             1
#define MAP_TYPE_IP_TOPOLOGY                 2
#define MAP_INTERNAL_COMMUNICATION_TOPOLOGY  3
#define MAP_TYPE_OSPF_TOPOLOGY               4
#define MAP_TYPE_HYBRID_TOPOLOGY             5

/**
 * Network map layouts
 */
#define MAP_LAYOUT_MANUAL        0x7FFF
#define MAP_LAYOUT_SPRING        0
#define MAP_LAYOUT_RADIAL        1
#define MAP_LAYOUT_HTREE         2
#define MAP_LAYOUT_VTREE		   3
#define MAP_LAYOUT_SPARSE_VTREE  4

/**
 * Network map canvas type
 */
enum class MapCanvasType
{
   GRAPH        = 0,
   GEOGRAPHICAL = 1
};

/**
 * Network map initial view mode (geographical canvas only)
 */
enum class MapInitialViewMode
{
   FIT_TO_SCREEN   = 0,
   ZOOM_AND_CENTER = 1
};

/**
 * Core subscription channels
 */
#define NXC_CHANNEL_AGENT_TUNNELS   L"Core.AgentTunnels"
#define NXC_CHANNEL_ALARMS          L"Core.Alarms"
#define NXC_CHANNEL_AUDIT_LOG       L"Core.Audit"
#define NXC_CHANNEL_DC_THRESHOLDS   L"Core.DC.Thresholds"
#define NXC_CHANNEL_EVENTS          L"Core.Events"
#define NXC_CHANNEL_GEO_AREAS       L"Core.GeoAreas"
#define NXC_CHANNEL_OBJECTS         L"Core.Objects"
#define NXC_CHANNEL_PACKAGE_JOBS    L"Core.PackageJobs"
#define NXC_CHANNEL_SNMP_TRAPS      L"Core.SNMP.Traps"
#define NXC_CHANNEL_SYSLOG          L"Core.Syslog"
#define NXC_CHANNEL_USERDB          L"Core.UserDB"

/**
 * Node creation flags
 */
#define NXC_NCF_DISABLE_ICMP         0x0001
#define NXC_NCF_DISABLE_NXCP         0x0002
#define NXC_NCF_DISABLE_SNMP         0x0004
#define NXC_NCF_CREATE_UNMANAGED     0x0008
#define NXC_NCF_ENTER_MAINTENANCE    0x0010
#define NXC_NCF_AS_ZONE_PROXY        0x0020
#define NXC_NCF_DISABLE_ETHERNET_IP  0x0040
#define NXC_NCF_SNMP_SETTINGS_LOCKED 0x0080
#define NXC_NCF_EXTERNAL_GATEWAY     0x0100
#define NXC_NCF_DISABLE_SSH          0x0200
#define NXC_NCF_DISABLE_MODBUS_TCP   0x0400
#define NXC_NCF_DISABLE_VNC          0x0800
#define NXC_NCF_DISABLE_BACNET       0x1000

/**
 * Network range scan request flags
 */
#define NSCAN_PROBE_AGENT          0x0001
#define NSCAN_PROBE_SNMP           0x0002
#define NSCAN_REPORT_UNREACHABLE   0x0004
#define NSCAN_RESOLVE_HOSTNAMES    0x0008
#define NSCAN_PROBE_MODBUS         0x0010
#define NSCAN_PROBE_ETHERNET_IP    0x0020
#define NSCAN_PROBE_BACNET         0x0040

/**
 * Network range scan per-host result flags
 */
#define NSCAN_HOST_REACHABLE       0x0001
#define NSCAN_HAS_AGENT            0x0002
#define NSCAN_HAS_SNMP             0x0004
#define NSCAN_HAS_TCP_PORT_OPEN    0x0008
#define NSCAN_HAS_MODBUS           0x0010
#define NSCAN_HAS_ETHERNET_IP      0x0020
#define NSCAN_HAS_BACNET           0x0040

/**
 * Agent data cache modes
 */
#define AGENT_CACHE_DEFAULT      0
#define AGENT_CACHE_ON           1
#define AGENT_CACHE_OFF          2

/**
 * Server components
 */
#define SRV_COMPONENT_DISCOVERY_MGR    1

/**
 * Configuration import flags
 */
#define CFG_IMPORT_REPLACE_EVENTS                     0x00000001
#define CFG_IMPORT_REPLACE_ACTIONS                    0x00000002
#define CFG_IMPORT_REPLACE_TEMPLATES                  0x00000004
#define CFG_IMPORT_REPLACE_TRAPS                      0x00000008
#define CFG_IMPORT_REPLACE_SCRIPTS                    0x00000010
#define CFG_IMPORT_REPLACE_SUMMARY_TABLES             0x00000020
#define CFG_IMPORT_REPLACE_OBJECT_TOOLS               0x00000040
#define CFG_IMPORT_REPLACE_EPP_RULES                  0x00000080
#define CFG_IMPORT_REPLACE_TEMPLATE_NAMES_LOCATIONS   0x00000100
#define CFG_IMPORT_DELETE_EMPTY_TEMPLATE_GROUPS       0x00000200
#define CFG_IMPORT_REPLACE_WEB_SVCERVICE_DEFINITIONS  0x00000400
#define CFG_IMPORT_REPLACE_AM_DEFINITIONS             0x00000800
#define CFG_IMPORT_REPLACE_LOGPARSER_MACROS           0x00001000
#define CFG_IMPORT_REPLACE_SYSLOG_PARSERS             0x00002000
#define CFG_IMPORT_REPLACE_WINDOWS_LOG_PARSERS        0x00004000
#define CFG_IMPORT_REPLACE_MAPPING_TABLES             0x00008000
#define CFG_IMPORT_REPLACE_OTEL_LOG_PARSERS           0x00010000
#define CFG_IMPORT_REPLACE_NETCONF_QUERIES            0x00020000
#define CFG_IMPORT_REPLACE_RETENTION_POLICIES         0x00040000
#define CFG_IMPORT_REPLACE_EVERYTHING                 0x0007FFFF
#define CFG_IMPORT_IGNORE_MISSING_EPP_ACTIONS         0x00100000
#define CFG_IMPORT_IGNORE_MISSING_EPP_EVENTS          0x00200000

/**
 * Configuration export flags
 */
#define CFG_EXPORT_SKIP_UNEXPORTABLE_FILES            0x00000001

/**
* Alarm category flags
*/
#define ALARM_MODIFY_CATEGORY      0x0001
#define ALARM_MODIFY_ACCESS_LIST   0x0002

//
// Graph access flags
//

#define NXGRAPH_ACCESS_READ		0x01
#define NXGRAPH_ACCESS_WRITE		0x02


//
// Cluster types
//

#define CLUSTER_TYPE_GENERIC			0


//
// SNMP trap flags
//

#define TRAP_VARBIND_FORCE_TEXT     0x0001

/**
 * DCI resolve flags
 */
#define DCI_RES_SEARCH_NAME   0x01

#ifdef __cplusplus

/**
 * Action types
 */
enum class ServerActionType
{
   LOCAL_COMMAND = 0,
   AGENT_COMMAND = 1,
   SSH_COMMAND = 2,
   NOTIFICATION = 3,
   FORWARD_EVENT = 4,
   NXSL_SCRIPT = 5
};

/**
 * IP network
 */
struct IP_NETWORK
{
   UINT32 dwAddr;
   UINT32 dwMask;
};

/**
 * Agent's parameter information
 */
struct NXC_AGENT_PARAM
{
   TCHAR szName[MAX_PARAM_NAME];
   TCHAR szDescription[MAX_DB_STRING];
   int iDataType;
};

/**
 * Alarm structure
 */
struct NXC_ALARM
{
   uint64_t sourceEventId;   // Originating event ID
   uint32_t alarmId;         // Unique alarm ID
   uint32_t creationTime;    // Alarm creation time in UNIX time format
   uint32_t lastChangeTime;  // Alarm's last change time in UNIX time format
   uint32_t sourceObject;    // Source object ID
   uint32_t sourceEventCode; // Originating event code
   uint32_t dciId;           // related DCI ID
   BYTE currentSeverity;   // Alarm's current severity
   BYTE originalSeverity;  // Alarm's original severity
   BYTE state;             // Current state
   BYTE helpDeskState;     // State of alarm in helpdesk system
   uint32_t ackByUser;       // ID of user who was acknowledged this alarm (0 for system)
   uint32_t resolvedByUser;  // ID of user who was resolved this alarm (0 for system)
   uint32_t termByUser;      // ID of user who was terminated this alarm (0 for system)
   uint32_t repeatCount;
   uint32_t timeout;
   uint32_t timeoutEvent;
   TCHAR message[MAX_EVENT_MSG_LENGTH];
   TCHAR key[MAX_DB_STRING];
   TCHAR helpDeskRef[MAX_HELPDESK_REF_LEN];
   void *userData;         // Can be freely used by client application
   uint32_t noteCount;       // Number of notes added to alarm
   uint32_t ackTimeout;      // Sticky acknowledgment end time. If acknowladgmant without timeout put 0
};

/**
 * Condition's input DCI definition
 */
struct INPUT_DCI
{
   uint32_t id;
   uint32_t nodeId;
   int function;    // Average, last, diff
   int polls;       // Number of polls used for average
};

/**
 * Cluster resource
 */
struct CLUSTER_RESOURCE
{
   uint32_t dwId;
	TCHAR szName[MAX_DB_STRING];
	InetAddress ipAddr;
	uint32_t dwCurrOwner;
};

#endif	/* __cplusplus */

#endif   /* _nxcldefs_h_ */
