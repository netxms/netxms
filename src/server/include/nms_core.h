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
** File: nms_core.h
**
**/

#ifndef _nms_core_h_
#define _nms_core_h_

#ifndef MODULE_NXDBMGR_EXTENSION

#ifdef NXCORE_EXPORTS
#define NXCORE_EXPORTABLE __EXPORT
#else
#define NXCORE_EXPORTABLE __IMPORT
#endif

#define LIBNXCL_NO_DECLARATIONS  1

#include <nms_common.h>
#include <iosfwd>
#include <set>

#include <openssl/ssl.h>

/**
 * Unique identifier group codes
 */
#define IDG_NETWORK_OBJECT          0
#define IDG_EVENT                   1
#define IDG_ITEM                    2
#define IDG_SNMP_TRAP               3
#define IDG_ACTION                  4
#define IDG_THRESHOLD               5
#define IDG_USER                    6
#define IDG_USER_GROUP              7
#define IDG_ALARM                   8
#define IDG_ALARM_NOTE              9
#define IDG_PACKAGE                 10
#define IDG_BUSINESS_SERVICE_TICKET 11
#define IDG_OBJECT_TOOL             12
#define IDG_SCRIPT                  13
#define IDG_AGENT_CONFIG            14
#define IDG_GRAPH                   15
#define IDG_AUTHTOKEN               16
#define IDG_MAPPING_TABLE           17
#define IDG_DCI_SUMMARY_TABLE       18
#define IDG_ALARM_CATEGORY          19
#define IDG_UA_MESSAGE              20
#define IDG_RACK_ELEMENT            21
#define IDG_PHYSICAL_LINK           22
#define IDG_WEBSVC_DEFINITION       23
#define IDG_OBJECT_CATEGORY         24
#define IDG_GEO_AREA                25
#define IDG_SSH_KEY                 26
#define IDG_OBJECT_QUERY            27
#define IDG_BUSINESS_SERVICE_CHECK  28
#define IDG_BUSINESS_SERVICE_RECORD 29
#define IDG_MAINTENANCE_JOURNAL     30
#define IDG_PACKAGE_DEPLOYMENT_JOB  31
#define IDG_INCIDENT                32
#define IDG_INCIDENT_COMMENT        33
#define IDG_INCIDENT_ACTIVITY       34
#define IDG_SC_MIGRATION_TASK       35
#define IDG_TRUSTED_DEVICE          36
#define IDG_CONNECTION_HISTORY      37
#define IDG_AI_SAVED_PROMPT         38
#define IDG_NETCONF_QUERY           39
#define IDG_ROOM_ELEMENT            40
#define IDG_AI_CHAT                 41
#define IDG_RETENTION_POLICY        42

/**** Common includes ****/
#include <nms_util.h>
#include <dbdrv.h>
#include <nms_cscp.h>
#include <uuid.h>
#include <nxsrvapi.h>
#include <nxqueue.h>
#include <nxsnmp.h>
#include <nxmodule.h>
#include <nxsl.h>
#include <nxdbapi.h>
#include <nddrv.h>
#include <nxproc.h>
#include <nxkpi.h>

/**** ID functions *****/
bool InitIdTable();
uint32_t NXCORE_EXPORTABLE CreateUniqueId(int group);
void SaveCurrentFreeId();
bool SaveFirstFreeDCIId(DB_HANDLE hdb);

/**** Server includes ****/
#include "server_console.h"
#include "nms_dcoll.h"
#include "nxcore_winperf.h"
#include "nxcore_schedule.h"
#include "nms_objects.h"
#include "nms_script.h"

/**
 * Common constants and macros
 */
#define DEFAULT_AFFINITY_MASK    0xFFFFFFFF

#define PING_TIME_TIMEOUT     10000

#define DEBUG_TAG_AGENT             _T("node.agent")
#define DEBUG_TAG_AUTOBIND_POLL     _T("poll.autobind")
#define DEBUG_TAG_BIZSVC            _T("bizsvc")
#define DEBUG_TAG_CONF_POLL         _T("poll.conf")
#define DEBUG_TAG_DC_AGENT          _T("dc.agent")
#define DEBUG_TAG_DC_ANOMALY        _T("dc.anomaly")
#define DEBUG_TAG_DC_CACHE          _T("dc.cache")
#define DEBUG_TAG_DC_COLLECTOR      _T("dc.collector")
#define DEBUG_TAG_DC_EIP            _T("dc.eip")
#define DEBUG_TAG_DC_MODBUS         _T("dc.modbus")
#define DEBUG_TAG_DC_BACNET         L"dc.bacnet"
#define DEBUG_TAG_DC_NETCONF        _T("dc.netconf")
#define DEBUG_TAG_DC_POLLER         _T("dc.poller")
#define DEBUG_TAG_DC_RTREAD         _T("dc.rtread")
#define DEBUG_TAG_DC_SSH            _T("dc.ssh")
#define DEBUG_TAG_DC_TEMPLATES      _T("dc.templates")
#define DEBUG_TAG_DC_THRESHOLDS     _T("dc.thresholds")
#define DEBUG_TAG_DC_TRANSFORM      _T("dc.transform")
#define DEBUG_TAG_INSTANCE_POLL     _T("poll.instance")
#define DEBUG_TAG_GEOLOCATION       _T("geolocation")
#define DEBUG_TAG_LOGS              _T("logs")
#define DEBUG_TAG_MAINTENANCE       _T("obj.maint")
#define DEBUG_TAG_OBJECT_INIT       _T("obj.init")
#define DEBUG_TAG_OBJECT_RELATIONS  _T("obj.relations")
#define DEBUG_TAG_OBJECT_LIFECYCLE  _T("obj.lifecycle")
#define DEBUG_TAG_OBJECT_DATA       _T("obj.data")
#define DEBUG_TAG_SSH               _T("ssh")
#define DEBUG_TAG_STATUS_POLL       _T("poll.status")
#define DEBUG_TAG_TOPOLOGY_POLL     _T("poll.topology")
#define DEBUG_TAG_VNC               _T("vnc")

/**
 * Exit codes for console commands
 */
#define CMD_EXIT_CONTINUE        0
#define CMD_EXIT_CLOSE_SESSION   1
#define CMD_EXIT_SHUTDOWN        2

/**
 * Network discovery mode
 */
#define DISCOVERY_DISABLED       0
#define DISCOVERY_PASSIVE_ONLY   1
#define DISCOVERY_ACTIVE         2

/**
 * Client session flags
 */
#define CSF_TERMINATED           ((uint32_t)0x00000001)
#define CSF_EPP_UPLOAD           ((uint32_t)0x00000010)
#define CSF_CONSOLE_OPEN         ((uint32_t)0x00000020)
#define CSF_AUTHENTICATED        ((uint32_t)0x00000080)
#define CSF_COMPRESSION_ENABLED  ((uint32_t)0x00000100)
#define CSF_OBJECT_SYNC_FINISHED ((uint32_t)0x00000800)
#define CSF_OBJECTS_OUT_OF_SYNC  ((uint32_t)0x00001000)
#define CSF_TERMINATE_REQUESTED  ((uint32_t)0x00002000)
#define CSF_KEEP_OTHER_SESSIONS  ((uint32_t)0x00004000)

/**
 * Options for primary IP update on status poll
 */
enum class PrimaryIPUpdateMode
{
   NEVER = 0,
   ALWAYS = 1,
   ON_FAILURE = 2
};

/**
 * Certificate types
 */
enum CertificateType
{
   CERT_TYPE_TRUSTED_CA = 0,
   CERT_TYPE_USER = 1,
   CERT_TYPE_AGENT = 2,
   CERT_TYPE_SERVER = 3
};

/**
 * Certificate operations
 */
enum CertificateOperation
{
   ISSUE_CERTIFICATE = 1,
   REVOKE_CERTIFICATE = 2
};

/**
 * "Reload CRLs" scheduled task
 */
#define RELOAD_CRLS_TASK_ID _T("System.ReloadCRLs")

/**
 * "Execute report" scheduled task
 */
#define EXECUTE_REPORT_TASK_ID _T("Report.Execute")

/**
 * Audit subsystems
 */
#define AUDIT_SECURITY     _T("SECURITY")
#define AUDIT_OBJECTS      _T("OBJECTS")
#define AUDIT_SYSCFG       _T("SYSCFG")
#define AUDIT_CONSOLE      _T("CONSOLE")
#define AUDIT_NETWORK      _T("NETWORK")
#define AUDIT_AI           _T("AI")

#define AUDIT_SYSTEM_SID   (-1)

/**
 * Event handling subsystem definitions
 */
#include "nms_events.h"
#include "nms_actions.h"
#include <efdrv.h>
#include "nms_alarm.h"

/**
 * New node flags
 */
#define NNF_IS_SNMP           0x0001
#define NNF_IS_AGENT          0x0002
#define NNF_IS_ROUTER         0x0004
#define NNF_IS_BRIDGE         0x0008
#define NNF_IS_PRINTER        0x0010
#define NNF_IS_CDP            0x0020
#define NNF_IS_SONMP          0x0040
#define NNF_IS_LLDP           0x0080
#define NNF_IS_SSH            0x0100

/**
 * Address list element types
 */
enum AddressListElementType
{
   InetAddressListElement_SUBNET = 0,
   InetAddressListElement_RANGE = 1
};

/**
 * SNMP config global ID
 */
#define SNMP_CONFIG_GLOBAL -1

/**
 * Max address list comments length
 */
#define MAX_ADDRESS_LIST_COMMENTS_LEN  256

/**
 * Max length of certificate mapping data
 */
#define MAX_CERT_MAPPING_DATA_LENGTH   500

/**
 * IP address list element
 */
class NXCORE_EXPORTABLE InetAddressListElement
{
private:
   AddressListElementType m_type;
   int32_t m_zoneUIN;
   uint32_t m_proxyId;
   InetAddress m_baseAddress;
   InetAddress m_endAddress;
   TCHAR m_comments[MAX_ADDRESS_LIST_COMMENTS_LEN];

public:
   InetAddressListElement(const NXCPMessage& msg, uint32_t baseId);
   InetAddressListElement(const InetAddress& baseAddr, const InetAddress& endAddr);
   InetAddressListElement(const InetAddress& baseAddr, int maskBits);
   InetAddressListElement(const InetAddress& baseAddr, const InetAddress& endAddr, int32_t zoneUIN, uint32_t proxyId);
   InetAddressListElement(DB_RESULT hResult, int row);

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;

   bool contains(const InetAddress& addr) const;

   AddressListElementType getType() const { return m_type; }
   const InetAddress& getBaseAddress() const { return m_baseAddress; }
   const InetAddress& getEndAddress() const { return m_endAddress; }
   int32_t getZoneUIN() const { return m_zoneUIN; }
   uint32_t getProxyId() const { return m_proxyId; }
   const TCHAR *getComments() const { return m_comments; }

   String toString() const;
};

/**
 * State of encryption setup in client and mobile device sessions. Setup can be done only once per session.
 */
enum class EncryptionSetupState
{
   NONE,             // Setup was not requested
   WAITING_FOR_KEY,  // Session key requested from client
   KEY_RECEIVED,     // Session key received and being processed
   COMPLETED         // Setup completed (successfully or not)
};

/**
 * Mobile device session
 */
class NXCORE_EXPORTABLE MobileDeviceSession
{
private:
   SOCKET m_socket;
   session_id_t m_id;
   uint32_t m_userId;
   uint32_t m_deviceObjectId;
   shared_ptr<NXCPEncryptionContext> m_encryptionContext;
	BYTE m_challenge[CLIENT_CHALLENGE_SIZE];
	Mutex m_mutexSocketWrite;
	InetAddress m_clientAddr;
	TCHAR m_hostName[256]; // IP address of name of conneced host in textual form
   TCHAR m_userName[MAX_SESSION_NAME];   // String in form login_name@host
   TCHAR m_clientInfo[96];  // Client app info string
   Mutex m_encryptionLock;  // Protects encryption context and encryption setup state
   EncryptionSetupState m_encryptionSetupState;
   uint32_t m_encryptionRqId;
   uint32_t m_encryptionResult;
   Condition m_condEncryptionSetup;
   VolatileCounter m_refCount;
	bool m_authenticated;

   void incRefCount() { InterlockedIncrement(&m_refCount); }
   void decRefCount() { InterlockedDecrement(&m_refCount); }

   void readThread();

   void processRequest(NXCPMessage *request);
   void setupEncryption(NXCPMessage *request);
   void respondToKeepalive(uint32_t requestId);
   void debugPrintf(int level, const TCHAR *format, ...);
   void sendServerInfo(uint32_t requestId);
   void login(const NXCPMessage& request);
   void updateDeviceInfo(NXCPMessage *request);
   void updateDeviceStatus(NXCPMessage *request);
   void pushData(NXCPMessage *request);

   shared_ptr<NXCPEncryptionContext> getEncryptionContext() const { return GetAttributeWithLock(m_encryptionContext, m_encryptionLock); }

public:
   MobileDeviceSession(SOCKET hSocket, const InetAddress& addr);
   ~MobileDeviceSession();

   void run();

   void sendMessage(const NXCPMessage& msg);

	session_id_t getId() const { return m_id; }
   void setId(session_id_t id) { if (m_id == -1) m_id = id; }
   const TCHAR *getUserName() const { return m_userName; }
   const TCHAR *getClientInfo() const { return m_clientInfo; }
	const TCHAR *getHostName() const { return m_hostName; }
   uint32_t getUserId() const { return m_userId; }
   bool isAuthenticated() const { return m_authenticated; }
   int getCipher() const
   {
      shared_ptr<NXCPEncryptionContext> ctx = getEncryptionContext();
      return (ctx == nullptr) ? -1 : ctx->getCipher();
   }
};

/**
 * Processing thread starter declaration for client session
 */
#define DECLARE_THREAD_STARTER(func) static void ThreadStarter_##func(void *);

/**
 * Class that stores information about file that will be received
 */
class ServerDownloadFileInfo : public DownloadFileInfo
{
protected:
   std::function<void (const wchar_t*, uint32_t, bool)> m_completionCallback;
   uint32_t m_uploadData;

public:
   ServerDownloadFileInfo(const wchar_t *name, time_t fileModificationTime = 0) : DownloadFileInfo(name, fileModificationTime)
   {
      m_uploadData = 0;
   }
   ServerDownloadFileInfo(const wchar_t *name, std::function<void (const wchar_t*, uint32_t, bool)> completionCallback, time_t fileModificationTime = 0) :
         DownloadFileInfo(name, fileModificationTime), m_completionCallback(completionCallback)
   {
      m_uploadData = 0;
   }
   virtual ~ServerDownloadFileInfo();

   virtual void close(bool success, bool deleteOnFailure = true, bool replaceLocked = false) override;

   void setUploadData(uint32_t data) { m_uploadData = data; }
   void updatePackageDBInfo(const wchar_t *description, const wchar_t *pkgName, const wchar_t *pkgVersion, const wchar_t *pkgType,
      const wchar_t *platform, const wchar_t *cleanFileName, const wchar_t *command);
};

/**
 * TCP proxy information
 */
struct TcpProxy
{
   shared_ptr<AgentConnectionEx> agentConnection;
   uint32_t agentChannelId;
   uint32_t clientChannelId;
   uint32_t nodeId;
   bool sshChannel;  // true if agent side is an interactive SSH channel (CMD_SSH_CHANNEL_*) instead of a TCP proxy channel

   TcpProxy(const shared_ptr<AgentConnectionEx>& c, uint32_t aid, uint32_t cid, uint32_t nid, bool ssh) : agentConnection(c)
   {
      agentChannelId = aid;
      clientChannelId = cid;
      nodeId = nid;
      sshChannel = ssh;
   }
};

/**
 * Real-time DCI read feed: periodically reads value of configured DCI (through its private
 * working copy, so delta calculation and transformation script are applied without touching
 * state of the live DCI) and pushes the result to the owning client session as CMD_RT_DCI_DATA
 * messages with message ID equal to feed ID.
 */
class RealTimeDciFeed
{
private:
   uint32_t m_id;
   session_id_t m_sessionId;
   uint32_t m_objectId;
   uint32_t m_dciId;
   DCItem *m_dci;    // Private working copy of the DCI
   uint32_t m_interval;    // Polling interval in milliseconds
   VolatileCounter m_cancelled;
   bool m_firstSample;

   static void poll(const shared_ptr<RealTimeDciFeed>& feed);
   static void schedule(const shared_ptr<RealTimeDciFeed>& feed, uint32_t delay);

public:
   RealTimeDciFeed(uint32_t id, session_id_t sessionId, const DCItem& dci, uint32_t interval);
   ~RealTimeDciFeed();

   uint32_t getId() const { return m_id; }
   bool isCancelled() const { return m_cancelled != 0; }

   void cancel() { InterlockedIncrement(&m_cancelled); }

   static void start(const shared_ptr<RealTimeDciFeed>& feed) { schedule(feed, 0); }
};

/**
 * Maximum number of concurrent real-time DCI read feeds per client session
 */
#define MAX_RT_DCI_FEEDS_PER_SESSION   64

/**
 * Client session console
 */
class NXCORE_EXPORTABLE ClientSessionConsole : public ServerConsole
{
private:
   ClientSession *m_session;
   uint16_t m_messageCode;

protected:
   virtual void write(const TCHAR *text) override;

public:
   ClientSessionConsole(ClientSession *session, uint16_t msgCode = CMD_ADM_MESSAGE);
   virtual ~ClientSessionConsole();

   virtual const GenericClientSession *getClientSession() const override;
};

/**
 * Agent file transfer
 */
struct AgentFileTransfer
{
   shared_ptr<AgentConnection> connection;
   uint32_t requestId;
   TCHAR key[24];
   TCHAR *fileName;
   Mutex mutex;
   bool active;
   bool failure;
   bool reportProgress;
   time_t lastReportTime;
   uint64_t bytesTransferred;

   AgentFileTransfer(session_id_t sessionId, uint32_t _requestId, const shared_ptr<AgentConnection>& _connection, bool _reportProgress) : connection(_connection), mutex(MutexType::FAST)
   {
      requestId = _requestId;
      _sntprintf(key, 24, _T("FT_%d_%u"), sessionId, _requestId);
      fileName = nullptr;
      active = true;
      failure = false;
      reportProgress = _reportProgress;
      lastReportTime = time(nullptr);
      bytesTransferred = 0;
   }

   ~AgentFileTransfer()
   {
      if (fileName != nullptr)
      {
         _tremove(fileName);
         MemFree(fileName);
      }
   }
};

class BackgroundTask;
class ClientSession;

/**
 * Interface for all kinds of client sessions that provides minimal information about logged in user as well as audit logging functionality
 */
class NXCORE_EXPORTABLE GenericClientSession
{
protected:
   session_id_t m_id;
   uint32_t m_userId;
   uint64_t m_systemAccessRights; // User's system access rights
   TCHAR m_loginName[MAX_USER_NAME];
   TCHAR m_workstation[64];       // IP address or name of connected host in textual form

   GenericClientSession()
   {
      m_id = -1;
      m_userId = 0;
      m_systemAccessRights = 0;
      m_loginName[0] = 0;
      m_workstation[0] = 0;
   }

public:
   virtual ~GenericClientSession() {}

   session_id_t getId() const { return m_id; }
   void setId(session_id_t id) { if (m_id == -1) m_id = id; }

   const wchar_t *getLoginName() const { return m_loginName; }
   uint32_t getUserId() const { return m_userId; }
   uint64_t getSystemAccessRights() const { return m_systemAccessRights; }
   const wchar_t *getWorkstation() const { return m_workstation; }

   bool checkSystemAccessRights(uint64_t requiredAccess) const
   {
      return (m_userId == 0) ? true : ((requiredAccess & m_systemAccessRights) == requiredAccess);
   }

   bool checkBackgroundTaskAccess(const BackgroundTask& task) const;

   /**
    * Get this session as NXCP client session (nullptr for other kinds of sessions)
    */
   virtual ClientSession *toClientSession() { return nullptr; }

   virtual void writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const = 0;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const = 0;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const = 0;
};

/**
 * Identity of a user detached from client connection: copy of a session for work that outlives the request, or user
 * acting through a channel that has no session object (tools called by AI assistant or MCP client)
 */
class NXCORE_EXPORTABLE DetachedClientSession : public GenericClientSession
{
public:
   DetachedClientSession(const GenericClientSession *session);
   DetachedClientSession(uint32_t userId, const wchar_t *workstation);

   virtual void writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const override;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const override;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const override;
};

/**
 * Forward declaration for syslog message class
 */
class SyslogMessage;
struct DeletedRuleInfo;
class EPPConflict;

/**
 * Client login information
 */
struct LoginInfo;

/**
 * Client (user) session
 */
class NXCORE_EXPORTABLE ClientSession : public GenericClientSession, public TcpProxyCallback
{
private:
   SOCKET m_socket;
   BackgroundSocketPollerHandle *m_socketPoller;
   SocketMessageReceiver *m_messageReceiver;
   LoginInfo *m_loginInfo;
   VolatileCounter m_flags;       // Session flags
	int m_clientType;              // Client system type - desktop, web, mobile, etc.
   shared_ptr<NXCPEncryptionContext> m_encryptionContext;
	BYTE m_challenge[CLIENT_CHALLENGE_SIZE];
	Mutex m_mutexSocketWrite;
	Mutex m_mutexSendAlarms;
	Mutex m_mutexSendActions;
	Mutex m_mutexSendAuditLog;
	InetAddress m_clientAddr;
	wchar_t m_webServerAddress[64];  // IP address or name of web server for web sessions
	wchar_t m_sessionName[MAX_SESSION_NAME];   // String in form login_name@host
	wchar_t m_clientInfo[96];    // Client app info string
	wchar_t m_language[8];       // Client's desired language
   time_t m_loginTime;
   SynchronizedCountingHashSet<uint32_t> m_openDataCollectionConfigurations; // List of nodes with DCI lists open
   uint32_t m_eppExpectedRuleCount;  // Number of rules expected to be uploaded
   uint32_t m_eppRequestId;          // Request ID of CMD_SAVE_EPP that started current EPP upload
   SharedObjectArray<EPRule> m_eppRuleList;   // List of loaded EPP rules
   uint32_t m_eppChainId;            // Chain being saved by current EPP upload
   uint32_t m_eppBaseVersion;        // Base version of that chain for EPP optimistic concurrency
   DeletedRuleInfo *m_eppDeletedRules;  // Deleted rules info for EPP optimistic concurrency
   uint32_t m_eppDeletedRuleCount;   // Number of deleted rules
   SynchronizedHashMap<uint32_t, ServerDownloadFileInfo> m_downloadFileMap;
   VolatileCounter m_refCount;
   Mutex m_encryptionLock;          // Protects encryption context, encryption setup state, and received session key message
   EncryptionSetupState m_encryptionSetupState;
   uint32_t m_encryptionRqId;
   NXCPMessage *m_sessionKeyMessage;
   Condition m_condEncryptionSetup;
   bool m_socketReadSuspended;      // Accessed only by thread reading from socket (socket poller or encryption setup thread)
   bool m_loginDeadlinePoll;        // Socket poll timeout is set to login deadline; accessed only by thread reading from socket
   bool m_messageReceived;          // At least one message was received; accessed only by thread reading from socket
   bool m_agentRequestReceived;     // Request from agent (configuration download or registration) was received, other messages are ignored; accessed only by thread reading from socket
	ClientSessionConsole *m_console;			// Server console context
	StringList m_soundFileTypes;
	SharedPointerIndex<AgentFileTransfer> m_agentFileTransfers;
	StringSet m_subscriptions;
	Mutex m_subscriptionLock;
	SharedPointerIndex<ProcessExecutor> m_serverCommands;
	SharedObjectArray<TcpProxy> m_tcpProxyConnections;
	Mutex m_tcpProxyLock;
	VolatileCounter m_tcpProxyChannelId;
	SynchronizedSharedHashMap<uint32_t, RealTimeDciFeed> m_rtDciFeeds;
	Mutex m_rtDciFeedStartLock;   // Makes feed ID and feed limit checks atomic with feed registration
	HashSet<uint32_t> m_pendingObjectNotifications;
   HashSet<uint32_t> m_unverifiedObjectNotifications;   // Pending objects queued without known read access, skipped at send time if not readable
   uint64_t m_objectSyncAccessSequence;
   bool m_objectSyncHandoffPending;
   int m_activeObjectSyncs;
   Mutex m_pendingObjectNotificationsLock;
   bool m_objectNotificationScheduled;
   uint32_t m_objectNotificationDelay;
   size_t m_objectNotificationBatchSize;
   time_t m_lastScreenshotTime;
   uint32_t m_lastScreenshotObject;
   uint32_t m_scriptExecutorId;
   HashMap<uint32_t, NXSL_VM> m_scriptExecutors;
   Mutex m_scriptExecutorsLock;

   static void socketPollerCallback(BackgroundSocketPollResult pollResult, SOCKET hSocket, ClientSession *session);
   static void terminate(ClientSession *session);
   static EnumerationCallbackResult checkFileTransfer(const uint32_t &key, ServerDownloadFileInfo *fileTransfer,
      std::pair<ClientSession*, IntegerArray<uint32_t>*> *context);

   bool readSocket();
   void readSocketAndWait();
   void waitForSocketData();
   MessageReceiverResult readMessage(bool allowSocketRead);
   void finalize();

   shared_ptr<NXCPEncryptionContext> getEncryptionContext() const { return GetAttributeWithLock(m_encryptionContext, m_encryptionLock); }

   void processRequest(NXCPMessage *request);
   void processFileTransferMessage(NXCPMessage *msg);
   void sendAgentFileTransferMessage(shared_ptr<AgentFileTransfer> ft, NXCPMessage *msg);
   void agentFileTransferFromFile(shared_ptr<AgentFileTransfer> ft);
   bool sendDataFromCacheFile(AgentFileTransfer *ft);

   void postRawMessageAndDelete(NXCP_MESSAGE *msg);
   void sendRawMessageAndDelete(NXCP_MESSAGE *msg);

   void debugPrintf(int level, const TCHAR *format, ...);

   void setupEncryption(const NXCPMessage& request);
   void login(const NXCPMessage& request);
   uint32_t finalizeLogin(const NXCPMessage& request, NXCPMessage *response);
   String getClientInfoForAudit() const;
   uint32_t authenticateUserByPassword(const NXCPMessage& request, LoginInfo *loginInfo);
   uint32_t authenticateUserByCertificate(const NXCPMessage& request, LoginInfo *loginInfo);
   uint32_t authenticateUserBySSOTicket(const NXCPMessage& request, LoginInfo *loginInfo);
   uint32_t authenticateUserByToken(const NXCPMessage& request, LoginInfo *loginInfo);
   void prepare2FAChallenge(const NXCPMessage& request);
   void validate2FAResponse(const NXCPMessage& request);
   void issueAuthToken(const NXCPMessage& request);
   void revokeAuthToken(const NXCPMessage& request);
   void getAuthTokens(const NXCPMessage& request);
   void getAuthTokenScopes(const NXCPMessage& request);

   unique_ptr<SharedObjectArray<DCObject>> resolveDCOsByRegex(uint32_t objectId, const TCHAR *objectNameRegex, const TCHAR *dciRegex, bool searchByName);

   void respondToKeepalive(uint32_t requestId)
   {
      NXCPMessage msg(CMD_REQUEST_COMPLETED, requestId);
      msg.setField(VID_RCC, RCC_SUCCESS);
      postMessage(msg);
   }

   bool checkDelegatedDciAccess(const NetObj& object, uint32_t delegateObjectId, uint32_t dciId, uint64_t additionalRights = 0);
   bool getCollectedDataFromDB(const NXCPMessage& request, NXCPMessage *response, const DataCollectionTarget& object, int dciType, HistoricalDataType historicalDataType);

   void forwardToReportingServer(NXCPMessage *request);
   void fileManagerControl(NXCPMessage *request);
   void uploadUserFileToAgent(NXCPMessage *request);

   void sendServerInfo(const NXCPMessage& request);
   void getObjects(const NXCPMessage& request);
   void getSelectedObjects(const NXCPMessage& request);
   void queryObjectDetails(const NXCPMessage& request);
   void getObjectQueries(const NXCPMessage& request);
   void modifyObjectQuery(const NXCPMessage& request);
   void deleteObjectQuery(const NXCPMessage& request);
   void getConfigurationVariables(const NXCPMessage& request);
   void getPublicConfigurationVariable(const NXCPMessage& request);
   void setDefaultConfigurationVariableValues(const NXCPMessage& request);
   void setConfigurationVariable(const NXCPMessage& request);
   void deleteConfigurationVariable(const NXCPMessage& request);
   void sendUserDB(const NXCPMessage& request);
   void getSelectedUsers(const NXCPMessage& request);
   void createUser(const NXCPMessage& request);
   void updateUser(const NXCPMessage& request);
   void detachLdapUser(const NXCPMessage& request);
   void deleteUser(const NXCPMessage& request);
   void setPassword(const NXCPMessage& request);
   void validatePassword(const NXCPMessage& request);
   void getAlarmCategories(const NXCPMessage& request);
   void modifyAlarmCategory(const NXCPMessage& request);
   void deleteAlarmCategory(const NXCPMessage& request);
   void getEventTemplates(const NXCPMessage& request);
   void modifyEventTemplate(const NXCPMessage& request);
   void deleteEventTemplate(const NXCPMessage& request);
   void modifyObject(const NXCPMessage& request);
   void enableAnonymousObjectAccess(const NXCPMessage& request);
   void changeObjectMgmtStatus(const NXCPMessage& request);
   void enterMaintenanceMode(const NXCPMessage& request);
   void leaveMaintenanceMode(const NXCPMessage& request);
   void openNodeDCIList(const NXCPMessage& request);
   void closeNodeDCIList(const NXCPMessage& request);
   void getDCObject(const NXCPMessage& request);
   void modifyNodeDCI(const NXCPMessage& request);
   void copyDCI(const NXCPMessage& request);
   void bulkDCIUpdate(const NXCPMessage& request);
   void getCollectedData(const NXCPMessage& request);
   void getTableCollectedData(const NXCPMessage& request);
	void clearDCIData(const NXCPMessage& request);
	void deleteDCIEntry(const NXCPMessage& request);
	void forceDCIPoll(const NXCPMessage& request);
   void recalculateDCIValues(const NXCPMessage& request);
   void regenerateAnomalyProfile(const NXCPMessage& request);
   void changeDCIStatus(const NXCPMessage& request);
   void getDataCollectionSummary(const NXCPMessage& request);
   void getReconciliationStatus(const NXCPMessage& request);
   void getLastValuesByDciId(const NXCPMessage& request);
   void getTooltipLastValues(const NXCPMessage& request);
   void getTableLastValue(const NXCPMessage& request);
   void getLastValue(const NXCPMessage& request);
	void getThresholdSummary(const NXCPMessage& request);
   void getMIBTimestamp(const NXCPMessage& request);
   void getMIBFile(const NXCPMessage& request);
   void createObject(const NXCPMessage& request);
   void changeObjectBinding(const NXCPMessage& request, bool bind);
   void moveObject(const NXCPMessage& request);
   void deleteObject(const NXCPMessage& request);
   void decommissionNode(const NXCPMessage& request);
   void getAlarms(const NXCPMessage& request);
   void getAlarm(const NXCPMessage& request);
   void getAlarmEvents(const NXCPMessage& request);
   void acknowledgeAlarm(const NXCPMessage& request);
   void resolveAlarm(const NXCPMessage& request, bool terminate);
   void bulkResolveAlarms(const NXCPMessage& request, bool terminate);
   void openHelpdeskIssue(const NXCPMessage& request);
   void getHelpdeskUrl(const NXCPMessage& request);
   void unlinkHelpdeskIssue(const NXCPMessage& request);
	void getAlarmComments(const NXCPMessage& request);
	void updateAlarmComment(const NXCPMessage& request);
	void deleteAlarmComment(const NXCPMessage& request);
   void getIncidents(const NXCPMessage& request);
   void getIncidentDetails(const NXCPMessage& request);
   void createIncident(const NXCPMessage& request);
   void updateIncident(const NXCPMessage& request);
   void changeIncidentState(const NXCPMessage& request);
   void assignIncident(const NXCPMessage& request);
   void linkAlarmToIncident(const NXCPMessage& request);
   void unlinkAlarmFromIncident(const NXCPMessage& request);
   void addIncidentComment(const NXCPMessage& request);
   void getIncidentActivity(const NXCPMessage& request);
   void createAction(const NXCPMessage& request);
   void updateAction(const NXCPMessage& request);
   void deleteAction(const NXCPMessage& request);
   void sendAllActions(const NXCPMessage& request);
   void forcedObjectPoll(const NXCPMessage& request);
   void onTrap(const NXCPMessage& request);
   void onWakeUpNode(const NXCPMessage& request);
   void queryMetric(const NXCPMessage& request);
   void queryList(const NXCPMessage& request);
   void queryTable(const NXCPMessage& request);
   void editTrap(const NXCPMessage& request, int operation);
   void lockTrapCfg(const NXCPMessage& request, bool lock);
   void sendAllTraps(const NXCPMessage& request);
   void sendAllTraps2(const NXCPMessage& request);
   void getInstalledPackages(const NXCPMessage& request);
   void installPackage(const NXCPMessage& request);
   void updatePackageMetadata(const NXCPMessage& request);
   void removePackage(const NXCPMessage& request);
   void deployPackage(const NXCPMessage& request);
   void getPackageDeploymentJobs(const NXCPMessage& request);
   void cancelPackageDeploymentJob(const NXCPMessage& request);
   void getParametersList(const NXCPMessage& request);
   void getListsList(const NXCPMessage& request);
   void getUserVariable(const NXCPMessage& request);
   void setUserVariable(const NXCPMessage& request);
   void enumUserVariables(const NXCPMessage& request);
   void deleteUserVariable(const NXCPMessage& request);
   void changeObjectZone(const NXCPMessage& request);
   void readAgentConfiguration(const NXCPMessage& request, AgentConfigType type);
   void writeAgentConfigFile(const NXCPMessage& request);
   void executeAction(const NXCPMessage& request);
   void getObjectTools(const NXCPMessage& request);
   void getObjectToolDetails(const NXCPMessage& request);
   void updateObjectTool(const NXCPMessage& request);
   void deleteObjectTool(const NXCPMessage& request);
   void changeObjectToolStatus(const NXCPMessage& request);
   void generateObjectToolId(const NXCPMessage& request);
   void execTableTool(const NXCPMessage& request);
   void changeSubscription(const NXCPMessage& request);
   void sendScriptList(const NXCPMessage& request);
   void sendScript(const NXCPMessage& request);
   void updateScript(const NXCPMessage& request);
   void renameScript(const NXCPMessage& request);
   void deleteScript(const NXCPMessage& request);
   void startSnmpWalk(const NXCPMessage& request);
   void queryWebService(const NXCPMessage& request);
   void resolveDCINames(const NXCPMessage& request);
   void sendConfigForAgent(const NXCPMessage& request);
   void getAgentConfigurationList(const NXCPMessage& request);
   void getAgentConfiguration(const NXCPMessage& request);
   void updateAgentConfiguration(const NXCPMessage& request);
   void deleteAgentConfiguration(const NXCPMessage& request);
   void swapAgentConfigurations(const NXCPMessage& request);
   void updateObjectComments(const NXCPMessage& request);
   void updateResponsibleUsers(const NXCPMessage& request);
   void getEffectiveResponsibleUsers(const NXCPMessage& request);
   void pushDCIData(const NXCPMessage& request);
   void getAddrList(const NXCPMessage& request);
   void setAddrList(const NXCPMessage& request);
   void resetComponent(const NXCPMessage& request);
   void getRelatedEventList(const NXCPMessage& request);
   void getDCIScriptList(const NXCPMessage& request);
   void getEPPScriptList(const NXCPMessage& request);
   void getSummaryTableScriptList(const NXCPMessage& request);
   void getScriptDependencies(const NXCPMessage& request);
   void getPerfTabDCIList(const NXCPMessage& request);
   void exportConfiguration(const NXCPMessage& request);
   void importConfiguration(const NXCPMessage& request);
   void importConfigurationLegacy(const NXCPMessage& request);
   void importConfigurationFromFile(const NXCPMessage& request);
   void finalizeConfigurationImport(const char* content, uint32_t flags, NXCPMessage *response);
   void getGraph(const NXCPMessage& request);
	void getGraphList(const NXCPMessage& request);
	void saveGraph(const NXCPMessage& request);
	void deleteGraph(const NXCPMessage& request);
	void queryL2Topology(const NXCPMessage& request);
   void queryIPTopology(const NXCPMessage& request);
   void queryOSPFTopology(const NXCPMessage& request);
   void queryInternalCommunicationTopology(const NXCPMessage& request);
   void getDependentNodes(const NXCPMessage& request);
	void sendNotification(const NXCPMessage& request);
	void getPersistantStorage(const NXCPMessage& request);
	void setPstorageValue(const NXCPMessage& request);
	void deletePstorageValue(const NXCPMessage& request);
	void setConfigCLOB(const NXCPMessage& request);
	void getConfigCLOB(const NXCPMessage& request);
	void registerAgent(const NXCPMessage& request);
	void getServerFile(const NXCPMessage& request);
	void getAgentFile(const NXCPMessage& request);
   void getAgentLogFile(const NXCPMessage& request);
   void cancelFileMonitoring(const NXCPMessage& request);
	void testDCITransformation(const NXCPMessage& request);
	void getBackgroundTaskState(const NXCPMessage& request);
	void openServerLog(const NXCPMessage& request);
	void closeServerLog(const NXCPMessage& request);
	void queryServerLog(const NXCPMessage& request);
	void getServerLogQueryData(const NXCPMessage& request);
   void getServerLogRecordDetails(const NXCPMessage& request);
   void getServerLogQuerySql(const NXCPMessage& request);
	void sendDCIThresholds(const NXCPMessage& request);
	void addClusterNode(const NXCPMessage& request);
   void addWirelessDomainController(const NXCPMessage& request);
	void findNodeConnection(const NXCPMessage& request);
	void findMacAddress(const NXCPMessage& request);
	void findIpAddress(const NXCPMessage& request);
	void findHostname(const NXCPMessage& request);
	void sendImage(const NXCPMessage& request);
	void updateImage(const NXCPMessage& request);
	void listImages(const NXCPMessage& request);
	void deleteImage(const NXCPMessage& request);
	void executeServerCommand(const NXCPMessage& request);
	void stopServerCommand(const NXCPMessage& request);
	void uploadFileToAgent(const NXCPMessage& request);
	void listServerFileStore(const NXCPMessage& request);
	void processConsoleCommand(const NXCPMessage& request);
	void openConsole(const NXCPMessage& request);
	void closeConsole(const NXCPMessage& request);
	void getVlans(const NXCPMessage& request);
	void receiveFile(const NXCPMessage& request);
   void uploadReportDefinition(const NXCPMessage& request);
   void renameFile(const NXCPMessage& request);
	void deleteFile(const NXCPMessage& request);
	void getNetworkPath(const NXCPMessage& request);
	void getL2NetworkPath(const NXCPMessage& request);
	void getNodeComponents(const NXCPMessage& request);
   void getDeviceView(const NXCPMessage& request);
	void getNodeSoftware(const NXCPMessage& request);
   void getNodeHardware(const NXCPMessage& request);
   void startDeviceConfigBackup(const NXCPMessage& request);
   void getLastDeviceConfigBackup(const NXCPMessage& request);
   void getDeviceConfigBackups(const NXCPMessage& request);
   void getDeviceConfigBackup(const NXCPMessage& request);
   void restoreDeviceConfig(const NXCPMessage& request);
	void getWinPerfObjects(const NXCPMessage& request);
	void getUserSessions(const NXCPMessage& request);
	void listMappingTables(const NXCPMessage& request);
	void getMappingTable(const NXCPMessage& request);
	void updateMappingTable(const NXCPMessage& request);
	void deleteMappingTable(const NXCPMessage& request);
   void listRetentionPolicies(const NXCPMessage& request);
   void updateRetentionPolicy(const NXCPMessage& request);
   void deleteRetentionPolicy(const NXCPMessage& request);
	void getWirelessStations(const NXCPMessage& request);
   void getDhcpScopes(const NXCPMessage& request);
   void getDhcpLeases(const NXCPMessage& request);
   void getFirmwarePlatforms(const NXCPMessage& request);
   shared_ptr<Node> findDhcpServerNode(const NXCPMessage& request, NXCPMessage *response);
   void getSummaryTables(const NXCPMessage& request);
   void getSummaryTableDetails(const NXCPMessage& request);
   void modifySummaryTable(const NXCPMessage& request);
   void deleteSummaryTable(const NXCPMessage& request);
   void querySummaryTable(const NXCPMessage& request);
   void queryAdHocSummaryTable(const NXCPMessage& request);
   void getSubnetAddressMap(const NXCPMessage& request);
   void getEffectiveRights(const NXCPMessage& request);
   void getStatusExplanation(const NXCPMessage& request);
   void getSwitchForwardingDatabase(const NXCPMessage& request);
   void getLinkLayerNeighbors(const NXCPMessage& request);
   void getRoutingTable(const NXCPMessage& request);
   void getArpCache(const NXCPMessage& request);
   void getLocationHistory(const NXCPMessage& request);
   void getScreenshot(const NXCPMessage& request);
   void compileScript(const NXCPMessage& request);
	void executeScript(const NXCPMessage& request);
   void executeLibraryScript(const NXCPMessage& request);
   void executeDashboardScript(const NXCPMessage& request);
   void stopScript(const NXCPMessage& request);
	void resyncAgentDciConfiguration(const NXCPMessage& request);
   void cleanAgentDciConfiguration(const NXCPMessage& request);
   void getSchedulerTaskHandlers(const NXCPMessage& request);
   void getScheduledTasks(const NXCPMessage& request);
   void getScheduledReportingTasks(const NXCPMessage& request);
   void addScheduledTask(const NXCPMessage& request);
   void updateScheduledTask(const NXCPMessage& request);
   void removeScheduledTask(const NXCPMessage& request);
   void getRepositories(const NXCPMessage& request);
   void addRepository(const NXCPMessage& request);
   void modifyRepository(const NXCPMessage& request);
   void deleteRepository(const NXCPMessage& request);
   void getAgentTunnels(const NXCPMessage& request);
   void bindAgentTunnel(const NXCPMessage& request);
   void unbindAgentTunnel(const NXCPMessage& request);
   void setupTcpProxy(const NXCPMessage& request);
   void closeTcpProxy(const NXCPMessage& request);
   void setupSshTerminal(const NXCPMessage& request);
   void resizeSshTerminal(const NXCPMessage& request);
   void onSshTerminalData(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator);
   void sendTcpProxyDataToClient(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator);
   void startRealTimeDciRead(const NXCPMessage& request);
   void stopRealTimeDciRead(const NXCPMessage& request);
   void expandMacros(const NXCPMessage& request);
   void updatePolicy(const NXCPMessage& request);
   void deletePolicy(const NXCPMessage& request);
   void getPolicyList(const NXCPMessage& request);
   void getPolicy(const NXCPMessage& request);
   void getPolicyFile(const NXCPMessage& request);
   void onPolicyEditorClose(const NXCPMessage& request);
   void forceApplyPolicy(const NXCPMessage& request);
   void getMatchingDCI(const NXCPMessage& request);
   void getUserAgentNotification(const NXCPMessage& request);
   void addUserAgentNotification(const NXCPMessage& request);
   void recallUserAgentNotification(const NXCPMessage& request);
   void getNotificationChannels(const NXCPMessage& request);
   void addNotificationChannel(const NXCPMessage& request);
   void updateNotificationChannel(const NXCPMessage& request);
   void removeNotificationChannel(const NXCPMessage& request);
   void renameNotificationChannel(const NXCPMessage& request);
   void clearNotificationChannelQueue(const NXCPMessage& request);
   void getEventForwarders(const NXCPMessage& request);
   void addEventForwarder(const NXCPMessage& request);
   void updateEventForwarder(const NXCPMessage& request);
   void removeEventForwarder(const NXCPMessage& request);
   void renameEventForwarder(const NXCPMessage& request);
   void getEventForwarderDrivers(const NXCPMessage& request);
   void getChatBots(const NXCPMessage& request);
   void createChatBot(const NXCPMessage& request);
   void updateChatBot(const NXCPMessage& request);
   void deleteChatBot(const NXCPMessage& request);
   void renameChatBot(const NXCPMessage& request);
   void getChatBotDrivers(const NXCPMessage& request);
   void getNotificationDrivers(const NXCPMessage& request);
   void startActiveDiscovery(const NXCPMessage& request);
   void scanNetworkRange(const NXCPMessage& request);
   void getPhysicalLinks(const NXCPMessage& request);
   void updatePhysicalLink(const NXCPMessage& request);
   void deletePhysicalLink(const NXCPMessage& request);
   void getWebServices(const NXCPMessage& request);
   void modifyWebService(const NXCPMessage& request);
   void deleteWebService(const NXCPMessage& request);
   void getNetconfQueries(const NXCPMessage& request);
   void modifyNetconfQuery(const NXCPMessage& request);
   void deleteNetconfQuery(const NXCPMessage& request);
   void getObjectCategories(const NXCPMessage& request);
   void modifyObjectCategory(const NXCPMessage& request);
   void deleteObjectCategory(const NXCPMessage& request);
   void getGeoAreas(const NXCPMessage& request);
   void modifyGeoArea(const NXCPMessage& request);
   void deleteGeoArea(const NXCPMessage& request);
   void getNetworkCredentials(const NXCPMessage& request);
   void updateSharedSecretList(const NXCPMessage& request);
   void updateCommunityList(const NXCPMessage& request);
   void updateUsmCredentials(const NXCPMessage& request);
   void updateSshCredentials(const NXCPMessage& request);
   void updateWellKnownPortList(const NXCPMessage& request);
   void findProxyForNode(const NXCPMessage& request);
   void getSshKeys(const NXCPMessage& request);
   void deleteSshKey(const NXCPMessage& request);
   void updateSshKey(const NXCPMessage& request);
   void generateSshKey(const NXCPMessage& request);
   void get2FADrivers(const NXCPMessage& request);
   void get2FAMethods(const NXCPMessage& request);
   void modify2FAMethod(const NXCPMessage& request);
   void rename2FAMethod(const NXCPMessage& request);
   void delete2FAMethod(const NXCPMessage& request);
   void getUser2FABindings(const NXCPMessage& request);
   void modifyUser2FABinding(const NXCPMessage& request);
   void deleteUser2FABinding(const NXCPMessage& request);
   void getBusinessServiceCheckList(const NXCPMessage& request);
   void modifyBusinessServiceCheck(const NXCPMessage& request);
   void deleteBusinessServiceCheck(const NXCPMessage& request);
   void getBusinessServiceUptime(const NXCPMessage& request);
   void getBusinessServiceTickets(const NXCPMessage& request);
   void executeSshCommand(const NXCPMessage& request);
   void findDci(const NXCPMessage& request);
   void exportDciData(const NXCPMessage& request);
   void getDciDataExportFile(const NXCPMessage& request);
   void getDciDataExportMetrics(const NXCPMessage& request);
   void getEventRefences(const NXCPMessage& request);
   void readMaintenanceJournal(const NXCPMessage& request);
   void writeMaintenanceJournal(const NXCPMessage& request);
   void updateMaintenanceJournal(const NXCPMessage& request);
   void cloneNetworkMap(const NXCPMessage& request);
   void findVendorByMac(const NXCPMessage& request);
   void getOspfData(const NXCPMessage& request);
   void getAssetManagementSchema(const NXCPMessage& request);
   void createAssetAttribute(const NXCPMessage& request);
   void updateAssetAttribute(const NXCPMessage& request);
   void deleteAssetAttribute(const NXCPMessage& request);
   void setAssetProperty(const NXCPMessage& request);
   void deleteAssetProperty(const NXCPMessage& request);
   void linkAsset(const NXCPMessage& request);
   void unlinkAsset(const NXCPMessage& request);
   void updateNetworkMapElementLocaiton(const NXCPMessage& request);
   void compileMibs(const NXCPMessage& request);
   void getEventProcessingPolicy(const NXCPMessage& request);
   void saveEventProcessingPolicy(const NXCPMessage& request);
   void createEppChain(const NXCPMessage& request);
   void modifyEppChain(const NXCPMessage& request);
   void deleteEppChain(const NXCPMessage& request);
   void getEppChainCallers(const NXCPMessage& request);
   void processEventProcessingPolicyRecord(const NXCPMessage& request);
   void finishEPPSave(uint32_t requestId);
   void explainEventProcessingPolicyRule(const NXCPMessage& request);
   void updatePeerInterface(const NXCPMessage& request);
   void clearPeerInterface(const NXCPMessage& request);
   void queryAiAssistant(const NXCPMessage& request);
   void createAiAssistantChat(const NXCPMessage& request);
   void clearAiAssistantChat(const NXCPMessage& request);
   void deleteAiAssistantChat(const NXCPMessage& request);
   void getAiAssistantChats(const NXCPMessage& request);
   void getAiAssistantChatHistory(const NXCPMessage& request);
   void updateAiAssistantChat(const NXCPMessage& request);
   void requestAiAssistantComment(const NXCPMessage& request);
   void getAiSkillsAndTools(const NXCPMessage& request);
   void modifyAiDisabledList(const NXCPMessage& request);
   void getAiTasks(const NXCPMessage& request);
   void deleteAiTask(const NXCPMessage& request);
   void addAiTask(const NXCPMessage& request);
   void handleAiQuestionResponse(const NXCPMessage& request);
   void getAIMessages(const NXCPMessage& request);
   void setAIMessageStatus(const NXCPMessage& request);
   void deleteAIMessage(const NXCPMessage& request);
   void getAiOperators(const NXCPMessage& request);
   void modifyAiOperator(const NXCPMessage& request);
   void deleteAiOperator(const NXCPMessage& request);
   void resetAiOperator(const NXCPMessage& request);
   void setAiObservationState(const NXCPMessage& request);
   void getAiOperatorChecks(const NXCPMessage& request);
   void modifyAiOperatorCheck(const NXCPMessage& request);
   void deleteAiOperatorCheck(const NXCPMessage& request);
   void getAiOperatorInstructionsHistory(const NXCPMessage& request);
   void getAiMemory(const NXCPMessage& request);
   void modifyAiMemoryEntry(const NXCPMessage& request);
   void deleteAiMemoryEntry(const NXCPMessage& request);
   void getSmclpProperties(const NXCPMessage& request);
   void getBACnetDeviceObjects(const NXCPMessage& request);
   void processKpiRequest(const NXCPMessage& request);
   void getDciSampleAttributes(const NXCPMessage& request);
   void getInterfaceTrafficDcis(const NXCPMessage& request);
   void autoConnectNetworkMapNodes(const NXCPMessage& request);
   void getCloudConnectorNames(const NXCPMessage& request);
   void getTrafficConnectors(const NXCPMessage& request);
   void getTrafficMetricDefinitions(const NXCPMessage& request);
   void queryTrafficData(const NXCPMessage& request);
   void getConnectionHistory(const NXCPMessage& request);

   void alarmUpdateWorker(Alarm *alarm);
   void sendActionDBUpdateMessage(NXCP_MESSAGE *msg);
   void sendObjectUpdates();
   void scheduleObjectUpdatesLocked();
   void completeObjectSyncHandoff();

   void finalizeFileTransferToAgent(shared_ptr<AgentConnection> conn, uint32_t requestId);

   uint32_t resolveDCIName(uint32_t nodeId, uint32_t dciId, WCHAR *name, WCHAR *description, WCHAR *tag);

public:
   ClientSession(SOCKET hSocket, const InetAddress& addr);
   virtual ~ClientSession() noexcept;

   void incRefCount() { InterlockedIncrement(&m_refCount); }
   void decRefCount() { InterlockedDecrement(&m_refCount); }

   bool start();

   void postMessage(const NXCPMessage& msg)
   {
      if (!isTerminated())
         postRawMessageAndDelete(msg.serialize(isCompressionEnabled()));
   }
   void postMessage(const NXCPMessage *msg)
   {
      postMessage(*msg);
   }
   bool sendMessage(const NXCPMessage& msg);
   bool sendMessage(const NXCPMessage *msg)
   {
      return sendMessage(*msg);
   }
   void sendRawMessage(NXCP_MESSAGE *msg);
	bool sendFile(const TCHAR *file, uint32_t requestId, off64_t offset, bool allowCompression = true);
	bool sendFile(std::istream &stream, uint32_t requestId, bool allowCompression = true);
   bool receiveFile(uint32_t requestId, const wchar_t *fileName, std::function<void (const wchar_t*, bool)> completionHandler);

   virtual void writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const override;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const override;
   virtual void writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const override;

   virtual ClientSession *toClientSession() override { return this; }

   void setSocketPoller(BackgroundSocketPollerHandle *p) { m_socketPoller = p; }

   const wchar_t *getSessionName() const { return m_sessionName; }
   const wchar_t *getClientInfo() const { return m_clientInfo; }
   const wchar_t *getWebServerAddress() const { return m_webServerAddress; }
   const wchar_t *getLanguage() const { return m_language; }
   uint32_t getFlags() const { return static_cast<uint32_t>(m_flags); }
   bool isAuthenticated() const { return (getFlags() & CSF_AUTHENTICATED) != 0; }
   bool isTerminated() const { return (getFlags() & (CSF_TERMINATED | CSF_TERMINATE_REQUESTED)) != 0; }
   bool isConsoleOpen() const { return (getFlags() & CSF_CONSOLE_OPEN) != 0; }
   bool isCompressionEnabled() const { return (getFlags() & CSF_COMPRESSION_ENABLED) != 0; }
   bool keepsOtherSessions() const { return (getFlags() & CSF_KEEP_OTHER_SESSIONS) != 0; }
   int getCipher() const
   {
      shared_ptr<NXCPEncryptionContext> ctx = getEncryptionContext();
      return (ctx == nullptr) ? -1 : ctx->getCipher();
   }
	int getClientType() const { return m_clientType; }
   time_t getLoginTime() const { return m_loginTime; }
   const InetAddress& getClientAddress() const { return m_clientAddr; }
   bool isSubscribedTo(const wchar_t *channel) const;
   bool isDataCollectionConfigurationOpen(uint32_t objectId) const { return m_openDataCollectionConfigurations.contains(objectId); }

   void runHousekeeper();

   void terminate();
   void notify(uint32_t code, uint32_t data = 0);

   void updateSystemAccessRights();

   void onNewEvent(Event *pEvent);
   void onSyslogMessage(const SyslogMessage *sm);
   void onObjectChange(const shared_ptr<NetObj>& object, bool accessChange = false);
   void onAlarmUpdate(UINT32 dwCode, const Alarm *alarm);
   void onActionDBUpdate(UINT32 dwCode, const Action *action);
   void onLibraryImageChange(const uuid& guid, bool removed = false);
   virtual void onTcpProxyData(AgentConnectionEx *conn, uint32_t channelId, const void *data, size_t size, bool errorIndicator) override;
   virtual void onTcpProxyAgentDisconnect(AgentConnectionEx *conn) override;

   void unregisterServerCommand(pid_t taskId);
};

/**
 * Thread pool stats
 */
enum ThreadPoolStat
{
   THREAD_POOL_CURR_SIZE,
   THREAD_POOL_MIN_SIZE,
   THREAD_POOL_MAX_SIZE,
   THREAD_POOL_ACTIVE_REQUESTS,
   THREAD_POOL_SCHEDULED_REQUESTS,
   THREAD_POOL_LOAD,
   THREAD_POOL_USAGE,
   THREAD_POOL_LOADAVG_1,
   THREAD_POOL_LOADAVG_5,
   THREAD_POOL_LOADAVG_15,
   THREAD_POOL_AVERAGE_WAIT_TIME
};

/**
 * Server command execution data
 */
class ServerCommandExecutor : public ProcessExecutor
{
private:
   uint32_t m_requestId;
   ClientSession *m_session;
   StringBuffer m_maskedCommand;

   ServerCommandExecutor(const TCHAR *command, const TCHAR *maskedCommand, bool sendOutput, ClientSession *session, uint32_t requestId);

   virtual void onOutput(const char *text, size_t length) override;
   virtual void endOfOutput() override;

public:
   virtual ~ServerCommandExecutor();

   const TCHAR *getMaskedCommand() const { return m_maskedCommand.cstr(); }

   static shared_ptr<ServerCommandExecutor> createFromMessage(const NXCPMessage& request, Alarm *alarm, ClientSession *session);
};

/**
 * SNMP Trap parameter map object
 */
class SNMPTrapParameterMapping
{
private:
   SNMP_ObjectId *m_objectId;           // Trap OID
   uint32_t m_position;                 // Trap position
   uint32_t m_flags;
   TCHAR *m_description;

public:
   SNMPTrapParameterMapping();
   SNMPTrapParameterMapping(DB_RESULT mapResult, int row);
   SNMPTrapParameterMapping(ConfigEntry *entry);
   SNMPTrapParameterMapping(json_t *json);
   SNMPTrapParameterMapping(const NXCPMessage& msg, uint32_t base);
   ~SNMPTrapParameterMapping();

   void fillMessage(NXCPMessage *msg, uint32_t base) const;

   SNMP_ObjectId *getOid() const { return m_objectId; }
   int getPosition() const { return static_cast<int>(m_position); }
   bool isPositional() const { return m_objectId == nullptr; }

   uint32_t getFlags() const { return m_flags; }

   const TCHAR *getDescription() const { return m_description; }
};

/**
 * SNMP Trap mapping object
 */
class SNMPTrapMapping
{
private:
   uuid m_guid;                   // Trap guid
   uint32_t m_id;                 // Entry ID
   SNMP_ObjectId m_objectId;      // Trap OID
   uint32_t m_eventCode;          // Event code
   TCHAR *m_eventTag;
   TCHAR *m_description;
   TCHAR *m_scriptSource;
   NXSL_Program *m_script;
   ObjectArray<SNMPTrapParameterMapping> m_mappings;

   void compileScript();

public:
   SNMPTrapMapping();
   SNMPTrapMapping(DB_RESULT trapResult, DB_HANDLE hdb, DB_STATEMENT stmt, int row);
   SNMPTrapMapping(const ConfigEntry& entry, const uuid& guid, uint32_t id, uint32_t eventCode, bool nxslV5);
   SNMPTrapMapping(json_t *json, const uuid& guid, uint32_t id, uint32_t eventCode, bool nxslV5);
   SNMPTrapMapping(const NXCPMessage& msg);
   ~SNMPTrapMapping();

   void fillMessage(NXCPMessage *msg) const;
   void fillMessage(NXCPMessage *msg, uint32_t base) const;
   bool saveParameterMapping(DB_HANDLE hdb);
   void notifyOnTrapCfgChange(uint32_t code);

   uint32_t getId() const { return m_id; }
   const uuid& getGuid() const { return m_guid; }
   const SNMP_ObjectId& getOid() const { return m_objectId; }
   const SNMPTrapParameterMapping *getParameterMapping(int index) const { return m_mappings.get(index); }
   int getParameterMappingCount() const { return m_mappings.size(); }
   uint32_t getEventCode() const { return m_eventCode; }
   const TCHAR *getEventTag() const { return m_eventTag; }
   const TCHAR *getDescription() const { return m_description; }
   const TCHAR *getScriptSource() const { return m_scriptSource; }
   const NXSL_Program *getScript() const { return m_script; }

   json_t *createExportRecord() const;
   json_t *toJson() const;
};

/**
 * File download task
 */
class FileDownloadTask
{
private:
   shared_ptr<Node> m_node;
   ClientSession *m_session;
   uint32_t m_requestId;
   TCHAR m_localFile[60];
   TCHAR *m_remoteFile;
   uint64_t m_fileSize;
   uint64_t m_currentSize;
   uint64_t m_maxFileSize;
   bool m_monitor;
   bool m_allowExpansion;

public:
   FileDownloadTask(const shared_ptr<Node>& node, ClientSession *session, uint32_t requestId, const TCHAR *remoteName, bool allowExpansion, uint64_t maxFileSize, bool monitor);
   ~FileDownloadTask();

   void run();
};

/**
 * Structure for Windows event
 */
struct WindowsEvent
{
   time_t timestamp;
   uint32_t  nodeId;
   int32_t zoneUIN;
   wchar_t logName[64];
   time_t originTimestamp;
   wchar_t eventSource[128];
   int eventSeverity;
   int eventCode;
   wchar_t *message;
   char *rawData;

   WindowsEvent(uint32_t _nodeId, int32_t _zoneUIN, const NXCPMessage& msg);
   ~WindowsEvent();
};

/**
 * Normalized OpenTelemetry log record handed off from the OTLP module to core.
 * All timestamps are epoch milliseconds.
 */
struct OtelLogRecord
{
   uint32_t nodeId;
   int32_t zoneUIN;
   int64_t timestamp;            // Server receive time (set by core)
   int64_t originTimestamp;      // OTLP time_unix_nano converted to ms (0 if unset)
   int64_t observedTimestamp;    // OTLP observed_time_unix_nano converted to ms
   int severityNumber;           // Raw OTLP severity number (1-24)
   uint32_t mappedSeverity;      // NetXMS severity used as LogParser level
   wchar_t severityText[32];
   wchar_t serviceName[128];
   wchar_t scopeName[128];
   wchar_t traceId[33];          // Hex representation of 16-byte trace ID
   wchar_t spanId[17];           // Hex representation of 8-byte span ID
   uint32_t flags;
   uint32_t droppedAttributesCount;
   wchar_t *body;
   StringMap attributes;         // Flattened resource and record attributes

   OtelLogRecord()
   {
      nodeId = 0;
      zoneUIN = 0;
      timestamp = 0;
      originTimestamp = 0;
      observedTimestamp = 0;
      severityNumber = 0;
      mappedSeverity = 0;
      severityText[0] = 0;
      serviceName[0] = 0;
      scopeName[0] = 0;
      traceId[0] = 0;
      spanId[0] = 0;
      flags = 0;
      droppedAttributesCount = 0;
      body = nullptr;
   }

   ~OtelLogRecord()
   {
      MemFree(body);
   }
};

/**
 * Queue OpenTelemetry log record for processing (called from OTLP module)
 */
void NXCORE_EXPORTABLE QueueOtelLog(OtelLogRecord *record);

/**
 * Watchdog thread state codes
 */
enum WatchdogState
{
   WATCHDOG_UNKNOWN = -1,
   WATCHDOG_RUNNING = 0,
   WATCHDOG_SLEEPING = 1,
   WATCHDOG_NOT_RESPONDING = 2
};

/**
 * Shutdown reasons
 */
enum class ShutdownReason
{
   OTHER                = 0,
   FROM_LOCAL_CONSOLE   = 1,
   FROM_REMOTE_CONSOLE  = 2,
   BY_SIGNAL            = 3,
   BY_SERVICE_MANAGER   = 4
};

/**
 * Structure for SSH credentials
 */
struct SSHCredentials
{
   TCHAR login[MAX_USER_NAME];
   TCHAR password[MAX_PASSWORD];
   uint32_t keyId;
};

/**
 * Import context
 */
class ImportContext : public StringBuffer
{
public:
   void log(int severity, const TCHAR *function, const TCHAR *message, ...)
   {
      switch(severity)
      {
         case NXLOG_ERROR:
            append(_T("[ERROR] "));
            break;
         case NXLOG_WARNING:
            append(_T("[WARNING] "));
            break;
         default:
            append(_T("[INFO] "));
            break;
      }

      va_list args;
      va_start(args, message);
      appendFormattedStringV(message, args);
      va_end(args);
      append(_T("\n"));

      TCHAR logMessage[1024];
      _sntprintf(logMessage, 1024, _T("%s: %s%s"), function, (severity == NXLOG_ERROR) ? _T("ERROR: ") : _T(""), message);
      va_start(args, message);
      nxlog_debug_tag2(_T("import"), 4, logMessage, args);
      va_end(args);
   }
};

/**
 * DCI data query functions
 */
DB_STATEMENT NXCORE_EXPORTABLE PrepareDataSelect(DB_HANDLE hdb, const DCObject& dci, uint32_t maxRows, HistoricalDataType historicalDataType, const TCHAR *condition);
DB_STATEMENT NXCORE_EXPORTABLE PrepareAggregatedDataSelect(DB_HANDLE hdb, const DCObject& dci, int64_t bucketSizeMs, HistoricalDataType historicalDataType,
         const TCHAR *condition);
int64_t NXCORE_EXPORTABLE CalculateAggregationBucketSize(int64_t timeFrom, int64_t timeTo, uint32_t maxDataPoints);
#define SAMPLE_ATTR_FLAG_BOUNDED    0x0001   // dci_sample_attributes.flags: lower_bound and upper_bound are valid

uint32_t NXCORE_EXPORTABLE RegisterComputationMethod(const MethodDescriptor& method);
bool NXCORE_EXPORTABLE RegisterComputationProvider(const shared_ptr<ComputationProvider>& provider);
shared_ptr<ComputationProvider> NXCORE_EXPORTABLE FindComputationProvider(const wchar_t *id, uint32_t *methodId = nullptr);

/**
 * Physical quantity measured by series bound to a slot
 */
enum class QuantityKind : int16_t
{
   ENERGY = 0,
   POWER = 1,
   VOLUME = 2,
   FLOW = 3,
   TEMPERATURE = 4,
   HUMIDITY = 5
};

/**
 * Slot cardinality: single binding per facility or sum of all bindings at the summing level
 */
enum class SlotCardinality : int16_t
{
   SINGLE = 0,
   SUMMING = 1
};

/**
 * Slot tier: FIRST_CLASS slots are resolved and computed, DEFERRED slots are recognized vocabulary that feeds nothing yet,
 * RETIRED slots are tags no longer in use (bindings are reported and ignored), CONTEXT slots are resolved and supplied to
 * computation providers that declare them. CONTEXT slots feed no component, are not part of metering profile, and have no
 * summing level: all their bindings are PRIMARY.
 */
enum class SlotTier : int16_t
{
   FIRST_CLASS = 0,
   DEFERRED = 1,
   RETIRED = 2,
   CONTEXT = 3
};

/**
 * Object classes a slot can be bound at (SlotDefinition::bindableClasses, SlotDefinition::qualifierRequiredAt)
 */
#define SLOT_BIND_FACILITY       0x01
#define SLOT_BIND_POWERDOMAIN    0x02
#define SLOT_BIND_COOLINGZONE    0x04
#define SLOT_BIND_RACK           0x08

/**
 * Get SLOT_BIND_* bit for given object class. Returns 0 if series cannot be bound to objects of that class.
 */
static inline uint32_t SlotBindingClassBit(int objectClass)
{
   switch(objectClass)
   {
      case OBJECT_FACILITY:
         return SLOT_BIND_FACILITY;
      case OBJECT_POWERDOMAIN:
         return SLOT_BIND_POWERDOMAIN;
      case OBJECT_COOLINGZONE:
         return SLOT_BIND_COOLINGZONE;
      case OBJECT_RACK:
         return SLOT_BIND_RACK;
      default:
         return 0;
   }
}

/**
 * Slot definition (entry in slot catalog)
 */
struct SlotDefinition
{
   const wchar_t *tag;            // system tag without qualifier, e.g. L"eed.eit"
   QuantityKind kind;
   const wchar_t *canonicalUnit;  // unit of resolved values, e.g. L"kWh"
   uint32_t bindableClasses;      // SLOT_BIND_* bit mask; 0 = not bindable (deferred and retired slots)
   uint32_t domainTypeMask;       // power domain bindings: allowed domain types as (1 << PowerDomainType) bits, 0 = any
   uint32_t sourceKindMask;       // generator domain bindings: allowed source kinds as (1 << PowerSourceKind) bits, 0 = any
   uint32_t qualifierRequiredAt;  // SLOT_BIND_* bit mask of classes at which feed qualifier is mandatory
   SlotCardinality cardinality;
   const wchar_t *parentTag;      // slot this one is a subset ("of which") of, nullptr = none
   SlotTier tier;
   int16_t component;             // EnergyComponent fed by the slot, -1 = none
};

const SlotDefinition NXCORE_EXPORTABLE *GetSlotCatalog(size_t *count);
const SlotDefinition NXCORE_EXPORTABLE *FindSlotDefinition(const wchar_t *tag);

/**
 * Reason for rejecting a candidate binding
 */
enum class BindingReason : int16_t
{
   NONE = 0,
   COMPUTED_ORIGIN = 1,             // DCI is written by the engine itself (origin DS_COMPUTED)
   NO_UNIT = 2,
   APPARENT_POWER = 3,              // VA is never converted to W
   REACTIVE_POWER = 4,
   NOT_A_FLOW_QUANTITY = 5,         // current, percentage
   UNKNOWN_UNIT = 6,
   UNIT_SLOT_MISMATCH = 7,          // unit is known but slot takes another quantity
   RATE_WITH_DELTA = 8,             // power or flow with delta calculation
   AVERAGE_DELTA_ON_QUANTITY = 9,   // energy or volume with average delta calculation
   UNBOUND = 10,                    // neither DCI owner nor its related object is a facility, power domain, cooling zone, or rack
   OUTSIDE_FACILITY = 11,           // DCI owner is within the facility but the object it is bound to is not
   AMBIGUOUS_FACILITY = 12,         // object the DCI is bound to belongs to more than one facility
   SLOT_RETIRED = 13,
   LEVEL_NOT_ALLOWED = 14,          // slot cannot be bound at this object class or power domain type
   SOURCE_KIND_MISMATCH = 15,       // generator domain has source kind the slot does not take
   QUALIFIER_REQUIRED = 16,
   QUALIFIER_NOT_ALLOWED = 17,
   QUALIFIER_UNKNOWN_FEED = 18,     // qualifier does not match feed tag of the power domain (for rack: of any parent power domain)
   SLOT_DEFERRED = 19,              // slot of a regulatory quantity (eed. tag) is not supported yet and feeds nothing
   DELTA_DATA_TYPE = 20,            // energy or volume with delta calculation on data type that hides counter reset (only signed integer and float types are accepted)
   DELTA_NOT_ALL_STORED = 21        // energy or volume with delta calculation, and not every sample is stored (only changes or every N-th sample)
};

const char NXCORE_EXPORTABLE *BindingReasonName(BindingReason reason);
BindingReason NXCORE_EXPORTABLE ClassifySeries(const SlotDefinition& slot, const wchar_t *unit, int deltaCalculation, int origin, SeriesKind *kind, double *unitFactor);

/**
 * Candidate binding rejected by binding resolution
 */
struct RejectedBinding
{
   wchar_t systemTag[MAX_DCI_TAG_LENGTH];   // system tag as set on the DCI, qualifier included
   uint32_t dciId;
   uint32_t ownerId;
   uint32_t bindingObjectId;   // 0 if DCI is not bound to facility, power domain, cooling zone, or rack
   BindingReason reason;
};

/**
 * Summing level of a slot with valid bindings within facility: declared in metering profile or inferred from bindings
 */
struct SlotLevel
{
   const SlotDefinition *slot;
   bool declared;                // level is declared in metering profile
   bool ambiguous;               // LEVEL_AMBIGUOUS: level is not declared and bindings sit at several levels; no binding is PRIMARY, summing level fields are not valid
   bool profileContradiction;    // PROFILE_CONTRADICTION: slot is declared NOT_APPLICABLE and has valid bindings
   bool basisBelowMinimum;       // BASIS_BELOW_MINIMUM: summing level of eed.eit gives measurement basis below 2
   bool waterUnclassified;       // WATER_UNCLASSIFIED: eed.win is bound, eed.win_fre is neither bound nor declared
   bool nuclearUnmetered;        // NUCLEAR_GENERATION_UNMETERED: eed.edc is summed below facility level and facility has
                                 // a nuclear generator, which no slot takes; effective state of eed.edc is ABSENT
   int32_t summingClass;         // object class of the level
   int32_t summingDomainType;    // PowerDomainType when summingClass is power domain; -1 otherwise
};

/**
 * Stored metering profile record (kpi_metering_profiles)
 */
struct MeteringProfileRecord
{
   wchar_t slotTag[MAX_DCI_TAG_LENGTH];
   SlotState state;              // METERED, PROXIED, ABSENT, or NOT_APPLICABLE
   int32_t expectedBindings;     // PRIMARY bindings at the summing level; 0 = unspecified
   int32_t summingClass;         // 0 = unspecified, else object class of the summing level
   int32_t summingDomainType;    // PowerDomainType when summingClass is power domain; -1 otherwise
   wchar_t comments[256];
};

/**
 * Result of binding resolution for one facility. Bindings and rejected candidates are ordered by slot (catalog order
 * for bindings, system tag for rejected candidates) and then by DCI ID. For slots that feed no component
 * ResolvedBinding::component is -1.
 */
struct BindingSet
{
   std::vector<ResolvedBinding> bindings;
   std::vector<RejectedBinding> rejected;
   std::vector<SlotLevel> levels;               // one entry per slot with valid bindings, except context slots, in catalog order
   std::vector<MeteringProfileEntry> profile;   // effective entry for each stored profile record, in catalog order
};

bool NXCORE_EXPORTABLE ResolveFacilityBindings(const Facility& facility, BindingSet *result);
void CollectKpiSubtree(const NetObj& root, HashSet<uint32_t> *subtree);

const wchar_t NXCORE_EXPORTABLE *SlotStateName(SlotState state);
bool NXCORE_EXPORTABLE LoadMeteringProfile(uint32_t facilityId, std::vector<MeteringProfileRecord> *profile);
const MeteringProfileRecord NXCORE_EXPORTABLE *FindMeteringProfileRecord(const std::vector<MeteringProfileRecord>& profile, const wchar_t *slotTag);
/**
 * Set reason of failed KPI request to given buffer (if not null). Always returns false.
 */
static inline bool SetKpiErrorText(StringBuffer *errorText, const wchar_t *text)
{
   if (errorText != nullptr)
      *errorText = text;
   return false;
}

uint32_t NXCORE_EXPORTABLE SetMeteringProfileRecord(const Facility& facility, const MeteringProfileRecord& record, const GenericClientSession *session, StringBuffer *errorText = nullptr);
uint32_t NXCORE_EXPORTABLE DeleteMeteringProfileRecord(const Facility& facility, const wchar_t *slotTag, const GenericClientSession *session, StringBuffer *errorText = nullptr);

/**
 * Facility declaration record (kpi_facility_declarations)
 */
struct FacilityDeclaration
{
   wchar_t key[32];
   int32_t effectiveFrom;     // YYYYMMDD, facility-local
   wchar_t value[256];
   time_t createdAt;
   uint32_t createdBy;
};

int32_t NXCORE_EXPORTABLE GetFacilityLocalDay(const Facility& facility, time_t t);
time_t NXCORE_EXPORTABLE GetFacilityLocalDayStart(const Facility& facility, int32_t day);
const wchar_t NXCORE_EXPORTABLE * const *GetFacilityDeclarationKeys(size_t *count);
bool NXCORE_EXPORTABLE IsFacilityDeclarationExpected(const wchar_t *key);
uint32_t NXCORE_EXPORTABLE SetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t effectiveFrom, const wchar_t *value, const GenericClientSession *session, StringBuffer *errorText = nullptr);
bool NXCORE_EXPORTABLE GetFacilityDeclaration(const Facility& facility, const wchar_t *key, int32_t day, MutableString *value);
bool NXCORE_EXPORTABLE LoadFacilityDeclarations(uint32_t facilityId, std::vector<FacilityDeclaration> *declarations);

/**
 * Stored operator-declared static proxy (kpi_proxy_declarations)
 */
struct ProxyDeclarationRecord
{
   uint32_t id;
   uint32_t facilityId;
   wchar_t slotTag[MAX_DCI_TAG_LENGTH];
   ProxyKind kind;
   double dailyQuantity;      // canonical unit of the slot per 24 hours
   int32_t validFrom;         // first facility-local day (YYYYMMDD)
   int32_t validTo;           // last facility-local day inclusive; 0 = open
   wchar_t justification[1024];
   uint32_t createdBy;
   time_t createdAt;
   uint32_t supersededBy;     // 0 = current

   bool isInForce(int32_t day) const { return (supersededBy == 0) && (validFrom <= day) && ((validTo == 0) || (day <= validTo)); }
};

uint32_t NXCORE_EXPORTABLE AddProxyDeclaration(const Facility& facility, const wchar_t *slotTag, ProxyKind kind, double dailyQuantity,
      int32_t validFrom, int32_t validTo, const wchar_t *justification, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText = nullptr);
uint32_t NXCORE_EXPORTABLE SupersedeProxyDeclaration(const Facility& facility, uint32_t id, double dailyQuantity, int32_t validFrom, int32_t validTo,
      const wchar_t *justification, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText = nullptr);
uint32_t NXCORE_EXPORTABLE EndProxyDeclaration(const Facility& facility, uint32_t id, int32_t lastDay, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText = nullptr);
bool NXCORE_EXPORTABLE FindProxyDeclaration(uint32_t id, ProxyDeclarationRecord *record, bool *found);
bool NXCORE_EXPORTABLE LoadProxyDeclarations(uint32_t facilityId, std::vector<ProxyDeclarationRecord> *declarations);
bool NXCORE_EXPORTABLE GetProxyDeclarationsInForce(uint32_t facilityId, int32_t day, std::vector<ProxyDeclaration> *declarations);

/**
 * Stored set of model parameters (kpi_model_parameter_sets and kpi_model_parameter_values)
 */
struct ModelParameterSetRecord
{
   uint32_t id;
   uint32_t facilityId;
   wchar_t providerId[64];
   uint32_t objectId;         // power domain, or 0 for the facility as a whole
   int32_t effectiveFrom;     // first facility-local day (YYYYMMDD)
   std::vector<ModelParameterValue> values;   // ordered by name; empty if the set ends the previous one
   wchar_t justification[1024];
   uint32_t createdBy;
   time_t createdAt;
   uint32_t supersededBy;     // 0 = current
};

bool NXCORE_EXPORTABLE LoadModelParameterSets(uint32_t facilityId, std::vector<ModelParameterSetRecord> *sets);
std::vector<const ModelParameterSetRecord*> NXCORE_EXPORTABLE GetModelParameterSetsInForce(const std::vector<ModelParameterSetRecord>& sets, const wchar_t *providerId, int32_t day);
bool NXCORE_EXPORTABLE GetModelParameterInputs(const Facility& facility, const ComputationProvider& provider, std::vector<ModelParameterSetRecord> *sets);
uint32_t NXCORE_EXPORTABLE AddModelParameterSet(const Facility& facility, const wchar_t *providerId, uint32_t objectId, int32_t effectiveFrom,
      const std::vector<ModelParameterValue>& values, const wchar_t *justification, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText = nullptr);
uint32_t NXCORE_EXPORTABLE SupersedeModelParameterSet(const Facility& facility, uint32_t id, int32_t effectiveFrom, const std::vector<ModelParameterValue>& values,
      const wchar_t *justification, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText = nullptr);

int32_t NXCORE_EXPORTABLE ParseEntryIntoOperation(const wchar_t *value);
bool NXCORE_EXPORTABLE ParseEmissionFactor(const wchar_t *value, double *factor);
bool NXCORE_EXPORTABLE GetFacilityClipDay(const Facility& facility, int32_t day, int32_t *clipDay);

/**
 * State of daily record
 */
enum class KpiDayState : char
{
   PROVISIONAL = '0',
   SETTLED = '1'
};

/**
 * Daily component record (kpi_daily_records)
 */
struct KpiDailyRecord
{
   uint32_t facilityId;
   int32_t day;                   // YYYYMMDD, facility-local
   EnergyComponent component;
   double value;                  // canonical unit; NaN if quality is MISSING
   SampleAttributes attributes;   // quality, bounds, completeness, method registry ID
   KpiDayState state;
   EitBasis basis;                // EIT records only; lowest is -1 and shares are zero otherwise
   char inputDigest[65];          // SHA-256 of computation input as hexadecimal string
   time_t computedAt;
};

bool NXCORE_EXPORTABLE ReadKpiDailyRecords(uint32_t facilityId, int dayFrom, int dayTo, std::vector<KpiDailyRecord> *records);
bool NXCORE_EXPORTABLE ReadKpiDailyDiagnostics(uint32_t facilityId, int day, std::vector<ComputationDiagnostic> *diagnostics);
bool NXCORE_EXPORTABLE ReadKpiDailyDiagnostics(uint32_t facilityId, int dayFrom, int dayTo, std::vector<std::pair<int32_t, ComputationDiagnostic>> *diagnostics);
bool NXCORE_EXPORTABLE WriteKpiDailyRecords(const KpiDailyRecord *records, const std::vector<ComputationDiagnostic>& diagnostics);
bool NXCORE_EXPORTABLE SettleKpiDay(uint32_t facilityId, int32_t day);
bool NXCORE_EXPORTABLE ReadLastKpiDay(uint32_t facilityId, int32_t *day);
bool NXCORE_EXPORTABLE ReadKpiLostDays(uint32_t facilityId, EnergyComponent component, int32_t day, int32_t endDay, int32_t *firstDay, int32_t *lastDay, int32_t *count);
void NXCORE_EXPORTABLE CalculateKpiInputDigest(const ComputationInput& input, const char *timeZoneRule, char *digest);

/**
 * Regulatory quantities composed from component totals and ledger totals by a definition set
 */
enum class RegQuantity : int16_t
{
   EDC = 0,          // Total energy consumption of the data centre
   EIT = 1,          // Energy consumption of IT equipment
   WIN = 2,          // Water input
   WIN_FRE = 3,      // Freshwater input
   REUSE = 4,        // Reused energy
   ERES_OS = 5,      // Renewable energy generated on site
   ERES_PPA = 6,     // Renewable energy from power purchase agreements
   ERES_GOO = 7,     // Renewable energy from guarantees of origin
   ERES_TOT = 8,     // Total renewable energy
   ENUC_OS = 9,      // Nuclear energy generated on site
   ENUC_PPA = 10,    // Nuclear energy from power purchase agreements
   ENUC_GOO = 11,    // Nuclear energy from guarantees of origin
   ELE_TOT = 12,     // Total low emission energy
   ERES_PPA_NC = 13, // Of ERES_PPA: from new capacity
   ERES_GOO_NC = 14, // Of ERES_GOO: from new capacity
   ENUC_PPA_NC = 15, // Of ENUC_PPA: from new capacity
   ENUC_GOO_NC = 16  // Of ENUC_GOO: from new capacity
};

constexpr int REG_QUANTITY_COUNT = 17;

/**
 * Key performance indicators
 */
enum class KpiId : int16_t
{
   PUE = 0,          // Power usage effectiveness
   WUE = 1,          // Water usage effectiveness
   ERF = 2,          // Energy reuse factor
   REF = 3,          // Renewable energy factor
   LEEF = 4          // Low emission energy factor
};

constexpr int KPI_COUNT = 5;

/**
 * Reason for a regulatory quantity or KPI being undefined
 */
enum class Undefined : int16_t
{
   NONE = 0,              // value is defined
   MISSING_INPUT = 1,     // required component has no value on at least one day of the window
   ZERO_DENOMINATOR = 2,  // denominator is zero or its interval contains zero
   NOT_IN_SET = 3,        // definition set does not define the quantity
   FACTOR_NOT_DECLARED = 4   // emission factor is not declared for a day with energy from the source
};

/**
 * Total of one component over a window
 */
struct ComponentTotal
{
   double value;          // sum over days with a value; NaN if no day has a value
   SampleQuality quality; // worst quality among days with a value; MISSING if no day has a value
   bool bounded;          // false if any day with a value has no bounds
   double lower;
   double upper;
   double completeness;   // mean over all days of the window, days without a value counted as 0
   int32_t daysTotal;
   int32_t daysMissing;   // days without a record or with quality MISSING
};

/**
 * Regulatory quantity or KPI derived for a window
 */
struct KpiValue
{
   Undefined undefined;
   double value;
   bool bounded;
   double lower;
   double upper;
};

/**
 * Indicative rating class of a KPI ('A'..'G'). Classes of bounds equal class of the value for KPI without bounds.
 */
struct RatingClass
{
   bool defined;
   char value;
   char low;         // class of the lower bound (the better one)
   char high;        // class of the upper bound
   double margin;    // distance from the value to the nearest class threshold
};

/**
 * Totals of energy attribute ledger over a window (qualifying volumes in kWh)
 */
struct LedgerTotals
{
   double eresPpa;
   double eresGoo;
   double enucPpa;
   double enucGoo;
   double eresPpaNc;
   double eresGooNc;
   double enucPpaNc;
   double enucGooNc;
   double osAdjRes;  // adjustment of renewable energy generated on site
   double osAdjNuc;  // adjustment of nuclear energy generated on site

   LedgerTotals()
   {
      memset(this, 0, sizeof(LedgerTotals));
   }
};

/**
 * Kind of energy attribute ledger entry (stored as character)
 */
enum class LedgerEntryKind : char
{
   PPA = '0',        // power purchase agreement
   GOO = '1',        // guarantee of origin
   OS_ADJ = '2'      // adjustment of energy generated on site: adds generation that no slot sees, or (negative) deducts metered
                     // generation whose guarantees of origin are not owned and cancelled by the facility
};

/**
 * Type of energy of ledger entry (stored as character)
 */
enum class LedgerEnergyType : char
{
   RENEWABLE = '0',
   NUCLEAR = '1'
};

/**
 * Energy attribute ledger entry (kpi_ledger_entries). Days are facility-local (YYYYMMDD).
 */
struct LedgerEntry
{
   uint32_t id;
   uint32_t facilityId;
   LedgerEntryKind kind;
   LedgerEnergyType energyType;
   double quantity;              // kWh
   int32_t periodFrom;           // first day covered
   int32_t periodTo;             // last day covered, inclusive
   int32_t assetCommissioned;    // commissioning or last substantial refurbishment day of production asset; 0 = not stated
   int32_t productionFrom;       // guarantee of origin: first day of production period; 0 = not stated
   int32_t productionTo;         // last day of production period, inclusive; 0 = not stated
   bool sameZone;                // guarantee of origin: production located in the bidding zone or Member State of the facility (stated by operator)
   wchar_t externalRef[128];     // certificate or contract number
   wchar_t justification[1024];
   uint32_t createdBy;
   time_t createdAt;
   uint32_t supersededBy;        // 0 = current
};

/**
 * Reason for ledger entry not qualifying, or qualifying with a remark, in a reporting year.
 * Numeric values are stored in annual snapshots and never change.
 */
enum class LedgerReason : int16_t
{
   NONE = 0,                        // qualifies in full
   OUTSIDE_REPORT_YEAR = 1,         // not qualifying: covered period does not overlap the reporting year
   PERIOD_PARTLY_OUTSIDE = 2,       // qualifies pro rata by days: covered period is partly outside the reporting year
   ASSET_AGE_UNKNOWN = 3,           // qualifies, not for _NC: commissioning day of production asset is not stated
   GRANULARITY_NOT_DECLARED = 4,    // qualifies, not for _NC: facility has no goGranularity declaration in force
   PRODUCTION_PERIOD_MISSING = 5,   // qualifies, not for _NC: guarantee of origin without production period
   PERIOD_EXCEEDS_GRANULARITY = 6,  // qualifies, not for _NC: covered period is not within one unit of declared granularity
   PRODUCTION_PERIOD_MISMATCH = 7,  // qualifies, not for _NC: production period is not within the unit of covered period
   ZONE_NOT_MATCHED = 8,            // qualifies, not for _NC: guarantee of origin production is not stated to be in the bidding zone or Member State of the facility
   ASSET_TOO_OLD = 9                // qualifies, not for _NC: production asset was commissioned too long before the reporting year
};

/**
 * Result of qualification of a ledger entry for a reporting year under a definition set
 */
struct LedgerQualification
{
   int16_t quantity;       // RegQuantity fed by the entry (ERES_OS or ENUC_OS for adjustment); -1 if entry does not qualify
   bool nc;                // entry meets the stricter requirements and also feeds the _NC quantity
   double volume;          // qualifying volume in the reporting year, kWh
   LedgerReason reason;
};

/**
 * Contribution of a ledger entry to a window, for one reporting year touched by both
 */
struct LedgerContribution
{
   LedgerEntry entry;
   int32_t reportYear;
   LedgerQualification qualification;
   double windowVolume;    // part of qualifying volume that falls into the window (pro rata by days), kWh
};

/**
 * Carbon derivation method: carbon usage effectiveness by ISO/IEC 30134-8, location-based, with emission factors
 * declared for the facility. Change to the formula is a new version.
 */
#define KPI_CARBON_METHOD_ID        L"CUE-LB"
#define KPI_CARBON_METHOD_VERSION   L"2"

/**
 * Highest emission factor that can be declared (gCO2eq/kWh)
 */
#define KPI_MAX_EMISSION_FACTOR     5000

/**
 * Emission factor applied to days of a window (declaration in force on those days)
 */
struct EmissionFactorPeriod
{
   int32_t dayFrom;    // first day of the window the factor is applied to (YYYYMMDD)
   int32_t dayTo;      // last day, inclusive
   double factor;      // gCO2eq/kWh
};

/**
 * Carbon emissions and carbon usage effectiveness derived for a window. Energy is in kWh, emissions in kgCO2eq,
 * carbon usage effectiveness in kgCO2eq/kWh. Constructed with all values undefined.
 */
struct CarbonWindow
{
   KpiValue gridEnergy;           // energy supplied from the grid within the boundary of total energy consumption
   KpiValue generatorEnergy;      // energy from back-up generators
   KpiValue gridEmissions;
   KpiValue generatorEmissions;
   KpiValue emissions;            // total emissions for energy consumption of the data centre
   KpiValue cue;
   std::vector<EmissionFactorPeriod> gridFactors;        // factors in force within the window, ordered by day
   std::vector<EmissionFactorPeriod> generatorFactors;
   wchar_t factorBasis[256];      // declared source and basis of emission factors in force on the last day; empty if not declared
   bool negativeGridEnergy;       // on at least one day generation on site and heat upgrade exceed gross energy supply (grid energy of that day is taken as zero)
   bool gridFactorMissing;        // on at least one day there is grid energy and no grid emission factor in force
   bool generatorFactorMissing;   // on at least one day there is back-up generator energy and no generator emission factor in force

   CarbonWindow()
   {
      KpiValue *values[] = { &gridEnergy, &generatorEnergy, &gridEmissions, &generatorEmissions, &emissions, &cue };
      for(KpiValue *v : values)
      {
         v->undefined = Undefined::MISSING_INPUT;
         v->value = NAN;
         v->bounded = false;
         v->lower = 0;
         v->upper = 0;
      }
      factorBasis[0] = 0;
      negativeGridEnergy = false;
      gridFactorMissing = false;
      generatorFactorMissing = false;
   }
};

/**
 * KPI derived for one facility over a window of facility-local days
 */
struct KpiWindow
{
   uint32_t facilityId;
   int32_t dayFrom;               // first day of the window after clipping (YYYYMMDD)
   int32_t dayTo;
   wchar_t setId[32];
   wchar_t setVersion[32];
   ComponentTotal components[ENERGY_COMPONENT_COUNT];
   KpiValue quantities[REG_QUANTITY_COUNT];
   KpiValue kpis[KPI_COUNT];
   EitBasis eitBasis;             // lowest daily basis and shares weighted by daily EIT
   bool nonConformantBasis;       // lowest EIT basis is below minimum of the definition set
   bool negativeOnSiteRenewable;  // on-site adjustments deduct more than on-site renewable generation of the window
   bool classApplicable;          // window is a calendar year or 12 months ending on last day
   RatingClass pueClass;
   RatingClass wueClass;
   std::vector<LedgerContribution> ledger;      // every current ledger entry overlapping the window, per reporting year
   std::vector<uint32_t> ledgerEntryIds;        // entries with volume in the window
   CarbonWindow carbon;           // filled by DeriveKpiWindow; all values undefined after DeriveKpiWindowFromRecords
};

/**
 * Parameters of regulatory definition set
 */
struct DefinitionSetParameters
{
   int minimumEitBasis;
   double wueUnitScale;           // m3/kWh to unit of WUE
   int classRoundingDecimals;     // -1 = compare unrounded
   bool capLeef;
   int ncMaxAssetAgeYears;
};

/**
 * Reportable data point of regulatory definition set with the source that satisfies it
 */
struct DataPoint
{
   const wchar_t *id;               // e.g. L"E_DC"
   const wchar_t *slotTag;          // slot that provides the data point; nullptr if it comes from energy attribute ledger
   const wchar_t *deductedSlotTag;  // slot deducted from the data point, which is undefined without it; nullptr if nothing is deducted
   const wchar_t *ledgerKind;       // kind of ledger entries that provide the data point; nullptr if it comes from a slot
   int16_t ledgerQuantity;          // RegQuantity fed by ledger entries that provide the data point; -1 if it comes from a slot
   bool nc;                         // only ledger entries that meet the stricter requirements (_NC) provide the data point
};

/**
 * Regulatory definition set: formulas, parameters and rating classes in force for a reporting period.
 * Change to any formula or parameter is a new version of the set.
 */
class NXCORE_EXPORTABLE RegulatoryDefinitionSet
{
public:
   virtual ~RegulatoryDefinitionSet() = default;

   virtual const wchar_t *id() const = 0;
   virtual const wchar_t *version() const = 0;
   virtual const wchar_t *displayName() const = 0;
   virtual const DefinitionSetParameters& parameters() const = 0;
   virtual void compose(const ComponentTotal *raw, const LedgerTotals& ledger, KpiWindow *out) const = 0;
   virtual LedgerQualification qualify(const LedgerEntry& entry, int reportYear, const std::vector<FacilityDeclaration>& declarations) const = 0;
   virtual char classify(KpiId kpi, double value, double *margin) const = 0;   // returns 0 if set has no rating scale for the KPI
   virtual const DataPoint *dataPoints(int *count) const = 0;                  // reportable data points
};

const RegulatoryDefinitionSet NXCORE_EXPORTABLE *FindDefinitionSet(const wchar_t *id);
const RegulatoryDefinitionSet NXCORE_EXPORTABLE *DefaultDefinitionSet(int reportYear);
void RegisterDefinitionSets();
json_t *DefinitionSetParametersToJson(const DefinitionSetParameters& p);
void ComposeEed2026(const DefinitionSetParameters& parameters, const ComponentTotal *raw, const LedgerTotals& ledger, KpiWindow *out);
LedgerQualification QualifyEed2026(const DefinitionSetParameters& parameters, const LedgerEntry& entry, int reportYear, const std::vector<FacilityDeclaration>& declarations);
void NXCORE_EXPORTABLE DeriveCarbonWindow(const std::vector<KpiDailyRecord>& records, int32_t dayFrom, int32_t dayTo,
      const std::vector<FacilityDeclaration>& declarations, CarbonWindow *out);
const wchar_t NXCORE_EXPORTABLE *LedgerReasonName(LedgerReason reason);
const wchar_t NXCORE_EXPORTABLE *LedgerEntryKindName(LedgerEntryKind kind);
uint32_t NXCORE_EXPORTABLE AddKpiLedgerEntry(const Facility& facility, const LedgerEntry& entry, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText = nullptr);
uint32_t NXCORE_EXPORTABLE SupersedeKpiLedgerEntry(const Facility& facility, uint32_t id, const LedgerEntry& entry, const GenericClientSession *session, uint32_t *newId,
      StringBuffer *errorText = nullptr);
bool NXCORE_EXPORTABLE FindKpiLedgerEntry(uint32_t id, LedgerEntry *entry, bool *found);
bool NXCORE_EXPORTABLE LoadKpiLedgerEntries(uint32_t facilityId, std::vector<LedgerEntry> *entries);
bool NXCORE_EXPORTABLE ReadKpiLedgerEntries(uint32_t facilityId, int32_t dayFrom, int32_t dayTo, std::vector<LedgerEntry> *entries);
void NXCORE_EXPORTABLE SumLedgerEntries(const std::vector<LedgerEntry>& entries, const std::vector<FacilityDeclaration>& declarations,
      const RegulatoryDefinitionSet& set, int32_t dayFrom, int32_t dayTo, LedgerTotals *totals, std::vector<LedgerContribution> *contributions);
bool NXCORE_EXPORTABLE ReadKpiLedgerContributions(uint32_t facilityId, int32_t dayFrom, int32_t dayTo, const RegulatoryDefinitionSet& set,
      LedgerTotals *totals, std::vector<LedgerContribution> *contributions);
const wchar_t NXCORE_EXPORTABLE *EnergyComponentName(EnergyComponent component);
const wchar_t NXCORE_EXPORTABLE *RegQuantityName(RegQuantity quantity);
const wchar_t NXCORE_EXPORTABLE *KpiName(KpiId kpi);
void NXCORE_EXPORTABLE DeriveKpiWindowFromRecords(const std::vector<KpiDailyRecord>& records, int32_t dayFrom, int32_t dayTo,
      const RegulatoryDefinitionSet& set, const LedgerTotals& ledger, KpiWindow *out);
bool NXCORE_EXPORTABLE GetKpiWindowStart(const Facility& facility, int32_t dayFrom, int32_t dayTo, int32_t *start);
bool NXCORE_EXPORTABLE DeriveKpiWindow(const Facility& facility, int32_t dayFrom, int32_t dayTo, const RegulatoryDefinitionSet *set, KpiWindow *out);

/**
 * Reason for facility not being processed by KPI engine
 */
enum class KpiSkipReason : int16_t
{
   NONE = 0,
   ENGINE_DISABLED = 1,            // no computation provider is selected
   PROVIDER_NOT_REGISTERED = 2,
   TIME_ZONE_UNAVAILABLE = 3,
   FACILITY_IN_DESIGN = 4,
   DATABASE_FAILURE = 5            // facility configuration stored in database (declarations, metering profile) cannot be read
};

/**
 * Facility-local day to be processed by KPI engine
 */
struct KpiDayPlan
{
   int32_t day;      // YYYYMMDD
   time_t start;     // UTC bound of the day (inclusive)
   time_t end;       // UTC bound of the day (exclusive)
   bool settle;      // settlement point of the day is reached
};

/**
 * State of KPI engine for one facility
 */
struct KpiEngineStatus
{
   bool enabled;
   wchar_t providerId[64];
   wchar_t methodVersion[32];     // empty if provider is not registered
   uint32_t methodId;             // method registry ID; 0 if provider is not registered
   KpiSkipReason skipReason;
   int32_t clipDay;               // 0 = no clipping, -1 = facility is in design
   int32_t lastComputedDay;       // 0 = none
   int32_t lastSettledDay;        // 0 = none
   int32_t provisionalDays;
};

/**
 * Maximum number of days computed for one facility in one engine cycle
 */
#define KPI_MAX_DAYS_PER_CYCLE   31

/**
 * Maximum number of days in one compute or recompute request
 */
#define KPI_MAX_DAYS_PER_REQUEST 3660

/**
 * Time to wait for completion of another computation for the same facility before rejecting a request (milliseconds)
 */
#define KPI_COMPUTATION_LOCK_TIMEOUT   5000

/**
 * Exclusive access to daily KPI records of one facility for the lifetime of the object
 */
class KpiComputationLock
{
private:
   const Facility& m_facility;
   bool m_acquired;

public:
   KpiComputationLock(const Facility& facility, uint32_t timeout) : m_facility(facility)
   {
      m_acquired = facility.lockKpiComputation(timeout);
   }
   KpiComputationLock(const KpiComputationLock& src) = delete;
   KpiComputationLock& operator=(const KpiComputationLock& src) = delete;
   ~KpiComputationLock()
   {
      if (m_acquired)
         m_facility.unlockKpiComputation();
   }

   bool isAcquired() const { return m_acquired; }
};

const wchar_t NXCORE_EXPORTABLE *KpiSkipReasonName(KpiSkipReason reason);
const wchar_t NXCORE_EXPORTABLE *SampleQualityName(SampleQuality quality);
const wchar_t NXCORE_EXPORTABLE *ComputationDiagnosticCodeName(ComputationDiagnosticCode code);
bool NXCORE_EXPORTABLE GetKpiDayNumber(int32_t day, int32_t *number);
int32_t NXCORE_EXPORTABLE AddDaysToKpiDay(int32_t day, int32_t count);
void NXCORE_EXPORTABLE GetKpiDayPlan(const TimeZoneRule& rule, int32_t day, time_t now, int32_t settlementLag, KpiDayPlan *plan);
int32_t NXCORE_EXPORTABLE GetLastComputableKpiDay(const TimeZoneRule& rule, time_t now, int32_t marginSeconds);
void NXCORE_EXPORTABLE PlanKpiEngineDays(const TimeZoneRule& rule, time_t now, int32_t marginSeconds, int32_t settlementLag, int32_t clipDay,
      const std::vector<std::pair<int32_t, KpiDayState>>& existingDays, std::vector<KpiDayPlan> *plan);
bool NXCORE_EXPORTABLE IsKpiDayUpToDate(const std::vector<KpiDailyRecord>& stored, const char *digest, uint32_t methodId);
bool NXCORE_EXPORTABLE ReadKpiDayStates(uint32_t facilityId, std::vector<std::pair<int32_t, KpiDayState>> *days);
void NXCORE_EXPORTABLE RunKpiEngineCycle(time_t now);
uint32_t NXCORE_EXPORTABLE ComputeKpiDays(const Facility& facility, int32_t dayFrom, int32_t dayTo, int32_t *computedDays);
uint32_t NXCORE_EXPORTABLE RecomputeKpiDays(const Facility& facility, int dayFrom, int dayTo, const wchar_t *reason, const GenericClientSession *session);
uint32_t NXCORE_EXPORTABLE ResyncKpiDcis(const Facility& facility);
bool NXCORE_EXPORTABLE GetKpiEngineStatus(const Facility& facility, KpiEngineStatus *status);
shared_ptr<DCItem> NXCORE_EXPORTABLE FindKpiBoundItem(uint32_t ownerId, uint32_t dciId);
json_t NXCORE_EXPORTABLE *BuildGapMap(const Facility& facility, time_t from, time_t to, uint32_t userId);

/**
 * Header of annual snapshot (kpi_annual_snapshots)
 */
struct KpiSnapshotInfo
{
   uint32_t id;
   uint32_t facilityId;
   int32_t reportingYear;     // facility-local calendar year
   int32_t version;           // 1 for first snapshot of the year
   uint32_t supersedes;       // ID of previous version; 0 for version 1
   wchar_t setId[32];
   wchar_t setVersion[32];
   time_t frozenAt;
   uint32_t frozenBy;         // 0 if frozen automatically
   wchar_t reason[1024];
};

/**
 * State of annual snapshot of a reporting year
 */
enum class KpiSnapshotState : int16_t
{
   NONE = 0,      // no snapshot; year can be frozen
   FROZEN = 1,    // year has a snapshot
   BLOCKED = 2    // no snapshot; year cannot be frozen
};

/**
 * State of annual snapshot of a reporting year with details
 */
struct KpiSnapshotStatus
{
   KpiSnapshotState state;
   uint32_t snapshotId;       // FROZEN: ID of latest version
   int32_t version;           // FROZEN: latest version
   time_t frozenAt;           // FROZEN: time of latest version
   bool stale;                // FROZEN: records, ledger or declarations of the year were changed after latest version was frozen
   int32_t firstUnsettledDay; // BLOCKED: first day without settled records; 0 if facility is in design or not in operation in that year
};

const wchar_t NXCORE_EXPORTABLE *KpiSnapshotStateName(KpiSnapshotState state);
uint32_t NXCORE_EXPORTABLE FreezeKpiSnapshot(const Facility& facility, int32_t year, const wchar_t *reason, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText = nullptr);
void NXCORE_EXPORTABLE FreezeDueKpiSnapshots();
bool NXCORE_EXPORTABLE ReadKpiSnapshots(uint32_t facilityId, std::vector<KpiSnapshotInfo> *snapshots);
bool NXCORE_EXPORTABLE ReadKpiSnapshot(uint32_t id, KpiSnapshotInfo *info, char **content);
bool NXCORE_EXPORTABLE GetKpiSnapshotStatus(const Facility& facility, int32_t year, KpiSnapshotStatus *status);
bool IsFacilityDeclarationFrozen(uint32_t facilityId, const wchar_t *key, int32_t effectiveFrom, bool *frozen);
bool NXCORE_EXPORTABLE ReadAttributedSamples(const DCItem& dci, Timestamp from, Timestamp to, std::vector<AttributedSample>& samples);
json_t NXCORE_EXPORTABLE *ReadSampleAttributesAsJson(uint32_t dciId, int64_t from, int64_t to, uint32_t maxSamples);

/**
 * JSON documents of KPI entities (kpi_json.cpp)
 */
json_t NXCORE_EXPORTABLE *KpiDayToJson(int32_t day);
bool NXCORE_EXPORTABLE ParseKpiDay(const char *text, int32_t *day);
bool NXCORE_EXPORTABLE ParseKpiDay(const wchar_t *text, int32_t *day);
bool NXCORE_EXPORTABLE KpiDayFromJson(json_t *json, const char *key, int32_t *day);
json_t NXCORE_EXPORTABLE *KpiLevelToJson(int32_t objectClass, int32_t domainType);
bool NXCORE_EXPORTABLE IsKpiObjectAccessible(uint32_t objectId, uint32_t userId);
json_t NXCORE_EXPORTABLE *ResolvedBindingToJson(const ResolvedBinding& b, const DCItem *dci, uint32_t userId);
json_t NXCORE_EXPORTABLE *RejectedBindingToJson(const RejectedBinding& r, uint32_t userId);
json_t NXCORE_EXPORTABLE *BindingSetToJson(const BindingSet& bindings);
json_t NXCORE_EXPORTABLE *ComputationDiagnosticToJson(const ComputationDiagnostic& d);
json_t NXCORE_EXPORTABLE *MeteringProfileRecordToJson(const MeteringProfileRecord& r);
json_t NXCORE_EXPORTABLE *MeteringProfileEntryToJson(const MeteringProfileEntry& e);
json_t NXCORE_EXPORTABLE *FacilityDeclarationToJson(const FacilityDeclaration& d);
json_t NXCORE_EXPORTABLE *ProxyDeclarationToJson(const ProxyDeclarationRecord& r);
json_t NXCORE_EXPORTABLE *ModelParameterSetToJson(const ModelParameterSetRecord& r, uint32_t userId = 0);
json_t NXCORE_EXPORTABLE *LedgerEntryToJson(const LedgerEntry& e);
json_t NXCORE_EXPORTABLE *LedgerContributionsToJson(const std::vector<LedgerContribution>& contributions);
json_t NXCORE_EXPORTABLE *KpiWindowToJson(const KpiWindow& w);
json_t NXCORE_EXPORTABLE *KpiDailyRecordsToJson(const std::vector<KpiDailyRecord>& records, const std::vector<std::pair<int32_t, ComputationDiagnostic>> *diagnostics,
      std::set<uint32_t> *methods);
json_t NXCORE_EXPORTABLE *KpiDailyRecordToAuditJson(const KpiDailyRecord *record);
json_t NXCORE_EXPORTABLE *KpiEngineStatusToJson(const KpiEngineStatus& status);
json_t NXCORE_EXPORTABLE *KpiSnapshotStatusToJson(int32_t year, const KpiSnapshotStatus& status);
json_t NXCORE_EXPORTABLE *KpiSnapshotInfoToJson(const KpiSnapshotInfo& s);
json_t NXCORE_EXPORTABLE *GetKpiCatalog();
uint32_t NXCORE_EXPORTABLE MeteringProfileRecordFromJson(json_t *json, const wchar_t *slotTag, MeteringProfileRecord *r, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE ProxyDeclarationFromJson(json_t *json, ProxyDeclarationRecord *r, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE ModelParameterSetFromJson(json_t *json, ModelParameterSetRecord *r, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE LedgerEntryFromJson(json_t *json, LedgerEntry *e, StringBuffer *errorText);

/**
 * KPI documents served to clients (kpi_api.cpp)
 */
uint32_t NXCORE_EXPORTABLE GetKpiDayRange(const Facility& facility, const char *from, const char *to, int32_t *dayFrom, int32_t *dayTo);
uint32_t NXCORE_EXPORTABLE GetKpiDayRangeFromJson(const Facility& facility, json_t *request, int32_t *dayFrom, int32_t *dayTo, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE GetKpiComputationRangeFromJson(const Facility& facility, json_t *request, int32_t *dayFrom, int32_t *dayTo, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE GetKpiStatusDocument(const Facility& facility, json_t **document);
uint32_t NXCORE_EXPORTABLE GetKpiDailyRecordsDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, bool diagnostics, json_t **document);
uint32_t NXCORE_EXPORTABLE DeriveKpiWindowDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *setId, json_t **document);
uint32_t NXCORE_EXPORTABLE GetKpiGapMapDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, uint32_t userId, json_t **document);
uint32_t NXCORE_EXPORTABLE GetKpiConfigurationDocument(const Facility& facility, uint32_t userId, json_t **document);
uint32_t NXCORE_EXPORTABLE GetKpiMeterCandidatesDocument(const Facility& facility, json_t *request, uint32_t userId, json_t **document, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE BindKpiMetersFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, json_t **document, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE GetKpiLedgerDocument(const Facility& facility, int32_t yearFrom, int32_t yearTo, json_t **document);
uint32_t NXCORE_EXPORTABLE QualifyKpiLedger(const Facility& facility, int32_t year, const wchar_t *setId, json_t **document);
uint32_t NXCORE_EXPORTABLE AddKpiLedgerEntryFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE SupersedeKpiLedgerEntryFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId,
      StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE GetKpiSnapshotsDocument(const Facility& facility, json_t **document);
uint32_t NXCORE_EXPORTABLE GetKpiSnapshot(const Facility& facility, uint32_t id, json_t **header, char **content);
uint32_t NXCORE_EXPORTABLE SetKpiProfileRecordFromJson(const Facility& facility, const wchar_t *slotTag, json_t *request, const GenericClientSession *session, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE SetKpiDeclarationFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE AddKpiProxyFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE SupersedeKpiProxyFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE EndKpiProxyFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE AddKpiModelParameterSetFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE SupersedeKpiModelParameterSetFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId,
      StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE StartKpiComputation(const shared_ptr<Facility>& facility, int32_t dayFrom, int32_t dayTo, const GenericClientSession *session,
      json_t **document, StringBuffer *errorText);
uint32_t NXCORE_EXPORTABLE StartKpiRecomputation(const shared_ptr<Facility>& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *reason,
      const GenericClientSession *session, json_t **document, StringBuffer *errorText);
json_t *ComputationProvidersToJson();
json_t *DefinitionSetsToJson();
json_t *FacilityDeclarationKeysToJson();
DB_STATEMENT NXCORE_EXPORTABLE PrepareTieredDataSelect(DB_HANDLE hdb, uint32_t nodeId, DciTier tier,
         DciAggregationFunction function, uint32_t maxRows, const wchar_t *condition);

/**
 * Retention time of DCI data by storage tier, in days (0 if the tier holds no data for the DCI)
 */
struct DciRetentionInfo
{
   int32_t raw;
   int32_t hourly;
   int32_t daily;
};

DciRetentionInfo NXCORE_EXPORTABLE GetDciRetentionInfo(const DCObject& dci, uint32_t runtimeFlags);
DciTier NXCORE_EXPORTABLE ResolveDciTier(DciTier requested, const DCObject& dci, int dciType, int64_t timeFrom, int64_t timeTo,
         uint32_t runtimeFlags, int autoSelectThreshold);
void NXCORE_EXPORTABLE HourlyDataAggregationRollup(const shared_ptr<ScheduledTaskParameters>& parameters);
void NXCORE_EXPORTABLE DailyDataAggregationRollup(const shared_ptr<ScheduledTaskParameters>& parameters);

/**
 * DCI history export request (optionally with event log records of selected objects)
 */
struct NXCORE_EXPORTABLE DataExportRequest
{
   uint32_t rootObjectId;                                // Root of object subtree to search for tagged DCIs (ignored when dciList is not empty)
   StringList tagPatterns;                               // Glob patterns matched against DCI system tag
   std::vector<std::pair<uint32_t, uint32_t>> dciList;   // Explicit (owner object ID, DCI ID) list; takes precedence over tag patterns
   int64_t timeFrom;                                     // Milliseconds since epoch, inclusive
   int64_t timeTo;                                       // Milliseconds since epoch, inclusive
   DciTier tier;                                         // DCI_TIER_RAW, DCI_TIER_HOURLY, or DCI_TIER_DAILY
   int format;                                           // DATA_EXPORT_FORMAT_*
   bool anonymize;
   bool keepMapping;                                     // Produce pseudonym mapping file (anonymized exports only)
   bool includeEvents;                                   // Export event log records of selected objects (root object subtree, or owners of explicitly listed DCIs if root object is not set)

   DataExportRequest()
   {
      rootObjectId = 0;
      timeFrom = 0;
      timeTo = 0;
      tier = DCI_TIER_RAW;
      format = DATA_EXPORT_FORMAT_CSV;
      anonymize = false;
      keepMapping = false;
      includeEvents = false;
   }

   DataExportRequest(const NXCPMessage& msg);
};

/**
 * Metric selected by export request (preview of what an export would contain)
 */
struct NXCORE_EXPORTABLE DataExportMetricInfo
{
   uint32_t ownerId;
   uint32_t dciId;
   MutableString tag;
   MutableString name;
   MutableString description;
   MutableString unit;
   int origin;
   int dataType;
   DciTier tier;     // Tier that will actually be read for this metric

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
};

/**
 * State of DCI history export (result of completed background task)
 */
struct DataExportInfo
{
   uint32_t userId;           // User who started export
   MutableString archiveFile; // Full path to archive
   MutableString mappingFile; // Full path to pseudonym mapping file (empty if not produced)
   uint32_t metricCount;
   uint32_t skippedCount;
   uint64_t sampleCount;
   uint64_t eventCount;
};

void InitDataExport();
void NXCORE_EXPORTABLE ResolveDataExportSelection(const DataExportRequest& request, uint32_t userId, std::vector<DataExportMetricInfo>& metrics, uint32_t *skipped);
shared_ptr<BackgroundTask> NXCORE_EXPORTABLE StartDataExport(const DataExportRequest& request, uint32_t userId);
bool NXCORE_EXPORTABLE GetDataExportInfo(uint64_t taskId, DataExportInfo *info);
void NXCORE_EXPORTABLE MarkDataExportFileDownloaded(uint64_t taskId, int fileType);

/**
 * Functions
 */
void ConfigPreLoad();
void ConfigReload(StringMap *changes);
void ConfigApplyChanges(const StringMap& changes);
bool NXCORE_EXPORTABLE ConfigReadStr(const wchar_t *variable, wchar_t *buffer, size_t size, const wchar_t *defaultValue);
wchar_t NXCORE_EXPORTABLE *ConfigReadStr(const wchar_t *variable, const wchar_t *defaultValue);
bool NXCORE_EXPORTABLE ConfigReadStrEx(DB_HANDLE hdb, const wchar_t *variable, wchar_t *buffer, size_t size, const wchar_t *defaultValue);
bool NXCORE_EXPORTABLE ConfigReadStrA(const wchar_t *variable, char *buffer, size_t size, const char *defaultValue);
bool NXCORE_EXPORTABLE ConfigReadStrUTF8(const wchar_t *variable, char *buffer, size_t size, const char *defaultValue);
char NXCORE_EXPORTABLE *ConfigReadStrUTF8(const wchar_t *variable, const char *defaultValue);
int32_t NXCORE_EXPORTABLE ConfigReadInt(const wchar_t *variable, int32_t defaultValue);
int32_t NXCORE_EXPORTABLE ConfigReadIntEx(DB_HANDLE hdb, const wchar_t *variable, int32_t defaultValue);
uint32_t NXCORE_EXPORTABLE ConfigReadULong(const wchar_t *variable, uint32_t defaultValue);
int64_t NXCORE_EXPORTABLE ConfigReadInt64(const wchar_t *variable, int64_t defaultValue);
uint64_t NXCORE_EXPORTABLE ConfigReadUInt64(const wchar_t *variable, uint64_t defaultValue);
bool NXCORE_EXPORTABLE ConfigReadBoolean(const wchar_t *variable, bool defaultValue);
bool NXCORE_EXPORTABLE ConfigReadByteArray(const wchar_t *variable, int *buffer, size_t size, int defaultElementValue);
bool NXCORE_EXPORTABLE ConfigWriteStr(DB_HANDLE hdb, const wchar_t *variable, const wchar_t *value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteStr(const wchar_t *variable, const wchar_t *value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteInt(DB_HANDLE hdb, const TCHAR *variable, int32_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteInt(const TCHAR *variable, int32_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteUInt32(DB_HANDLE hdb, const TCHAR *variable, uint32_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteUInt32(const TCHAR *variable, uint32_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteInt64(DB_HANDLE hdb, const TCHAR *variable, int64_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteInt64(const TCHAR *variable, int64_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteUInt64(DB_HANDLE hdb, const TCHAR *variable, uint64_t value, bool create, bool isVisible = true, bool needRestart = false);
bool NXCORE_EXPORTABLE ConfigWriteUInt64(const TCHAR *variable, uint64_t value, bool create, bool isVisible = true, bool needRestart = false);
uint32_t NXCORE_EXPORTABLE ValidateConfigVariableValue(const wchar_t *variable, const wchar_t *value);
bool NXCORE_EXPORTABLE IsSecretConfigVariable(const wchar_t *variable);

/**
 * Value reported to clients and scripts in place of non-empty value of secret configuration variable.
 * When received as new value of such variable it means "keep current value".
 */
#define CONFIG_SECRET_PLACEHOLDER   L"********"
bool NXCORE_EXPORTABLE ConfigWriteByteArray(const TCHAR *variable, int *value, size_t size, bool create, bool isVisible = true, bool needRestart = false);
TCHAR NXCORE_EXPORTABLE *ConfigReadCLOB(const TCHAR *varariable, const TCHAR *defaultValue);
char NXCORE_EXPORTABLE *ConfigReadCLOBUTF8(const TCHAR *variable, const char *defaultValue);
bool NXCORE_EXPORTABLE ConfigWriteCLOB(const wchar_t *variable, const wchar_t *value, bool create);
bool NXCORE_EXPORTABLE ConfigDelete(const wchar_t *variable);
json_t NXCORE_EXPORTABLE *GetClientConfigurationHintsAsJson(uint32_t userId);

void MetaDataPreLoad();
bool NXCORE_EXPORTABLE MetaDataReadStr(const wchar_t *variable, wchar_t *buffer, int size, const wchar_t *defaultValue);
bool NXCORE_EXPORTABLE MetaDataReadStrFromDatabase(const wchar_t *variable, wchar_t *buffer, int size, const wchar_t *defaultValue);
int32_t NXCORE_EXPORTABLE MetaDataReadInt32(const wchar_t *variable, int32_t defaultValue);
bool NXCORE_EXPORTABLE MetaDataWriteStr(const wchar_t *variable, const wchar_t *value);
bool NXCORE_EXPORTABLE MetaDataWriteInt32(const wchar_t *variable, int32_t value);

void NXCORE_EXPORTABLE FindConfigFile();
bool NXCORE_EXPORTABLE LoadConfig(int *debugLevel);

void ExecuteDatabasePasswordCommand();
void RetrieveDatabaseCredentialsFromVault();

void NXCORE_EXPORTABLE UnlockDatabase();
void NXCORE_EXPORTABLE ShutdownDatabase();

void NXCORE_EXPORTABLE Shutdown();
void NXCORE_EXPORTABLE FastShutdown(ShutdownReason reason);
bool NXCORE_EXPORTABLE Initialize();
THREAD_RESULT NXCORE_EXPORTABLE THREAD_CALL Main(void *);
void NXCORE_EXPORTABLE InitiateShutdown(ShutdownReason reason);
void NXCORE_EXPORTABLE WaitForServerStartupCompletion();

int NXCORE_EXPORTABLE ProcessConsoleCommand(const wchar_t *command, ServerConsole *console);

void SaveObjects(DB_HANDLE hdb, uint32_t watchdogId, bool saveRuntimeData);

void NXCORE_EXPORTABLE QueueSQLRequest(const TCHAR *query);
void NXCORE_EXPORTABLE QueueSQLRequest(const TCHAR *query, int bindCount, int *sqlTypes, const TCHAR **values);
void QueueIDataInsert(Timestamp timestamp, uint32_t nodeId, uint32_t dciId, const TCHAR *rawValue, const TCHAR *transformedValue, DCObjectStorageClass storageClass);
bool ReplaceIDataRecord(Timestamp timestamp, uint32_t nodeId, uint32_t dciId, const wchar_t *rawValue, const wchar_t *transformedValue,
      DCObjectStorageClass storageClass, const SampleAttributes *attributes);  // Intentionally not exported - DCItem::processNewValue is the only producer
bool ReplaceSampleAttributes(Timestamp timestamp, uint32_t nodeId, uint32_t dciId, DCObjectStorageClass storageClass, const SampleAttributes& attributes);  // Intentionally not exported - DCItem::processNewValue is the only producer
void QueueRawDciDataUpdate(Timestamp timestamp, uint32_t dciId, const TCHAR *rawValue, const TCHAR *transformedValue, Timestamp cacheTimestamp, bool anomalyDetected);
void QueueRawDciDataDelete(uint32_t dciId);
int64_t GetIDataWriterQueueSize();
int64_t GetRawDataWriterQueueSize();
uint64_t GetRawDataWriterMemoryUsage();
void StartDBWriter();
void StopDBWriter();
void OnDBWriterMaxQueueSizeChange();
void ClearDBWriterData(ServerConsole *console, const TCHAR *component);

void PerfDataStorageRequest(DCItem *dci, Timestamp timestamp, Timestamp startTimestamp, const TCHAR *value);
void PerfDataStorageRequest(DCTable *dci, Timestamp timestamp, Table *value);

bool SnmpTestRequest(SNMP_Transport *snmp, const StringList &testOids, bool separateRequests);
SNMP_Transport *SnmpCheckCommSettings(uint32_t snmpProxy, const InetAddress& ipAddr, SNMP_Version *version,
         uint16_t originalPort, SNMP_SecurityContext *originalContext, const StringList &customTestOids,
         int32_t zoneUIN, bool initialDiscovery, SNMP_Version minVersion = SNMP_VERSION_1);
unique_ptr<StringList> SnmpGetKnownCommunities(int32_t zoneUIN);

bool LoadMIBTree();
void ReloadMIBTree();
SNMP_MIBObject NXCORE_EXPORTABLE *AcquireMIBTreeReadLock();
void NXCORE_EXPORTABLE ReleaseMIBTreeReadLock();
wchar_t NXCORE_EXPORTABLE *FormatSNMPValue(const SNMP_Variable *var, wchar_t *buffer, size_t bufferSize);

bool SSHCheckConnection(const shared_ptr<Node>& proxyNode, const InetAddress& addr, uint16_t port,
   const TCHAR *login, const TCHAR *password, uint32_t keyId);
bool SSHCheckConnection(uint32_t proxyNodeId, const InetAddress& addr, uint16_t port, const TCHAR *login,
   const TCHAR *password, uint32_t keyId);
bool SSHCheckCommSettings(uint32_t proxyNodeId, const InetAddress& addr, int32_t zoneUIN,
   SSHCredentials *selectedCredentials, uint16_t *selectedPort);

bool NetconfCheckConnection(uint32_t proxyNodeId, const InetAddress& addr, uint16_t port, const TCHAR *login,
   const TCHAR *password, uint32_t keyId, StringList *capabilities);
bool SSHCheckCommandChannel(const shared_ptr<Node>& proxyNode, const InetAddress& addr, uint16_t port,
   const wchar_t *login, const wchar_t *password, uint32_t keyId,
   const char *testCommand, const char *testPattern);
bool SSHCheckCommandChannel(uint32_t proxyNodeId, const InetAddress& addr, uint16_t port,
   const wchar_t *login, const wchar_t *password, uint32_t keyId,
   const char *testCommand, const char *testPattern);
bool SSHCheckInteractiveChannel(const shared_ptr<Node>& proxyNode, const InetAddress& addr, uint16_t port,
   const wchar_t *login, const wchar_t *password, uint32_t keyId,
   const char *promptPattern, const char *terminalType);
bool SSHCheckInteractiveChannel(uint32_t proxyNodeId, const InetAddress& addr, uint16_t port,
   const wchar_t *login, const wchar_t *password, uint32_t keyId,
   const char *promptPattern, const char *terminalType);

bool VNCCheckConnection(Node *proxyNode, const InetAddress& addr, uint16_t port);
bool VNCCheckConnection(uint32_t proxyNodeId, const InetAddress& addr, uint16_t port);
bool VNCCheckCommSettings(uint32_t proxyNodeId, const InetAddress& addr, int32_t zoneUIN, uint16_t *selectedPort);

void InitLocalNetInfo();

bool NXCORE_EXPORTABLE SanitizeSVGFile(const TCHAR *fileName);
const wchar_t NXCORE_EXPORTABLE *SniffImageMimeType(const BYTE *data, size_t size);

shared_ptr<ArpCache> GetLocalArpCache();
InterfaceList *GetLocalInterfaceList();

shared_ptr<RoutingTable> SnmpGetRoutingTable(SNMP_Transport *snmp, const Node& node);

void LoadNetworkDeviceDrivers();
NetworkDeviceDriver *FindDriverForNode(Node *node, DeviceContext *context);
NetworkDeviceDriver *FindDriverForNode(const wchar_t *name, const SNMP_ObjectId& snmpObjectId, SNMP_Transport *snmpTransport);
NetworkDeviceDriver *FindDriverByName(const TCHAR *name);
bool IsDriverUsable(NetworkDeviceDriver *driver, uint32_t availableTransports);
void AddDriverSpecificOids(StringList *list);
void PrintNetworkDeviceDriverList(ServerConsole *console);

class NCDriver;
class NCDriverStorageManager;
struct NCConfigurationTemplate;
class ChatBotDriver;

void LoadNotificationChannelDrivers();
void LoadNotificationChannels();
void ShutdownNotificationChannels();
void NXCORE_EXPORTABLE SendNotification(const TCHAR *name, TCHAR *recipient, const TCHAR *subject, const TCHAR *message, uint32_t eventCode, uint64_t eventId, const uuid& ruleId, const TCHAR *ruleDescription = nullptr, bool isMarkdown = false, const GeoLocation& location = GeoLocation());
void NXCORE_EXPORTABLE SendNotification(const TCHAR *name, TCHAR *recipient, const TCHAR *subject, const TCHAR *message, const Event *event, const shared_ptr<NetObj>& sourceObject, const uuid& ruleId, const TCHAR *ruleDescription = nullptr, bool isMarkdown = false, const GeoLocation& location = GeoLocation());
bool NXCORE_EXPORTABLE ClearNotificationChannelQueue(const wchar_t *name);
void NXCORE_EXPORTABLE GetNotificationChannels(NXCPMessage *msg);
void NXCORE_EXPORTABLE GetNotificationChannels(Table *table);
json_t NXCORE_EXPORTABLE *GetNotificationChannels(bool basicInfoOnly, bool includeSensitiveData = false);
json_t NXCORE_EXPORTABLE *GetNotificationChannelByName(const wchar_t *name, bool includeSensitiveData = false);
json_t NXCORE_EXPORTABLE *GetNotificationDriversAsJson();
void NXCORE_EXPORTABLE GetNotificationDrivers(NXCPMessage *msg);
char NXCORE_EXPORTABLE *GetNotificationChannelConfiguration(const TCHAR *name);
bool NXCORE_EXPORTABLE IsNotificationChannelExists(const wchar_t *name);
bool NXCORE_EXPORTABLE IsNotificationChannelProvidedByChatBot(const wchar_t *name);
void NXCORE_EXPORTABLE CreateNotificationChannel(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, char *configuration);
void NXCORE_EXPORTABLE UpdateNotificationChannel(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, char *configuration);
void NXCORE_EXPORTABLE RenameNotificationChannel(wchar_t *name, wchar_t *newName);
bool NXCORE_EXPORTABLE DeleteNotificationChannel(const wchar_t *name);
void NXCORE_EXPORTABLE RegisterNotificationChannelDriver(const wchar_t *name, NCDriver *(*instanceFactory)(Config*, NCDriverStorageManager*),
      const NCConfigurationTemplate *confTemplate, bool xmlConfiguration);
NCDriverStorageManager *CreateNCDriverStorageManager(const wchar_t *channelName);
void DestroyNCDriverStorageManager(NCDriverStorageManager *storageManager);
bool RegisterChatBotNotificationChannel(const wchar_t *name, const wchar_t *description, NCDriver *driver);
void UnregisterChatBotNotificationChannel(const wchar_t *name);
void RenameChatBotNotificationChannel(const wchar_t *name, const wchar_t *newName);

/**
 * Chat bot user mapping entry (platform peer ID to NetXMS user ID)
 */
struct ChatBotUserMapping
{
   char peerId[128];    // Platform-specific peer ID (UTF-8)
   uint32_t userId;
};

void LoadChatBots();
void ShutdownChatBots();
void NXCORE_EXPORTABLE RegisterChatBotDriver(const wchar_t *name, ChatBotDriver *(*instanceFactory)(Config*, NCDriverStorageManager*));
bool NXCORE_EXPORTABLE IsChatBotExists(const wchar_t *name);
void NXCORE_EXPORTABLE GetChatBots(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetChatBots(bool includeSensitiveData);
json_t NXCORE_EXPORTABLE *GetChatBotByName(const wchar_t *name, bool includeSensitiveData = false);
void NXCORE_EXPORTABLE GetChatBotDrivers(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetChatBotDriversAsJson();
uint32_t NXCORE_EXPORTABLE CreateChatBot(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, char *configuration,
      uint32_t idleTimeout, const char *providerSlot, const StructArray<ChatBotUserMapping>& userMappings);
uint32_t NXCORE_EXPORTABLE UpdateChatBot(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, char *configuration,
      uint32_t idleTimeout, const char *providerSlot, const StructArray<ChatBotUserMapping>& userMappings);
uint32_t NXCORE_EXPORTABLE RenameChatBot(const wchar_t *name, const wchar_t *newName);
uint32_t NXCORE_EXPORTABLE DeleteChatBot(const wchar_t *name);
uint32_t NXCORE_EXPORTABLE CreateChatBotFromJson(json_t *config);
uint32_t NXCORE_EXPORTABLE UpdateChatBotFromJson(const wchar_t *name, json_t *config);

void LoadEventForwarders();
void ShutdownEventForwarders();
void NXCORE_EXPORTABLE RegisterEventForwarderDriver(const wchar_t *name, EventForwarderDriverFactory factory);
EventForwarderDriver *CreateSnmpTrapEventForwarderDriver(json_t *configuration);
bool NXCORE_EXPORTABLE ForwardEventToForwarder(const wchar_t *name, const Event& event, const TCHAR *recipient, const shared_ptr<NetObj>& source);
void NXCORE_EXPORTABLE GetEventForwarders(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetEventForwarders(bool basicInfoOnly, bool includeSensitiveData = false);
json_t NXCORE_EXPORTABLE *GetEventForwarderByName(const wchar_t *name, bool includeSensitiveData = false);
json_t NXCORE_EXPORTABLE *GetEventForwarderDriversAsJson();
void NXCORE_EXPORTABLE GetEventForwarderDrivers(NXCPMessage *msg);
bool NXCORE_EXPORTABLE IsEventForwarderExists(const wchar_t *name);
void NXCORE_EXPORTABLE CreateEventForwarder(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, json_t *configuration);
void NXCORE_EXPORTABLE UpdateEventForwarder(const wchar_t *name, const wchar_t *description, const wchar_t *driverName, json_t *configuration);
void NXCORE_EXPORTABLE RenameEventForwarder(wchar_t *name, wchar_t *newName);
bool NXCORE_EXPORTABLE DeleteEventForwarder(const wchar_t *name);

bool LookupDevicePortLayout(const SNMP_ObjectId& objectId, NDD_MODULE_LAYOUT *layout);

void CheckForMgmtNode();
shared_ptr<Node> NXCORE_EXPORTABLE PollNewNode(NewNodeData *newNodeData, uint32_t *rcc = nullptr);

void NXCORE_EXPORTABLE EnumerateClientSessions(void (*callback)(ClientSession*, void*), void *context);
template <typename C> static inline void EnumerateClientSessions(void (*callback)(ClientSession *, C *), C *context)
{
   EnumerateClientSessions(reinterpret_cast<void (*)(ClientSession*, void*)>(callback), context);
}
template <typename C> static inline void EnumerateClientSessions(void (*callback)(ClientSession *, const C *), const C *context)
{
   EnumerateClientSessions(reinterpret_cast<void (*)(ClientSession*, void*)>(callback), const_cast<C*>(context));
}
void NXCORE_EXPORTABLE EnumerateClientSessions(std::function<void(ClientSession*)> callback);

void NXCORE_EXPORTABLE NotifyClientSessions(const NXCPMessage& msg, std::function<bool (ClientSession*)> filter);
void NXCORE_EXPORTABLE NotifyClientSessions(const NXCPMessage& msg, const wchar_t *channel = nullptr);
void NXCORE_EXPORTABLE NotifyClientSessions(uint32_t code, uint32_t data, const wchar_t *channel = nullptr);
void NXCORE_EXPORTABLE NotifyClientSession(session_id_t sessionId, uint32_t code, uint32_t data);
void NXCORE_EXPORTABLE NotifyClientSession(session_id_t sessionId, NXCPMessage *data);
void NXCORE_EXPORTABLE NotifyClientsOnGraphUpdate(const NXCPMessage& msg, uint32_t graphId);
void NotifyClientsOnPolicyUpdate(const NXCPMessage& msg, const Template& object);
void NotifyClientsOnPolicyDelete(uuid guid, const Template& object);
void NotifyClientsOnBusinessServiceCheckUpdate(const NetObj& service, const shared_ptr<BusinessServiceCheck>& check);
void NotifyClientsOnBusinessServiceCheckDelete(const NetObj& service, uint32_t checkId);
void NXCORE_EXPORTABLE NotifyClientsOnDCIUpdate(const DataCollectionOwner& object, DCObject *dco);
void NotifyClientsOnDCIDelete(const DataCollectionOwner& object, uint32_t dcoId);
void NotifyClientsOnDCIStatusChange(const DataCollectionOwner& object, uint32_t dcoId, int status);
void NotifyClientsOnDCIUpdate(const NXCPMessage& msg, const NetObj& object);
void NotifyClientsOnThresholdChange(UINT32 objectId, UINT32 dciId, UINT32 thresholdId, const TCHAR *instance, ThresholdCheckResult change);
int GetSessionCount(bool includeSystemAccount, bool includeNonAuthenticated, int typeFilter, const TCHAR *loginFilter);
bool NXCORE_EXPORTABLE IsLoggedIn(uint32_t userId);
bool ExecuteLoginHook(GenericClientSession *session, uint32_t userId);
bool NXCORE_EXPORTABLE KillClientSession(session_id_t id);
void NXCORE_EXPORTABLE CloseOtherSessions(uint32_t userId, session_id_t thisSession);

void GetSysInfoStr(TCHAR *buffer, int nMaxSize);
InetAddress GetLocalIPAddress();
bool IsLocalIPAddress(const InetAddress& addr);

InetAddress NXCORE_EXPORTABLE ResolveHostName(int32_t zoneUIN, const wchar_t *hostname, int afHint = AF_UNSPEC);
bool EventNameResolver(const wchar_t *name, uint32_t *code);

bool NXCORE_EXPORTABLE SendMagicPacket(const InetAddress& ipAddr, const MacAddress& macAddr, int count);
StringList NXCORE_EXPORTABLE SplitCommandLine(const wchar_t *command);

void SendTrapMappingsToClient(ClientSession *session, uint32_t requestId);
void NXCORE_EXPORTABLE CreateTrapMappingMessage(NXCPMessage *msg);
uint32_t NXCORE_EXPORTABLE CreateNewTrapMapping(uint32_t *trapId);
uint32_t NXCORE_EXPORTABLE CreateTrapMappingFromJson(json_t *json, uint32_t *trapId);
uint32_t NXCORE_EXPORTABLE UpdateTrapMappingFromMsg(const NXCPMessage& msg);
uint32_t NXCORE_EXPORTABLE ModifyTrapMappingFromJson(uint32_t id, json_t *json, json_t **oldValue, json_t **newValue);
uint32_t NXCORE_EXPORTABLE DeleteTrapMapping(uint32_t id);
json_t NXCORE_EXPORTABLE *GetTrapMappingsAsJson();
json_t NXCORE_EXPORTABLE *GetTrapMappingAsJson(uint32_t id);
json_t NXCORE_EXPORTABLE *CreateTrapMappingExportRecord(uint32_t id);
uint32_t NXCORE_EXPORTABLE ResolveTrapMappingGuid(const uuid& guid);
void AddTrapMappingToList(const shared_ptr<SNMPTrapMapping>& tm);
shared_ptr<SNMPTrapMapping> FindBestMatchTrapMapping(const SNMP_ObjectId& oid);

bool NXCORE_EXPORTABLE IsTableTool(uint32_t toolId);
bool NXCORE_EXPORTABLE CheckObjectToolAccess(uint32_t toolId, uint32_t userId);
uint32_t ExecuteTableTool(uint32_t toolId, const shared_ptr<Node>& node, uint32_t requestId, ClientSession *session,
      const StringMap *inputFields = nullptr, const StringList *maskedFields = nullptr);
uint32_t NXCORE_EXPORTABLE DeleteObjectToolFromDB(uint32_t toolId);
uint32_t NXCORE_EXPORTABLE ChangeObjectToolStatus(uint32_t toolId, bool enabled);
uint32_t UpdateObjectToolFromMessage(const NXCPMessage& msg);
uint32_t NXCORE_EXPORTABLE CreateObjectToolFromJson(const json_t *config, uint32_t *newToolId);
uint32_t NXCORE_EXPORTABLE UpdateObjectToolFromJson(uint32_t toolId, const json_t *config);
json_t *CreateObjectToolExportRecord(uint32_t id);
bool ImportObjectTool(ConfigEntry *config, bool overwrite, ImportContext *context);
bool ImportObjectTool(json_t *config, bool overwrite, ImportContext *context);
uint32_t GetObjectToolsIntoMessage(NXCPMessage *msg, uint32_t userId, bool fullAccess, const wchar_t *language);
uint32_t GetObjectToolDetailsIntoMessage(uint32_t toolId, NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetObjectToolsIntoJSON(uint32_t userId, bool fullAccess, const char *typesFilter, uint32_t objectId = 0);
json_t NXCORE_EXPORTABLE *GetObjectToolIntoJSON(uint32_t toolId, uint32_t userId, bool fullAccess);
uint32_t NXCORE_EXPORTABLE ExecuteTableToolToJSON(uint32_t toolId, const shared_ptr<Node>& node, json_t **result,
      const StringMap *inputFields = nullptr, const StringList *maskedFields = nullptr, const wchar_t *userName = nullptr);
uint32_t NXCORE_EXPORTABLE GetObjectToolType(uint32_t toolId, int *toolType, TCHAR **toolData, uint32_t *flags);
uint32_t NXCORE_EXPORTABLE GetObjectToolPasswordFields(uint32_t toolId, StringList *names);
String NXCORE_EXPORTABLE BuildAuditInputFieldsString(const StringMap& inputFields, const StringList *maskedFields);

uint32_t ModifySummaryTable(const NXCPMessage& msg, uint32_t *newId);
uint32_t NXCORE_EXPORTABLE ModifySummaryTable(uint32_t id, const wchar_t *menuPath, const wchar_t *title, const wchar_t *nodeFilter, uint32_t flags, const wchar_t *columns, const wchar_t *tableDciName, const IntegerArray<uint32_t> *acl, uint32_t *newId);
uint32_t NXCORE_EXPORTABLE DeleteSummaryTable(uint32_t tableId);
Table NXCORE_EXPORTABLE *QuerySummaryTable(uint32_t tableId, SummaryTable *adHocDefinition, uint32_t baseObjectId, uint32_t userId, uint32_t *rcc);
bool NXCORE_EXPORTABLE CheckSummaryTableAccess(uint32_t tableId, uint32_t userId);
bool GetSummaryTableACL(uint32_t tableId, IntegerArray<uint32_t> *acl);
bool CreateSummaryTableExportRecord(uint32_t id, json_t *array);
bool ImportSummaryTable(ConfigEntry *config, bool overwrite, ImportContext *context, bool nxslV5);
bool ImportSummaryTable(json_t *config, bool overwrite, ImportContext *context);
uint32_t GetSummaryTablesIntoMessage(NXCPMessage *msg, uint32_t userId);
json_t NXCORE_EXPORTABLE *GetSummaryTablesIntoJSON(uint32_t userId);
json_t NXCORE_EXPORTABLE *GetSummaryTableDetails(uint32_t id, uint32_t *rcc);

void FullCommunityListToMessage(uint32_t userId, NXCPMessage *msg);
void ZoneCommunityListToMessage(int32_t zoneUIN, NXCPMessage *msg);
uint32_t UpdateCommunityList(const NXCPMessage& request, int32_t zoneUIN);

void FullUsmCredentialsListToMessage(uint32_t userId, NXCPMessage *msg);
void ZoneUsmCredentialsListToMessage(int32_t zoneUIN, NXCPMessage *msg);
uint32_t UpdateUsmCredentialsList(const NXCPMessage& request, int32_t zoneUIN);

void FullAgentSecretListToMessage(uint32_t userId, NXCPMessage *msg);
void ZoneAgentSecretListToMessage(int32_t zoneUIN, NXCPMessage *msg);
uint32_t UpdateAgentSecretList(const NXCPMessage& request, int32_t zoneUIN);

void FullSSHCredentialsListToMessage(uint32_t userId, NXCPMessage *msg);
void ZoneSSHCredentialsListToMessage(int32_t zoneUIN, NXCPMessage *msg);
uint32_t UpdateSSHCredentials(const NXCPMessage& request, int32_t zoneUIN);
StructArray<SSHCredentials> GetSSHCredentials(int32_t zoneUIN);

void FullWellKnownPortListToMessage(const TCHAR *tag, uint32_t userId, NXCPMessage *msg);
void ZoneWellKnownPortListToMessage(const TCHAR *tag, int32_t zoneUIN, NXCPMessage *msg);
uint32_t NXCORE_EXPORTABLE UpdateWellKnownPortList(const NXCPMessage& request, const TCHAR *tag, int32_t zoneUIN);
IntegerArray<uint16_t> NXCORE_EXPORTABLE GetWellKnownPorts(const TCHAR *tag, int32_t zoneUIN);
void NXCORE_EXPORTABLE LoadWellKnownPortList();

void InitializeWindowsEventParser();
void OnWindowsEventsConfigurationChange(const TCHAR *name, const TCHAR *value);
void InitializeOtelLogParser();
void OnOtelLogsConfigurationChange(const TCHAR *name, const TCHAR *value);
void OnAIConfigurationChange(const TCHAR *name, const TCHAR *value);
void UpdateAgentReverseTunnelMode();
void LoadNXSLHttpRequestsConfiguration();

void EscapeString(StringBuffer &str);

void InitAuditLog();
void NXCORE_EXPORTABLE WriteAuditLog(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, const TCHAR *format, ...);
void NXCORE_EXPORTABLE WriteAuditLog2(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, const TCHAR *format, va_list args);
void NXCORE_EXPORTABLE WriteAuditLogWithValues(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, const TCHAR *oldValue, const TCHAR *newValue, char valueType, const TCHAR *format, ...);
void NXCORE_EXPORTABLE WriteAuditLogWithJsonValues(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, json_t *oldValue, json_t *newValue, const TCHAR *format, ...);
void NXCORE_EXPORTABLE WriteAuditLogWithValues2(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, const TCHAR *oldValue, const TCHAR *newValue, char valueType, const TCHAR *format, va_list args);
void NXCORE_EXPORTABLE WriteAuditLogWithJsonValues2(const TCHAR *subsys, bool isSuccess, uint32_t userId, const TCHAR *workstation,
         session_id_t sessionId, uint32_t objectId, json_t *oldValue, json_t *newValue, const TCHAR *format, va_list args);

uint32_t ImportConfig(const Config& config, uint32_t flags, StringBuffer **log);
uint32_t ImportConfigFromContent(const char* content, uint32_t flags, StringBuffer **log);
uint32_t ImportConfigFromJson(const char* content, uint32_t flags, StringBuffer **log);
uint32_t ResolveImportedObjectReference(const uuid& guid, bool localManagement, const wchar_t *name, int objectClassHint = -1,
      ImportContext *context = nullptr, const wchar_t *referenceKind = nullptr, const wchar_t *referrerDescription = nullptr);
void ReportConfigurationError(const wchar_t *subsystem, const wchar_t *tag, const wchar_t *descriptionFormat, ...);

X509 *CertificateFromLoginMessage(const NXCPMessage& msg);
bool ValidateUserCertificate(X509 *cert, const TCHAR *login, const BYTE *challenge, const BYTE *signature,
      size_t sigLen, CertificateMappingMethod mappingMethod, const TCHAR *mappingData);
bool NXCORE_EXPORTABLE GetPublicKeyFingerprint(EVP_PKEY *key, wchar_t *buffer);
bool NXCORE_EXPORTABLE NormalizeCertificateMappingData(CertificateMappingMethod method, const wchar_t *data, wchar_t **normalizedData);
const char NXCORE_EXPORTABLE *CertificateMappingMethodToName(CertificateMappingMethod method);
bool NXCORE_EXPORTABLE CertificateMappingMethodFromName(const char *name, CertificateMappingMethod *method);
void ReloadCertificates();
bool GetServerCertificateCountry(TCHAR *buffer, size_t size);
bool GetServerCertificateOrganization(TCHAR *buffer, size_t size);
X509 *IssueCertificate(X509_REQ *request, const char *ou, const char *cn, int days, const wchar_t *identityHostname = nullptr,
         const BYTE *identityHardwareId = nullptr, bool acceptLegacyVersion = false);
void GetAgentCertificateIdentity(const X509 *cert, StringBuffer *hostname, GenericId<HARDWARE_ID_LENGTH> *hardwareId);
void LogCertificateAction(CertificateOperation operation, uint32_t userId, uint32_t nodeId, const uuid& nodeGuid, CertificateType type, X509 *cert);
void LogCertificateAction(CertificateOperation operation, uint32_t userId, uint32_t nodeId, const uuid& nodeGuid, CertificateType type, const TCHAR *subject, int32_t serial);
String GetServerCertificateExpirationDate();
int GetServerCertificateDaysUntilExpiration();
time_t GetServerCertificateExpirationTime();
bool IsServerCertificateLoaded();
bool GenerateAutoSignedCertificates(RSA_KEY *serverKey);
bool SetupServerTlsContext(SSL_CTX *context);

#ifndef _WIN32
THREAD_RESULT NXCORE_EXPORTABLE THREAD_CALL SignalHandler(void *);
#endif   /* not _WIN32 */

json_t NXCORE_EXPORTABLE *GetServerStats();

void DumpClientSessions(ServerConsole *console);
void DumpMobileDeviceSessions(CONSOLE_CTX console);
void ShowServerStats(CONSOLE_CTX console);
void ShowQueueStats(ServerConsole *console, const Queue *queue, const TCHAR *name);
void ShowQueueStats(ServerConsole *console, int64_t size, const TCHAR *name);
void ShowThreadPoolPendingQueue(ServerConsole *console, ThreadPool *p, const TCHAR *name);
void ShowThreadPool(ServerConsole *console, const TCHAR *p);
DataCollectionError GetThreadPoolStat(ThreadPoolStat stat, const TCHAR *param, TCHAR *value);
void DumpProcess(CONSOLE_CTX console);

#define GRAPH_FLAG_TEMPLATE 1

uint32_t CheckGraphAccess(uint32_t graphId, uint32_t userId, uint32_t requiredAccess);
void FillGraphListMsg(NXCPMessage *msg, uint32_t userId, bool templageGraphs, uint32_t graphId = 0);
uint32_t SaveGraph(const NXCPMessage& request, uint32_t userId, uint32_t *assignedId);
uint32_t DeleteGraph(uint32_t graphId, uint32_t userId);

const TCHAR NXCORE_EXPORTABLE *CountryAlphaCode(const TCHAR *code);
const TCHAR NXCORE_EXPORTABLE *CountryName(const TCHAR *code);
const TCHAR NXCORE_EXPORTABLE *CurrencyAlphaCode(const TCHAR *numericCode);
int NXCORE_EXPORTABLE CurrencyExponent(const TCHAR *code);
const TCHAR NXCORE_EXPORTABLE *CurrencyName(const TCHAR *code);

void NXCORE_EXPORTABLE RegisterComponent(const TCHAR *id);
bool NXCORE_EXPORTABLE IsComponentRegistered(const TCHAR *id);
json_t NXCORE_EXPORTABLE *ComponentsToJson();

bool NXCORE_EXPORTABLE IsCommand(const TCHAR *cmdTemplate, const TCHAR *str, int minChars);

ObjectArray<InetAddressListElement> *LoadServerAddressList(int listType);

void LoadTopologyExcludedSubnets();
void ReloadTopologyExcludedSubnets();
bool NXCORE_EXPORTABLE IsAddressInTopologyExcludedSubnet(int32_t zoneUIN, const InetAddress& addr);

bool ExecuteSQLCommandFile(const TCHAR *filePath, DB_HANDLE hdb);

/**
 * Watchdog API
 */
void WatchdogInit();
void WatchdogShutdown();
uint32_t WatchdogAddThread(const TCHAR *name, time_t notifyInterval);
void WatchdogNotify(uint32_t id);
void WatchdogStartSleep(uint32_t id);
void WatchdogPrintStatus(CONSOLE_CTX console);
WatchdogState WatchdogGetState(const TCHAR *name);
void WatchdogGetThreads(StringList *out);

/**
 * Address range scan functions
 */
void ScanAddressRangeICMP(const InetAddress& from, const InetAddress& to, void (*callback)(const InetAddress&, int32_t, const Node*, uint32_t, const TCHAR*, ServerConsole*, void*), ServerConsole *console, void *context);

/**
 * Prepare MERGE statement if possible, otherwise INSERT or UPDATE depending on record existence
 * Identification column appended to provided column list
 */
DB_STATEMENT NXCORE_EXPORTABLE DBPrepareMerge(DB_HANDLE hdb, const TCHAR *table, const TCHAR *idColumn, uint32_t id, const TCHAR * const *columns);
DB_STATEMENT NXCORE_EXPORTABLE DBPrepareMerge(DB_HANDLE hdb, const TCHAR *table, const TCHAR *idColumn, const TCHAR *id, const TCHAR * const *columns);

/**
 * Managing file monitors
 */
void AddFileMonitor(Node *node, const shared_ptr<AgentConnection>& conn, ClientSession *session, const TCHAR *agentId, const uuid& clientId);
bool IsFileMonitorActive(uint32_t nodeId, const TCHAR *agentId);
bool RemoveFileMonitorsByAgentId(const TCHAR *agentId, session_id_t sessionId = -1);
bool RemoveFileMonitorByClientId(const uuid& clientId, session_id_t sessionId = -1);
void RemoveFileMonitorsBySessionId(session_id_t sessionId);
void RemoveFileMonitorsByNodeId(uint32_t nodeId);
unique_ptr<StructArray<std::pair<ClientSession*, uuid>>> FindFileMonitoringSessions(const TCHAR *agentId);

/**
 * License problem
 */
struct NXCORE_EXPORTABLE LicenseProblem
{
   uint32_t id;
   time_t timestamp;
   TCHAR component[MAX_OBJECT_NAME];
   TCHAR type[MAX_OBJECT_NAME];
   TCHAR *description;

   LicenseProblem(uint32_t id, const TCHAR *component, const TCHAR *type, const TCHAR *description)
   {
      this->id = id;
      this->timestamp = time(nullptr);
      _tcslcpy(this->component, component, MAX_OBJECT_NAME);
      _tcslcpy(this->type, type, MAX_OBJECT_NAME);
      this->description = MemCopyString(description);
   }

   ~LicenseProblem()
   {
      MemFree(description);
   }
};

uint32_t NXCORE_EXPORTABLE RegisterLicenseProblem(const TCHAR *component, const TCHAR *type, const TCHAR *description);
void NXCORE_EXPORTABLE UnregisterLicenseProblem(uint32_t id);
void NXCORE_EXPORTABLE UnregisterLicenseProblem(const TCHAR *component, const TCHAR *type);
void NXCORE_EXPORTABLE FillLicenseProblemsMessage(NXCPMessage *msg);
time_t NXCORE_EXPORTABLE GetLicenseProblemTimestamp(uint32_t id);

/**
 * Downtime information
 */
struct DowntimeInfo
{
   uint32_t objectId;
   uint32_t totalDowntime;  // number of seconds in downtime
   double uptimePct;  // uptime percentage
};

/**
 * Calculate downtime
 */
StructArray<DowntimeInfo> CalculateDowntime(uint32_t objectId, time_t periodStart, time_t periodEnd, const TCHAR *tag);


/**********************
 * Distance calculation
 **********************/

/**
 * Class stores object and distance to it from provided node
 */
struct ObjectsDistance
{
   shared_ptr<NetObj> object;
   int distance;

   ObjectsDistance(const shared_ptr<NetObj>& _object, int _distance) : object(_object)
   {
      distance = _distance;
   }
};

/**
 * Calculate nearest objects from current one
 * Object ref count will be automatically decreased on array delete
 */
ObjectArray<ObjectsDistance> *FindNearestObjects(uint32_t currObjectId, int maxDistance,
         bool (* filter)(NetObj *object, void *context), void *context, int (* calculateRealDistance)(GeoLocation &loc1, GeoLocation &loc2));

/**
 * Global variables
 */
extern NXCORE_EXPORTABLE TCHAR g_szConfigFile[];
extern NXCORE_EXPORTABLE TCHAR g_szLogFile[];
extern uint32_t g_logRotationMode;
extern uint64_t g_maxLogSize;
extern uint32_t g_logHistorySize;
extern TCHAR g_szDailyLogFileSuffix[64];
extern NXCORE_EXPORTABLE TCHAR g_szDumpDir[];
extern NXCORE_EXPORTABLE TCHAR g_szListenAddress[];
#ifndef _WIN32
extern NXCORE_EXPORTABLE TCHAR g_szPIDFile[];
#endif
extern NXCORE_EXPORTABLE TCHAR g_netxmsdDataDir[];
extern NXCORE_EXPORTABLE TCHAR g_netxmsdLibDir[];
extern NXCORE_EXPORTABLE uint32_t g_processAffinityMask;
extern NXCORE_EXPORTABLE uint64_t g_serverId;
extern RSA_KEY g_serverKey;
extern NXCORE_EXPORTABLE uint32_t g_icmpPingSize;
extern NXCORE_EXPORTABLE uint32_t g_icmpPingTimeout;
extern uint32_t g_auditFlags;
extern time_t g_serverStartTime;
extern uint32_t g_agentCommandTimeout;
extern uint32_t g_agentConnectionTimeout;
extern uint32_t g_agentConnectionRetries;
extern uint32_t g_agentRestartWaitTime;
extern uint32_t g_agentUploadBandwidthLimit;
extern uint32_t g_thresholdRepeatInterval;
extern uint32_t g_requiredPolls;
extern int64_t g_offlineDataRelevanceTime;
extern int32_t g_instanceRetentionTime;
extern SNMP_Version g_snmpMinVersion;
extern uint32_t g_snmpTrapStormCountThreshold;
extern uint32_t g_snmpTrapStormDurationThreshold;
extern uint32_t g_pollsBetweenPrimaryIpUpdate;
extern PrimaryIPUpdateMode g_primaryIpUpdateMode;
extern char g_snmpCodepage[16];

extern wchar_t g_szDbDriver[];
extern wchar_t g_szDbDrvParams[];
extern wchar_t g_szDbServer[];
extern wchar_t g_szDbLogin[];
extern wchar_t g_szDbPassword[];
extern wchar_t g_szDbName[];
extern wchar_t g_szDbSchema[];
extern DB_DRIVER g_dbDriver;
extern VolatileCounter64 g_idataWriteRequests;
extern uint64_t g_rawDataWriteRequests;
extern VolatileCounter64 g_otherWriteRequests;

struct DELAYED_SQL_REQUEST;
extern ObjectQueue<DELAYED_SQL_REQUEST> g_dbWriterQueue;

extern NXCORE_EXPORTABLE ThreadPool *g_mainThreadPool;
extern NXCORE_EXPORTABLE ThreadPool *g_clientThreadPool;
extern NXCORE_EXPORTABLE ThreadPool *g_mobileThreadPool;
extern NXCORE_EXPORTABLE ThreadPool *g_pollerThreadPool;

class BACnetClient;
extern NXCORE_EXPORTABLE BACnetClient g_bacnetClient;

extern wchar_t g_startupSqlScriptPath[];
extern wchar_t g_dbSessionSetupSqlScriptPath[];

#endif   /* MODULE_NXDBMGR_EXTENSION */

#endif   /* _nms_core_h_ */
