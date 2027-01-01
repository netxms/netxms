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
** File: nms_objects.h
**
**/

#ifndef _nms_objects_h_
#define _nms_objects_h_

#include <atomic>
#include <nms_agent.h>
#include <nms_topo.h>
#include <geolocation.h>
#include <math.h>
#include <gauge_helpers.h>
#include "auth-token.h"
#include <unordered_map>

/**
 * Forward declarations of classes
 */
class GenericClientSession;
class ClientSession;
class AgentConnectionEx;
struct BACnetDeviceInfo;
struct BACnetObjectInfo;
class Queue;
class DataCollectionTarget;
class Cluster;
class AccessPoint;
class ComponentTree;
class Pollable;
class DelegateObject;
class EventReference;
class NetworkMap;
class ImportContext;
struct ResourceDescriptor;
struct ObservationPointDescriptor;
struct TrafficBackendInfo;
struct TrafficConnectorInterface;

/**
 * Global variables used by inline methods
 */
extern uint32_t g_discoveryPollingInterval;
extern uint32_t g_statusPollingInterval;
extern uint32_t g_configurationPollingInterval;
extern uint32_t g_routingTableUpdateInterval;
extern uint32_t g_topologyPollingInterval;
extern uint32_t g_conditionPollingInterval;
extern uint32_t g_instancePollingInterval;
extern uint32_t g_icmpPollingInterval;
extern uint32_t g_autobindPollingInterval;
extern uint32_t g_mapUpdatePollingInterval;
extern uint32_t g_agentRestartWaitTime;
extern int16_t g_defaultAgentCacheMode;

/**
 * Utility functions used by inline methods
 */
bool NXCORE_EXPORTABLE ExecuteQueryOnObject(DB_HANDLE hdb, int32_t objectId, const wchar_t *query);
bool NXCORE_EXPORTABLE ExecuteQueryOnObject(DB_HANDLE hdb, uint32_t objectId, const wchar_t *query);
bool NXCORE_EXPORTABLE ExecuteQueryOnObject(DB_HANDLE hdb, uint64_t objectId, const wchar_t *query);
bool NXCORE_EXPORTABLE ExecuteQueryOnObject(DB_HANDLE hdb, const wchar_t *objectId, const wchar_t *query);
DB_RESULT NXCORE_EXPORTABLE ExecuteSelectOnObject(DB_HANDLE hdb, uint32_t objectId, const wchar_t *query);

/**
 * Constants
 */
#define MAX_INTERFACES        4096
#define MAX_ATTR_NAME_LEN     128
#define INVALID_INDEX         0xFFFFFFFF

/**
 * Serialization key for thread pool tasks that rebind a node or chassis to its physical container
 * or a chassis to its controller. Every such task snapshots the parent list, releases the lock,
 * and then unlinks and links; two of them overlapping on the same object can double-link it or
 * leave it under a container the object no longer names. One key for all of them also keeps a
 * controller rebind and a placement rebind from racing to close a cycle between a node and a chassis.
 */
#define PHYSICAL_BINDING_TASK_KEY   _T("PhysicalBindingUpdate")

/**
 * Last events
 */
#define MAX_LAST_EVENTS       8

#define LAST_EVENT_NODE_DOWN     0
#define LAST_EVENT_AGENT_DOWN    1
#define LAST_EVENT_NETWORK_LOSS  2  /* SYS_NETWORK_CONN_LOST event current node outage is attributed to */

/**
 * Special object ID meaning "context" or "current object"
 */
#define BUILTIN_OID_CONTEXT_OBJECT        ((uint32_t)0xFFFFFFFF)

/**
 * "All zones" pseudo-ID
 */
#define ALL_ZONES ((int32_t)-1)

class AgentTunnel;
class GenericAgentPolicy;

/**
 * Geo area
 */
class NXCORE_EXPORTABLE GeoArea
{
private:
   uint32_t m_id;
   wchar_t m_name[128];
   wchar_t *m_comments;
   ObjectArray<GeoLocation> m_border;

public:
   GeoArea(const NXCPMessage& msg);
   GeoArea(DB_RESULT hResult, int row);
   ~GeoArea();

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;

   bool containsLocation(const GeoLocation& location) const { return location.isWithinArea(m_border); }

   uint32_t getId() const { return m_id; }
   const wchar_t *getName() const { return m_name; }
   const wchar_t *getComments() const { return m_comments; }
   StringBuffer getBorderAsString() const;
};

/**
 * Web service call rrror message max field lenght
 */
#define WEBSVC_ERROR_TEXT_MAX_SIZE 256

/**
 * Web service custom request result data
 */
struct WebServiceCallResult
{
   bool success;
   bool headersAvailable;  // false if agent does not report response headers
   uint32_t agentErrorCode;
   uint32_t httpResponseCode;
   wchar_t errorMessage[WEBSVC_ERROR_TEXT_MAX_SIZE];
   char *document;         // Response body (UTF-8)
   wchar_t *redirectUrl;   // Target of unfollowed HTTP redirect, nullptr if response was not a redirect
   std::vector<std::pair<std::string, std::string>> headers;   // Response headers (UTF-8) in order received; same name can appear more than once

   WebServiceCallResult()
   {
      success = false;
      headersAvailable = false;
      agentErrorCode = ERR_SUCCESS;
      httpResponseCode = 0;
      errorMessage[0] = 0;
      document = nullptr;
      redirectUrl = nullptr;
   }

   WebServiceCallResult(const WebServiceCallResult& src) : headers(src.headers)
   {
      success = src.success;
      headersAvailable = src.headersAvailable;
      agentErrorCode = src.agentErrorCode;
      httpResponseCode = src.httpResponseCode;
      memcpy(errorMessage, src.errorMessage, sizeof(errorMessage));
      document = MemCopyStringA(src.document);
      redirectUrl = MemCopyStringW(src.redirectUrl);
   }

   WebServiceCallResult(WebServiceCallResult&& src) : headers(std::move(src.headers))
   {
      success = src.success;
      headersAvailable = src.headersAvailable;
      agentErrorCode = src.agentErrorCode;
      httpResponseCode = src.httpResponseCode;
      memcpy(errorMessage, src.errorMessage, sizeof(errorMessage));
      document = src.document;
      src.document = nullptr;
      redirectUrl = src.redirectUrl;
      src.redirectUrl = nullptr;
   }

   ~WebServiceCallResult()
   {
      MemFree(document);
      MemFree(redirectUrl);
   }

   WebServiceCallResult& operator=(const WebServiceCallResult& src)
   {
      success = src.success;
      headersAvailable = src.headersAvailable;
      agentErrorCode = src.agentErrorCode;
      httpResponseCode = src.httpResponseCode;
      memcpy(errorMessage, src.errorMessage, sizeof(errorMessage));
      MemFree(document);
      document = MemCopyStringA(src.document);
      MemFree(redirectUrl);
      redirectUrl = MemCopyStringW(src.redirectUrl);
      headers = src.headers;
      return *this;
   }

   WebServiceCallResult& operator=(WebServiceCallResult&& src)
   {
      success = src.success;
      headersAvailable = src.headersAvailable;
      agentErrorCode = src.agentErrorCode;
      httpResponseCode = src.httpResponseCode;
      memcpy(errorMessage, src.errorMessage, sizeof(errorMessage));
      MemFree(document);
      document = src.document;
      src.document = nullptr;
      MemFree(redirectUrl);
      redirectUrl = src.redirectUrl;
      src.redirectUrl = nullptr;
      headers = std::move(src.headers);
      return *this;
   }

   /**
    * Get value of first response header with given name (case-insensitive). Returns nullptr if there is no such header.
    */
   const char *getHeader(const char *name) const
   {
      for(const auto& h : headers)
         if (!stricmp(h.first.c_str(), name))
            return h.second.c_str();
      return nullptr;
   }
};

/**
 * Interface for receiving TCP proxy data from agent
 */
class NXCORE_EXPORTABLE TcpProxyCallback
{
public:
   virtual ~TcpProxyCallback() = default;

   virtual void onTcpProxyData(AgentConnectionEx *conn, uint32_t channelId, const void *data, size_t size, bool errorIndicator) = 0;
   virtual void onTcpProxyAgentDisconnect(AgentConnectionEx *conn) = 0;
};

/**
 * Extended agent connection
 */
class NXCORE_EXPORTABLE AgentConnectionEx : public AgentConnection
{
protected:
   uint32_t m_nodeId;
   uint32_t m_proxyNodeId;
   shared_ptr<AgentTunnel> m_tunnel;
   shared_ptr<AgentTunnel> m_proxyTunnel;
   TcpProxyCallback *m_tcpProxyCallback;
   Mutex m_tcpProxyCallbackLock;   // held while callback is invoked, so setTcpProxyCallback() waits for in-flight calls
   int64_t m_dbWriterQueueThreshold;
   Mutex m_trapAckLock;
   bool m_trapAckScheduled;

   void scheduleTrapAcknowledgement();
   void sendTrapAcknowledgement();

   virtual shared_ptr<AbstractCommChannel> createChannel() override;
   virtual void onTrap(NXCPMessage *msg) override;
   virtual void onSyslogMessage(const NXCPMessage& msg) override;
   virtual void onWindowsEvent(const NXCPMessage& msg) override;
   virtual void onDataPush(NXCPMessage *msg) override;
   virtual void onFileMonitoringData(NXCPMessage *msg) override;
   virtual void onSnmpTrap(NXCPMessage *pMsg) override;
   virtual void onDisconnect() override;
   virtual void onNotify(NXCPMessage *msg) override;
   virtual uint32_t processCollectedData(NXCPMessage *msg) override;
   virtual uint32_t processBulkCollectedData(NXCPMessage *request, NXCPMessage *response) override;
   virtual bool processCustomMessage(NXCPMessage *msg) override;
   virtual void processTcpProxyData(uint32_t channelId, const void *data, size_t size, bool errorIndicator) override;
   virtual void getSshKeys(NXCPMessage *msg, NXCPMessage *response) override;

public:
   AgentConnectionEx(uint32_t nodeId, const InetAddress& ipAddr, uint16_t port = AGENT_LISTEN_PORT, const TCHAR *secret = nullptr, bool allowCompression = true);
   AgentConnectionEx(uint32_t nodeId, const shared_ptr<AgentTunnel>& tunnel, const TCHAR *secret = nullptr, bool allowCompression = true);
   virtual ~AgentConnectionEx();

   shared_ptr<AgentConnectionEx> self() { return static_pointer_cast<AgentConnectionEx>(AgentConnection::self()); }
   shared_ptr<const AgentConnectionEx> self() const { return static_pointer_cast<const AgentConnectionEx>(AgentConnection::self()); }

   virtual void onBytesSent(size_t numBytes) override;
   virtual void onBytesReceived(size_t numBytes) override;

   uint32_t deployPolicy(NXCPMessage *msg);
   uint32_t uninstallPolicy(uuid guid, const TCHAR *type, bool newTypeFormatSupported);

   WebServiceCallResult webServiceCustomRequest(HttpRequestMethod requestMethod, const TCHAR *url, uint32_t requestTimeout, const TCHAR *login, const TCHAR *password,
         const WebServiceAuthType authType, const StringMap& headers, bool verifyCert, bool verifyHost, bool followLocation, uint32_t cacheRetentionTime, const TCHAR *data);

   void setTunnel(const shared_ptr<AgentTunnel>& tunnel) { m_tunnel = tunnel; }
   bool isOverTunnel() const { return m_tunnel != nullptr; }

   using AgentConnection::setProxy;
   void setProxy(const shared_ptr<AgentTunnel>& tunnel, const TCHAR *secret);

   void setProxyNodeId(uint32_t nodeId) { m_proxyNodeId = nodeId; }
   uint32_t getProxyNodeId() const { return m_proxyNodeId; }

   void setTcpProxyCallback(TcpProxyCallback *callback);
};

/**
 * Proxy selection method
 */
enum class ProxySelection
{
   PRIMARY = 0,   // Force primary proxy selection
   BACKUP = 1,    // Force backup proxy selection
   AVAILABLE = 2  // Select any available proxy
};

/**
 * Auto bind/apply decisions
 */
enum AutoBindDecision
{
   AutoBindDecision_Ignore = -1,
   AutoBindDecision_Unbind = 0,
   AutoBindDecision_Bind = 1
};

/**
 * ICMP statistic collection mode
 */
enum class IcmpStatCollectionMode
{
   DEFAULT = 0,
   ON = 1,
   OFF = 2
};

/**
 * Template update types
 */
#define APPLY_TEMPLATE        0
#define REMOVE_TEMPLATE       1

/**
 * Queued template update task
 */
struct TemplateUpdateTask
{
   shared_ptr<DataCollectionOwner> source;
   uint32_t targetId;
   int updateType;
   bool removeDCI;

   TemplateUpdateTask(const shared_ptr<DataCollectionOwner>& _source, uint32_t _targetId, int _updateType, bool _removeDCI) : source(_source)
   {
      targetId = _targetId;
      updateType = _updateType;
      removeDCI = _removeDCI;
   }
};

/**
 * Index head
 */
struct INDEX_HEAD;

/**
 * Generic index implementation
 */
class NXCORE_EXPORTABLE AbstractIndexBase
{
protected:
   std::atomic<INDEX_HEAD*> m_primary;   // all accesses are seq_cst; reader/writer handshake depends on it
   INDEX_HEAD *m_secondary;              // accessed only by writer under m_writerLock
   Mutex m_writerLock;
   bool m_owner;
   bool m_startupMode;
   bool m_dirty;
   void (*m_objectDestructor)(void*, AbstractIndexBase*);

   void destroyObject(void *object)
   {
      if (object != nullptr)
         m_objectDestructor(object, this);
   }

   INDEX_HEAD *acquireIndex() const;
   void swapAndWait();

   static ssize_t findElement(INDEX_HEAD *index, uint64_t key);

   void findAll(Array *resultSet, bool (*comparator)(void*, void*), void *data) const;
   void findAll(Array *resultSet, std::function<bool (void*)> comparator) const;

public:
   AbstractIndexBase(Ownership owner);
   AbstractIndexBase(const AbstractIndexBase& src) = delete;
   ~AbstractIndexBase();

   size_t size() const;
   bool put(uint64_t key, void *object);
   void remove(uint64_t key);
   void clear();
   void *get(uint64_t key) const;
   bool contains(uint64_t key) const { return get(key) != nullptr; }
   IntegerArray<uint64_t> keys() const;

   void *find(bool (*comparator)(void*, void*), void *data) const;
   void *find(std::function<bool (void*)> comparator) const;

   void forEach(EnumerationCallbackResult (*callback)(void*, void*), void *data) const;
   void forEach(std::function<EnumerationCallbackResult (void*)> callback) const;

   bool isOwner() const
   {
      return m_owner;
   }

   void setOwner(Ownership owner)
   {
      m_owner = (owner == Ownership::True);
   }

   void setStartupMode(bool startupMode);
};

/**
 * Index that keeps shared pointers
 */
template<typename T> class SharedPointerIndex : public AbstractIndexBase
{
private:
   SynchronizedObjectMemoryPool<shared_ptr<T>> m_pool;

   static void destructor(void *object, AbstractIndexBase *index)
   {
      static_cast<SharedPointerIndex<T>*>(index)->m_pool.destroy(static_cast<shared_ptr<T>*>(object));
   }

   static bool comparatorWrapper(shared_ptr<T> *element, std::pair<bool (*)(T*, void*), void*> *context)
   {
      return context->first(element->get(), context->second);
   }

   static EnumerationCallbackResult enumeratorWrapper(shared_ptr<T> *element, std::pair<EnumerationCallbackResult (*)(T*, void*), void*> *context)
   {
      return context->first(element->get(), context->second);
   }

   static EnumerationCallbackResult getAllCallback(shared_ptr<T> *element, SharedObjectArray<T> *resultSet)
   {
      resultSet->add(*element);
      return _CONTINUE;
   }

public:
   SharedPointerIndex() : AbstractIndexBase(Ownership::True)
   {
      this->m_objectDestructor = destructor;
   }
   SharedPointerIndex(const SharedPointerIndex& src) = delete;
   ~SharedPointerIndex()
   {
      clear(); // Delete all entries before memory pool is destroyed
   }

   bool put(uint64_t key, T *object)
   {
      return AbstractIndexBase::put(key, new(m_pool.allocate()) shared_ptr<T>(object));
   }

   bool put(uint64_t key, const shared_ptr<T>& object)
   {
      return AbstractIndexBase::put(key, new(m_pool.allocate()) shared_ptr<T>(object));
   }

   shared_ptr<T> get(uint64_t key) const
   {
      auto v = static_cast<shared_ptr<T>*>(AbstractIndexBase::get(key));
      return (v != nullptr) ? shared_ptr<T>(*v) : shared_ptr<T>();
   }

   unique_ptr<SharedObjectArray<T>> getAll() const
   {
      auto resultSet = make_unique<SharedObjectArray<T>>();
      AbstractIndexBase::forEach(reinterpret_cast<EnumerationCallbackResult (*)(void*, void*)>(getAllCallback), resultSet.get());
      return resultSet;
   }

   shared_ptr<T> find(bool (*comparator)(T *, void *), void *context) const
   {
      std::pair<bool (*)(T*, void*), void*> wrapperData(comparator, context);
      auto v = static_cast<shared_ptr<T>*>(AbstractIndexBase::find(reinterpret_cast<bool (*)(void*, void*)>(comparatorWrapper), &wrapperData));
      return (v != nullptr) ? shared_ptr<T>(*v) : shared_ptr<T>();
   }

   template<typename P> shared_ptr<T> find(bool (*comparator)(T *, P *), P *context) const
   {
      return find(reinterpret_cast<bool (*)(T *, void *)>(comparator), (void *)context);
   }

   shared_ptr<T> find(std::function<bool (T*)> comparator) const
   {
      auto v = static_cast<shared_ptr<T>*>(AbstractIndexBase::find([comparator](void *element) { return comparator(static_cast<shared_ptr<T>*>(element)->get()); }));
      return (v != nullptr) ? shared_ptr<T>(*v) : shared_ptr<T>();
   }

   unique_ptr<SharedObjectArray<T>> findAll(bool (*comparator)(T *, void *), void *context) const
   {
      std::pair<bool (*)(T*, void*), void*> wrapperData(comparator, context);
      ObjectArray<shared_ptr<T>> tempResultSet;
      AbstractIndexBase::findAll(&tempResultSet, reinterpret_cast<bool (*)(void*, void*)>(comparatorWrapper), &wrapperData);
      auto resultSet = make_unique<SharedObjectArray<T>>(tempResultSet.size());
      for(int i = 0; i < tempResultSet.size(); i++)
         resultSet->add(*tempResultSet.get(i));
      return resultSet;
   }

   template<typename P> unique_ptr<SharedObjectArray<T>> findAll(bool (*comparator)(T *, P *), P *context) const
   {
      return findAll(reinterpret_cast<bool (*)(T *, void *)>(comparator), (void *)context);
   }

   unique_ptr<SharedObjectArray<T>> findAll(std::function<bool (T*)> comparator) const
   {
      ObjectArray<shared_ptr<T>> tempResultSet;
      AbstractIndexBase::findAll(&tempResultSet, [comparator](void *element) { return comparator(static_cast<shared_ptr<T>*>(element)->get()); });
      auto resultSet = make_unique<SharedObjectArray<T>>(tempResultSet.size());
      for(int i = 0; i < tempResultSet.size(); i++)
         resultSet->add(*tempResultSet.get(i));
      return resultSet;
   }

   void forEach(EnumerationCallbackResult (*callback)(T *, void *), void *context) const
   {
      std::pair<EnumerationCallbackResult (*)(T*, void*), void*> wrapperData(callback, context);
      AbstractIndexBase::forEach(reinterpret_cast<EnumerationCallbackResult (*)(void*, void*)>(enumeratorWrapper), &wrapperData);
   }

   template<typename P> void forEach(EnumerationCallbackResult (*callback)(T *, P *), P *context) const
   {
      std::pair<EnumerationCallbackResult (*)(T*, void*), void*> wrapperData(reinterpret_cast<EnumerationCallbackResult (*)(T*, void*)>(callback), context);
      AbstractIndexBase::forEach(reinterpret_cast<EnumerationCallbackResult (*)(void*, void*)>(enumeratorWrapper), &wrapperData);
   }

   void forEach(std::function<EnumerationCallbackResult (T*)> callback) const
   {
      AbstractIndexBase::forEach([callback](void *element) -> EnumerationCallbackResult { return callback(static_cast<shared_ptr<T>*>(element)->get()); });
   }
};

/**
 * Abstract index template
 */
template<typename T> class AbstractIndex : public AbstractIndexBase
{
public:
   AbstractIndex(Ownership owner) : AbstractIndexBase(owner) { }
   AbstractIndex(const AbstractIndex& src) = delete;

   bool put(uint64_t key, T *object)
   {
      return AbstractIndexBase::put(key, object);
   }

   T *get(uint64_t key)
   {
      return static_cast<T*>(AbstractIndexBase::get(key));
   }

   T *find(bool (*comparator)(T *, void *), void *context)
   {
      return static_cast<T*>(AbstractIndexBase::find(reinterpret_cast<bool (*)(void*, void*)>(comparator), context));
   }

   template<typename P> T *find(bool (*comparator)(T *, P *), P *context)
   {
      return static_cast<T*>(AbstractIndexBase::find(reinterpret_cast<bool (*)(void*, void*)>(comparator), (void *)context));
   }

   T *find(std::function<bool (T*)> comparator)
   {
      return static_cast<T*>(AbstractIndexBase::find(
         [comparator] (void *e) -> bool
         {
            return comparator(static_cast<T*>(e));
         }));
   }

   ObjectArray<T> *findAll(bool (*comparator)(T *, void *), void *context)
   {
      ObjectArray<T> *resultSet = new ObjectArray<T>(64, 64, Ownership::False);
      AbstractIndexBase::findAll(resultSet, reinterpret_cast<bool (*)(void*, void*)>(comparator), context);
      return resultSet;
   }

   template<typename P> ObjectArray<T> *findAll(bool (*comparator)(T *, P *), P *context)
   {
      return findAll(reinterpret_cast<bool (*)(T *, void *)>(comparator), (void *)context);
   }

   ObjectArray<T> *findAll(std::function<bool (T*)> comparator)
   {
      ObjectArray<T> *resultSet = new ObjectArray<T>(64, 64, Ownership::False);
      AbstractIndexBase::findAll(resultSet,
         [comparator] (void *e) -> bool
         {
            return comparator(static_cast<T*>(e));
         });
      return resultSet;
   }

   void forEach(EnumerationCallbackResult (*callback)(T *, void *), void *context)
   {
      AbstractIndexBase::forEach(reinterpret_cast<EnumerationCallbackResult (*)(void*, void*)>(callback), context);
   }

   template<typename P> void forEach(EnumerationCallbackResult (*callback)(T *, P *), P *context)
   {
      AbstractIndexBase::forEach(reinterpret_cast<EnumerationCallbackResult (*)(void*, void*)>(callback), context);
   }

   void forEach(std::function<EnumerationCallbackResult (T*)> callback)
   {
      AbstractIndexBase::forEach(
         [callback] (void *e) -> EnumerationCallbackResult
         {
            return callback(static_cast<T*>(e));
         });
   }
};

/**
 * Abstract index template
 */
template<typename T> class AbstractIndexWithDestructor : public AbstractIndex<T>
{
private:
   static void destructor(void *object, AbstractIndexBase *index)
   {
      delete static_cast<T*>(object);
   }

public:
   AbstractIndexWithDestructor(Ownership owner) : AbstractIndex<T>(owner)
   {
      this->m_objectDestructor = destructor;
   }
   AbstractIndexWithDestructor(const AbstractIndexWithDestructor& src) = delete;
};

struct InetAddressIndexEntry;

/**
 * Object index by IP address
 */
class NXCORE_EXPORTABLE InetAddressIndex
{
private:
   InetAddressIndexEntry *m_root;
   RWLock m_lock;

public:
   InetAddressIndex();
   ~InetAddressIndex();

   bool put(const InetAddress& addr, const shared_ptr<NetObj>& object);
   bool put(const InetAddressList *addrList, const shared_ptr<NetObj>& object);
   bool put(const InetAddressList& addrList, const shared_ptr<NetObj>& object) { return put(&addrList, object); }
   void remove(const InetAddress& addr);
   shared_ptr<NetObj> get(const InetAddress& addr) const;
   shared_ptr<NetObj> find(bool (*comparator)(NetObj *, void *), void *context) const;

   int size() const;
   unique_ptr<SharedObjectArray<NetObj>> getObjects(bool (*filter)(NetObj *, void *) = nullptr, void *context = nullptr) const;

   void forEach(void (*callback)(const InetAddress&, NetObj *, void *), void *context) const;
};

struct HashIndexHead;

/**
 * Generic hash-based index
 */
class NXCORE_EXPORTABLE HashIndexBase
{
private:
   std::atomic<HashIndexHead*> m_primary;   // all accesses are seq_cst; reader/writer handshake depends on it
   HashIndexHead *m_secondary;              // accessed only by writer under m_writerLock
   Mutex m_writerLock;
   size_t m_keyLength;

   HashIndexHead *acquireIndex() const;
   void swapAndWait();

public:
   HashIndexBase(size_t keyLength);
   ~HashIndexBase();

   bool put(const void *key, const shared_ptr<NetObj>& object);
   void remove(const void *key);

   int size() const;
   shared_ptr<NetObj> get(const void *key) const;
   shared_ptr<NetObj> find(bool (*comparator)(NetObj *, void *), void *context) const;
   void forEach(void (*callback)(const void *, NetObj *, void *), void *context) const;
};

/**
 * Hash index template
 */
template<typename K> class HashIndex : public HashIndexBase
{
public:
   HashIndex() : HashIndexBase(sizeof(K)) { }

   bool put(const K *key, const shared_ptr<NetObj>& object) { return HashIndexBase::put(key, object); }
   bool put(const K& key, const shared_ptr<NetObj>& object) { return HashIndexBase::put(&key, object); }
   void remove(const K *key) { HashIndexBase::remove(key); }
   void remove(const K& key) { HashIndexBase::remove(&key); }

   shared_ptr<NetObj> get(const K *key) const { return HashIndexBase::get(key); }
   shared_ptr<NetObj> get(const K& key) const { return HashIndexBase::get(&key); }
   void forEach(void (*callback)(const K *, NetObj *, void *), void *context) const { HashIndexBase::forEach(reinterpret_cast<void (*)(const void *, NetObj *, void *)>(callback), context); }
};

/**
 * Change code
 */
enum ChangeCode
{
   CHANGE_NONE = 0,
   CHANGE_ADDED = 1,
   CHANGE_UPDATED = 2,
   CHANGE_REMOVED = 3
};

/**
 * Software package information
 */
class SoftwarePackage
{
private:
   wchar_t *m_name;
   wchar_t *m_version;
   wchar_t *m_vendor;
   time_t m_date;
   wchar_t *m_url;
   wchar_t *m_description;
   wchar_t *m_uninstallKey;
   wchar_t *m_user;
   ChangeCode m_changeCode;

   SoftwarePackage();

public:
   SoftwarePackage(DB_RESULT result, int row);
   SoftwarePackage(const SoftwarePackage& src);
   ~SoftwarePackage();

   SoftwarePackage& operator=(const SoftwarePackage& src);

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   bool saveToDatabase(DB_STATEMENT hStmt) const;

   const wchar_t *getName() const { return m_name; }
   const wchar_t *getVersion() const { return m_version; }
   const wchar_t *getVendor() const { return m_vendor; }
   time_t getDate() const { return m_date; }
   const wchar_t *getUrl() const { return m_url; }
   const wchar_t *getDescription() const { return m_description; }
   const wchar_t *getUninstallKey() const { return m_uninstallKey; }
   const wchar_t *getUser() const { return m_user; }
   ChangeCode getChangeCode() const { return m_changeCode; }

   json_t *toJson() const;

   void setChangeCode(ChangeCode c) { m_changeCode = c; }

   static SoftwarePackage *createFromTableRow(const Table& table, int row);
};

/**
 * Hardware component categories
 */
enum HardwareComponentCategory
{
   HWC_OTHER = 0,
   HWC_BASEBOARD = 1,
   HWC_PROCESSOR = 2,
   HWC_MEMORY = 3,
   HWC_STORAGE = 4,
   HWC_BATTERY = 5,
   HWC_NETWORK_ADAPTER = 6
};

/**
 * Hardware component information
 */
class HardwareComponent
{
private:
   HardwareComponentCategory m_category;
   ChangeCode m_changeCode;
   uint32_t m_index;
   uint64_t m_capacity;
   wchar_t *m_type;
   wchar_t *m_vendor;
   wchar_t *m_model;
   wchar_t *m_partNumber;
   wchar_t *m_serialNumber;
   wchar_t *m_location;
   wchar_t *m_description;

public:
   HardwareComponent(HardwareComponentCategory category, uint32_t index, const wchar_t *type,
            const wchar_t *vendor, const wchar_t *model, const wchar_t *partNumber, const wchar_t *serialNumber);
   HardwareComponent(DB_RESULT result, int row);
   HardwareComponent(HardwareComponentCategory category, const Table& table, int row);
   HardwareComponent(const HardwareComponent& src);
   ~HardwareComponent();

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   bool saveToDatabase(DB_STATEMENT hStmt) const;

   ChangeCode getChangeCode() const { return m_changeCode; }
   HardwareComponentCategory getCategory() const { return m_category; }
   const wchar_t *getCategoryName() const;
   uint32_t getIndex() const { return m_index; }
   uint64_t getCapacity() const { return m_capacity; }
   const wchar_t *getType() const { return CHECK_NULL_EX(m_type); }
   const wchar_t *getVendor() const { return CHECK_NULL_EX(m_vendor); }
   const wchar_t *getModel() const { return CHECK_NULL_EX(m_model); }
   const wchar_t *getLocation() const { return CHECK_NULL_EX(m_location); }
   const wchar_t *getPartNumber() const { return CHECK_NULL_EX(m_partNumber); }
   const wchar_t *getSerialNumber() const { return CHECK_NULL_EX(m_serialNumber); }
   const wchar_t *getDescription() const { return CHECK_NULL_EX(m_description); }

   json_t *toJson() const;

   void setIndex(int index) { m_index = index; }
   void setChangeCode(ChangeCode code) { m_changeCode = code; }
};

/**
 * New node origin
 */
enum NodeOrigin
{
   NODE_ORIGIN_MANUAL = 0,
   NODE_ORIGIN_NETWORK_DISCOVERY = 1,
   NODE_ORIGIN_TUNNEL_AUTOBIND = 2
};

/**
 * Data for new node creation
 */
struct NXCORE_EXPORTABLE NewNodeData
{
   InetAddress ipAddr;
   MacAddress macAddr;
   uint32_t creationFlags;
   uint16_t agentPort;
   uint16_t snmpPort;
   uint16_t eipPort;
   InetAddress eipAddress;
   uint16_t modbusTcpPort;
   uint16_t modbusUnitId;
   uint16_t bacnetPort;
   TCHAR name[MAX_OBJECT_NAME];
   uint32_t agentProxyId;
   uint32_t snmpProxyId;
   uint32_t eipProxyId;
   uint32_t mqttProxyId;
   uint32_t modbusProxyId;
   uint32_t bacnetProxyId;
   uint32_t icmpProxyId;
   uint32_t sshProxyId;
   uint32_t vncProxyId;
   uint32_t webServiceProxyId;
   TCHAR sshLogin[MAX_USER_NAME];
   TCHAR sshPassword[MAX_PASSWORD];
   uint16_t sshPort;
   uint32_t sshKeyId;
   TCHAR vncPassword[MAX_PASSWORD];
   uint16_t vncPort;
   shared_ptr<Cluster> cluster;
   int32_t zoneUIN;
   bool doConfPoll;
   NodeOrigin origin;
   TCHAR agentSecret[MAX_SECRET_LENGTH];
   SNMP_SecurityContext *snmpSecurity;
   SNMP_Version snmpVersion;
   uuid agentId;

   NewNodeData(const InetAddress& ipAddress);
   NewNodeData(const InetAddress& ipAddress, const MacAddress& macAddress);
   NewNodeData(const NXCPMessage& msg, const InetAddress& ipAddress);
   NewNodeData(json_t *json, const InetAddress& ipAddress);
   ~NewNodeData();
};

/**
 * Summary table flags
 */
#define SUMMARY_TABLE_MULTI_INSTANCE      0x0001
#define SUMMARY_TABLE_TABLE_DCI_SOURCE    0x0002

/**
 * Summary table column flags
 */
#define COLUMN_DEFINITION_REGEXP_MATCH    0x0001
#define COLUMN_DEFINITION_MULTIVALUED     0x0002
#define COLUMN_DEFINITION_BY_DESCRIPTION  0x0004

/**
 * Flags for NetObj::toJson
 */
#define OBJECT_JSON_SENSITIVE_DATA           0x0001   /* include sensitive data (credentials, secrets) */
#define OBJECT_JSON_SERVER_SIDE_ATTRIBUTES   0x0002   /* include server-side custom attributes (prefixed with $) */
#define OBJECT_JSON_RUNTIME_DATA             0x0004   /* include values that change during normal operation (poll state, counters, operational state) */

/**
 * Object modification flags
 */
#define MODIFY_RUNTIME              0x00000000
#define MODIFY_OTHER                0x00000001
#define MODIFY_CUSTOM_ATTRIBUTES    0x00000002
#define MODIFY_DATA_COLLECTION      0x00000004
#define MODIFY_RELATIONS            0x00000008
#define MODIFY_COMMON_PROPERTIES    0x00000010
#define MODIFY_ACCESS_LIST          0x00000020
#define MODIFY_NODE_PROPERTIES      0x00000040
#define MODIFY_INTERFACE_PROPERTIES 0x00000080
#define MODIFY_CLUSTER_RESOURCES    0x00000100
#define MODIFY_LINK_LAYER_NEIGHBORS 0x00000100   /* nodes only, shares bit with MODIFY_CLUSTER_RESOURCES */
#define MODIFY_MAP_CONTENT          0x00000200
#define MODIFY_SENSOR_PROPERTIES    0x00000400
#define MODIFY_MODULE_DATA          0x00000800
#define MODIFY_POLICY               0x00001000
#define MODIFY_SOFTWARE_INVENTORY   0x00002000
#define MODIFY_HARDWARE_INVENTORY   0x00004000
#define MODIFY_COMPONENTS           0x00008000
#define MODIFY_ICMP_POLL_SETTINGS   0x00010000
#define MODIFY_DC_TARGET            0x00020000
#define MODIFY_BIZSVC_PROPERTIES    0x00040000
#define MODIFY_BIZSVC_CHECKS        0x00080000
#define MODIFY_POLL_TIMES           0x00100000
#define MODIFY_DASHBOARD_LIST       0x00200000
#define MODIFY_OSPF_AREAS           0x00400000
#define MODIFY_OSPF_NEIGHBORS       0x00800000
#define MODIFY_ASSET_PROPERTIES     0x01000080
#define MODIFY_RESPONSIBLE_USERS    0x02000000
#define MODIFY_OBJECT_URLS          0x04000000
#define MODIFY_RADIO_INTERFACES     0x08000000
#define MODIFY_AP_PROPERTIES        0x10000000
#define MODIFY_FIRMWARE             0x20000000
#define MODIFY_PORT_STOP_LIST       0x40000000
#define MODIFY_CLOUD_DOMAIN_PROPERTIES 0x80000000
#define MODIFY_RESOURCE_PROPERTIES  0x80000000
#define MODIFY_TRAFFIC_OBSERVER_PROPERTIES 0x80000000
#define MODIFY_OBSERVATION_POINT_PROPERTIES 0x80000000
#define MODIFY_SNMP_AGENT_LIST      0x80000000
#define MODIFY_ALL                  0xFFFFFFFF

/**
 * Column definition for DCI summary table
 */
class NXCORE_EXPORTABLE SummaryTableColumn
{
public:
   TCHAR m_name[MAX_DB_STRING];
   TCHAR m_dciName[MAX_PARAM_NAME];
   uint32_t m_flags;
   TCHAR m_separator[16];

   SummaryTableColumn(const NXCPMessage& msg, uint32_t baseId);
   SummaryTableColumn(json_t *json);
   SummaryTableColumn(TCHAR *configStr);

   json_t *createExportRecord() const;
};

/**
 * DCI summary table class
 */
class NXCORE_EXPORTABLE SummaryTable
{
private:
   uint32_t m_id;
   uuid m_guid;
   TCHAR m_title[MAX_DB_STRING];
   uint32_t m_flags;
   ObjectArray<SummaryTableColumn> m_columns;
   TCHAR *m_filterSource;
   NXSL_VM *m_filter;
   AggregationFunction m_aggregationFunction;
   time_t m_periodStart;
   time_t m_periodEnd;
   TCHAR m_menuPath[MAX_DB_STRING];
   TCHAR m_tableDciName[MAX_PARAM_NAME];

   SummaryTable(uint32_t id, DB_RESULT hResult);

public:
   static SummaryTable *loadFromDB(uint32_t id, uint32_t *rcc);

   SummaryTable(const NXCPMessage& msg);
   SummaryTable(json_t *json);
   ~SummaryTable();

   bool filter(const shared_ptr<DataCollectionTarget>& node);
   Table *createEmptyResultTable() const;

   uint32_t getId() const { return m_id; }
   const uuid& getGuid() const { return m_guid; }
   const TCHAR *getTitle() const { return m_title; }
   uint32_t getFlags() const { return m_flags; }
   const TCHAR *getMenuPath() const { return m_menuPath; }
   const TCHAR *getFilterSource() const { return m_filterSource; }
   int getNumColumns() const { return m_columns.size(); }
   SummaryTableColumn *getColumn(int index) const { return m_columns.get(index); }
   AggregationFunction getAggregationFunction() const { return m_aggregationFunction; }
   const TCHAR *getTableDciName() const { return m_tableDciName; }
   time_t getPeriodStart() const { return m_periodStart; }
   time_t getPeriodEnd() const { return m_periodEnd; }
   bool isMultiInstance() const { return is_bit_set(m_flags, SUMMARY_TABLE_MULTI_INSTANCE); }
   bool isTableDciSource() const { return is_bit_set(m_flags, SUMMARY_TABLE_TABLE_DCI_SOURCE); }

   void createExportRecord(json_t *array) const;
   void getScriptDependencies(StringSet *dependencies) const;
};

/**
 * Object-associated URL
 */
class NXCORE_EXPORTABLE ObjectUrl
{
private:
   uint32_t m_id;
   char *m_url;
   char *m_description;

public:
   ObjectUrl(const NXCPMessage& msg, uint32_t baseId);
   ObjectUrl(DB_RESULT hResult, int row);
   ObjectUrl(uint32_t id, const char *url, const char *description);
   ~ObjectUrl();

   void fillMessage(NXCPMessage *msg, uint32_t baseId);

   uint32_t getId() const { return m_id; }
   const char *getUrl() const { return m_url; }
   const char *getDescription() const { return m_description; }

   json_t *toJson() const;
};

/**
 * Object category
 */
class ObjectCategory
{
private:
   uint32_t m_id;
   TCHAR m_name[MAX_OBJECT_NAME];
   uuid m_mapImage;
   uuid m_icon;

public:
   ObjectCategory(const NXCPMessage& msg);
   ObjectCategory(DB_RESULT hResult, int row);

   uint32_t getId() const { return m_id; }
   const TCHAR *getName() const { return m_name; }
   const uuid& getMapImage() const { return m_mapImage; }
   const uuid& getIcon() const { return m_icon; }

   void fillMessage(NXCPMessage *msg, uint32_t baseId);
   json_t *toJson() const;
};

/**
 * Poll state information
 */
class NXCORE_EXPORTABLE PollState
{
private:
   VolatileCounter m_pollerCount;
   time_t m_lastCompleted;
   GaugeData<int64_t> m_timer;
   Mutex m_lock;
   bool m_saveNeeded;
   const TCHAR *m_name;

public:
   PollState(const TCHAR *name, bool saveNeeded = false) : m_timer(1, 1000), m_lock(MutexType::FAST)
   {
      m_name = name;
      m_pollerCount = 0;
      m_lastCompleted = TIMESTAMP_NEVER;
      m_saveNeeded = saveNeeded;
   }

   /**
    * Check if poll is pending
    */
   bool isPending()
   {
      bool pending = (InterlockedIncrement(&m_pollerCount) > 1);
      InterlockedDecrement(&m_pollerCount);
      return pending;
   }

   /**
    * Schedule execution if there are no active/queued pollers
    */
   bool schedule()
   {
      if (InterlockedIncrement(&m_pollerCount) > 1)
      {
         InterlockedDecrement(&m_pollerCount);
         return false;
      }
      return true;
   }

   /**
    * Notify about manual poller start
    */
   void manualStart()
   {
      InterlockedIncrement(&m_pollerCount);
   }

   /**
    * Notify about poller completion
    */
   void complete(int64_t elapsed)
   {
      m_lock.lock();
      m_lastCompleted = time(nullptr);
      m_timer.update(elapsed);
      InterlockedDecrement(&m_pollerCount);
      m_lock.unlock();
   }

   /**
    * Reset poll counter (used during shutdown to clear orphaned poll states)
    */
   void resetPendingCounter()
   {
      m_pollerCount = 0;
   }

   /**
    * Set last completed time (intended only for reading from database)
    */
   void setLastCompleted(time_t lastCompleted)
   {
      m_lastCompleted = lastCompleted;
   }

   /**
    * Check if save is needed after this poll completion
    */
   bool isSaveNeeded() const
   {
      return m_saveNeeded;
   }

   /**
    * Reset poll timer
    */
   void resetTimer()
   {
      m_lock.lock();
      m_timer.reset();
      m_lock.unlock();
   }

   /**
    * Get timestamp of last completed poll
    */
   time_t getLastCompleted() const
   {
      m_lock.lock();
      time_t t = m_lastCompleted;
      m_lock.unlock();
      return t;
   }

   /**
    * Get timer average value
    */
   int64_t getTimerAverage() const
   {
      m_lock.lock();
      int64_t v = static_cast<int64_t>(m_timer.getAverage());
      m_lock.unlock();
      return v;
   }

   /**
    * Get timer minimum value
    */
   int64_t getTimerMin() const
   {
      m_lock.lock();
      int64_t v = m_timer.getMin();
      m_lock.unlock();
      return v;
   }

   /**
    * Get timer maximum value
    */
   int64_t getTimerMax() const
   {
      m_lock.lock();
      int64_t v = m_timer.getMax();
      m_lock.unlock();
      return v;
   }

   /**
    * Get last timer value
    */
   int64_t getTimerLast() const
   {
      m_lock.lock();
      int64_t v = m_timer.getCurrent();
      m_lock.unlock();
      return v;
   }

   /**
    * Fill NXCP message
    */
   void fillMessage(NXCPMessage *msg, uint32_t baseId);

   /**
    * Create JSON representation. Mirrors the fields emitted by fillMessage,
    * with additional timer min/max/average exposed by the timer accessors.
    */
   json_t *toJson();
};

/**
 * Class to make advanced search
 */
class SearchQuery
{
   StringSet *m_excludedTexts;
   StringSet *m_includedTexts;
   StringObjectMap<StringSet> *m_excludedAttributes;
   StringObjectMap<StringSet> *m_includedAttributes;

public:
   SearchQuery(const String &searchString);
   ~SearchQuery();
   bool match(const SearchAttributeProvider &provider) const;
};

/**
 * Access list element structure
 */
struct ACL_ELEMENT
{
   uint32_t userId;
   uint64_t accessRights;
};

/**
 * Access list class
 */
class NXCORE_EXPORTABLE AccessList
{
private:
   Mutex m_mutex;
   StructArray<ACL_ELEMENT> m_elements;  // Assigned to object
   mutable StructArray<ACL_ELEMENT> m_cache;  // Entries share a generation and are cleared on every local revision
   mutable uint64_t m_cacheGeneration = 0;
   uint64_t m_revision = 0;

   void clearCacheLocked()
   {
      m_revision++;
      m_cache.clear();
   }

public:
   struct CacheVersion
   {
      uint64_t generation;
      uint64_t revision;
   };

   AccessList() : m_mutex(MutexType::FAST) {}

   void updateFromMessage(const NXCPMessage& msg);
   void updateFromJson(json_t *json);
   bool addElement(uint32_t userId, uint64_t accessRights);
   bool deleteElement(uint32_t userId);

   void deleteAll()
   {
      m_mutex.lock();
      m_elements.clear();
      clearCacheLocked();
      m_mutex.unlock();
   }

   void clearCache()
   {
      m_mutex.lock();
      clearCacheLocked();
      m_mutex.unlock();
   }

   bool getUserRights(uint32_t userId, uint64_t *accessRights, CacheVersion *version) const;
   bool getCachedUserRights(uint32_t userId, const CacheVersion& version, uint64_t *accessRights) const;
   void cacheUserRights(uint32_t userId, uint64_t rights, const CacheVersion& version) const;

   void enumerateElements(void(*handler)(uint32_t, uint64_t, void*), void *context) const;
   template<typename C> void enumerateElements(void(*handler)(uint32_t, uint64_t, C*), C *context) const
   {
      enumerateElements(reinterpret_cast<void(*)(uint32_t, uint64_t, void*)>(handler), context);
   }

   void fillMessage(NXCPMessage *msg) const;

   json_t *toJson() const;
};

/**
 * Maximum length of responsible user tag
 */
#define MAX_RESPONSIBLE_USER_TAG_LEN   32

/**
 * Responsible user information. Field sourceObjectId is meaningful only in lists
 * returned by NetObj::getAllResponsibleUsers(), where it identifies the object that
 * contributed the entry (the object itself or one of its ancestors).
 */
struct ResponsibleUser
{
   uint32_t userId;
   TCHAR tag[MAX_RESPONSIBLE_USER_TAG_LEN];
   uint32_t sourceObjectId;
};

/**
 * Port stop list entry
 */
struct PortStopEntry
{
   uint16_t port;
   char protocol;   // 'T' = TCP, 'U' = UDP, 'B' = Both
};

class ObjectIndex;

/**
 * Prepared statement indexes for loadFromDatabase
 */
enum LoadStatementIndex
{
   LSI_COMMON_PROPERTIES = 0,
   LSI_CUSTOM_ATTRIBUTES,
   LSI_ACL,
   LSI_OBJECT_URLS,
   LSI_DASHBOARD_ASSOCIATIONS,
   LSI_RESPONSIBLE_USERS,
   LSI_SUBNET_MAPPING,
   LSI_NODE_COMPONENTS,
   LSI_SOFTWARE_INVENTORY,
   LSI_HARDWARE_INVENTORY,
   LSI_DC_ITEMS,
   LSI_DC_TABLES,
   LSI_DCI_THRESHOLDS,
   LSI_DCI_RAW_VALUE,
   LSI_DCI_ACL,
   LSI_DCI_SCHEDULES,
   LSI_DCI_TABLE_COLUMNS,
   LSI_DC_TARGET,
   LSI_NODE,
   LSI_INTERFACE,
   LSI_IF_VLANS,
   LSI_IF_ADDRESSES,
   LSI_ACCESS_POINT,
   LSI_PORT_STOP_LIST,
   LSI_NODE_SNMP_AGENTS,
   LSI_FIRMWARE,
   LSI_MAX_VALUE
};

/**
 * Prepare statement for object load and and cache it for reuse
 */
static inline DB_STATEMENT PrepareObjectLoadStatement(DB_HANDLE hdb, DB_STATEMENT *cache, int index, const TCHAR *statement)
{
   if (cache[index] == nullptr)
      cache[index] = DBPrepare(hdb, statement, true);
   return cache[index];
}

/**
 * Expand text with macros
 */
StringBuffer NXCORE_EXPORTABLE ExpandText(const wchar_t *textTemplate, const shared_ptr<NetObj>& object, const Alarm *alarm,
   const Event *event, shared_ptr<DCObjectInfo> dci, const TCHAR *userName,
   const TCHAR *objectName, const TCHAR *instance, const StringMap *inputFields, const StringList *args);

/**
 * Poll output message level
 */
enum class PollOutputLevel
{
   NORMAL = 0,
   INFO = 1,
   WARNING = 2,
   FAILURE = 3
};

/**
 * Receiver of poll output messages. Installed on the polled object for the duration of a poll (under poller lock).
 * Each message is a single line without line terminator.
 */
class NXCORE_EXPORTABLE PollOutputWriter
{
public:
   virtual ~PollOutputWriter() = default;

   virtual void write(PollOutputLevel level, const wchar_t *text) = 0;
};

/**
 * Thread-safe append-only capture buffer for poll output. Messages are stored one per line;
 * warning and error messages are prefixed with level name.
 */
class NXCORE_EXPORTABLE PollOutputBuffer : public PollOutputWriter
{
private:
   mutable Mutex m_lock;
   StringBuffer m_data;

public:
   virtual void write(PollOutputLevel level, const wchar_t *text) override;

   StringBuffer snapshot() const
   {
      LockGuard g(m_lock);
      return StringBuffer(m_data);
   }
};

/**
 * Base class for network objects
 */
class NXCORE_EXPORTABLE NetObj : public NObject
{
   friend class AutoBindTarget;
   friend class ContainerBase;
   friend class DelegateObject;
   friend class Pollable;
   friend class VersionableObject;

private:
   typedef NObject super;
   time_t m_creationTime; //Object creation time

   void getFullChildListInternal(ObjectIndex *list, bool eventSourceOnly) const;

   bool saveTrustedObjects(DB_HANDLE hdb);
   bool saveACLToDB(DB_HANDLE hdb);
   bool saveModuleData(DB_HANDLE hdb);

protected:
   time_t m_timestamp;           // Last change time stamp
   SharedString m_alias;         // Object's alias
   SharedString m_comments;      // User comments
   SharedString m_commentsSource; // User comments with macros
   SharedString m_nameOnMap;     // Object's name on network map
   int m_status;
   int m_savedStatus;            // Object status in database
   int m_statusCalcAlg;          // Status calculation algorithm
   int m_statusPropAlg;          // Status propagation algorithm
   int m_fixedStatus;            // Status if propagation is "Fixed"
   int m_statusShift;            // Shift value for "shifted" status propagation
   int m_statusTranslation[4];
   int m_statusSingleThreshold;
   int m_statusThresholds[4];
   uint32_t m_flags;
   uint32_t m_runtimeFlags;
   uint32_t m_state;
   uint32_t m_savedState; // Object state in database
   uint32_t m_stateBeforeMaintenance;
   uint64_t m_maintenanceEventId;
   time_t m_maintenanceStartTime;
   uint32_t m_maintenanceInitiator;
   bool m_maintenanceScheduled;  // Object has pending scheduled maintenance task (calculated at runtime, not persisted)
   VolatileCounter m_modified;   // Modification flags (MODIFY_xxx) not yet saved to database
   uint32_t m_saveFlags;         // Modification flags being processed by current save operation
   VolatileCounter m_notificationHold;  // Client notifications on changes of this object are held while non-zero (object move in progress)
   bool m_isDeleted;
   bool m_isDeleteInitiated;
   bool m_isUnpublished;
   bool m_isHidden;
   uuid m_mapImage;
   uint32_t m_drilldownObjectId;    // Object that should be opened on drill-down request
   uint32_t m_categoryId;
   Mutex m_mutexProperties;         // Object data access mutex
   GeoLocation m_geoLocation;
   PostalAddress m_postalAddress;
   PollOutputWriter *m_pollOutputWriter;  // Receiver of poll output messages, set under poller lock for the duration of a poll
   IntegerArray<uint32_t> m_dashboards; // Dashboards and network maps associated with this object
   ObjectArray<ObjectUrl> m_urls;       // URLs associated with this object
   uint32_t m_primaryZoneProxyId;       // ID of assigned primary zone proxy node
   uint32_t m_backupZoneProxyId;        // ID of assigned backup zone proxy node
   uint32_t m_assetId;  // ID of linked asset object
   SharedString m_aiHint;  // Hint for AI anomaly profile generation

   AccessList m_accessList;
   bool m_inheritAccessRights;
   std::atomic<uint64_t> m_accessChangeSequence;

   IntegerArray<uint32_t> *m_trustedObjects;

   StringObjectMap<ModuleData> *m_moduleData;
   Mutex m_moduleDataLock;

   StructArray<ResponsibleUser> *m_responsibleUsers;
   Mutex m_mutexResponsibleUsers;


   StructArray<PortStopEntry> *m_portStopList;
   mutable Mutex m_mutexPortStopList;

   Pollable* m_asPollable; // Only changed in Pollable class constructor
   DelegateObject* m_asDelegate; // Only changed in DelegateObject class constructor

   const SharedObjectArray<NetObj>& getChildList() const { return reinterpret_cast<const SharedObjectArray<NetObj>&>(super::getChildList()); }
   const SharedObjectArray<NetObj>& getParentList() const { return reinterpret_cast<const SharedObjectArray<NetObj>&>(super::getParentList()); }

   void lockProperties() const { m_mutexProperties.lock(); }
   void unlockProperties() const { m_mutexProperties.unlock(); }
   void lockResponsibleUsersList() const { m_mutexResponsibleUsers.lock(); }
   void unlockResponsibleUsersList() const { m_mutexResponsibleUsers.unlock(); }
   void lockPortStopList() const { m_mutexPortStopList.lock(); }
   void unlockPortStopList() const { m_mutexPortStopList.unlock(); }

   void setModified(uint32_t flags, bool notify = true);                  // Used to mark object as modified

   bool loadACLFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
   bool loadCommonProperties(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, bool ignoreEmptyResults = false);
   bool loadTrustedObjects(DB_HANDLE hdb);
   bool loadPortStopListFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
   bool executeQueryOnObject(DB_HANDLE hdb, const TCHAR *query)
   {
      return ExecuteQueryOnObject(hdb, m_id, query);
   }
   DB_RESULT executeSelectOnObject(DB_HANDLE hdb, const TCHAR *query) const
   {
      return ExecuteSelectOnObject(hdb, m_id, query);
   }

   virtual void prepareForDeletion();
   virtual uint32_t getDeleteEventCode() const;
   virtual void onObjectDelete(const NetObj& object);
   virtual void onParentRemove(const NetObj& parent);

   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr);

   virtual void fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId);
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId);
   virtual void fillMessageUnlockedEssential(NXCPMessage *msg, uint32_t userId);
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId);
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session);
   virtual uint32_t modifyFromMessageInternalStage2(const NXCPMessage& msg, ClientSession *session);
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session);
   virtual uint32_t modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session);

   bool readTimeZoneAttribute(wchar_t *name, size_t nameSize, char *rule, size_t ruleSize, uint32_t *sourceObjectId) const;
   virtual void updateFlags(uint32_t flags, uint32_t mask);

   void setResponsibleUsers(StructArray<ResponsibleUser> *responsibleUsers, GenericClientSession *session);
   void setPortStopListFromMessage(const NXCPMessage& msg);

   bool isGeoLocationHistoryTableExists(DB_HANDLE hdb) const;
   bool createGeoLocationHistoryTable(DB_HANDLE hdb);

   void getAllResponsibleUsersInternal(StructArray<ResponsibleUser> *list, const TCHAR *tag) const;

   void collectAccessSubtree(SharedObjectArray<NetObj> *list, HashSet<uint32_t> *processed);

public:
   NetObj();
   NetObj(const NetObj& src) = delete;
   virtual ~NetObj();

   shared_ptr<NetObj> self() { return static_pointer_cast<NetObj>(NObject::self()); }
   shared_ptr<const NetObj> self() const { return static_pointer_cast<const NetObj>(NObject::self()); }

   virtual int getObjectClass() const { return OBJECT_GENERIC; }
   virtual const WCHAR *getObjectClassNameW() const;
   virtual const char *getObjectClassNameA() const;
   const wchar_t *getObjectClassName() const { return getObjectClassNameW(); }

   virtual int32_t getZoneUIN() const { return 0; }

   virtual InetAddress getPrimaryIpAddress() const { return InetAddress::INVALID; }

   virtual bool getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const override;

   int getStatus() const { return m_status; }
   uint32_t getState() const { return m_state; }
   uint32_t getRuntimeFlags() const { return m_runtimeFlags; }
   uint32_t getFlags() const { return m_flags; }
   int getPropagatedStatus();
   time_t getTimeStamp() const { return m_timestamp; }
   uint64_t getAccessChangeSequence() const { return m_accessChangeSequence.load(); }
   SharedString getAlias() const { return GetAttributeWithLock(m_alias, m_mutexProperties); }
   SharedString getComments() const { return GetAttributeWithLock(m_comments, m_mutexProperties); }
   SharedString getCommentsSource() const { return GetAttributeWithLock(m_commentsSource, m_mutexProperties); }
   SharedString getNameOnMap() const { return GetAttributeWithLock(m_nameOnMap, m_mutexProperties); }

   uint32_t getCategoryId() const { return m_categoryId; }
   void setCategoryId(uint32_t id) { m_categoryId = id; setModified(MODIFY_COMMON_PROPERTIES); }

   GeoLocation getGeoLocation() const { return GetAttributeWithLock(m_geoLocation, m_mutexProperties); }
   void setGeoLocation(const GeoLocation& geoLocation);
   void cleanGeoLocationHistoryTable(DB_HANDLE hdb, int64_t retentionTime);

   PostalAddress getPostalAddress() const { return GetAttributeWithLock(m_postalAddress, m_mutexProperties); }
   void setPostalAddress(const PostalAddress& addr) { lockProperties(); m_postalAddress = addr; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }

   const uuid& getMapImage() const { return m_mapImage; }
   void setMapImage(const uuid& image) { lockProperties(); m_mapImage = image; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }

   uint32_t getDrillDownObjectId() const { return m_drilldownObjectId; }
   void setDrillDownObjectId(uint32_t id) { lockProperties(); m_drilldownObjectId = id; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }

   bool isModified() const { return m_modified != 0; }
   bool isModified(uint32_t bit) const { return (m_modified & bit) != 0; }
   bool isDeleted() const { return m_isDeleted; }
   bool isDeleteInitiated() const { return m_isDeleteInitiated; }
   bool isOrphaned() const { return getParentCount() == 0; }
   bool isEmpty() const { return getChildCount() == 0; }

   void setFlag(uint32_t flag) { lockProperties(); m_flags |= flag; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }
   void clearFlag(uint32_t flag) { lockProperties(); m_flags &= ~flag; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }

   bool isTrustedObject(uint32_t id) const;
   void setTrustedObjects(const IntegerArray<uint32_t>& trustedObjects);

   virtual void onCustomAttributeChange(const TCHAR *name, const TCHAR *value) override;

   void deleteObject(NetObj *initiator = nullptr, SharedObjectArray<NetObj> *accumulatedDeletions = nullptr);     // Prepare object for deletion
   void destroy();   // Destroy partially loaded object

   void updateObjectIndexes();

   bool isUnpublished() const { return m_isUnpublished; }
   void unpublish();
   void publish();

   bool isHidden() const { return m_isHidden; }
   void setHidden(bool hidden);

   void markAsModified(uint32_t flags) { setModified(flags); }  // external API to mark object as modified
   void beginSave() { m_saveFlags = static_cast<uint32_t>(InterlockedExchange(&m_modified, 0)); }  // must be called before saveToDatabase(); object changed after this call will be saved again
   void cancelSave() { InterlockedOr(&m_modified, m_saveFlags); }  // must be called if changes were not committed to database
   uint32_t getModifyFlags() { return m_modified; }

   virtual bool saveToDatabase(DB_HANDLE hdb);
   virtual bool saveRuntimeData(DB_HANDLE hdb);
   virtual bool deleteFromDatabase(DB_HANDLE hdb);
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements);
   virtual void postLoad();
   virtual void cleanup();

   void detachForClusterSync(bool markDeleted);
   bool resyncCommonDataForClusterSync(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);

   void setId(uint32_t dwId) { m_id = dwId; setModified(MODIFY_ALL); }
   void generateGuid() { m_guid = uuid::generate(); }
   void setName(const TCHAR *name) { lockProperties(); _tcslcpy(m_name, name, MAX_OBJECT_NAME); setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }
   void resetStatus()
   {
      lockProperties();
      if (m_status != STATUS_UNMANAGED)
      {
         m_status = STATUS_UNKNOWN;
         setModified(MODIFY_RUNTIME);
      }
      unlockProperties();
   }
   void setAlias(const TCHAR *alias);
   void setComments(const TCHAR *comments);

   SharedString getTimeZone() const;
   bool getTimeZoneRule(TimeZoneRule *rule) const;
   uint32_t getTimeZoneSourceObjectId() const;
   uint32_t setTimeZone(const wchar_t *name, const wchar_t *rule);
   void clearTimeZone();
   void expandCommentMacros();
   void setNameOnMap(const TCHAR *name);
   void setCreationTime() { m_creationTime = time(nullptr); }
   time_t getCreationTime() const { return m_creationTime; }

   bool isInMaintenanceMode() const { return m_maintenanceEventId != 0; }
   uint64_t getMaintenanceEventId() const { return m_maintenanceEventId; }
   time_t getMaintenanceStartTime() const { return m_maintenanceStartTime; }
   uint32_t getMaintenanceInitiator() const { return m_maintenanceInitiator; }
   virtual void enterMaintenanceMode(uint32_t userId, const TCHAR *comments);
   virtual void leaveMaintenanceMode(uint32_t userId);
   void updateMaintenanceEventId(uint64_t eventId);
   virtual bool isMaintenanceApplicable() const { return false; }
   bool isMaintenanceScheduled() const { return m_maintenanceScheduled; }
   void setMaintenanceScheduled(bool scheduled);

   struct AccessSnapshot
   {
      uint64_t rights;
      uint64_t generation;
      bool consistent;  // true if rights generation stayed unchanged during lookup; membership edit can finish before its generation advances
   };
   AccessSnapshot getAccessSnapshot(uint32_t userId) const;
   void fillMessage(NXCPMessage *msg, uint32_t userId, bool full, const AccessSnapshot& access);
   uint32_t modifyFromMessage(const NXCPMessage& msg, ClientSession *session);
   uint32_t modifyFromJSON(json_t *json, GenericClientSession *session);

   json_t *accessListToJson();
   uint32_t updateAccessListFromJson(json_t *json);

   virtual void postModify();

   virtual bool setMgmtStatus(bool bIsManaged) final;
   virtual void onMgmtStatusChange(bool isManaged, int oldStatus);
   virtual bool isManagementStatusChangeAllowed(bool isManaged);
   virtual void calculateCompoundStatus(bool forcedRecalc = false);

   json_t *buildStatusExplanation();

   uint64_t getUserRights(uint32_t userId) const;
   bool getKnownUserRights(uint32_t userId, uint64_t *rights) const;
   bool checkAccessRights(uint32_t userId, uint64_t requiredRights) const;
   void setUserAccess(uint32_t userId, uint64_t accessRights);
   void dropUserAccess(uint32_t userId);
   void clearInheritedAccessCache();
   void notifyClientsOnAccessChange();

   void addChildNodesToList(SharedObjectArray<Node> *nodeList, uint32_t userId);
   void addChildDCTargetsToList(SharedObjectArray<DataCollectionTarget> *dctList, uint32_t userId);

   uint32_t getAssignedZoneProxyId(bool backup = false) const { return backup ? m_backupZoneProxyId : m_primaryZoneProxyId; }
   void setAssignedZoneProxyId(uint32_t id, bool backup) { if (backup) m_backupZoneProxyId = id; else m_primaryZoneProxyId = id; }

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm);

   void executeHookScript(const TCHAR *hookName);

   void setAssetId(uint32_t assetId)  { lockProperties(); m_assetId = assetId; setModified(MODIFY_COMMON_PROPERTIES); unlockProperties(); }
   uint32_t getAssetId() const { return m_assetId; }
   SharedString getAIHint() const { return GetAttributeWithLock(m_aiHint, m_mutexProperties); }

   bool addDashboard(uint32_t id);
   bool removeDashboard(uint32_t id);
   void setDashboards(const IntegerArray<uint32_t>& dashboards);

   json_t *getURLsAsJson() const;
   uint32_t addURL(const char *url, const char *description);
   bool updateURL(uint32_t urlId, const char *url, const char *description);
   bool deleteURL(uint32_t urlId);

   ModuleData *getModuleData(const TCHAR *module);
   void setModuleData(const TCHAR *module, ModuleData *data);

   unique_ptr<SharedObjectArray<NetObj>> getParents(int typeFilter = -1) const;
   unique_ptr<SharedObjectArray<NetObj>> getChildren(int typeFilter = -1) const;
   unique_ptr<SharedObjectArray<NetObj>> getAllChildren(bool eventSourceOnly) const;
   int getParentsCount(int typeFilter = -1) const;
   int getChildrenCount(int typeFilter = -1) const;
   int getChildrenCount(std::function<bool (const NetObj&)> filter) const;
   bool hasAccessibleParents(uint32_t userId, uint64_t requiredRights = OBJECT_ACCESS_READ) const;

   shared_ptr<NetObj> findChildObject(const TCHAR *name, int typeFilter) const;
   shared_ptr<Node> findChildNode(const InetAddress& addr) const;

   virtual NXSL_Value *getParentsForNXSL(NXSL_VM *vm);
   virtual NXSL_Value *getChildrenForNXSL(NXSL_VM *vm);

   virtual bool showThresholdSummary() const;
   virtual bool isEventSource() const;
   virtual bool isDataCollectionTarget() const;
   virtual bool isContainerObject() const;
   virtual uint32_t validateParent(const NetObj& parent, const NetObj *replacedParent) const;

   bool isPollable() const { return m_asPollable != nullptr; }
   Pollable *getAsPollable() { return m_asPollable; }
   const Pollable *getAsPollable() const { return m_asPollable; }

   bool isDelegate() const { return m_asDelegate != nullptr; }
   DelegateObject *getAsDelegate() { return m_asDelegate; }

   void setStatusCalculation(int method, int arg1 = 0, int arg2 = 0, int arg3 = 0, int arg4 = 0);
   void setStatusPropagation(int method, int arg1 = 0, int arg2 = 0, int arg3 = 0, int arg4 = 0);

   void sendPollerMsg(const wchar_t *format, ...);
   void sendPollerMsg(PollOutputLevel level, const wchar_t *format, ...);

   StringBuffer expandText(const wchar_t *textTemplate, const Alarm *alarm, const Event *event, shared_ptr<DCObjectInfo> dci,
            const wchar_t *userName, const wchar_t *objectName, const wchar_t *instance, const StringMap *inputFields, const StringList *args)
   {
      return ExpandText(textTemplate, self(), alarm, event, dci, userName, objectName, instance, inputFields, args);
   }
   StringBuffer expandText(const wchar_t *textTemplate)
   {
      return expandText(textTemplate, nullptr, nullptr, shared_ptr<DCObjectInfo>(), nullptr, nullptr, nullptr, nullptr, nullptr);
   }
   void expandScriptMacro(const wchar_t *scriptName, const Alarm *alarm, const Event *event, const shared_ptr<DCObjectInfo>& dci, StringBuffer *output);

   void updateGeoLocationHistory(GeoLocation location);

   unique_ptr<StructArray<ResponsibleUser>> getAllResponsibleUsers(const TCHAR *tag = nullptr) const;
   unique_ptr<StructArray<ResponsibleUser>> getResponsibleUsers() const;
   void setResponsibleUsersFromMessage(const NXCPMessage& msg, ClientSession *session);
   void updateResponsibleUser(uint32_t userId, const wchar_t *tag, GenericClientSession *session);
   bool deleteResponsibleUser(uint32_t userId, GenericClientSession *session);

   bool hasOwnPortStopList() const;
   void getEffectivePortStopList(IntegerArray<uint16_t> *tcpPorts, IntegerArray<uint16_t> *udpPorts) const;
   bool isPortBlocked(uint16_t port, bool tcp) const;


   virtual json_t *toJson(uint32_t flags = 0);

   virtual int getRackPlacement(json_t *element) const { return 0; }
   virtual json_t *getChassisPlacement() const { return nullptr; }

   static bool linkObjects(const shared_ptr<NetObj>& parent, const shared_ptr<NetObj>& child);
   static void unlinkObjects(NetObj *parent, NetObj *child);
   static bool moveObject(const shared_ptr<NetObj>& object, const shared_ptr<NetObj>& oldParent, const shared_ptr<NetObj>& newParent);

   static const wchar_t *getObjectClassNameW(int objectClass);
   static const char *getObjectClassNameA(int objectClass);
   static const wchar_t *getObjectClassName(int objectClass) { return getObjectClassNameW(objectClass); }
   static int getObjectClassByNameW(const wchar_t *name);
   static int getObjectClassByNameA(const char *name);
   static int getObjectClassByName(const wchar_t *name) { return getObjectClassByNameW(name); }
};

/**
 * Create new object from JSON definition (used by REST API). On success returns RCC_SUCCESS
 * and stores the new object in *newObject. On subnet overlap / IP address conflict the list of
 * conflicting object identifiers is returned via *conflictList (caller must release it).
 */
uint32_t NXCORE_EXPORTABLE CreateObjectFromJSON(json_t *json, GenericClientSession *session, shared_ptr<NetObj> *newObject, json_t **conflictList);

/**
 * Object find functions
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectById(uint32_t id, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectById(uint32_t id, std::initializer_list<int> objectClassHints);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByName(const TCHAR *name, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByFuzzyName(const wchar_t *name, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByGUID(const uuid& guid, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObject(bool (*comparator)(NetObj*, void*), void *context, int objectClassHint = -1);
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObject(std::function<bool (NetObj*)> comparator, int objectClassHint = -1);
unique_ptr<SharedObjectArray<NetObj>> NXCORE_EXPORTABLE FindObjectsByRegex(const TCHAR *regex, int objectClassHint = -1);

/**
 * Poller types
 */
enum class PollerType
{
   STATUS = 0,
   CONFIGURATION = 1,
   INSTANCE_DISCOVERY = 2,
   ROUTING_TABLE = 3,
   DISCOVERY = 4,
   TOPOLOGY = 5,
   ICMP = 6,
   AUTOBIND = 7,
   MAP_UPDATE = 8
};

/**
 * Poller information
 */
class NXCORE_EXPORTABLE PollerInfo
{
   friend PollerInfo NXCORE_EXPORTABLE *RegisterPoller(PollerType, const shared_ptr<NetObj>&);

private:
   PollerType m_type;
   shared_ptr<NetObj> m_object;
   TCHAR m_status[128];

   PollerInfo(PollerType type, const shared_ptr<NetObj>& object) : m_object(object)
   {
      m_type = type;
      _tcscpy(m_status, _T("awaiting execution"));
   }

public:
   ~PollerInfo();

   PollerType getType() const { return m_type; }
   NetObj *getObject() const { return m_object.get(); }
   const TCHAR *getStatus() const { return m_status; }

   void startExecution() { _tcscpy(m_status, _T("started")); }
   void setStatus(const TCHAR *status) { _tcslcpy(m_status, status, 128); }
};

/**
 * Generic pollable class. Intended to be used only as secondary class in multi-inheritance with primary class derived from NetObj.
 */
class NXCORE_EXPORTABLE Pollable
{
public:
   static constexpr uint32_t NONE               = 0;
   static constexpr uint32_t STATUS             = 0x0001;
   static constexpr uint32_t CONFIGURATION      = 0x0002;
   static constexpr uint32_t INSTANCE_DISCOVERY = 0x0004;
   static constexpr uint32_t TOPOLOGY           = 0x0008;
   static constexpr uint32_t ROUTING_TABLE      = 0x0010;
   static constexpr uint32_t DISCOVERY          = 0x0020;
   static constexpr uint32_t ICMP               = 0x0040;
   static constexpr uint32_t AUTOBIND           = 0x0080;
   static constexpr uint32_t MAP_UPDATE         = 0x0100;

protected:
   NetObj *m_this;

   uint32_t m_acceptablePolls;
   PollState m_statusPollState;
   PollState m_configurationPollState;
   PollState m_instancePollState;
   PollState m_discoveryPollState;
   PollState m_topologyPollState;
   PollState m_routingPollState;
   PollState m_icmpPollState;
   PollState m_autobindPollState;
   PollState m_mapUpdatePollState;

   Mutex m_pollerMutex;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void instanceDiscoveryPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void topologyPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void routingTablePoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void discoveryPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void icmpPoll(PollerInfo *poller) {}
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) {}
   virtual void mapUpdatePoll(PollerInfo *poller, PollOutputWriter *output) {}

   virtual void startForcedStatusPoll() { m_statusPollState.manualStart(); }
   virtual void startForcedConfigurationPoll() { m_configurationPollState.manualStart(); }
   virtual void startForcedInstanceDiscoveryPoll() { m_instancePollState.manualStart(); }
   virtual void startForcedTopologyPoll() { m_topologyPollState.manualStart(); }
   virtual void startForcedRoutingTablePoll() { m_routingPollState.manualStart(); }
   virtual void startForcedDiscoveryPoll() { m_discoveryPollState.manualStart(); }
   virtual void startForcedAutobindPoll() { m_autobindPollState.manualStart(); }
   virtual void startForcedMapUpdatePoll() { m_mapUpdatePollState.manualStart(); }

   void _pollerLock() { m_pollerMutex.lock(); }
   void _pollerUnlock() { m_pollerMutex.unlock(); }

   bool loadFromDatabase(DB_HANDLE hdb, uint32_t id);

   void autoFillAssetProperties();

public:
   Pollable(NetObj *_this, uint32_t acceptablePolls);
   virtual ~Pollable();

   // Status poll
   bool isStatusPollAvailable() const { return (m_acceptablePolls & Pollable::STATUS) != 0; }
   void doForcedStatusPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedStatusPoll(PollerInfo *poller) { doForcedStatusPoll(poller, nullptr); }
   void doStatusPoll(PollerInfo *parentPoller, PollOutputWriter *output);
   void doStatusPoll(PollerInfo *poller);
   virtual bool lockForStatusPoll();

   // Configuration poll
   bool isConfigurationPollAvailable() const { return (m_acceptablePolls & Pollable::CONFIGURATION) != 0; }
   void doForcedConfigurationPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedConfigurationPoll(PollerInfo *poller) { doForcedConfigurationPoll(poller, nullptr); }
   void doConfigurationPoll(PollerInfo *poller);
   virtual bool lockForConfigurationPoll();

   // Instance Discovery
   bool isInstanceDiscoveryPollAvailable() const { return (m_acceptablePolls & Pollable::INSTANCE_DISCOVERY) != 0; }
   void doForcedInstanceDiscoveryPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedInstanceDiscoveryPoll(PollerInfo *poller) { doForcedInstanceDiscoveryPoll(poller, nullptr); }
   void doInstanceDiscoveryPoll(PollerInfo *poller);
   virtual bool lockForInstanceDiscoveryPoll() { return false; }

   // Topology
   bool isTopologyPollAvailable() const { return (m_acceptablePolls & Pollable::TOPOLOGY) != 0; }
   void doForcedTopologyPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedTopologyPoll(PollerInfo *poller) { doForcedTopologyPoll(poller, nullptr); }
   void doTopologyPoll(PollerInfo *poller);
   virtual bool lockForTopologyPoll() { return false; }

   // Routing Table
   bool isRoutingTablePollAvailable() const { return (m_acceptablePolls & Pollable::ROUTING_TABLE) != 0; }
   void doForcedRoutingTablePoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedRoutingTablePoll(PollerInfo *poller) { doForcedRoutingTablePoll(poller, nullptr); }
   void doRoutingTablePoll(PollerInfo *poller);
   virtual bool lockForRoutingTablePoll() { return false; }

   // Network discovery
   bool isDiscoveryPollAvailable() const { return (m_acceptablePolls & Pollable::DISCOVERY) != 0; }
   void doForcedDiscoveryPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedDiscoveryPoll(PollerInfo *poller) { doForcedDiscoveryPoll(poller, nullptr); }
   void doDiscoveryPoll(PollerInfo *poller);
   virtual bool lockForDiscoveryPoll() { return false; }

   // ICMP
   bool isIcmpPollAvailable() const { return (m_acceptablePolls & Pollable::ICMP) != 0; }
   void doIcmpPoll(PollerInfo *poller);
   virtual bool lockForIcmpPoll() { return false; }

   // Autobind
   bool isAutobindPollAvailable() const { return (m_acceptablePolls & Pollable::AUTOBIND) != 0; }
   void doForcedAutobindPoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedAutobindPoll(PollerInfo *poller) { doForcedAutobindPoll(poller, nullptr); }
   void doAutobindPoll(PollerInfo *poller);
   virtual bool lockForAutobindPoll();

   // Map update
   bool isMapUpdatePollAvailable() const { return (m_acceptablePolls & Pollable::MAP_UPDATE) != 0; }
   void doForcedMapUpdatePoll(PollerInfo *poller, PollOutputWriter *output);
   void doForcedMapUpdatePoll(PollerInfo *poller) { doForcedMapUpdatePoll(poller, nullptr); }
   void doMapUpdatePoll(PollerInfo *poller);
   virtual bool lockForMapUpdatePoll();

   void resetPollTimers();
   void resetAllPendingPolls();

   DataCollectionError getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size);
   bool saveToDatabase(DB_HANDLE hdb);
   void pollStateToMessage(NXCPMessage *msg);
   void pollStateToJson(json_t *root);
   void pollDisableFlagsToJson(json_t *root);
   bool updatePollDisableFlagsFromJson(json_t *json);
};

/**
 * Generic versionable object
 */
class NXCORE_EXPORTABLE VersionableObject
{
private:
   NetObj *m_this;

protected:
   VolatileCounter m_version;

   void fillMessage(NXCPMessage *msg);

   bool saveToDatabase(DB_HANDLE hdb);
   bool deleteFromDatabase(DB_HANDLE hdb);
   bool loadFromDatabase(DB_HANDLE hdb, UINT32 id);

   void toJson(json_t *root);
   void updateFromImport(ConfigEntry *config);
   void updateFromImport(json_t *data);

public:
   VersionableObject(NetObj *_this);

   void updateVersion() { InterlockedIncrement(&m_version); }
   uint32_t getVersion() const { return m_version; }
};

/**
 * Number of filters in auto bind target
 */
#define MAX_AUTOBIND_TARGET_FILTERS    2

/**
 * Generic auto-bind target. Intended to be used only as secondary class in multi-inheritance with primary class derived from NetObj.
 */
class NXCORE_EXPORTABLE AutoBindTarget
{
private:
   NetObj *m_this;
   Mutex m_mutexProperties;

   void internalLock() const { m_mutexProperties.lock(); }
   void internalUnlock() const { m_mutexProperties.unlock(); }

protected:
   TCHAR *m_autoBindFilterSources[MAX_AUTOBIND_TARGET_FILTERS];
   NXSL_Program *m_autoBindFilters[MAX_AUTOBIND_TARGET_FILTERS];
   uint32_t m_autoBindFlags;

   void modifyFromMessage(const NXCPMessage& msg);
   void fillMessage(NXCPMessage* msg) const;

   bool loadFromDatabase(DB_HANDLE hdb, uint32_t objectId);
   bool saveToDatabase(DB_HANDLE hdb);
   bool deleteFromDatabase(DB_HANDLE hdb);
   void updateFromImport(const ConfigEntry& config, bool defaultAutoBindFlag, bool nxslV5);
   void updateFromImport(json_t *data);

   void toJson(json_t *root);
   json_t *createExportRecord();

   unique_ptr<SharedObjectArray<NetObj>> getObjectsForAutoBind(const TCHAR *configurationSuffix);
   void runContainerAutoBindPoll();

public:
   AutoBindTarget(NetObj *_this);
   virtual ~AutoBindTarget();

   AutoBindDecision isApplicable(NXSL_VM **cachedFilterVM, const shared_ptr<NetObj>& object, const shared_ptr<DCObject>& dci, int filterNumber, NetObj *pollContext = nullptr) const;
   AutoBindDecision isApplicable(NXSL_VM **cachedFilterVM, const shared_ptr<NetObj>& object, NetObj *pollContext = nullptr) const
   {
      return isApplicable(cachedFilterVM, object, shared_ptr<DCObject>(), 0, pollContext);
   }

   uint32_t getAutoBindFlags() const { return m_autoBindFlags; }
   bool isAutoBindEnabled(int filterNumber = 0) const { return (filterNumber >= 0) && (filterNumber < MAX_AUTOBIND_TARGET_FILTERS) && (m_autoBindFlags & (AAF_AUTO_APPLY_1 << filterNumber * 2)); }
   bool isAutoUnbindEnabled(int filterNumber = 0) const { return isAutoBindEnabled(filterNumber) && (m_autoBindFlags & (AAF_AUTO_REMOVE_1 << filterNumber * 2)); }
   const TCHAR *getAutoBindFilterSource(int filterNumber = 0) const { return (filterNumber >= 0) && (filterNumber < MAX_AUTOBIND_TARGET_FILTERS) ? m_autoBindFilterSources[filterNumber] : nullptr; }

   void setAutoBindFilter(int filterNumber, const TCHAR *filter);
   void setAutoBindMode(int filterNumber, bool doBind, bool doUnbind);

   uint32_t modifyFromJSON(json_t *config);

   void getAutoBindScriptDependencies(StringSet *dependencies) const;
};

/**
 * Get AutoBindTarget interface for given object, or nullptr if object's class
 * does not support auto-binding. Uses object class dispatch (no RTTI).
 */
AutoBindTarget NXCORE_EXPORTABLE *GetObjectAsAutoBindTarget(NetObj *object);

/**
 * Deleage object class
 */
class NXCORE_EXPORTABLE DelegateObject
{
protected:
   Mutex& m_basePropertiesLock;
   CountingHashSet<uint32_t> m_objectSet;
   CountingHashSet<uint32_t> m_dciSet;

public:
   DelegateObject(NetObj *_this) : m_basePropertiesLock(_this->m_mutexProperties) { _this->m_asDelegate = this; }
   DelegateObject(NetObj *_this, const DelegateObject &src) : m_basePropertiesLock(_this->m_mutexProperties), m_objectSet(src.m_objectSet), m_dciSet(src.m_dciSet) { _this->m_asDelegate = this; }

   bool containsObject(const shared_ptr<NetObj>& object) const
   {
      LockGuard lockGuard(m_basePropertiesLock);
      return m_objectSet.contains(object->getId());
   }
   bool containsDci(uint32_t dciId) const
   {
      LockGuard lockGuard(m_basePropertiesLock);
      return m_dciSet.contains(dciId);
   }
};

/**
 * ICMP statistics collector
 */
class NXCORE_EXPORTABLE IcmpStatCollector
{
private:
   uint32_t m_lastResponseTime;
   uint32_t m_minResponseTime;
   uint32_t m_maxResponseTime;
   uint32_t m_avgResponseTime;
   uint32_t m_packetLoss;
   uint32_t m_jitter;
   uint16_t *m_rawResponseTimes;
   int m_writePos;
   int m_bufferSize;

   void recalculate();

public:
   IcmpStatCollector(int period);
   ~IcmpStatCollector();

   uint32_t last() const { return m_lastResponseTime; }
   uint32_t average() const { return m_avgResponseTime; }
   uint32_t min() const { return m_minResponseTime; }
   uint32_t max() const { return m_maxResponseTime; }
   uint32_t packetLoss() const { return m_packetLoss; }
   uint32_t jitter() const { return m_jitter; }
   bool empty() const { return (m_writePos == 0) && (m_rawResponseTimes[m_bufferSize - 1] == 0xFFFF); }

   void update(uint32_t responseTime);
   void resize(int period);

   bool saveToDatabase(DB_HANDLE hdb, uint32_t objectId, const TCHAR *target) const;

   static IcmpStatCollector *loadFromDatabase(DB_HANDLE hdb, uint32_t objectId, const TCHAR *target, int period);
};

/**
 * Data collection owner class
 */
class NXCORE_EXPORTABLE DataCollectionOwner : public NetObj
{
private:
   typedef NetObj super;

protected:
   SharedObjectArray<DCObject> m_dcObjects;
   RWLock m_dciAccessLock;
   bool m_dciListModified;
   bool m_instanceDiscoveryChanges;

   virtual void prepareForDeletion() override;

   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;

   virtual void onDataCollectionLoad() { }
   virtual void onDataCollectionChange() { }
   virtual void onInstanceDiscoveryChange() { }

   void loadItemsFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
   void destroyItems();
   void updateInstanceDiscoveryItems(DCObject *dci);

   void readLockDciAccess() const { m_dciAccessLock.readLock(); }
   void writeLockDciAccess() { m_dciAccessLock.writeLock(); }
   void unlockDciAccess() const { m_dciAccessLock.unlock(); }

   void deleteChildDCIs(uint32_t dcObjectId);
   void deleteDCObject(DCObject *object);

public:
   DataCollectionOwner();
   DataCollectionOwner(const TCHAR *name, const uuid& guid = uuid::NULL_UUID);
   virtual ~DataCollectionOwner();

   shared_ptr<DataCollectionOwner> self() { return static_pointer_cast<DataCollectionOwner>(NObject::self()); }
   shared_ptr<const DataCollectionOwner> self() const { return static_pointer_cast<const DataCollectionOwner>(NObject::self()); }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual void updateFromImport(ConfigEntry *config, ImportContext *context, bool nxslV5);
   virtual void updateFromImport(json_t *data, ImportContext *context);

   virtual void getEventReferences(uint32_t eventCode, ObjectArray<EventReference>* eventReferences) const;

   virtual uint32_t getDataCollectionSummary(NXCPMessage *msg, bool objectTooltipOnly, bool overviewOnly, bool includeNoValueObjects, uint32_t userId);
   virtual uint32_t getDataCollectionSummary(json_t *values, bool objectTooltipOnly, bool overviewOnly, bool includeNoValueObjects, uint32_t userId, std::function<bool(DCObject*)> filter = nullptr);

   int getItemCount() const { return m_dcObjects.size(); }
   bool addDCObject(DCObject *object, bool alreadyLocked = false, bool notify = true);
   uint32_t updateDCObject(uint32_t dcObjectId, const NXCPMessage& msg, uint32_t *numMaps, uint32_t **mapIndex, uint32_t **mapId, uint32_t userId);
   bool deleteDCObject(uint32_t dcObjectId, bool needLock, uint32_t userId = 0, uint32_t *rcc = nullptr, json_t **json = nullptr);
   unique_ptr<IntegerArray<uint32_t>> setItemStatus(const IntegerArray<uint32_t>& dciList, int status, uint32_t userId, bool userChange = false);
   int updateMultipleDCObjects(const NXCPMessage& request, uint32_t userId);
   shared_ptr<DCObject> getDCObjectById(uint32_t itemId, uint32_t userId, bool lock = true) const;
   shared_ptr<DCObject> getDCObjectByGUID(uuid guid, uint32_t userId, bool lock = true) const;
   shared_ptr<DCObject> getDCObjectByFilter(std::function<bool (DCObject*)> filter, uint32_t userId = 0, bool lock = true) const;
   shared_ptr<DCObject> getDCObjectByTemplateId(uint32_t tmplItemId, uint32_t userId) const;
   shared_ptr<DCObject> getDCObjectByName(const WCHAR *name, uint32_t userId) const;
   shared_ptr<DCObject> getDCObjectByDescription(const WCHAR *description, uint32_t userId) const;
   shared_ptr<DCObject> getDCObjectByTag(const WCHAR *tag, uint32_t userId) const;
   shared_ptr<DCObject> getDCObjectByTagPattern(const WCHAR *tagPattern, uint32_t userId) const;
   unique_ptr<SharedObjectArray<DCObject>> getAllDCObjects(uint32_t userId = 0) const;
   unique_ptr<SharedObjectArray<DCObject>> getDCObjectsByRegex(const TCHAR *regex, bool searchName, uint32_t userId) const;
   SharedObjectArray<DCObject> getDCObjectsByFilter(std::function<bool (DCObject*)> filter, uint32_t userId = 0) const;
   void getAllDCObjectsForNXSL(NXSL_Array *list, NXSL_VM *vm, const wchar_t *name, const wchar_t *description, const wchar_t *tag, uint32_t relatedObjectId, uint32_t userId) const;
   void setDCIModificationFlag() { lockProperties(); m_dciListModified = true; unlockProperties(); }
   void sendItemsToClient(ClientSession *session, uint32_t requestId) const;
   virtual HashSet<uint32_t> *getRelatedEventsList() const;
   unique_ptr<StringSet> getDCIScriptList() const;
   bool isDataCollectionSource(UINT32 nodeId) const;

   virtual void applyDCIChanges(bool forcedChange);
   virtual bool applyToTarget(const shared_ptr<DataCollectionTarget>& target);

   /**
    * Check if processing of data collection configuration changes for this object should be postponed
    * until client closes data collection configuration or until next housekeeper run. It is done for
    * objects where change processing is expensive - templates and clusters push data collection
    * configuration to all member objects on every change.
    */
   virtual bool isDCIChangeProcessingDeferred() const { return false; }

   void queueUpdate();
   void queueRemoveFromTarget(uint32_t targetId, bool removeDCI);

   bool enumDCObjects(bool (*callback)(const shared_ptr<DCObject>&, uint32_t, void *), void *context) const;
   void associateItems();
};

#define EXPAND_MACRO 1

/**
 * Data for agent policy deployment task
 */
struct AgentPolicyDeploymentData
{
   shared_ptr<Node> node;
   bool forceInstall;
   uint32_t currVersion;
   uint8_t currHash[MD5_DIGEST_SIZE];
   bool newTypeFormat;
   TCHAR debugId[256];

   AgentPolicyDeploymentData(const shared_ptr<Node>& _node, bool _newTypeFormat) : node(_node)
   {
      forceInstall = false;
      currVersion = 0;
      memset(currHash, 0, MD5_DIGEST_SIZE);
      newTypeFormat = _newTypeFormat;
      debugId[0] = 0;
   }
};

/**
 * Data for agent policy removal task
 */
struct AgentPolicyRemovalData
{
   shared_ptr<Node> node;
   uuid guid;
   TCHAR policyType[MAX_POLICY_TYPE_LEN];
   bool newTypeFormat;
   TCHAR debugId[256];

   AgentPolicyRemovalData(const shared_ptr<Node>& _node, const uuid& _guid, const TCHAR *_type, bool _newTypeFormat) : node(_node), guid(_guid)
   {
      _tcslcpy(policyType, _type, MAX_POLICY_TYPE_LEN);
      newTypeFormat = _newTypeFormat;
      debugId[0] = 0;
   }
};

void RemoveAgentPolicy(const shared_ptr<AgentPolicyRemovalData>& data);

bool NXCORE_EXPORTABLE IsKnownAgentPolicyType(const wchar_t *type);

/**
 * Generic agent policy object
 */
class NXCORE_EXPORTABLE GenericAgentPolicy
{
protected:
   uint32_t m_ownerId;
   uuid m_guid;
   TCHAR m_name[MAX_OBJECT_NAME];
   TCHAR m_type[MAX_POLICY_TYPE_LEN];
   char *m_content;
   uint32_t m_version;
   uint32_t m_flags;
   time_t m_lastModified;
   Mutex m_contentLock;

   virtual bool createDeploymentMessage(NXCPMessage *msg, char *content, bool newTypeFormatSupported);
   virtual void importAdditionalData(const ConfigEntry *config, ImportContext *context);
   virtual void importAdditionalData(json_t *data, ImportContext *context);
   virtual void exportAdditionalData(json_t *root, StringList *errors) const;

public:
   GenericAgentPolicy(const uuid& guid, const TCHAR *type, uint32_t ownerId);
   GenericAgentPolicy(const TCHAR *name, const TCHAR *type, uint32_t ownerId);
   virtual ~GenericAgentPolicy();

   const TCHAR *getName() const { return m_name; }
   const uuid getGuid() const { return m_guid; }
   const uint32_t getVersion() const { return m_version; }
   const TCHAR *getType() const { return m_type; }
   const uint32_t getFlags() const { return m_flags; }
   time_t getLastModified() const { return m_lastModified; }

   virtual bool saveToDatabase(DB_HANDLE hdb);
   virtual bool deleteFromDatabase(DB_HANDLE hdb);
   virtual bool loadFromDatabase(DB_HANDLE hdb);

   virtual void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   virtual void fillUpdateMessage(NXCPMessage *msg) const;
   virtual uint32_t modifyFromMessage(const NXCPMessage& request);
   virtual void modifyFromJSON(json_t *data);

   virtual void updateFromImport(const ConfigEntry *config, ImportContext *context);
   virtual void updateFromImport(json_t *data, ImportContext *context);
   virtual void getEventList(HashSet<uint32_t> *eventList) const {}
   virtual bool isUsingEvent(uint32_t eventCode) const { return false; }

   virtual json_t *createExportRecord(StringList *errors) const;
   virtual json_t *toJson() const;

   virtual void deploy(shared_ptr<AgentPolicyDeploymentData> data);
   virtual void validate();
};

/**
 * File delivery policy
 */
class NXCORE_EXPORTABLE FileDeliveryPolicy : public GenericAgentPolicy
{
protected:
   virtual void importAdditionalData(const ConfigEntry *config, ImportContext *context) override;
   virtual void importAdditionalData(json_t *data, ImportContext *context) override;
   virtual void exportAdditionalData(json_t *root, StringList *errors) const override;

public:
   FileDeliveryPolicy(const uuid& guid, uint32_t ownerId) : GenericAgentPolicy(guid, _T("FileDelivery"), ownerId) { }
   FileDeliveryPolicy(const TCHAR *name, uint32_t ownerId) : GenericAgentPolicy(name, _T("FileDelivery"), ownerId) { }
   virtual ~FileDeliveryPolicy() { }

   virtual uint32_t modifyFromMessage(const NXCPMessage& request) override;
   virtual void modifyFromJSON(json_t *data) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual void deploy(shared_ptr<AgentPolicyDeploymentData> data) override;
   virtual void validate() override;

   bool hasFile(const uuid& fileGuid);
};

/**
 * Log parser policy
 */
class NXCORE_EXPORTABLE LogParserPolicy : public GenericAgentPolicy
{
public:
   LogParserPolicy(const uuid& guid, uint32_t ownerId) : GenericAgentPolicy(guid, _T("LogParserConfig"), ownerId) { }
   LogParserPolicy(const TCHAR *name, uint32_t ownerId) : GenericAgentPolicy(name, _T("LogParserConfig"), ownerId) { }
   virtual ~LogParserPolicy() { }

   virtual void getEventList(HashSet<uint32_t> *eventList) const override;
   virtual bool isUsingEvent(uint32_t eventCode) const override;
};

/**
 * Data collection template class
 */
class NXCORE_EXPORTABLE Template : public DataCollectionOwner, public AutoBindTarget, public Pollable, public VersionableObject
{
private:
   typedef DataCollectionOwner super;

protected:
   SharedObjectArray<GenericAgentPolicy> m_policyList;
   SharedObjectArray<GenericAgentPolicy> m_deletedPolicyList;
   SharedString m_exclusionGroup;
   std::atomic<int32_t> m_removeDCIOnDelete;  // word-sized: 16-bit CAS not available on all POWER targets

   virtual void prepareForDeletion() override;
   virtual void onDataCollectionChange() override;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

   void applyPolicyChanges(const SharedObjectArray<NetObj>& nodes);
   void forceDeployPolicies(const shared_ptr<Node>& target);

public:
   Template();
   Template(const TCHAR *name, const uuid& guid = uuid::NULL_UUID);
   ~Template();

   shared_ptr<Template> self() { return static_pointer_cast<Template>(NObject::self()); }
   shared_ptr<const Template> self() const { return static_pointer_cast<const Template>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_TEMPLATE; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual void applyDCIChanges(bool forcedChange) override;
   virtual bool applyToTarget(const shared_ptr<DataCollectionTarget>& target) override;
   virtual bool isDCIChangeProcessingDeferred() const override { return true; }

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual void getEventReferences(uint32_t eventCode, ObjectArray<EventReference>* eventReferences) const override;

   virtual void updateFromImport(ConfigEntry *config, ImportContext *context, bool nxslV5) override;
   virtual void updateFromImport(json_t *data, ImportContext *context) override;
   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   void createExportRecord(json_t *array, StringList *errors);
   virtual HashSet<uint32_t> *getRelatedEventsList() const override;

   bool hasPolicy(const uuid& guid) const;
   void fillPolicyListMessage(NXCPMessage *pMsg) const;
   bool fillPolicyDetailsMessage(NXCPMessage *msg, const uuid& guid) const;
   uint32_t resolvePolicyFile(const uuid& policyGuid, const uuid& fileGuid, wchar_t *outName, size_t outNameSize) const;
   uuid updatePolicyFromMessage(const NXCPMessage& request, json_t **oldValue, json_t **newValue);
   json_t *getPolicyListAsJson() const;
   json_t *getPolicyAsJson(const uuid& guid) const;
   uuid createPolicyFromJSON(json_t *data);
   bool updatePolicyFromJSON(const uuid& guid, json_t *data);
   bool removePolicy(const uuid& guid, json_t **oldValue);
   void applyPolicyChanges();
   void forceApplyPolicyChanges();
   void checkPolicyDeployment(const shared_ptr<Node>& node, AgentPolicyInfo *ap);
   void initiatePolicyValidation();
   void removeAllPolicies(Node *node);
   void setRemoveDCIOnDelete(bool removeDCI)
   {
      int32_t expected = -1;
      m_removeDCIOnDelete.compare_exchange_strong(expected, removeDCI ? 1 : 0);
   }

   SharedString getExclusionGroup() const { return GetAttributeWithLock(m_exclusionGroup, NetObj::m_mutexProperties); }
   shared_ptr<Template> findExclusionGroupConflict(const NetObj& target) const;
};

/**
 * Structure used to save interface state before maintenance
 */
struct InterfaceState
{
   uint32_t status;
   uint32_t operState;
   uint32_t adminState;
   uint32_t dot1xPaeAuthState;
   uint32_t dot1xBackendAuthState;
   SpanningTreePortState stpPortState;
};

/**
 * Interface class
 */
class NXCORE_EXPORTABLE Interface : public NetObj
{
private:
   typedef NetObj super;

protected:
   uint32_t m_parentInterfaceId;
   uint32_t m_aggregateInterfaceId;  // link aggregation interface this interface is member of
   uint32_t m_index;
   MacAddress m_macAddress;
   InetAddressList m_ipAddressList;
   SharedString m_description;   // Interface description - value of ifDescr for SNMP, equals to name for NetXMS agent
   SharedString m_ifName;        // Original interface name as received from SNMP or NetXMS agent (before expansion)
   SharedString m_ifAlias;
   uint32_t m_type;
   uint32_t m_mtu;
   uint64_t m_speed;
   uint64_t m_maxSpeed;
   uint64_t m_lastKnownSpeed;        // Last known speed observed while interface was operationally up
   int32_t m_inboundUtilization;
   int32_t m_outboundUtilization;
   uint32_t m_bridgePortNumber;       // 802.1D port number
   InterfacePhysicalLocation m_physicalLocation;
   uint32_t m_peerNodeId;             // ID of peer node object, or 0 if unknown
   uint32_t m_peerInterfaceId;       // ID of peer interface object, or 0 if unknown
   LinkLayerProtocol m_peerDiscoveryProtocol;  // Protocol used to discover peer node
   time_t m_peerLastUpdated;
   int16_t m_adminState;             // interface administrative state
   int16_t m_operState;             // interface operational state
   int16_t m_pendingOperState;
   int16_t m_confirmedOperState;
   int16_t m_lastKnownOperState;
   int16_t m_lastKnownAdminState;
   int16_t m_dot1xPaeAuthState;       // 802.1x port auth state
   int16_t m_dot1xBackendAuthState; // 802.1x backend auth state
   SpanningTreePortState m_stpPortState;
   int32_t m_pendingStatus;
   int32_t m_statusPollCount;
   int32_t m_operStatePollCount;
   int32_t m_requiredPollCount;
   int32_t m_zoneUIN;
   uint32_t m_ospfArea;
   OSPFInterfaceState m_ospfState;
   OSPFInterfaceType m_ospfType;
   int32_t m_ifTableSuffixLen;
   uint32_t *m_ifTableSuffix;
   IntegerArray<uint32_t> *m_vlans;
   uint64_t m_lastDownEventId;
   HashMap<uint32_t, InterfaceState> m_beforeMaintenaceData;

   void icmpStatusPoll(Node *node, Cluster *cluster, InterfaceAdminState *adminState, InterfaceOperState *operState);
   void paeStatusPoll(SNMP_Transport *transport, Node *node);
   void stpStatusPoll(SNMP_Transport *transport, const Node& node);

protected:
   virtual void onObjectDelete(const NetObj& object) override;
   virtual void prepareForDeletion() override;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;
   virtual uint32_t modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session) override;
   virtual void updateFlags(uint32_t flags, uint32_t mask) override;

   void setExpectedStateInternal(int state);
   void clearPeerData();

public:
   Interface();
   Interface(const InetAddressList& addrList, int32_t zoneUIN, bool bSyntheticMask);
   Interface(const TCHAR *objectName, const TCHAR *ifName, const TCHAR *description, uint32_t index, const InetAddressList& addrList, uint32_t ifType, int32_t zoneUIN);
   virtual ~Interface();

   shared_ptr<Interface> self() { return static_pointer_cast<Interface>(NObject::self()); }
   shared_ptr<const Interface> self() const { return static_pointer_cast<const Interface>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_INTERFACE; }
   virtual InetAddress getPrimaryIpAddress() const override
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.getFirstUnicastAddress();
   }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool saveRuntimeData(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }

   virtual void onMgmtStatusChange(bool isManaged, int oldStatus) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   shared_ptr<Node> getParentNode() const;
   uint32_t getParentNodeId() const;
   String getParentNodeName() const;
   uint32_t getParentInterfaceId() const { return m_parentInterfaceId; }
   uint32_t getAggregateInterfaceId() const { return GetAttributeWithLock(m_aggregateInterfaceId, m_mutexProperties); }

   void saveStateBeforeMaintenance(uint32_t nodeId);
   void generateEventsAfterMaintenace(uint32_t parentId);

   InetAddressList getIpAddressList() const { return GetAttributeWithLock(m_ipAddressList, m_mutexProperties); }
   InetAddress getFirstIpAddress() const;
   InetAddress getFirstUnicastAddress() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.getFirstUnicastAddress();
   }

   InetAddress getFirstUnicastAddressV4() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.getFirstUnicastAddressV4();
   }

   bool hasIpAddress(const InetAddress& addr) const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.hasAddress(addr);
   }

   bool hasAddressInSubnet(const InetAddress& subnet) const;
   bool hasAddressInSameSubnet(const InetAddress& addr) const;

   InetAddress findSameSubnetAddress(const InetAddress& addr) const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.findSameSubnetAddress(addr);
   }

   String getIpAddressListAsString() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_ipAddressList.toString();
   }

   uint32_t getIfIndex() const { return m_index; }
   uint32_t getIfType() const { return m_type; }
   uint32_t getMTU() const { return m_mtu; }
   uint64_t getSpeed() const { return m_speed; }
   uint64_t getMaxSpeed() const { return m_maxSpeed; }
   uint64_t getLastKnownSpeed() const { return m_lastKnownSpeed; }
   int32_t getInboundUtilization() const { return m_inboundUtilization; }
   int32_t getOutboundUtilization() const { return m_outboundUtilization; }
   uint32_t getBridgePortNumber() const { return m_bridgePortNumber; }
   uint32_t getChassis() const { return m_physicalLocation.chassis; }
   uint32_t getModule() const { return m_physicalLocation.module; }
   uint32_t getPIC() const { return m_physicalLocation.pic; }
   uint32_t getPort() const { return m_physicalLocation.port; }
   int32_t getLane() const { return m_physicalLocation.lane; }
   bool isSplitPort() const { return m_physicalLocation.isSplit(); }
   InterfacePhysicalLocation getPhysicalLocation() const { return GetAttributeWithLock(m_physicalLocation, m_mutexProperties); }
   uint32_t getPeerNodeId() const { return m_peerNodeId; }
   uint32_t getPeerInterfaceId() const { return m_peerInterfaceId; }
   LinkLayerProtocol getPeerDiscoveryProtocol() const { return m_peerDiscoveryProtocol; }
   time_t getPeerLastUpdateTime() const { return m_peerLastUpdated; }
   uint32_t getOSPFArea() const { return m_ospfArea; }
   OSPFInterfaceType getOSPFType() const { return m_ospfType; }
   OSPFInterfaceState getOSPFState() const { return m_ospfState; }
   int getExpectedState() const { return (int)((m_flags & IF_EXPECTED_STATE_MASK) >> 28); }
   int16_t getAdminState() const { return m_adminState; }
   int16_t getOperState() const { return m_operState; }
   SpanningTreePortState getSTPPortState() const { return m_stpPortState; }
   int getConfirmedOperState() const { return (int)m_confirmedOperState; }
   int getDot1xPaeAuthState() const { return (int)m_dot1xPaeAuthState; }
   int getDot1xBackendAuthState() const { return (int)m_dot1xBackendAuthState; }
   SharedString getDescription() const { return GetAttributeWithLock(m_description, m_mutexProperties); }
   SharedString getIfName() const { return GetAttributeWithLock(m_ifName, m_mutexProperties); }
   SharedString getIfAlias() const { return GetAttributeWithLock(m_ifAlias, m_mutexProperties); }
   MacAddress getMacAddress() const { return GetAttributeWithLock(m_macAddress, m_mutexProperties); }
   int32_t getIfTableSuffixLen() const { return m_ifTableSuffixLen; }
   const uint32_t *getIfTableSuffix() const { return m_ifTableSuffix; }
   bool isSyntheticMask() const { return (m_flags & IF_SYNTHETIC_MASK) != 0; }
   bool isPhysicalPort() const { return (m_flags & IF_PHYSICAL_PORT) != 0; }
   bool isLoopback() const { return (m_flags & IF_LOOPBACK) != 0; }
   bool isOSPF() const { return (m_flags & IF_OSPF_INTERFACE) != 0; }
   bool isManuallyCreated() const { return (m_flags & IF_CREATED_MANUALLY) != 0; }
   bool isExcludedFromTopology() const { return (m_flags & (IF_EXCLUDE_FROM_TOPOLOGY | IF_LOOPBACK)) != 0; }
   bool isPseudoInterface() const { return (m_flags & IF_PSEUDO) != 0; }
   bool isSubInterface() const { return m_parentInterfaceId != 0; }
   bool isPointToPoint() const;
   bool isIncludedInIcmpPoll() const { return (m_flags & IF_INCLUDE_IN_ICMP_POLL) != 0; }
   NXSL_Value *getVlanListForNXSL(NXSL_VM *vm) const;

   uint64_t getLastDownEventId() const { return m_lastDownEventId; }
   void setLastDownEventId(uint64_t id) { m_lastDownEventId = id; }

   int32_t getRequiredPollCount() const { return m_requiredPollCount; }
   void setRequiredPollCount(int32_t count) { m_requiredPollCount = count; markAsModified(MODIFY_INTERFACE_PROPERTIES); }

   void setMacAddress(const MacAddress& macAddr, bool updateMacDB);
   void setIpAddress(const InetAddress& addr);
   void addIpAddress(const InetAddress& addr);
   void deleteIpAddress(InetAddress addr);
   void clearIpAddresses();
   void setBridgePortNumber(uint32_t bpn)
   {
      m_bridgePortNumber = bpn;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setPhysicalLocation(const InterfacePhysicalLocation& location);

   void setPhysicalPortFlag(bool isPhysical)
   {
      LockGuard lockGuard(m_mutexProperties);
      if (isPhysical)
         m_flags |= IF_PHYSICAL_PORT;
      else
         m_flags &= ~IF_PHYSICAL_PORT;
      setModified(MODIFY_COMMON_PROPERTIES);
   }

   void setManualCreationFlag(bool isManual)
   {
      LockGuard lockGuard(m_mutexProperties);
      if (isManual)
         m_flags |= IF_CREATED_MANUALLY;
      else
         m_flags &= ~IF_CREATED_MANUALLY;
      setModified(MODIFY_COMMON_PROPERTIES);
   }

   void setPeer(Node *node, Interface *iface, LinkLayerProtocol protocol, bool reflection);
   void setPeer(AccessPoint *ap, LinkLayerProtocol protocol);
   void clearPeer();
   bool clearExpiredPeerData(uint32_t maxAgeSeconds);

   void setDescription(const TCHAR *description)
   {
      LockGuard lockGuard(m_mutexProperties);
      m_description = description;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }

   void setIfName(const TCHAR *ifName)
   {
      LockGuard lockGuard(m_mutexProperties);
      m_ifName = ifName;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }

   void setIfAlias(const TCHAR *ifAlias)
   {
      LockGuard lockGuard(m_mutexProperties);
      m_ifAlias = ifAlias;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }

   void setExcludeFromTopology(bool excluded);
   void setIncludeInIcmpPoll(bool included);
   void setNetMask(const InetAddress& addr);
   void setMTU(uint32_t mtu)
   {
      m_mtu = mtu;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setSpeed(uint64_t speed)
   {
      m_speed = speed;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setMaxSpeed(uint64_t speed)
   {
      m_maxSpeed = speed;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setIfType(uint32_t type)
   {
      m_type = type;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setIfTableSuffix(int len, const uint32_t *suffix)
   {
      LockGuard lockGuard(m_mutexProperties);
      MemFree(m_ifTableSuffix);
      m_ifTableSuffixLen = len;
      m_ifTableSuffix = (len > 0) ? MemCopyArray(suffix, len) : nullptr;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setParentInterface(uint32_t parentInterfaceId)
   {
      m_parentInterfaceId = parentInterfaceId;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   void setAggregateInterface(uint32_t aggregateInterfaceId)
   {
      LockGuard lockGuard(m_mutexProperties);
      if (m_aggregateInterfaceId != aggregateInterfaceId)
      {
         m_aggregateInterfaceId = aggregateInterfaceId;
         setModified(MODIFY_INTERFACE_PROPERTIES);
      }
   }
   void setExpectedState(int state)
   {
      lockProperties();
      setExpectedStateInternal(state);
      unlockProperties();
   }
   void setInboundUtilization(int32_t u) { m_inboundUtilization = u; }
   void setOutboundUtilization(int32_t u) { m_outboundUtilization = u; }

   void setOSPFInformation(const OSPFInterface& ospfInterface);
   void clearOSPFInformation();

   void expandName(const TCHAR *originalName, TCHAR *expandedName);

   void updateVlans(IntegerArray<uint32_t> *vlans);
   void updateZoneUIN();

   uint32_t wakeUp();

   void statusPoll(PollOutputWriter *output, ObjectQueue<Event> *eventQueue, Cluster *cluster, SNMP_Transport *snmpTransport, bool agentReachable);
};

/**
 * Network service class
 */
class NXCORE_EXPORTABLE NetworkService : public NetObj
{
private:
   typedef NetObj super;

protected:
   int m_serviceType;   // SSH, POP3, etc.
   weak_ptr<Node> m_hostNode;    // Pointer to node object which hosts this service
   uint32_t m_pollerNode; // ID of node object which is used for polling
                          // If 0, m_pHostNode->m_dwPollerNode will be used
   uint16_t m_proto;        // Protocol (TCP, UDP, etc.)
   uint16_t m_port;         // TCP or UDP port number
   InetAddress m_ipAddress;
   TCHAR *m_request;  // Service-specific request
   TCHAR *m_response; // Service-specific expected response
   int m_pendingStatus;
   uint32_t m_pollCount;
   uint32_t m_requiredPollCount;
   uint32_t m_responseTime;  // Response time from last poll

   virtual void onObjectDelete(const NetObj& object) override;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

public:
   static bool validateAttributes(const NXCPMessage& msg);
   static bool validateAttributes(json_t *json);

   NetworkService();
   NetworkService(int iServiceType, WORD wProto, WORD wPort,
                  TCHAR *pszRequest, TCHAR *pszResponse,
                  shared_ptr<Node> hostNode = shared_ptr<Node>(), uint32_t pollerNode = 0);
   virtual ~NetworkService();

   virtual int getObjectClass() const override { return OBJECT_NETWORKSERVICE; }

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   void saveStateBeforeMaintenance();
   void generateEventsAfterMaintenace();

   void statusPoll(PollOutputWriter *output, const shared_ptr<Node>& pollerNode, ObjectQueue<Event> *eventQueue);

   uint32_t getResponseTime() const { return m_responseTime; }
};

/**
 * VPN connector class
 */
class NXCORE_EXPORTABLE VPNConnector : public NetObj
{
private:
   typedef NetObj super;

protected:
   uint32_t m_dwPeerGateway;        // Object ID of peer gateway
   ObjectArray<InetAddress> *m_localNetworks;
   ObjectArray<InetAddress> *m_remoteNetworks;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   shared_ptr<Node> getParentNode() const;

public:
   VPNConnector();
   VPNConnector(bool hidden);
   virtual ~VPNConnector();

   virtual int getObjectClass() const override { return OBJECT_VPNCONNECTOR; }

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   bool isLocalAddr(const InetAddress& addr) const;
   bool isRemoteAddr(const InetAddress& addr) const;
   uint32_t getPeerGatewayId() const { return m_dwPeerGateway; }
   InetAddress getPeerGatewayAddr() const;
};

/**
 * Reset poll timers for all objects
 */
void ResetObjectPollTimers(const shared_ptr<ScheduledTaskParameters>& parameters);

/**
 * Poll timers reset task
 */
#define DCT_RESET_POLL_TIMERS_TASK_ID _T("System.ResetPollTimers")

#define pollerLock(name, output) \
   _pollerLock(); \
   m_pollOutputWriter = (output); \
   uint64_t __pollStartTime = GetCurrentTimeMs(); \
   PollState *__pollState = &m_ ##name##PollState; \

#define pollerUnlock() \
   m_pollOutputWriter = nullptr; \
   __pollState->complete(GetCurrentTimeMs() - __pollStartTime); \
   if (__pollState->isSaveNeeded()) \
      setModified(MODIFY_POLL_TIMES, true);\
   _pollerUnlock();

/**
 * Data collection proxy information structure
 */
struct ProxyInfo
{
   uint32_t proxyId;
   NXCPMessage *msg;
   uint32_t baseInfoFieldId;
   uint32_t extraInfoFieldId; // Separate field set is needed to keep compatibility with older agents
   uint32_t count;
   uint32_t nodeInfoFieldId;
   uint32_t nodeInfoCount;
};

/**
 * Geolocation control mode for objects
 */
enum GeoLocationControlMode
{
   GEOLOCATION_NO_CONTROL = 0,
   GEOLOCATION_RESTRICTED_AREAS = 1,
   GEOLOCATION_ALLOWED_AREAS = 2
};

/**
 * Common base class for all objects capable of collecting data
 */
class NXCORE_EXPORTABLE DataCollectionTarget : public DataCollectionOwner, public Pollable
{
private:
   typedef DataCollectionOwner super;

protected:
   IntegerArray<uint32_t> m_deletedItems;
   IntegerArray<uint32_t> m_deletedTables;
   StringMap m_scriptErrorReports;
   GeoLocationControlMode m_geoLocationControlMode;
   IntegerArray<uint32_t> m_geoAreas;
   bool m_geoLocationRestrictionsViolated;
   bool m_instanceDiscoveryPending;
   uint32_t m_webServiceProxy;
   atomic<double> m_proxyLoadFactor;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlockedEssential(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void onDataCollectionLoad() override;
   virtual void onDataCollectionChange() override;
   virtual void onInstanceDiscoveryChange() override;
   virtual bool isDataCollectionDisabled();

   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

   virtual void populateInternalCommunicationTopologyMap(NetworkMapObjectList *map, uint32_t currentObjectId, bool agentConnectionOnly, bool checkAllProxies);

   static void callPopulateInternalCommunicationTopologyMap(DataCollectionTarget *object, NetworkMapObjectList *map, uint32_t currentObjectId, bool agentConnectionOnly, bool checkAllProxies)
   {
      object->populateInternalCommunicationTopologyMap(map, currentObjectId, agentConnectionOnly, checkAllProxies);
   }

   virtual void instanceDiscoveryPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual StringMap *getInstanceList(DCObject *dco);
   virtual StringObjectMap<InstanceDiscoveryData> *discoverInstances(DCObject *root);
   void doInstanceDiscovery();
   bool updateInstances(DCObject *root, StringObjectMap<InstanceDiscoveryData> *instances);

   void updateDataCollectionTimeIntervals();

   void updateGeoLocation(const GeoLocation& geoLocation);

   shared_ptr<NetObj> objectFromParameter(const TCHAR *param) const;

   struct ScriptExecutionResult
   {
      NXSL_VM *vm; // Non-null after successful execution
      bool loaded; // true if script was successfully loaded
   };
   ScriptExecutionResult runDataCollectionScript(const TCHAR *param, DataCollectionTarget *targetObject, const shared_ptr<DCObjectInfo>& dciInfo);

   void updateContainerMembership();

   DataCollectionError queryWebService(const TCHAR *param, WebServiceRequestType queryType, TCHAR *buffer, size_t bufSize, StringList *list);

   void getItemDciValuesSummary(SummaryTable *tableDefinition, Table *tableData, uint32_t userId);
   void getTableDciValuesSummary(SummaryTable *tableDefinition, Table *tableData, uint32_t userId);

   void addProxyDataCollectionElement(ProxyInfo *info, const DCObject *dco, uint32_t primaryProxyId);
   void addProxySnmpTarget(ProxyInfo *info, const Node *node);
   void calculateProxyLoad();

   virtual void collectProxyInfo(ProxyInfo *info);
   static EnumerationCallbackResult collectProxyInfoCallback(NetObj *object, void *data);

   bool saveDCIListForCleanup(DB_HANDLE hdb);
   void loadDCIListForCleanup(DB_HANDLE hdb);

   static void parseInstanceDiscoveryTableName(const wchar_t *definition, wchar_t *tableName, wchar_t *nameColumn);

   StringMap *getInstanceListFromSourceNodeOrSelf(DCObject *dco);

public:
   DataCollectionTarget(uint32_t pollableFlags);
   DataCollectionTarget(const TCHAR *name, uint32_t pollableFlags);

   shared_ptr<DataCollectionTarget> self() { return static_pointer_cast<DataCollectionTarget>(NObject::self()); }
   shared_ptr<const DataCollectionTarget> self() const { return static_pointer_cast<const DataCollectionTarget>(NObject::self()); }

   void applyTemplates();

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual void onObjectDelete(const NetObj& object) override;

   virtual bool isDataCollectionTarget() const override;
   virtual bool isEventSource() const override;

   virtual void enterMaintenanceMode(uint32_t userId, const TCHAR *comments) override;
   virtual void leaveMaintenanceMode(uint32_t userId) override;
   virtual bool isMaintenanceApplicable() const override { return true; }

   virtual bool lockForInstanceDiscoveryPoll() override;

   virtual DataCollectionError getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size);
   virtual DataCollectionError getInternalTable(const TCHAR *name, shared_ptr<Table> *result);

   virtual uint16_t getModbusTcpPort() const { return 0; }
   virtual uint16_t getModbusUnitId() const { return 0; }

   virtual uint32_t getMetricForClient(int origin, uint32_t userId, const wchar_t *name, wchar_t *buffer, size_t size);
   virtual uint32_t getListForClient(int origin, uint32_t userId, const wchar_t *name, StringList **list);
   virtual uint32_t getTableForClient(int origin, uint32_t userId, const wchar_t *name, shared_ptr<Table> *table);

   DataCollectionError getMetricFromScript(const TCHAR *param, TCHAR *buffer, size_t bufSize, DataCollectionTarget *targetObject, const shared_ptr<DCObjectInfo>& dciInfo);
   DataCollectionError getTableFromScript(const TCHAR *param, shared_ptr<Table> *table, DataCollectionTarget *targetObject, const shared_ptr<DCObjectInfo>& dciInfo);
   DataCollectionError getStringMapFromScript(const TCHAR *param, StringMap **map, DataCollectionTarget *targetObject);

   DataCollectionError getMetricFromWebService(const TCHAR *param, TCHAR *buffer, size_t bufSize);
   DataCollectionError getListFromWebService(const TCHAR *param, StringList **list);

   virtual uint32_t getEffectiveSourceNode(DCObject *dco);
   shared_ptr<DataCollectionTarget> resolveDataSource(DCObject *dco);

   uint32_t getEffectiveWebServiceProxy();

   virtual json_t *toJson(uint32_t flags = 0) override;

   NXSL_Array *getTemplatesForNXSL(NXSL_VM *vm);

   virtual uint32_t getDataCollectionSummary(NXCPMessage *msg, bool objectTooltipOnly, bool overviewOnly, bool includeNoValueObjects, uint32_t userId) override;
   virtual uint32_t getDataCollectionSummary(json_t *values, bool objectTooltipOnly, bool overviewOnly, bool includeNoValueObjects, uint32_t userId, std::function<bool(DCObject*)> filter = nullptr) override;

   uint32_t getPerfTabDCIList(NXCPMessage *msg, uint32_t userId);
   uint32_t getPerfTabDCIList(json_t *output, uint32_t userId);
   uint32_t getTableLastValue(uint32_t dciId, uint32_t userId, NXCPMessage *msg);
   uint32_t getDciLastValue(uint32_t dciId, uint32_t userId, NXCPMessage *msg);
   uint32_t getThresholdSummary(NXCPMessage *msg, uint32_t baseId, uint32_t userId);
   int getDciThresholdSeverity(uint32_t dciId);
   void getDciValuesSummary(SummaryTable *tableDefinition, Table *tableData, uint32_t userId);
   void getTooltipLastValues(NXCPMessage *msg, uint32_t userId, uint32_t *index);
   double getProxyLoadFactor() const { return m_proxyLoadFactor.load(); }
   void findDcis(const SearchQuery &query, uint32_t userId, SharedObjectArray<DCObject> *result);

   shared_ptr<DCObject> createPushDciInstance(const wchar_t *name);

   uint64_t getCacheMemoryUsage();

   void updateDciCache();
   void updateDCItemCacheSize(uint32_t dciId);
   void reloadDCItemCache(uint32_t dciId);
   void cleanDCIData(DB_HANDLE hdb);
   void calculateDciCutoffTimes(time_t *cutoffTimeIData, time_t *cutoffTimeTData);
   bool hasV5IdataTable() const { return (m_runtimeFlags & ODF_HAS_IDATA_V5_TABLE) != 0; }
   bool hasV5TdataTable() const { return (m_runtimeFlags & ODF_HAS_TDATA_V5_TABLE) != 0; }
   void deleteV5DataTable(DB_HANDLE hdb, bool tdata, const wchar_t *reason);
   bool ensureAggregateTable(DB_HANDLE hdb, bool hourly);
   void queueItemsForPolling();
   bool processNewDCValue(const shared_ptr<DCObject>& dco, Timestamp timestamp, const wchar_t *itemValue, const shared_ptr<Table>& tableValue, bool allowPastDataPoints);
   void scheduleItemDataCleanup(uint32_t dciId);
   void scheduleTableDataCleanup(uint32_t dciId);

   bool applyTemplateItem(uint32_t templateId, DCObject *dcObject);
   void cleanDeletedTemplateItems(uint32_t templateId, const IntegerArray<uint32_t>& dciList);
   void removeTemplate(Template *templateObject, NetObj *pollTarget);
   void scheduleTemplateRemoval(Template *templateObject, NetObj *pollTarget);
   virtual void onTemplateRemove(const shared_ptr<DataCollectionOwner>& templateObject, bool removeDCI);

   shared_ptr<NetworkMapObjectList> buildInternalCommunicationTopology();

   bool isGeoAreaReferenced(uint32_t id) const;
   void removeGeoArea(uint32_t id);

   static void removeTemplate(const shared_ptr<ScheduledTaskParameters>& parameters);
};

/**
 * Mobile device system information
 */
struct MobileDeviceInfo
{
   const TCHAR *commProtocol;
   SharedString vendor;
   SharedString model;
   SharedString serialNumber;
   SharedString osName;
   SharedString osVersion;
   SharedString userId;
};

/**
 * Moile device status
 */
struct MobileDeviceStatus
{
   const wchar_t *commProtocol;
   GeoLocation geoLocation;
   int32_t altitude;
   float speed;
   int16_t direction;
   int8_t batteryLevel;
   InetAddress ipAddress;
   time_t timestamp;

   MobileDeviceStatus()
   {
      commProtocol = L"UNKNOWN";
      altitude = 0;
      speed = -1;
      direction = -1;
      batteryLevel = -1;
      timestamp = 0;
   }
};

/**
 * Mobile device class
 */
class NXCORE_EXPORTABLE MobileDevice : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   wchar_t m_commProtocol[32];
   time_t m_lastReportTime;
   SharedString m_deviceId;
   SharedString m_vendor;
   SharedString m_model;
   SharedString m_serialNumber;
   SharedString m_osName;
   SharedString m_osVersion;
   SharedString m_userId;
   int8_t m_batteryLevel;
   InetAddress m_ipAddress;
   int32_t m_altitude;
   float m_speed;
   int16_t m_direction;
   UserAuthenticationTokenHash m_tokenHash;  // Hash of agent token, valid only if token issue time is not 0
   time_t m_tokenIssueTime;                  // Issue time of agent token, 0 if token is not set

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

public:
   MobileDevice();
   MobileDevice(const TCHAR *name, const TCHAR *deviceId);
   virtual ~MobileDevice();

   shared_ptr<MobileDevice> self() { return static_pointer_cast<MobileDevice>(NObject::self()); }
   shared_ptr<const MobileDevice> self() const { return static_pointer_cast<const MobileDevice>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_MOBILEDEVICE; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   void updateSystemInfo(const MobileDeviceInfo& deviceInfo);
   void updateStatus(const MobileDeviceStatus& status);

   UserAuthenticationToken issueToken(time_t *issueTime);
   bool revokeToken();
   bool isTokenHashEqual(const BYTE *hash) const;
   time_t getTokenIssueTime() const { return GetAttributeWithLock(m_tokenIssueTime, m_mutexProperties); }

   const wchar_t *getCommProtocol() const { return m_commProtocol; }
   time_t getLastReportTime() const { return GetAttributeWithLock(m_lastReportTime, m_mutexProperties); }
   SharedString getDeviceId() const { return GetAttributeWithLock(m_deviceId, m_mutexProperties); }
   SharedString getVendor() const { return GetAttributeWithLock(m_vendor, m_mutexProperties); }
   SharedString getModel() const { return GetAttributeWithLock(m_model, m_mutexProperties); }
   SharedString getSerialNumber() const { return GetAttributeWithLock(m_serialNumber, m_mutexProperties); }
   SharedString getOsName() const { return GetAttributeWithLock(m_osName, m_mutexProperties); }
   SharedString getOsVersion() const { return GetAttributeWithLock(m_osVersion, m_mutexProperties); }
   SharedString getUserId() const { return GetAttributeWithLock(m_userId, m_mutexProperties); }
   int8_t getBatteryLevel() const { return GetAttributeWithLock(m_batteryLevel, m_mutexProperties); }
   int16_t getDirection() const { return GetAttributeWithLock(m_direction, m_mutexProperties); }
   float getSpeed() const { return GetAttributeWithLock(m_speed, m_mutexProperties); }
   int32_t getAltitude() const { return GetAttributeWithLock(m_altitude, m_mutexProperties); }

   virtual DataCollectionError getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size) override;
};

class WirelessDomain;

/**
 * Access point class
 */
class NXCORE_EXPORTABLE AccessPoint : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   uint32_t m_index;
   InetAddress m_ipAddress;
   uint32_t m_domainId;
   uint32_t m_controllerId;
   MacAddress m_macAddress;
   SharedString m_vendor;
   SharedString m_model;
   SharedString m_serialNumber;
   StructArray<RadioInterfaceInfo> m_radioInterfaces;
   AccessPointState m_apState;
   AccessPointState m_prevState;
   time_t m_gracePeriodStartTime;
   uint32_t m_peerNodeId;             // ID of ethernet peer node object, or 0 if unknown
   uint32_t m_peerInterfaceId;       // ID of ethernet peer interface object, or 0 if unknown
   LinkLayerProtocol m_peerDiscoveryProtocol;  // Protocol used to discover peer node
   time_t m_downSince;
   uint64_t m_networkLossEventId;    // SYS_NETWORK_CONN_LOST event current outage is attributed to, or 0
   uint32_t m_duplicateNodeId;       // ID of node object last reported as duplicate of this access point, or 0

   virtual void fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual StringMap *getInstanceList(DCObject *dco) override;

   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

public:
   AccessPoint();
   AccessPoint(const TCHAR *name, uint32_t index, const MacAddress& macAddr);

   shared_ptr<AccessPoint> self() { return static_pointer_cast<AccessPoint>(NObject::self()); }
   shared_ptr<const AccessPoint> self() const { return static_pointer_cast<const AccessPoint>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_ACCESSPOINT; }
   virtual InetAddress getPrimaryIpAddress() const override { return getIpAddress(); }
   virtual uint32_t getDeleteEventCode() const override;

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual DataCollectionError getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual int32_t getZoneUIN() const override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   void statusPollFromController(PollOutputWriter *output, Node *controller, SNMP_Transport *snmpTransport, WirelessControllerBridge *bridge);

   uint32_t getIndex() const { return m_index; }
   MacAddress getMacAddress() const { return GetAttributeWithLock(m_macAddress, m_mutexProperties); }
   InetAddress getIpAddress() const { return GetAttributeWithLock(m_ipAddress, m_mutexProperties); }
   bool isMyRadio(uint32_t rfIndex);
   bool isMyRadio(const BYTE *bssid);
   void getRadioName(uint32_t rfIndex, TCHAR *buffer, size_t bufSize) const;
   AccessPointState getApState() const { return m_apState; }
   uint32_t getWirelessDomainId() const { return m_domainId; }
   shared_ptr<WirelessDomain> getWirelessDomain() const { return static_pointer_cast<WirelessDomain>(FindObjectById(m_domainId, OBJECT_WIRELESSDOMAIN)); }
   String getWirelessDomainName() const;
   uint32_t getControllerId() const { return m_controllerId; }
   shared_ptr<Node> getController() const { return static_pointer_cast<Node>(FindObjectById(m_controllerId, OBJECT_NODE)); }
   String getControllerName() const;
   bool isIncludedInIcmpPoll() const { return (m_flags & APF_INCLUDE_IN_ICMP_POLL) ? true : false; }
   SharedString getVendor() const { return GetAttributeWithLock(m_vendor, m_mutexProperties); }
   SharedString getModel() const { return GetAttributeWithLock(m_model, m_mutexProperties); }
   SharedString getSerialNumber() const { return GetAttributeWithLock(m_serialNumber, m_mutexProperties); }
   std::vector<MacAddress> getRadioBSSID() const;
   NXSL_Value *getRadioInterfacesForNXSL(NXSL_VM *vm) const;
   json_t *getRadioInterfacesAsJson() const;
   time_t getGracePeriodStartTime() const { return m_gracePeriodStartTime; }
   uint32_t getPeerNodeId() const { return m_peerNodeId; }
   uint32_t getPeerInterfaceId() const { return m_peerInterfaceId; }
   LinkLayerProtocol getPeerDiscoveryProtocol() const { return m_peerDiscoveryProtocol; }
   time_t getDownSince() const { return m_downSince; }
   uint64_t getNetworkLossEventId() const { return m_networkLossEventId; }
   void setNetworkLossEventId(uint64_t eventId) { m_networkLossEventId = eventId; }

   ObjectArray<WirelessStationInfo> *getWirelessStations() const;
   NXSL_Value *getWirelessStationsForNXSL(NXSL_VM *vm) const;
   bool writeWsListToMessage(NXCPMessage *msg) const;

   void attachToDomain(uint32_t domainId, uint32_t controllerId);
   void setIpAddress(const InetAddress& addr);
   shared_ptr<Node> resolveDuplicateNode(bool deleteDuplicate);
   void updateRadioInterfaces(const StructArray<RadioInterfaceInfo>& ri);
   void updateInfo(const TCHAR *vendor, const TCHAR *model, const TCHAR *serialNumber);
   void updateState(AccessPointState state);
   void markAsDisappeared();
   void unmarkAsDisappeared()
   {
      m_gracePeriodStartTime = 0;
      setModified(MODIFY_AP_PROPERTIES, false);
   }

   void setPeer(Node *node, Interface *iface, LinkLayerProtocol protocol);
   void clearPeer();
};

/**
 * Cluster class
 */
class NXCORE_EXPORTABLE Cluster : public DataCollectionTarget, public AutoBindTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   uint32_t m_clusterType;
   ObjectArray<InetAddress> m_syncNetworks;
   uint32_t m_dwNumResources;
   CLUSTER_RESOURCE *m_pResourceList;
   int32_t m_zoneUIN;
   std::atomic<int32_t> m_removeDCIOnDelete;  // word-sized: 16-bit CAS not available on all POWER targets

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   virtual void onDataCollectionChange() override;
   virtual StringObjectMap<InstanceDiscoveryData> *discoverInstances(DCObject *root) override;
   uint32_t getResourceOwnerInternal(uint32_t id, const TCHAR *name);

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   Cluster();
   Cluster(const TCHAR *pszName, int32_t zoneUIN);
   virtual ~Cluster();

   shared_ptr<Cluster> self() { return static_pointer_cast<Cluster>(NObject::self()); }
   shared_ptr<const Cluster> self() const { return static_pointer_cast<const Cluster>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CLUSTER; }
   virtual uint32_t getDeleteEventCode() const override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool showThresholdSummary() const override;
   virtual bool isContainerObject() const override { return true; }
   virtual bool isDCIChangeProcessingDeferred() const override { return true; }
   virtual void prepareForDeletion() override;

   virtual void enterMaintenanceMode(uint32_t userId, const TCHAR *comments) override;
   virtual void leaveMaintenanceMode(uint32_t userId) override;

   virtual void onTemplateRemove(const shared_ptr<DataCollectionOwner>& templateObject, bool removeDCI) override;
   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;
   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }
   virtual json_t *toJson(uint32_t flags = 0) override;

   bool isSyncAddr(const InetAddress& addr);
   bool isVirtualAddr(const InetAddress& addr);
   bool isResourceOnNode(uint32_t resourceId, uint32_t nodeId);
   uint32_t getResourceOwner(uint32_t resourceId) { return getResourceOwnerInternal(resourceId, nullptr); }
   uint32_t getResourceOwner(const TCHAR *resourceName) { return getResourceOwnerInternal(0, resourceName); }

   uint32_t collectAggregatedData(const DCItem& dci, TCHAR *buffer);
   uint32_t collectAggregatedData(const DCTable& dci, shared_ptr<Table> *result);
   void onMemberInstancesChange();

   NXSL_Value *getNodesForNXSL(NXSL_VM *vm);
   bool addNode(const shared_ptr<Node>& node);
   void removeNode(const shared_ptr<Node>& node);
   void changeZone(uint32_t newZoneUIN);

   void setRemoveDCIOnDelete(bool removeDCI)
   {
      int32_t expected = -1;
      m_removeDCIOnDelete.compare_exchange_strong(expected, removeDCI ? 1 : 0);
   }
};

/**
 * Rack orientation
 */
enum RackOrientation
{
   FILL = 0,
   FRONT = 1,
   REAR = 2
};

/**
 * References to an object's physical placement properties. Node and Chassis own the same
 * property set under different member names and share no common base class that holds it,
 * so the shared read and write code addresses the owner's members through this structure.
 */
struct PhysicalPlacementRef
{
   uint32_t *containerId;
   int16_t *position;
   int16_t *height;
   RackOrientation *orientation;
   uuid *imageFront;
   uuid *imageRear;
};

/**
 * Serialize physical placement property group.
 */
json_t NXCORE_EXPORTABLE *PhysicalPlacementToJson(const PhysicalPlacementRef& placement);

/**
 * Apply physical placement property group as JSON merge-patch. Keys present in the document
 * are applied, omitted keys are left untouched, and null clears. Nothing is written to the
 * target unless every field validates. Set allowChassisContainer for objects that can be
 * placed inside a chassis as well as a rack. The object being placed is used to reject a
 * container that is one of its own descendants with RCC_OBJECT_LOOP. Must be called with the
 * caller's property lock released (takes child list locks).
 */
uint32_t NXCORE_EXPORTABLE ModifyPhysicalPlacementFromJson(json_t *group, const NetObj *object, const PhysicalPlacementRef& placement, bool allowChassisContainer);

/**
 * Copy the fields whose keys are present in the physical placement group from staged to target.
 * Fields the group does not mention are left untouched in target, so a concurrent change made while
 * the staged copy was validated without the property lock is not overwritten.
 * Returns true if at least one target field was changed.
 */
bool NXCORE_EXPORTABLE CommitPhysicalPlacement(json_t *group, const PhysicalPlacementRef& staged, const PhysicalPlacementRef& target);

/**
 * Check that a device of given height placed at given rack unit fits inside the rack.
 */
bool NXCORE_EXPORTABLE IsValidRackExtent(int position, int height, int rackHeight, bool topBottomNumbering);

/**
 * Serialize chassis placement geometry into the <placement> XML document format.
 * Returns a MemAlloc'ed UTF-8 string; caller takes ownership.
 */
char NXCORE_EXPORTABLE *ChassisPlacementToXml(json_t *placement);

/**
 * Validate the type of every key in a chassis placement geometry document without
 * mutating anything. Returns RCC_SUCCESS or RCC_INVALID_ARGUMENT.
 */
uint32_t NXCORE_EXPORTABLE ValidateChassisPlacementJson(json_t *placement);

/**
 * Chassis (represents physical chassis)
 */
class NXCORE_EXPORTABLE Chassis : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   uint32_t m_controllerId;
   int16_t m_rackHeight;
   int16_t m_rackPosition;
   uint32_t m_rackId;
   uuid m_rackImageFront;
   uuid m_rackImageRear;
   RackOrientation m_rackOrientation;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;
   virtual void updateFlags(uint32_t flags, uint32_t mask) override;

   virtual void onObjectDelete(const NetObj& object) override;

   virtual void onDataCollectionChange() override;
   virtual void collectProxyInfo(ProxyInfo *info) override;

   uint32_t modifyPhysicalPlacementLocked(json_t *group, bool *changed);
   void updateRackBinding();
   void updateControllerBinding();

public:
   Chassis();
   Chassis(const TCHAR *name, uint32_t controllerId);
   virtual ~Chassis();

   shared_ptr<Chassis> self() { return static_pointer_cast<Chassis>(NObject::self()); }
   shared_ptr<const Chassis> self() const { return static_pointer_cast<const Chassis>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CHASSIS; }
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual void postLoad() override;
   virtual bool showThresholdSummary() const override;
   virtual uint32_t getEffectiveSourceNode(DCObject *dco) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
   virtual int getRackPlacement(json_t *element) const override;

   json_t *getChassisLayout(uint32_t userId);

   uint32_t getControllerId() const { return m_controllerId; }
   uint32_t getRackId() const { return m_rackId; }
   int16_t getRackHeight() const { return m_rackHeight; }
   uuid getRackImageFront() const { return GetAttributeWithLock(m_rackImageFront, m_mutexProperties); }
   uuid getRackImageRear() const { return GetAttributeWithLock(m_rackImageRear, m_mutexProperties); }
   RackOrientation getRackOrientation() const { return m_rackOrientation; }
   int16_t getRackPosition() const { return m_rackPosition; }
   bool bindUnderController() { return (m_flags & CHF_BIND_UNDER_CONTROLLER) ? true : false; }

   void setBindUnderController(bool doBind);
   uint32_t modifyPhysicalPlacement(json_t *group, bool *changed);
};

/**
 * Sensor device class
 */
enum SensorDeviceClass
{
   SENSOR_OTHER = 0,
   SENSOR_UPS = 1,
   SENSOR_WATER_METER = 2,
   SENSOR_ELECTRICITY_METER = 3,
   SENSOR_TEMPERATURE = 4,
   SENSOR_HUMIDITY = 5,
   SENSOR_TEMPERATURE_HUMIDITY = 6,
   SENSOR_CO2 = 7,
   SENSOR_POWER_SUPPLY = 8,
   SENSOR_CURRENT = 9,
   SENSOR_WATER_LEAK = 10,
   SENSOR_SMOKE = 11,
   SENSOR_MAX_DEVICE_CLASS
};

/**
 * Convert integer to valid sensor device class value
 */
static inline SensorDeviceClass SensorDeviceClassFromInt(int n)
{
   return ((n >= 0) && (n < SENSOR_MAX_DEVICE_CLASS)) ? static_cast<SensorDeviceClass>(n) : SENSOR_OTHER;
}

/**
 * Get symbolic name of sensor device class (lowercase, e.g. "water_meter")
 */
const char NXCORE_EXPORTABLE *SensorDeviceClassName(SensorDeviceClass deviceClass);

/**
 * Mobile device class
 */
class NXCORE_EXPORTABLE Sensor : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   SensorDeviceClass m_deviceClass; // Internal device class - UPS, meter, etc.
   uint32_t m_gatewayNodeId;
   uint16_t m_modbusUnitId;
   uint32_t m_bacnetDeviceInstance;   // BACNET_WILDCARD_INSTANCE if not set
   uint32_t m_capabilities;
   MacAddress m_macAddress;
   SharedString m_deviceAddress;
   SharedString m_vendor;
   SharedString m_model;
   SharedString m_serialNumber;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;

   virtual StringMap *getInstanceList(DCObject *dco) override;

   virtual void populateInternalCommunicationTopologyMap(NetworkMapObjectList *map, uint32_t currentObjectId, bool agentConnectionOnly, bool checkAllProxies) override;

   bool confPollModbus();
   bool confPollBACnet();
   DataCollectionError readBACnetProperty(const wchar_t *reference, wchar_t *buffer, size_t size);

public:
   Sensor();
   Sensor(const wchar_t *name, const NXCPMessage& request);
   Sensor(const wchar_t *name, json_t *json);
   Sensor(const wchar_t *name, SensorDeviceClass deviceClass, uint32_t gatewayNodeId, uint16_t modbusUnitId, uint32_t bacnetDeviceInstance);
   virtual ~Sensor();

   shared_ptr<Sensor> self() { return static_pointer_cast<Sensor>(NObject::self()); }
   shared_ptr<const Sensor> self() const { return static_pointer_cast<const Sensor>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_SENSOR; }
   virtual uint32_t getDeleteEventCode() const override;

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual void prepareForDeletion() override;

   virtual uint32_t getEffectiveSourceNode(DCObject *dco) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual uint16_t getModbusUnitId() const override { return m_modbusUnitId; }
   uint32_t getBACnetDeviceInstance() const { return m_bacnetDeviceInstance; }

   SensorDeviceClass getDeviceClass() const { return m_deviceClass; }
   uint32_t getGatewayNodeId() const { return m_gatewayNodeId; }
   uint32_t getSourceNodeForOrigin(int origin) const;
   uint32_t getCapabilities() const { return m_capabilities; }
   const MacAddress getMacAddress() const { return GetAttributeWithLock(m_macAddress, m_mutexProperties); }
   SharedString getDeviceAddress() const { return GetAttributeWithLock(m_deviceAddress, m_mutexProperties); }
   SharedString getVendor() const { return GetAttributeWithLock(m_vendor, m_mutexProperties); }
   SharedString getModel() const { return GetAttributeWithLock(m_model, m_mutexProperties); }
   SharedString getSerialNumber() const { return GetAttributeWithLock(m_serialNumber, m_mutexProperties); }

   bool isModbusSupported() const { return is_bit_set(m_capabilities, SC_IS_MODBUS); }
   bool isBACnetSupported() const { return is_bit_set(m_capabilities, SC_IS_BACNET); }

   DataCollectionError getMetricFromModbus(const TCHAR *metric, TCHAR *buffer, size_t size);
   DataCollectionError getMetricFromBACnet(const wchar_t *metric, wchar_t *buffer, size_t size);

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Cloud domain class
 */
class NXCORE_EXPORTABLE CloudDomain : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   SharedString m_connectorName;
   char *m_credentials;
   json_t *m_parsedCredentials;
   SharedString m_discoveryFilter;
   int16_t m_removalPolicy;
   uint32_t m_gracePeriod;
   int16_t m_lastDiscoveryStatus;
   time_t m_lastDiscoveryTime;
   std::string m_lastDiscoveryMessage;

   void parseCredentials();

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   CloudDomain();
   CloudDomain(const wchar_t *name, const NXCPMessage& request);
   CloudDomain(const wchar_t *name, json_t *json);
   virtual ~CloudDomain();

   shared_ptr<CloudDomain> self() { return static_pointer_cast<CloudDomain>(NObject::self()); }
   shared_ptr<const CloudDomain> self() const { return static_pointer_cast<const CloudDomain>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CLOUDDOMAIN; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual void prepareForDeletion() override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   SharedString getConnectorName() const { return GetAttributeWithLock(m_connectorName, m_mutexProperties); }
   json_t *getCredentials() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return (m_parsedCredentials != nullptr) ? json_deep_copy(m_parsedCredentials) : nullptr;
   }
   int16_t getRemovalPolicy() const { return m_removalPolicy; }
   uint32_t getGracePeriod() const { return m_gracePeriod; }
   int16_t getLastDiscoveryStatus() const { return m_lastDiscoveryStatus; }
   time_t getLastDiscoveryTime() const { return m_lastDiscoveryTime; }

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Resource class
 */
class NXCORE_EXPORTABLE Resource : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   uint32_t m_parentId;
   SharedString m_cloudResourceId;
   std::string m_resourceType;
   std::string m_region;
   int16_t m_resourceState;
   std::string m_providerState;
   uint32_t m_linkedNodeId;
   StringMap *m_tags;
   std::string m_accountId;
   time_t m_lastDiscoveryTime;
   std::string m_connectorData;
   weak_ptr<CloudDomain> m_ownerDomain;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   Resource();
   virtual ~Resource();

   shared_ptr<Resource> self() { return static_pointer_cast<Resource>(NObject::self()); }
   shared_ptr<const Resource> self() const { return static_pointer_cast<const Resource>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_RESOURCE; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual void postLoad() override;
   virtual void prepareForDeletion() override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

   SharedString getCloudResourceId() const { return GetAttributeWithLock(m_cloudResourceId, m_mutexProperties); }
   std::string getResourceType() const { return GetAttributeWithLock(m_resourceType, m_mutexProperties); }
   std::string getRegion() const { return GetAttributeWithLock(m_region, m_mutexProperties); }
   int16_t getResourceState() const { return m_resourceState; }
   std::string getProviderState() const { return GetAttributeWithLock(m_providerState, m_mutexProperties); }
   uint32_t getParentDomainOrResourceId() const { return m_parentId; }
   uint32_t getLinkedNodeId() const { return m_linkedNodeId; }
   std::string getAccountId() const { return GetAttributeWithLock(m_accountId, m_mutexProperties); }
   time_t getLastDiscoveryTime() const { return m_lastDiscoveryTime; }
   const StringMap *getTags() const { return m_tags; }

   void updateFromDiscovery(const ResourceDescriptor *desc, uint32_t parentId);
   void updateState(int16_t newState, const char *providerState);
   void setLinkedNodeId(uint32_t nodeId);
   void setOwnerDomain(const shared_ptr<CloudDomain>& domain) { m_ownerDomain = domain; }
   shared_ptr<CloudDomain> getOwnerDomain() const { return m_ownerDomain.lock(); }

   DataCollectionError getMetricFromCloudConnector(const wchar_t *metric, wchar_t *buffer, size_t size);

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Traffic observer class - represents one external traffic analysis instance
 */
class NXCORE_EXPORTABLE TrafficObserver : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   SharedString m_connectorName;
   char *m_credentials;
   json_t *m_parsedCredentials;
   int32_t m_zoneUIN;            // >= 0 = specific zone for host matching, -1 = match in all zones
   uint32_t m_linkedNodeId;      // node representing the analyzer itself (0 = not linked)
   int16_t m_removalPolicy;
   uint32_t m_gracePeriod;
   char *m_syncConfig;
   int16_t m_lastDiscoveryStatus;
   time_t m_lastDiscoveryTime;
   std::string m_lastDiscoveryMessage;
   int16_t m_connectionState;    // runtime state, not persisted
   std::string m_backendProduct;
   std::string m_backendVersion;
   std::string m_backendEdition;
   uint64_t m_capabilities;
   bool m_capabilitiesKnown;     // capability set read from the backend since server start (guarded by properties lock)
   time_t m_aliasSyncLastRun;    // host alias sync status - runtime state, not persisted
   uint32_t m_aliasSyncRecords;
   uint32_t m_aliasSyncErrors;
   bool m_aliasSyncReset;        // connector or credentials changed - pushed aliases refer to another backend (guarded by properties lock)
   Mutex m_aliasSyncMutex;       // one host alias sync run at a time; guards m_pushedAliases and m_aliasFullSyncTime
   StringMap m_pushedAliases;    // host key -> alias pushed to the backend by successful runs
   time_t m_aliasFullSyncTime;   // time of last successful full push

   void parseCredentials();
   void setCredentials(char *credentials, TrafficConnectorInterface *connector);
   json_t *sanitizedCredentials(TrafficConnectorInterface *connector) const;
   void updateBackendInfo(const TrafficBackendInfo& info);
   void updateCapabilities(uint64_t capabilities);
   void readCapabilities(TrafficConnectorInterface *connector, json_t *credentials, const wchar_t *pollName);
   void updateConnectionState(int16_t newState, const wchar_t *details);
   bool isHostAliasSyncEnabled(uint32_t *interval) const;
   void syncHostAliases();

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   TrafficObserver();
   TrafficObserver(const wchar_t *name, const NXCPMessage& request);
   TrafficObserver(const wchar_t *name, json_t *json);
   virtual ~TrafficObserver();

   shared_ptr<TrafficObserver> self() { return static_pointer_cast<TrafficObserver>(NObject::self()); }
   shared_ptr<const TrafficObserver> self() const { return static_pointer_cast<const TrafficObserver>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_TRAFFICOBSERVER; }
   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual void prepareForDeletion() override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

   SharedString getConnectorName() const { return GetAttributeWithLock(m_connectorName, m_mutexProperties); }
   json_t *getCredentials() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return (m_parsedCredentials != nullptr) ? json_deep_copy(m_parsedCredentials) : nullptr;
   }
   uint32_t getLinkedNodeId() const { return m_linkedNodeId; }
   int16_t getRemovalPolicy() const { return m_removalPolicy; }
   uint32_t getGracePeriod() const { return m_gracePeriod; }
   int16_t getLastDiscoveryStatus() const { return m_lastDiscoveryStatus; }
   time_t getLastDiscoveryTime() const { return m_lastDiscoveryTime; }
   int16_t getConnectionState() const { return m_connectionState; }
   uint64_t getCapabilities() const { return m_capabilities; }
   std::string getBackendProduct() const { return GetAttributeWithLock(m_backendProduct, m_mutexProperties); }
   std::string getBackendVersion() const { return GetAttributeWithLock(m_backendVersion, m_mutexProperties); }
   std::string getBackendEdition() const { return GetAttributeWithLock(m_backendEdition, m_mutexProperties); }

   DataCollectionError getMetricFromConnector(const wchar_t *metric, wchar_t *buffer, size_t size);

   void runConfigSync(bool force);

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Observation point class - represents one monitored interface / observation point of a traffic observer
 */
class NXCORE_EXPORTABLE ObservationPoint : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   uint32_t m_observerId;
   std::string m_externalId;     // connector-side point identity (UTF-8)
   std::string m_pointType;
   bool m_inScope;
   int32_t m_zoneUIN;            // -1 = inherit from observer, >= 0 = explicit zone
   uint32_t m_samplingRate;      // 0 = unknown, 1 = unsampled, N = 1:N sampling
   std::string m_localNetworks;  // comma-separated CIDR list as reported by the analyzer
   int16_t m_pointState;
   std::string m_providerState;
   time_t m_lastDiscoveryTime;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromMessageInternalStage2(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;
   virtual uint32_t modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   ObservationPoint();
   virtual ~ObservationPoint();

   shared_ptr<ObservationPoint> self() { return static_pointer_cast<ObservationPoint>(NObject::self()); }
   shared_ptr<const ObservationPoint> self() const { return static_pointer_cast<const ObservationPoint>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_OBSERVATIONPOINT; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual void postLoad() override;
   virtual void prepareForDeletion() override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

   uint32_t getObserverId() const { return m_observerId; }
   std::string getExternalId() const { return GetAttributeWithLock(m_externalId, m_mutexProperties); }
   std::string getPointType() const { return GetAttributeWithLock(m_pointType, m_mutexProperties); }
   bool isInScope() const { return m_inScope; }
   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }
   int32_t getEffectiveZoneUIN() const;
   uint32_t getSamplingRate() const { return m_samplingRate; }
   std::string getLocalNetworks() const { return GetAttributeWithLock(m_localNetworks, m_mutexProperties); }
   int16_t getPointState() const { return m_pointState; }
   std::string getProviderState() const { return GetAttributeWithLock(m_providerState, m_mutexProperties); }
   time_t getLastDiscoveryTime() const { return m_lastDiscoveryTime; }

   void updateFromDiscovery(const ObservationPointDescriptor *desc, uint32_t observerId);
   void updateState(int16_t newState, const char *providerState);
   shared_ptr<TrafficObserver> getOwner() const;

   DataCollectionError getMetricFromConnector(const wchar_t *metric, wchar_t *buffer, size_t size);
   DataCollectionError getTableFromConnector(const wchar_t *metric, shared_ptr<Table> *table, uint32_t userId);

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Observation-point-to-node host match record (populated by the host matching pass)
 */
struct ObservationPointHostRecord
{
   uint32_t pointId;
   char hostKey[128];
   InetAddress ipAddr;
   int32_t vlan;
   uint32_t nodeId;
   time_t firstSeen;
   time_t lastSeen;
};

/**
 * Traffic observer host record index and host-level data serving
 */
void LoadObservationPointHosts();
void RunObservationPointHostMatching(ObservationPoint *point);
void DropObservationPointHosts(uint32_t pointId);
void DropNodeObservationRecords(uint32_t nodeId);
void AgeObservationPointHosts(DB_HANDLE hdb, time_t cycleStartTime);
unique_ptr<ObjectArray<ObservationPointHostRecord>> NXCORE_EXPORTABLE GetObservationPointHostsForNode(uint32_t nodeId);
unique_ptr<ObjectArray<ObservationPointHostRecord>> NXCORE_EXPORTABLE GetObservationPointMatchedHosts(uint32_t pointId);
void NXCORE_EXPORTABLE GetObservationPointIdsForNode(uint32_t nodeId, IntegerArray<uint32_t> *pointIds);
bool NXCORE_EXPORTABLE IsNodeObserved(uint32_t nodeId);
uint64_t NXCORE_EXPORTABLE NodeCapabilityFromName(const char *name);
uint32_t NXCORE_EXPORTABLE GetObservationPointActiveHosts(ObservationPoint *point, uint32_t userId, shared_ptr<Table> *table);
DataCollectionError NXCORE_EXPORTABLE GetObservationPointHostMetric(Node *node, const wchar_t *name, wchar_t *buffer, size_t size);
DataCollectionError NXCORE_EXPORTABLE GetObservationPointHostTable(Node *node, const wchar_t *name, shared_ptr<Table> *table, uint32_t userId);
uint32_t NXCORE_EXPORTABLE GetObservationPointHostPeers(ObservationPoint *point, const char *hostKey, uint32_t userId, shared_ptr<Table> *table);
uint32_t NXCORE_EXPORTABLE GetTrafficTimeseries(NetObj *object, const wchar_t *instance, const wchar_t *metric, time_t from, time_t to,
      uint32_t maxPoints, shared_ptr<Table> *table);
void NXCORE_EXPORTABLE AnnotateTrafficTable(uint32_t pointId, Table *table, uint32_t userId);
DataCollectionError NXCORE_EXPORTABLE GetNodeObservationPointsTable(Node *node, shared_ptr<Table> *table);

class Subnet;
struct ProxyInfo;

/**
 * Node subtypes
 */
enum NodeType
{
   NODE_TYPE_UNKNOWN = 0,
   NODE_TYPE_PHYSICAL = 1,
   NODE_TYPE_VIRTUAL = 2,
   NODE_TYPE_CONTROLLER = 3,
   NODE_TYPE_CONTAINER = 4
};

/**
 * Node agent compression modes
 */
enum NodeAgentCompressionMode
{
   NODE_AGENT_COMPRESSION_DEFAULT = 0,
   NODE_AGENT_COMPRESSION_ENABLED = 1,
   NODE_AGENT_COMPRESSION_DISABLED = 2
};

/**
 * Routing loop event information
 */
class RoutingLoopEvent
{
private:
   InetAddress m_address;
   uint32_t m_nodeId;
   uint64_t m_eventId;

public:
   RoutingLoopEvent(const InetAddress& address, uint32_t nodeId, uint64_t eventId)
   {
      m_address = address;
      m_nodeId = nodeId;
      m_eventId = eventId;
   }

   const InetAddress& getAddress() const { return m_address; }
   uint32_t getNodeId() const { return m_nodeId; }
   uint64_t getEventId() const { return m_eventId; }
};

/**
 * Proxy types
 */
enum ProxyType
{
   SNMP_PROXY = 0,
   SENSOR_PROXY,
   ZONE_PROXY,
   ETHERNET_IP_PROXY,
   WEB_SERVICE_PROXY,
   MODBUS_PROXY,
   ICMP_PROXY,
   SMCLP_PROXY,
   NETCONF_PROXY,
   BACNET_PROXY,
   MAX_PROXY_TYPE
};

/**
 * Duplicate check result
 */
enum DuplicateCheckResult
{
   NO_DUPLICATES,
   REMOVE_THIS,
   REMOVE_OTHER
};

/**
 * ICMP statistic function
 */
enum class IcmpStatFunction
{
   LAST,
   MIN,
   MAX,
   AVERAGE,
   LOSS,
   JITTER
};

/**
 * Reason of network path check failure
 */
enum class NetworkPathFailureReason
{
   NONE = 0,
   ROUTER_DOWN = 1,
   SWITCH_DOWN = 2,
   WIRELESS_AP_DOWN = 3,
   PROXY_NODE_DOWN = 4,
   PROXY_AGENT_UNREACHABLE = 5,
   VPN_TUNNEL_DOWN = 6,
   ROUTING_LOOP = 7,
   INTERFACE_DISABLED = 8,
   AGENT_TUNNEL_DOWN = 9
};

/**
 * Get failure reason enum value from int
 */
static inline NetworkPathFailureReason NetworkPathFailureReasonFromInt(int32_t i)
{
   switch(i)
   {
      case 1: return NetworkPathFailureReason::ROUTER_DOWN;
      case 2: return NetworkPathFailureReason::SWITCH_DOWN;
      case 3: return NetworkPathFailureReason::WIRELESS_AP_DOWN;
      case 4: return NetworkPathFailureReason::PROXY_NODE_DOWN;
      case 5: return NetworkPathFailureReason::PROXY_AGENT_UNREACHABLE;
      case 6: return NetworkPathFailureReason::VPN_TUNNEL_DOWN;
      case 7: return NetworkPathFailureReason::ROUTING_LOOP;
      case 8: return NetworkPathFailureReason::INTERFACE_DISABLED;
      case 9: return NetworkPathFailureReason::AGENT_TUNNEL_DOWN;
      default: return NetworkPathFailureReason::NONE;
   }
}

/**
 * Result of network path check
 */
struct NXCORE_EXPORTABLE NetworkPathCheckResult
{
   bool rootCauseFound;
   NetworkPathFailureReason reason;
   uint32_t rootCauseNodeId;
   uint32_t rootCauseInterfaceId;

   /**
    * Construct negative result
    */
   NetworkPathCheckResult()
   {
      rootCauseFound = false;
      reason = NetworkPathFailureReason::NONE;
      rootCauseNodeId = 0;
      rootCauseInterfaceId = 0;
   }

   /**
    * Construct positive result for other reasons
    */
   NetworkPathCheckResult(NetworkPathFailureReason r, uint32_t nodeId, uint32_t interfaceId = 0)
   {
      rootCauseFound = true;
      reason = r;
      rootCauseNodeId = nodeId;
      rootCauseInterfaceId = interfaceId;
   }

   /**
    * Reset
    */
   void reset()
   {
      rootCauseFound = false;
      reason = NetworkPathFailureReason::NONE;
      rootCauseNodeId = 0;
      rootCauseInterfaceId = 0;
   }

   /**
    * Build description
    */
   String buildDescription() const;

   /**
    * Check if two results are equal
    */
   bool equals(const NetworkPathCheckResult& other) const
   {
      return (reason == other.reason) && (rootCauseNodeId == other.rootCauseNodeId) && (rootCauseInterfaceId == other.rootCauseInterfaceId);
   }
};

/**
 * Zone proxy usage evidence accumulated during node status poll. Records which proxies
 * were actually used by failed poll attempts so that network path check can evaluate
 * those proxies instead of re-selecting a proxy at correlation time.
 */
struct StatusPollProxyEvidence
{
   struct Entry
   {
      uint32_t proxyNodeId;
      bool proxyUnreachable;  // true if communication with proxy agent itself failed
   };

   Entry entries[4];
   int count;

   StatusPollProxyEvidence()
   {
      count = 0;
   }

   /**
    * Record proxy used by failed poll attempt. Multiple records for same proxy are merged.
    */
   void record(uint32_t proxyNodeId, bool proxyUnreachable)
   {
      if (proxyNodeId == 0)
         return;
      for(int i = 0; i < count; i++)
      {
         if (entries[i].proxyNodeId == proxyNodeId)
         {
            if (proxyUnreachable)
               entries[i].proxyUnreachable = true;
            return;
         }
      }
      if (count < static_cast<int>(sizeof(entries) / sizeof(Entry)))
      {
         entries[count].proxyNodeId = proxyNodeId;
         entries[count].proxyUnreachable = proxyUnreachable;
         count++;
      }
   }
};

/**
 * Container for proxy agent connections
 */
class ProxyAgentConnection : public ObjectLock<shared_ptr<AgentConnectionEx>>
{
private:
   time_t m_lastConnect;
   uint32_t m_failureCount;

public:
   ProxyAgentConnection() : ObjectLock<shared_ptr<AgentConnectionEx>>() { m_lastConnect = 0; m_failureCount = 0; }
   ProxyAgentConnection(const shared_ptr<AgentConnectionEx>& object) : ObjectLock<shared_ptr<AgentConnectionEx>>(object) { m_lastConnect = 0; m_failureCount = 0; }

   void setLastConnectTime(time_t t) { m_lastConnect = t; }
   time_t getLastConnectTime() const { return m_lastConnect; }
   uint32_t getFailureCount() const { return m_failureCount; }
   void incrementFailureCount() { m_failureCount++; }
   void resetReconnectThrottle() { m_lastConnect = 0; m_failureCount = 0; }
};

/**
 * Node hardware ID
 */
class NXCORE_EXPORTABLE NodeHardwareId : public GenericId<HARDWARE_ID_LENGTH>
{
public:
   NodeHardwareId() : GenericId<HARDWARE_ID_LENGTH>(HARDWARE_ID_LENGTH) { }
   NodeHardwareId(const BYTE *value) : GenericId<HARDWARE_ID_LENGTH>(value, HARDWARE_ID_LENGTH) { }
   NodeHardwareId(const NodeHardwareId& src) : GenericId<HARDWARE_ID_LENGTH>(src) { }

   NodeHardwareId& operator=(const NodeHardwareId& src)
   {
      GenericId<HARDWARE_ID_LENGTH>::operator=(src);
      return *this;
   }

   using GenericId<HARDWARE_ID_LENGTH>::equals;
   bool equals(const NodeHardwareId &a) const { return GenericId<HARDWARE_ID_LENGTH>::equals(a); }
   bool equals(const BYTE *value) const { return GenericId<HARDWARE_ID_LENGTH>::equals(value, HARDWARE_ID_LENGTH); }

   TCHAR *toString(TCHAR *buffer) const { return BinToStr(m_value, HARDWARE_ID_LENGTH, buffer); }
   String toString() const
   {
      TCHAR buffer[HARDWARE_ID_LENGTH * 2 + 1];
      return String(BinToStr(m_value, HARDWARE_ID_LENGTH, buffer));
   }
};

struct ObjLink;

/**
 * Status of device configuration backup job
 */
enum class DeviceBackupJobStatus
{
   SUCCESSFUL = 0,
   FAILED = 1,
   UNKNOWN = 2
};

/**
 * Agent configuration type (for server-side agent configuration cache)
 */
enum class AgentConfigType
{
   MASTER_FILE = 0,
   EFFECTIVE = 1
};

/**
 * Result of SNMP trap credential validation
 */
enum class TrapCredentialCheckResult
{
   OK,
   VersionMismatch,
   UsernameMismatch,
   SecurityLevelMismatch,
   CommunityMismatch
};

/**
 * Runtime status of agent data reconciliation (offline data collection catch-up).
 * Allocated lazily and only for nodes whose agent actually reports cached data, so that
 * idle nodes (the vast majority) do not carry the overhead. Not persisted to database.
 */
struct ReconciliationStatus
{
   bool active;                     // true while agent still has cached data points to send
   int64_t queueSize;               // data points still pending as last reported by agent
   int64_t oldestDataTimestamp;     // timestamp (ms) of oldest cached data point
   int64_t lastReport;              // time (ms) when status was last reported by agent
   double rate;                     // smoothed drain rate in data points per second (0 if unknown)
   int64_t rateAnchorQueueSize;     // queue size sampled for rate calculation
   int64_t rateAnchorTime;          // time (ms) of rate calculation sample
};

/**
 * Additional SNMP agent on a node - defines alternative SNMP endpoint (different port,
 * credentials, and optionally IP address) that can be referenced by name from data
 * collection items and scripts.
 */
class NXCORE_EXPORTABLE AdditionalSnmpAgent
{
private:
   wchar_t m_name[MAX_OBJECT_NAME];
   InetAddress m_ipAddress;   // Invalid address = use node's primary IP address
   uint16_t m_port;
   SNMP_Version m_version;
   SNMP_SecurityContext m_securityContext;

   void createSecurityContext(const char *authName, const char *authPassword, const char *privPassword, int usmMethods, const char *contextName);

   AdditionalSnmpAgent()
   {
      m_name[0] = 0;
      m_port = SNMP_DEFAULT_PORT;
      m_version = SNMP_VERSION_2C;
   }

public:
   AdditionalSnmpAgent(DB_RESULT hResult, int row);
   AdditionalSnmpAgent(const NXCPMessage& msg, uint32_t baseId);
   AdditionalSnmpAgent(const AdditionalSnmpAgent& src);

   const wchar_t *getName() const { return m_name; }
   const InetAddress& getIpAddress() const { return m_ipAddress; }
   uint16_t getPort() const { return m_port; }
   SNMP_Version getSnmpVersion() const { return m_version; }
   const SNMP_SecurityContext& getSecurityContext() const { return m_securityContext; }

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   bool saveToDatabase(DB_STATEMENT hStmt) const;
   json_t *toJson(bool includeSensitiveData) const;

   static AdditionalSnmpAgent *createFromJson(json_t *json, uint32_t *rcc);
};

class NodeDeviceContext;

/**
 * Node
 */
class NXCORE_EXPORTABLE Node : public DataCollectionTarget
{
private:
   typedef DataCollectionTarget super;

   /**
    * Delete agent connection
    */
   void deleteAgentConnection()
   {
      if (m_agentConnection != nullptr)
         m_agentConnection.reset();
   }

   void onSnmpProxyChange(uint32_t oldProxy);
   void dataCollectionSyncCallback();

   bool updateSystemHardwareProperty(SharedString &property, const TCHAR *value, const TCHAR *displayName);

protected:
   InetAddress m_ipAddress;
   SharedString m_primaryHostName;
   uuid m_tunnelId;
   CertificateMappingMethod m_agentCertMappingMethod;
   TCHAR *m_agentCertMappingData;
   uint64_t m_capabilities;
   uint64_t m_expectedCapabilities;
   NodeType m_type;
   TCHAR m_subType[MAX_NODE_SUBTYPE_LENGTH];
   TCHAR m_hypervisorType[MAX_HYPERVISOR_TYPE_LENGTH];
   SharedString m_hypervisorInfo;
   SharedString m_vendor;
   SharedString m_productName;
   SharedString m_productVersion;
   SharedString m_productCode;
   SharedString m_serialNumber;
   int m_pendingState;
   uint32_t m_pollCountAgent;
   uint32_t m_pollCountSNMP;
   uint32_t m_pollCountSSH;
   uint32_t m_pollCountNetconf;
   uint32_t m_pollCountEtherNetIP;
   uint32_t m_pollCountModbus;
   uint32_t m_pollCountBACnet;
   uint32_t m_pollCountICMP;
   uint32_t m_requiredPollCount;
   uint32_t m_pollsAfterIpUpdate;
   int32_t m_zoneUIN;
   uint16_t m_agentPort;
   int16_t m_agentCacheMode;
   int16_t m_agentCompressionMode;  // agent compression mode (enabled/disabled/default)
   TCHAR m_agentSecret[MAX_SECRET_LENGTH];
   SNMP_Version m_snmpVersion;
   uint16_t m_snmpPort;
   uint16_t m_nUseIfXTable;
   SNMP_SecurityContext m_snmpSecurity;
   SNMP_SecurityContext *m_snmpTrapSecurity;  // Separate credentials for trap reception (null = use m_snmpSecurity)
   SNMP_Version m_snmpTrapVersion;            // Only used when m_snmpTrapSecurity != nullptr
   ObjectArray<AdditionalSnmpAgent> m_additionalSnmpAgents;
   char m_snmpCodepage[16];
   uuid m_agentId;
   TCHAR *m_agentCertSubject;
   int16_t m_agentTlsMode;
   bool m_agentEnforcesTls;  // Agent rejected legacy connection with ERR_TLS_REQUIRED (not persisted)
   bool m_agentCertFingerprintSet;
   BYTE m_agentCertFingerprint[SHA256_DIGEST_SIZE];
   BYTE m_mismatchedCertFingerprint[SHA256_DIGEST_SIZE];  // Last reported mismatched fingerprint (for event dampening, not persisted)
   Mutex m_reverseTunnelLock;   // Serializes reverse agent tunnel establishment
   TCHAR m_agentVersion[MAX_AGENT_VERSION_LEN];
   TCHAR m_platformName[MAX_PLATFORM_NAME_LEN];
   TCHAR m_agentPlatformName[MAX_PLATFORM_NAME_LEN];
   NodeHardwareId m_hardwareId;
   SNMP_ObjectId m_snmpObjectId;
   TCHAR *m_sysDescription;   // Agent's System.Uname or SNMP sysDescr
   TCHAR *m_sysName;            // SNMP sysName
   TCHAR *m_sysLocation;      // SNMP sysLocation
   TCHAR *m_sysContact;       // SNMP sysContact
   uint32_t m_ospfRouterId;
   StructArray<OSPFArea> m_ospfAreas;
   StructArray<OSPFNeighbor> m_ospfNeighbors;
   TCHAR *m_lldpNodeId;         // lldpLocChassisId combined with lldpLocChassisIdSubtype, or nullptr for non-LLDP nodes
   ObjectArray<LLDP_LOCAL_PORT_INFO> *m_lldpLocalPortInfo;
   NetworkDeviceDriver *m_driver;
   shared_ptr<DriverData> m_driverData;   // Replaced together with m_driver under properties lock
   ObjectArray<AgentParameterDefinition> *m_agentParameters; // List of metrics supported by agent
   ObjectArray<AgentTableDefinition> *m_agentTables; // List of supported tables
   ObjectArray<AgentListDefinition> *m_agentLists; // List of supported lists
   char *m_agentAIToolsSchema;  // JSON schema of AI tools from agent
   ObjectArray<AgentParameterDefinition> *m_driverParameters; // List of metrics supported by driver
   StringList *m_smclpMetrics;  // List of metrics supported by SM-CLP
   time_t m_failTimeAgent;
   time_t m_failTimeSNMP;
   time_t m_failTimeSSH;
   time_t m_failTimeNetconf;
   time_t m_failTimeEtherNetIP;
   time_t m_failTimeModbus;
   time_t m_failTimeBACnet;
   time_t m_recoveryTime;
   time_t m_downSince;
   time_t m_savedDownSince;
   time_t m_bootTime;
   time_t m_sysUpTime;
   time_t m_agentUpTime;
   time_t m_lastAgentCommTime;
   time_t m_lastAgentConnectAttempt;
   time_t m_agentRestartTime;
   NetworkPathCheckResult m_pathCheckResult;
   Mutex m_agentMutex;
   Mutex m_routingTableMutex;
   Mutex m_routingTableReadMutex;
   Mutex m_topologyMutex;
   shared_ptr<AgentConnectionEx> m_agentConnection;
   ProxyAgentConnection *m_proxyConnections;
   VolatileCounter m_pendingDataConfigurationSync;
   time_t m_lastDataCollectionSyncTime;
   uint32_t m_agentCacheElementCount;         // Number of data collection elements sent to agent during last synchronization
   IntegerArray<uint32_t> m_dciSourceNodes;   // Source nodes referenced by DCIs at the moment of last data collection change
   uint64_t m_lastAgentTrapId;        // ID of last received agent trap
   uint64_t m_lastAgentPushRequestId; // ID of last received agent push request
   uint32_t m_lastSNMPTrapId;
   uint64_t m_lastSyslogMessageId; // ID of last received syslog message
   uint64_t m_lastWindowsEventId;  // ID of last received Windows event
   uint32_t m_pollerNode;      // Node used for network service polling
   uint32_t m_agentProxy;      // Node used as proxy for agent connection
   uint32_t m_snmpProxy;       // Node used as proxy for SNMP requests
   uint32_t m_eipProxy;        // Node used as proxy for EtherNet/IP requests
   uint32_t m_mqttProxy;       // Node used as proxy for MQTT metrics
   uint32_t m_modbusProxy;     // Node used as proxy for MODBUS requests
   uint32_t m_bacnetProxy;     // Node used as proxy for BACnet requests
   uint32_t m_icmpProxy;       // Node used as proxy for ICMP ping
   uint64_t m_lastEvents[MAX_LAST_EVENTS];
   ObjectArray<RoutingLoopEvent> *m_routingLoopEvents;
   shared_ptr<RoutingTable> m_routingTable;
   shared_ptr<NetworkPath> m_lastKnownNetworkPath;
   shared_ptr<ForwardingDatabase> m_fdb;
   shared_ptr<ArpCache> m_arpCache;
   shared_ptr<ObjectArray<DhcpScopeInfo>> m_dhcpScopeCache;  // Short-lived DHCP scope cache for internal metrics
   time_t m_dhcpScopeCacheTimestamp = 0;
   DataCollectionError m_dhcpScopeCacheError = DCE_SUCCESS;
   Mutex m_dhcpScopeCacheLock;
   shared_ptr<LinkLayerNeighbors> m_linkLayerNeighbors;
   shared_ptr<VlanList> m_vlans;
   shared_ptr<VrrpInfo> m_vrrpInfo;
   StructArray<RadioInterfaceInfo> *m_radioInterfaces;
   ObjectArray<WirelessStationInfo> *m_wirelessStations;
   MacAddress m_baseBridgeAddress;   // Bridge base address (dot1dBaseBridgeAddress in bridge MIB)
   MacAddress m_stpBridgeId;   // Additional STP bridge ID reported by driver (e.g. bridge ID shared by both members of MC-LAG/V-STP pair); invalid if none
   bool m_l1TopologyUsed;
   int m_topologyDepth;
   shared_ptr<NetworkMapObjectList> m_topology;
   time_t m_topologyRebuildTimestamp;
   shared_ptr<ComponentTree> m_components;      // Hardware components
   shared_ptr<DeviceView> m_deviceView;
   ObjectArray<SoftwarePackage> *m_softwarePackages;  // installed software packages
   ObjectArray<HardwareComponent> *m_hardwareComponents;  // installed hardware components
   StructArray<FirmwareInfo> m_firmware;  // firmware running on the device
   ObjectArray<WinPerfObject> *m_winPerfObjects;  // Windows performance objects
   time_t m_winPerfObjectsTimestamp;
   shared_ptr<AgentConnection> m_fileUpdateConnection;
   int16_t m_rackHeight;
   int16_t m_rackPosition;
   uint32_t m_physicalContainer;
   uuid m_rackImageFront;
   uuid m_rackImageRear;
   char m_syslogCodepage[16];
   int64_t m_syslogMessageCount;
   int64_t m_snmpTrapCount;
   int64_t m_snmpTrapLastTotal;
   VolatileCounter64 m_agentTrafficBytesSent;      // NXCP bytes sent to agent since server start (not persisted)
   VolatileCounter64 m_agentTrafficBytesReceived;  // NXCP bytes received from agent since server start (not persisted)
   time_t m_snmpTrapStormLastCheckTime;
   uint32_t m_snmpTrapStormActualDuration;
   time_t m_lastSnmpTrapAuthFailureEventTime;   // last time SYS_SNMP_TRAP_AUTH_FAILURE was posted for this node; 0 = never. Not persisted.
   SharedString m_sshLogin;
   SharedString m_sshPassword;
   uint32_t m_sshKeyId;
   uint32_t m_sshProxy;
   uint16_t m_sshPort;
   uint16_t m_netconfPort;
   uint32_t m_netconfProxy;
   StringList m_netconfCapabilities;
   uint16_t m_vncPort;
   uint32_t m_vncProxy;
   SharedString m_vncPassword;
   uint32_t m_portNumberingScheme;
   uint32_t m_portRowCount;
   RackOrientation m_rackOrientation;
   IcmpStatCollectionMode m_icmpStatCollectionMode;
   StringObjectMap<IcmpStatCollector> *m_icmpStatCollectors;
   InetAddressList m_icmpTargets;
   char *m_chassisPlacementConf;   // Chassis placement configuration (UTF-8 XML, parsed/merged/re-serialized on the JSON write path)
   uint16_t m_eipPort;  // EtherNet/IP port
   InetAddress m_eipAddress;  // EtherNet/IP address (if different from primary)
   uint16_t m_cipDeviceType;
   uint16_t m_cipStatus;
   uint8_t m_cipState;
   uint16_t m_cipVendorCode;
   uint16_t m_modbusTcpPort;
   uint16_t m_modbusUnitId;
   uint16_t m_bacnetPort;
   uint32_t m_bacnetDeviceInstance;   // BACNET_WILDCARD_INSTANCE if not known yet
   int32_t m_bacnetSystemStatus;      // System status from last status poll, -1 if not available
   time_t m_decommissionTime;
   DeviceBackupJobStatus m_lastConfigBackupJobStatus;
   time_t m_lastConfigBackupJobTime;
   SharedString m_lastConfigBackupJobMessage;
   ReconciliationStatus *m_reconciliation;   // Agent data reconciliation status; nullptr until agent first reports cached data. Not persisted.

   virtual bool isDataCollectionDisabled() override;
   virtual void collectProxyInfo(ProxyInfo *info) override;

   virtual void prepareForDeletion() override;
   virtual void onObjectDelete(const NetObj& object) override;

   virtual void fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;
   uint32_t modifyJsonSnmpConfig(json_t *snmp);
   uint32_t modifyJsonAgentConfig(json_t *agent);
   uint32_t modifyJsonProtocolGroups(json_t *json);
   void setIcmpStatCollectionMode(IcmpStatCollectionMode mode);
   uint32_t updateAgentCertificateMapping(CertificateMappingMethod method, const wchar_t *data);
   json_t *chassisPlacementToJsonLocked() const;
   virtual void updateFlags(uint32_t flags, uint32_t mask) override;

   virtual void onDataCollectionChange() override;

   virtual StringMap *getInstanceList(DCObject *dco) override;

   virtual bool getObjectAttribute(const TCHAR *name, TCHAR **value, bool *isAllocated) const override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void topologyPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void routingTablePoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void discoveryPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void icmpPoll(PollerInfo *poller) override;

   virtual void populateInternalCommunicationTopologyMap(NetworkMapObjectList *map, uint32_t currentObjectId, bool agentConnectionOnly, bool checkAllProxies) override;
   bool checkProxyAndLink(NetworkMapObjectList *map, uint32_t seedNode, uint32_t proxyId, uint32_t linkType, const TCHAR *linkName, bool checkAllProxies);

   void agentLock() { m_agentMutex.lock(); }
   void agentUnlock() { m_agentMutex.unlock(); }

   void routingTableLock() { m_routingTableMutex.lock(); }
   void routingTableUnlock() { m_routingTableMutex.unlock(); }

   void checkOSPFSupport(SNMP_Transport *snmp);
   void addVrrpInterfaces(InterfaceList *ifList);
   bool resolveName(bool useOnlyDNS, wchar_t *name, const wchar_t **facility);
   void setPrimaryIPAddress(const InetAddress& addr);

   bool setAgentProxy(AgentConnectionEx *conn);
   bool isAgentCompressionAllowed();

   bool isAgentRestarting() const { return m_agentRestartTime + g_agentRestartWaitTime >= time(nullptr); }
   bool isProxyAgentRestarting();

   uint32_t getInterfaceCount(Interface **lastInterface);
   void deleteInterface(Interface *iface);
   void deleteObsoleteInterface(Interface *iface);

   void checkInterfaceNames(InterfaceList *pIfList);
   shared_ptr<Interface> createInterfaceObject(const InterfaceInfo& info, bool manuallyCreated, bool fakeInterface, bool syntheticMask);
   shared_ptr<Subnet> createSubnet(InetAddress& baseAddr, bool syntheticMask);
   void checkAgentPolicyBinding(const shared_ptr<AgentConnectionEx>& conn);
   void updatePrimaryIpAddr();
   bool confPollAgent();
   SNMP_Transport *confPollSnmp(bool *modified);
   bool confPollSnmpCapabilities(SNMP_Transport *snmpTransport, NodeDeviceContext *deviceContext);
   bool confPollSsh(uint32_t *transports);
   bool confPollNetconf(uint32_t *transports);
   bool confPollDeviceDriver(NodeDeviceContext *deviceContext);
   bool confPollDhcpServer(NodeDeviceContext *deviceContext);
   bool confPollSmclp();
   bool confPollVnc();
   bool confPollEthernetIP(StructArray<FirmwareInfo> *firmware);
   bool confPollModbus(StructArray<FirmwareInfo> *firmware);
   bool confPollBACnet(StructArray<FirmwareInfo> *firmware);
   shared_ptr<AgentConnectionEx> acquireBACnetProxyConnection(uint32_t proxyId, bool *connectionFailed);
   bool identifyBACnetDevice(uint32_t *instance, bool probe, StringBuffer *errorText);
   DataCollectionError getCachedDhcpScopes(shared_ptr<ObjectArray<DhcpScopeInfo>> *scopes);
   DataCollectionError getDhcpScopeTable(shared_ptr<Table> *result);
   DataCollectionError getDhcpScopeMetric(const wchar_t *name, wchar_t *buffer, size_t size);
   NodeType detectNodeType(TCHAR *hypervisorType, TCHAR *hypervisorInfo);
   bool updateSystemHardwareInformation(PollerInfo *poller);
   void readFirmwareInformation(PollerInfo *poller, const StructArray<FirmwareInfo>& identityFirmware);
   void checkFirmwarePlatforms(const StructArray<FirmwareInfo>& firmware);
   bool updateHardwareComponents(PollerInfo *poller);
   bool updateSoftwarePackages(PollerInfo *poller);
   bool querySnmpSysProperty(SNMP_Transport *snmp, const TCHAR *oid, const TCHAR *propName, TCHAR **value);
   void checkBridgeMib(SNMP_Transport *snmp, NodeDeviceContext *deviceContext);
   void checkIfXTable(SNMP_Transport *snmp);
   void checkSnmpGetBulk(SNMP_Transport *snmp);
   bool resetSnmpEngineTime();
   shared_ptr<ForwardingDatabase> readSwitchForwardingDatabase(NetworkDeviceDriver *driver, DeviceContext *context, DriverData *driverData);
   SNMP_Transport *createSnmpTransportInternal(const InetAddress& targetAddr, uint16_t port, bool pollerMessageOnFailure, uint32_t *proxyNodeId, bool *proxyConnectionFailed);
   NetworkPathCheckResult checkNetworkPath(const StatusPollProxyEvidence& proxyEvidence);
   NetworkPathCheckResult checkNetworkPathLayer2(bool secondPass, const StatusPollProxyEvidence& proxyEvidence);
   NetworkPathCheckResult checkNetworkPathLayer3(bool secondPass);
   NetworkPathCheckResult checkNetworkPathElement(uint32_t nodeId, const TCHAR *nodeType, bool isProxy, bool isSwitch, bool secondPass);
   NetworkPathCheckResult checkNetworkPathLayer2Trace(const shared_ptr<Node>& lastL3Hop, uint32_t lastL3HopIfIndex, bool secondPass);
   void icmpPollAddress(AgentConnection *conn, const TCHAR *target, const InetAddress& addr);

   bool checkSshConnection();
   bool checkSshInteractiveChannel(const SSHDriverHints& hints);
   bool checkNetconfConnection();

   void updateProxyDataCollectionConfiguration(uint32_t proxyId, const TCHAR *proxyRole);
   void syncDataCollectionWithAgent(AgentConnectionEx *conn);
   void syncEnvironmentWithAgent(AgentConnectionEx *conn);

   virtual void onCustomAttributeChange(const TCHAR *name, const TCHAR *value) override;

   bool updateInterfaceConfiguration();
   bool deleteDuplicateInterfaces();
   void executeInterfaceUpdateHook(Interface *iface);
   void updateInterfacesFromEntityMib(const Component *component);
   uint32_t modifyPhysicalPlacementLocked(json_t *group, bool *changed);
   void updatePhysicalContainerBinding();
   DuplicateCheckResult checkForDuplicates(shared_ptr<Node> *duplicate, TCHAR *reason, size_t size);
   bool isDuplicateOf(Node *node, TCHAR *reason, size_t size);
   void reconcileWithDuplicateNode(Node *node);
   bool getDataFromSmclp(const wchar_t *parameters, StringBuffer *output);
   StringList *getAvailableMetricFromSmclp();

   bool connectToAgent(uint32_t *error = nullptr, uint32_t *socketError = nullptr, bool *newConnection = nullptr, bool forceConnect = false, uint32_t *proxyNodeId = nullptr);
   void setLastAgentCommTime() { m_lastAgentCommTime = time(nullptr); }

   void updateClusterMembership();

public:
   Node();
   Node(const NewNodeData *newNodeData, uint32_t flags);
   virtual ~Node();

   shared_ptr<Node> self() { return static_pointer_cast<Node>(NObject::self()); }
   shared_ptr<const Node> self() const { return static_pointer_cast<const Node>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_NODE; }
   virtual InetAddress getPrimaryIpAddress() const override { return getIpAddress(); }
   virtual uint32_t getDeleteEventCode() const override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool saveRuntimeData(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual void postLoad() override;
   virtual void cleanup() override;

   virtual bool lockForStatusPoll() override;
   virtual bool lockForConfigurationPoll() override;
   virtual bool lockForDiscoveryPoll() override;
   virtual bool lockForRoutingTablePoll() override;
   virtual bool lockForTopologyPoll() override;
   virtual bool lockForIcmpPoll() override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }

   virtual json_t *toJson(uint32_t flags = 0) override;
   json_t *pollingConfigToJson();
   json_t *snmpConfigToJson(bool includeSensitiveData);
   json_t *agentConfigToJson(bool includeSensitiveData);
   virtual int getRackPlacement(json_t *element) const override;
   virtual json_t *getChassisPlacement() const override;

   virtual uint16_t getModbusTcpPort() const override { return m_modbusTcpPort; }
   virtual uint16_t getModbusUnitId() const override { return m_modbusUnitId; }

   shared_ptr<Cluster> getCluster() const;
   shared_ptr<WirelessDomain> getWirelessDomain() const;

   InetAddress getIpAddress() const { return GetAttributeWithLock(m_ipAddress, m_mutexProperties); }
   MacAddress getPrimaryMacAddress() const
   {
      shared_ptr<Interface> iface = findInterfaceByIP(getPrimaryIpAddress());
      return (iface != nullptr) ? iface->getMacAddress() : MacAddress();
   }

   NodeType getType() const { return m_type; }
   bool isVirtual() const { return (m_type == NODE_TYPE_VIRTUAL) || (m_type == NODE_TYPE_CONTAINER); }
   const TCHAR *getSubType() const { return m_subType; }
   const TCHAR *getHypervisorType() const { return m_hypervisorType; }
   SharedString getHypervisorInfo() const { return GetAttributeWithLock(m_hypervisorInfo, m_mutexProperties); }
   SharedString getVendor() const { return GetAttributeWithLock(m_vendor, m_mutexProperties); }
   SharedString getProductName() const { return GetAttributeWithLock(m_productName, m_mutexProperties); }
   SharedString getProductVersion() const { return GetAttributeWithLock(m_productVersion, m_mutexProperties); }
   SharedString getProductCode() const { return GetAttributeWithLock(m_productCode, m_mutexProperties); }
   SharedString getSerialNumber() const { return GetAttributeWithLock(m_serialNumber, m_mutexProperties); }
   void setVendor(const TCHAR *vendor) { lockProperties(); m_vendor = vendor; setModified(MODIFY_NODE_PROPERTIES); unlockProperties(); }
   void setProductName(const TCHAR *name) { lockProperties(); m_productName = name; setModified(MODIFY_NODE_PROPERTIES); unlockProperties(); }
   void setProductVersion(const TCHAR *version) { lockProperties(); m_productVersion = version; setModified(MODIFY_NODE_PROPERTIES); unlockProperties(); }
   uint32_t modifyPhysicalPlacement(json_t *group, bool *changed);
   void setProductCode(const TCHAR *code) { lockProperties(); m_productCode = code; setModified(MODIFY_NODE_PROPERTIES); unlockProperties(); }
   void setSerialNumber(const TCHAR *serialNumber) { lockProperties(); m_serialNumber = serialNumber; setModified(MODIFY_NODE_PROPERTIES); unlockProperties(); }

   uint64_t getCapabilities() const { return m_capabilities; }
   void setCapability(uint64_t flag)
   {
      lockProperties();
      m_capabilities |= flag;
      setModified(MODIFY_NODE_PROPERTIES);
      unlockProperties();
   }
   void clearCapability(uint64_t flag)
   {
      lockProperties();
      m_capabilities &= ~flag;
      setModified(MODIFY_NODE_PROPERTIES);
      unlockProperties();
   }
   uint64_t getExpectedCapabilities() const { return m_expectedCapabilities; }
   void setExpectedCapabilities(uint64_t expectedCapabilities)
   {
      lockProperties();
      m_expectedCapabilities = expectedCapabilities;
      setModified(MODIFY_NODE_PROPERTIES);
      unlockProperties();
   }
   void setLocalMgmtFlag() { setCapability(NC_IS_LOCAL_MGMT); }
   void clearLocalMgmtFlag() { clearCapability(NC_IS_LOCAL_MGMT); }

   void setType(NodeType type, const TCHAR *subType)
   {
      lockProperties();
      m_type = type;
      _tcslcpy(m_subType, subType, MAX_NODE_SUBTYPE_LENGTH);
      unlockProperties();
   }

   void setIfXtableUsageMode(int mode)
   {
      lockProperties();
      m_nUseIfXTable = mode;
      setModified(MODIFY_NODE_PROPERTIES);
      unlockProperties();
   }

   bool isSNMPSupported() const { return is_bit_set(m_capabilities, NC_IS_SNMP); }
   bool isSSHSupported() const { return is_bit_set(m_capabilities, NC_IS_SSH); }
   bool isNETCONFSupported() const { return is_bit_set(m_capabilities, NC_IS_NETCONF); }
   bool isNativeAgent() const { return is_bit_set(m_capabilities, NC_IS_NATIVE_AGENT); }
   bool isEthernetIPSupported() const { return is_bit_set(m_capabilities, NC_IS_ETHERNET_IP); }
   bool isModbusTCPSupported() const { return is_bit_set(m_capabilities, NC_IS_MODBUS_TCP); }
   bool isBACnetSupported() const { return is_bit_set(m_capabilities, NC_IS_BACNET); }
   bool isProfiNetSupported() const { return is_bit_set(m_capabilities, NC_IS_PROFINET); }
   bool isBridge() const { return is_bit_set(m_capabilities, NC_IS_BRIDGE); }
   bool isRouter() const { return is_bit_set(m_capabilities, NC_IS_ROUTER); }
   bool isOSPFSupported() const { return is_bit_set(m_capabilities, NC_IS_OSPF); }
   bool isLLDPSupported() const { return (m_capabilities & (NC_IS_LLDP | NC_HAS_AGENT_LLDP)) != 0; }
   bool isLLDPV2MIBSupported() const { return is_bit_set(m_capabilities, NC_LLDP_V2_MIB); }
   bool isAgentLLDPSupported() const { return is_bit_set(m_capabilities, NC_HAS_AGENT_LLDP); }
   bool isLocalManagement() const { return is_bit_set(m_capabilities, NC_IS_LOCAL_MGMT); }
   bool isLldpRemTableUsingIfIndex() const { auto d = getDriverWithData(); return d.first->isLldpRemTableUsingIfIndex(this, d.second.get()); }
   bool isValidLldpRemLocalPortNum() const { auto d = getDriverWithData(); return d.first->isValidLldpRemLocalPortNum(this, d.second.get()); }
   bool isWirelessController() const { return is_bit_set(m_capabilities, NC_IS_WIFI_CONTROLLER); }
   bool isWirelessAccessPoint() const { return is_bit_set(m_capabilities, NC_IS_WIFI_AP); }
   bool isDHCPServer() const { return is_bit_set(m_capabilities, NC_IS_DHCP_SERVER); }
   bool isNewPolicyTypeFormatSupported() const { return is_bit_set(m_capabilities, NC_IS_NEW_POLICY_TYPES); }
   bool isRegisteredForBackup() const { return is_bit_set(m_capabilities, NC_REGISTERED_FOR_BACKUP); }

   bool isIcmpStatCollectionEnabled() const
   {
      return (m_icmpStatCollectionMode == IcmpStatCollectionMode::DEFAULT) ?
               is_bit_set(g_flags, AF_COLLECT_ICMP_STATISTICS) : (m_icmpStatCollectionMode == IcmpStatCollectionMode::ON);
   }

   bool is8021xPollingEnabled() const
   {
      return is_bit_set(g_flags, AF_ENABLE_8021X_STATUS_POLL) && !is_bit_set(m_flags, NF_DISABLE_8021X_STATUS_POLL);
   }

   const uuid& getAgentId() const { return m_agentId; }
   const TCHAR *getAgentVersion() const { return m_agentVersion; }
   const TCHAR *getPlatformName() const { return m_platformName; }
   const TCHAR *getAgentPlatformName() const { return m_agentPlatformName; }
   const NodeHardwareId& getHardwareId() const { return m_hardwareId; }
   SNMP_Version getSNMPVersion() const { return m_snmpVersion; }
   uint16_t getSNMPPort() const { return m_snmpPort; }
   uint32_t getSNMPProxy() const { return m_snmpProxy; }
   SNMP_ObjectId getSNMPObjectId() const { return GetAttributeWithLock(m_snmpObjectId, m_mutexProperties); }
   const TCHAR *getSysName() const { return CHECK_NULL_EX(m_sysName); }
   const TCHAR *getSysDescription() const { return CHECK_NULL_EX(m_sysDescription); }
   const TCHAR *getSysContact() const { return CHECK_NULL_EX(m_sysContact); }
   const TCHAR *getSysLocation() const { return CHECK_NULL_EX(m_sysLocation); }
   time_t getBootTime() const { return m_bootTime; }
   const TCHAR *getLLDPNodeId() const { return m_lldpNodeId; }
   const MacAddress& getBridgeId() const { return m_baseBridgeAddress; }
   const MacAddress& getStpBridgeId() const { return m_stpBridgeId; }
   bool matchBridgeId(const BYTE *bridgeId) const { return m_baseBridgeAddress.equals(bridgeId) || (m_stpBridgeId.isValid() && m_stpBridgeId.equals(bridgeId)); }
   const TCHAR *getDriverName() const { return m_driver->getName(); }
   uint16_t getAgentPort() const { return m_agentPort; }
   int16_t getAgentCacheMode() const { return is_bit_set(m_state, NSF_CACHE_MODE_NOT_SUPPORTED) ? AGENT_CACHE_OFF : ((m_agentCacheMode == AGENT_CACHE_DEFAULT) ? g_defaultAgentCacheMode : m_agentCacheMode); }
   const TCHAR *getAgentSecret() const { return m_agentSecret; }
   uint32_t getAgentProxy() const { return m_agentProxy; }
   uint32_t getPhysicalContainerId() const { return m_physicalContainer; }
   int16_t getRackHeight() const { return m_rackHeight; }
   uuid getRackImageFront() const { return GetAttributeWithLock(m_rackImageFront, m_mutexProperties); }
   uuid getRackImageRear() const { return GetAttributeWithLock(m_rackImageRear, m_mutexProperties); }
   RackOrientation getRackOrientation() const { return m_rackOrientation; }
   int16_t getRackPosition() const { return m_rackPosition; }
   bool hasFileUpdateConnection() const
   {
      LockGuard lockGuard(m_mutexProperties);
      return m_fileUpdateConnection != nullptr;
   }
   uint32_t getIcmpProxy() const { return m_icmpProxy; }
   SharedString getSshLogin() const { return GetAttributeWithLock(m_sshLogin, m_mutexProperties); }
   SharedString getSshPassword() const { return GetAttributeWithLock(m_sshPassword, m_mutexProperties); }
   uint16_t getSshPort() const { return m_sshPort; }
   uint16_t getNetconfPort() const { return m_netconfPort; }
   uint32_t getNetconfProxy() const { return m_netconfProxy; }
   StringList getNetconfCapabilities() const;
   uint32_t getSshKeyId() const { return m_sshKeyId; }
   uint32_t getSshProxy() const { return m_sshProxy; }
   SharedString getVncPassword() const { return GetAttributeWithLock(m_vncPassword, m_mutexProperties); }
   uint16_t getVncPort() const { return m_vncPort; }
   uint32_t getVncProxy() const { return m_vncProxy; }
   time_t getLastAgentCommTime() const { return m_lastAgentCommTime; }
   void updateDataReconciliationStatus(int64_t queueSize, int64_t oldestDataTimestamp);
   bool fillReconciliationStatusMessage(NXCPMessage *msg);
   SharedString getPrimaryHostName() const { return GetAttributeWithLock(m_primaryHostName, m_mutexProperties); }
   const uuid& getTunnelId() const { return m_tunnelId; }
   const TCHAR *getAgentCertificateSubject() const { return m_agentCertSubject; }
   int16_t getAgentTlsMode() const { return m_agentTlsMode; }
   String getAgentCertificateFingerprint() const;
   CertificateMappingMethod getAgentCertificateMappingMethod() const { return m_agentCertMappingMethod; }
   const TCHAR *getAgentCertificateMappingData() const { return m_agentCertMappingData; }
   uint32_t getRequiredPollCount() const { return m_requiredPollCount; }
   uint16_t getCipDeviceType() const { return m_cipDeviceType; }
   uint16_t getCipStatus() const { return m_cipStatus; }
   uint8_t getCipState() const { return m_cipState; }
   uint16_t getCipVendorCode() const { return m_cipVendorCode; }
   uint32_t getModbusProxy() const { return m_modbusProxy; }
   uint16_t getBACnetPort() const { return m_bacnetPort; }
   uint32_t getBACnetDeviceInstance() const { return m_bacnetDeviceInstance; }
   uint32_t getBACnetProxy() const { return m_bacnetProxy; }
   const char *getSyslogCodepage() const { return m_syslogCodepage; }
   const char *getSnmpCodepage() const { return m_snmpCodepage; }
   uint32_t getOSPFRouterId() const { return m_ospfRouterId; }
   StructArray<OSPFArea> getOSPFAreas() const { return GetAttributeWithLock(m_ospfAreas, m_mutexProperties); }
   StructArray<OSPFNeighbor> getOSPFNeighbors() const { return GetAttributeWithLock(m_ospfNeighbors, m_mutexProperties); }
   NetworkPathCheckResult getNetworkPathCheckResult() const { return GetAttributeWithLock(m_pathCheckResult, m_mutexProperties); }
   DeviceBackupJobStatus getLastConfigBackupJobStatus() const { return m_lastConfigBackupJobStatus; }
   time_t getLastConfigBackupJobTime() const { return m_lastConfigBackupJobTime; }
   SharedString getLastConfigBackupJobMessage() const { return GetAttributeWithLock(m_lastConfigBackupJobMessage, m_mutexProperties); }
   void updateConfigBackupStatus();

   bool isDown() { return is_bit_set(m_state, DCSF_UNREACHABLE); }
   time_t getDownSince() const { return m_downSince; }
   bool isDecommissioned() const { return m_decommissionTime != 0; }
   bool isAgentRestartPending() const { return is_bit_set(m_state, NSF_AGENT_RESTART_PENDING); }
   time_t getDecommissionTime() const { return m_decommissionTime; }
   void decommission(time_t expirationTime, bool clearIpAddresses);
   void recommission();

   void setNewTunnelBindFlag() { lockProperties(); m_runtimeFlags |= NDF_NEW_TUNNEL_BIND; unlockProperties(); }
   void clearNewTunnelBindFlag() { lockProperties(); m_runtimeFlags &= ~NDF_NEW_TUNNEL_BIND; unlockProperties(); }

   void setAgentRestartTime() { m_agentRestartTime = time(nullptr); }
   time_t getAgentRestartTime() { return m_agentRestartTime; }

   uint32_t readAgentConfiguration(AgentConfigType type, char **content, time_t *cacheTime);
   void updateAgentConfigCache(AgentConfigType type, const char *content);

   shared_ptr<Interface> createNewInterface(InterfaceInfo *ifInfo, bool manuallyCreated, bool fakeInterface);
   shared_ptr<Interface> createNewInterface(const InetAddress& ipAddr, const MacAddress& macAddr, bool fakeInterface);

   void setPrimaryHostName(const TCHAR *name) { lockProperties(); m_primaryHostName = name; unlockProperties(); }
   void setAgentPort(uint16_t port) { m_agentPort = port; }
   void setSnmpPort(uint16_t port) { m_snmpPort = port; }
   void setSnmpVersion(SNMP_Version version);
   void setSnmpCommunity(const char *community);
   void setSnmpUSMCredentials(const char *userName, const char *authPassword, const char *privPassword, SNMP_AuthMethod authMethod, SNMP_EncryptionMethod privMethod);
   void setSnmpTrapCommunity(const char *community);
   void setSnmpTrapUSMCredentials(const char *userName, const char *authPassword, const char *privPassword, SNMP_AuthMethod authMethod, SNMP_EncryptionMethod privMethod);
   void clearSnmpTrapCredentials();
   void setSshCredentials(const TCHAR *login, const TCHAR *password);
   void setVncPassword(const TCHAR *password);
   void changeIPAddress(const InetAddress& ipAddr);
   void changeZone(UINT32 newZone);
   void setTunnelId(const uuid& tunnelId, const TCHAR *certSubject);
   uint32_t setAgentCertificateMapping(CertificateMappingMethod method, const wchar_t *data);
   bool setFileUpdateConnection(const shared_ptr<AgentConnection>& connection);
   void clearFileUpdateConnection();
   void clearDataCollectionConfigFromAgent(AgentConnectionEx *conn);
   void scheduleDataCollectionSyncWithAgent();
   uint32_t getAgentCacheElementCount() const { return m_agentCacheElementCount; }
   void relatedNodeDataCollectionChanged() { onDataCollectionChange(); }
   void clearSshKey(uint32_t keyId)
   {
      lockProperties();
      if (m_sshKeyId == keyId)
      {
         m_sshKeyId = 0;
         setModified(MODIFY_NODE_PROPERTIES);
      }
      unlockProperties();
   }

   shared_ptr<ArpCache> getArpCache(bool forceRead = false);
   MacAddress findMacAddressInArpCache(const InetAddress& ipAddr);

   InterfaceList *getInterfaceList();
   shared_ptr<Interface> findInterfaceByIndex(uint32_t ifIndex) const;
   shared_ptr<Interface> findInterfaceByName(const TCHAR *name) const;
   shared_ptr<Interface> findInterfaceByAlias(const TCHAR *alias) const;
   shared_ptr<Interface> findInterfaceByMAC(const MacAddress& macAddr) const;
   shared_ptr<Interface> findInterfaceByIP(const InetAddress& addr) const;
   shared_ptr<Interface> findInterfaceBySubnet(const InetAddress& subnet) const;
   shared_ptr<Interface> findInterfaceInSameSubnet(const InetAddress& addr) const;
   shared_ptr<Interface> findInterfaceByLocation(const InterfacePhysicalLocation& location) const;
   shared_ptr<Interface> findBridgePort(uint32_t bridgePortNumber) const;
   bool isMyIP(const InetAddress& addr) const;
   bool getInterfaceStateFromDriver(const Interface& iface, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed);
   void getInterfaceStateFromSNMP(SNMP_Transport *pTransport, const Interface& iface, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed);
   void getInterfaceStateFromAgent(uint32_t ifIndex, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed);
   shared_ptr<RoutingTable> readRoutingTable();
   shared_ptr<RoutingTable> getRoutingTable();
   shared_ptr<RoutingTable> getCachedRoutingTable() const { return GetAttributeWithLock(m_routingTable, m_routingTableMutex); }
   shared_ptr<NetworkPath> getLastKnownNetworkPath() const { return GetAttributeWithLock(m_lastKnownNetworkPath, m_mutexProperties); }
   shared_ptr<LinkLayerNeighbors> getLinkLayerNeighbors() const { return GetAttributeWithLock(m_linkLayerNeighbors, m_topologyMutex); }
   bool isLinkLayerNeighborListPending() const;
   void invalidateLinkLayerNeighbor(uint32_t ifIndex);
   shared_ptr<VlanList> getVlans() const { return GetAttributeWithLock(m_vlans, m_topologyMutex); }
   shared_ptr<VrrpInfo> getVrrpInfo() const { return GetAttributeWithLock(m_vrrpInfo, m_mutexProperties); }
   shared_ptr<ComponentTree> getComponents() const { return GetAttributeWithLock(m_components, m_mutexProperties); }
   shared_ptr<DeviceView> getDeviceView() const { return GetAttributeWithLock(m_deviceView, m_mutexProperties); }
   unique_ptr<StringSet> getComponentSerialNumbers() const;
   bool getComponentIdentification(const wchar_t *serial, MutableString *vendor, MutableString *model) const;
   bool hasComponent(const wchar_t *serial) const { MutableString vendor, model; return getComponentIdentification(serial, &vendor, &model); }
   NXSL_Value *getComponentAssetsForNXSL(NXSL_VM *vm);

   ObjectArray<AccessPointInfo> *getAccessPoints();
   uint32_t getAccessPointCount() const;
   uint32_t getAccessPointCount(AccessPointState state) const;
   AccessPointState getAccessPointState(AccessPoint *ap, SNMP_Transport *snmpTransport, const StructArray<RadioInterfaceInfo>& radioInterfaces);

   ObjectArray<WirelessStationInfo> *getWirelessStations(uint32_t apId = 0) const;
   NXSL_Value *getWirelessStationsForNXSL(NXSL_VM *vm, uint32_t apId = 0) const;
   json_t *getRadioInterfacesAsJson() const;

   DataCollectionError getDhcpScopes(ObjectArray<DhcpScopeInfo> *scopes);
   DataCollectionError getDhcpLeases(const wchar_t *scopeId, ObjectArray<DhcpLeaseInfo> *leases);
   void getRadioName(uint32_t rfIndex, TCHAR *buffer, size_t bufSize) const;

   bool getNextHop(const InetAddress& srcAddr, const InetAddress& destAddr, InetAddress *nextHop, InetAddress *route, uint32_t *ifIndex, bool *isVpn, TCHAR *name);
   bool getOutwardInterface(const InetAddress& destAddr, InetAddress *srcAddr, uint32_t *srcIfIndex);

   bool getLldpLocalPortInfo(uint32_t idType, BYTE *id, size_t idLen, LLDP_LOCAL_PORT_INFO *port) const;
   bool getLldpLocalPortInfo(uint32_t localPortNumber, LLDP_LOCAL_PORT_INFO *port) const;
   void showLLDPInfo(ServerConsole *console) const;

   void setRequiredPollCount(uint32_t count) { m_requiredPollCount = count; markAsModified(MODIFY_NODE_PROPERTIES); }
   void setRecheckCapsFlag() { lockProperties(); m_runtimeFlags |= NDF_RECHECK_CAPABILITIES; unlockProperties(); }
   void resolveVlanPorts(VlanList *vlanList);
   void updateInterfaceNames(PollOutputWriter *output);
   void checkSubnetBinding();

   void forceConfigurationPoll() { lockProperties(); m_runtimeFlags |= ODF_FORCE_CONFIGURATION_POLL; unlockProperties(); }

   virtual bool isManagementStatusChangeAllowed(bool isManaged) override;
   virtual void onMgmtStatusChange(bool isManaged, int oldStatus) override;
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   bool checkAgentTrapId(uint64_t id);
   uint64_t getLastAgentTrapId() const { return m_lastAgentTrapId; }
   bool checkSNMPTrapId(uint32_t id);
   bool checkSyslogMessageId(uint64_t id);
   bool checkWindowsEventId(uint64_t id);
   bool checkAgentPushRequestId(uint64_t id);

   virtual uint32_t getMetricForClient(int origin, uint32_t userId, const wchar_t *name, wchar_t *buffer, size_t size) override;
   virtual uint32_t getListForClient(int origin, uint32_t userId, const wchar_t *name, StringList **list) override;
   virtual uint32_t getTableForClient(int origin, uint32_t userId, const wchar_t *name, shared_ptr<Table> *table) override;

   virtual DataCollectionError getInternalMetric(const TCHAR *name, TCHAR *buffer, size_t size) override;
   virtual DataCollectionError getInternalTable(const TCHAR *name, shared_ptr<Table> *result) override;

   DataCollectionError getMetricFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *metric, TCHAR *buffer, size_t size, int interpretRawValue, const TCHAR *context = nullptr, const TCHAR *snmpAgentName = nullptr);
   DataCollectionError getTableFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *oid, const ObjectArray<DCTableColumn> &columns, shared_ptr<Table> *table, const TCHAR *context = nullptr, bool addInstanceOidColumn = false, const TCHAR *snmpAgentName = nullptr);
   DataCollectionError getListFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *oid, StringList **list, const TCHAR *context = nullptr, const TCHAR *snmpAgentName = nullptr);
   DataCollectionError getOIDSuffixListFromSNMP(uint16_t port, SNMP_Version version, const TCHAR *baseOid, StringMap **values, const TCHAR *context = nullptr, const TCHAR *snmpAgentName = nullptr);
   DataCollectionError getMetricFromAgent(const TCHAR *metric, TCHAR *buffer, size_t size);
   DataCollectionError getMetricFromNetconf(const TCHAR *metric, TCHAR *buffer, size_t size);
   DataCollectionError getTableFromAgent(const TCHAR *metric, shared_ptr<Table> *table);
   DataCollectionError getListFromAgent(const TCHAR *metric, StringList **list);
   DataCollectionError getMetricFromSmclp(const wchar_t *metric, wchar_t *buffer, size_t size);
   DataCollectionError getTargetListFromSmclp(const wchar_t *target, StringList **list);
   DataCollectionError getPropertyListFromSmclp(const wchar_t *target, StringList **list);
   DataCollectionError getMetricFromDeviceDriver(const TCHAR *metric, TCHAR *buffer, size_t size);
   DataCollectionError getMetricFromModbus(const TCHAR *metric, TCHAR *buffer, size_t size, uint16_t defaultUnitId = 0xFFFF);
   DataCollectionError getMetricFromBACnet(const wchar_t *metric, wchar_t *buffer, size_t size);
   bool readBACnetDeviceInfo(uint32_t instance, BACnetDeviceInfo *info, StringBuffer *errorText);
   bool readBACnetDeviceObjects(uint32_t instance, ObjectArray<BACnetObjectInfo> *objects, StringBuffer *errorText);
   DataCollectionError readBACnetProperty(const wchar_t *reference, wchar_t *buffer, size_t size, uint32_t *proxyNodeId = nullptr, bool *proxyConnectionFailed = nullptr);
   DataCollectionError getMetricFromEtherNetIP(const TCHAR *metric, TCHAR *buffer, size_t size);

   double getMetricFromAgentAsDouble(const TCHAR *name, double defaultValue = 0);
   int32_t getMetricFromAgentAsInt32(const TCHAR *name, int32_t defaultValue = 0);
   uint32_t getMetricFromAgentAsUInt32(const TCHAR *name, uint32_t defaultValue = 0);
   int64_t getMetricFromAgentAsInt64(const TCHAR *name, int64_t defaultValue = 0);
   uint64_t getMetricFromAgentAsUInt64(const TCHAR *name, uint64_t defaultValue = 0);

   virtual NXSL_Value *getParentsForNXSL(NXSL_VM *vm) override;
   NXSL_Value *getInterfacesForNXSL(NXSL_VM *vm);
   NXSL_Value *getHardwareComponentsForNXSL(NXSL_VM* vm);
   NXSL_Value *getFirmwareForNXSL(NXSL_VM *vm);

   StructArray<FirmwareInfo> getFirmwareInformation() const { return GetAttributeWithLock(m_firmware, m_mutexProperties); }
   bool getMainFirmware(FirmwareInfo *firmware) const;
   bool updateFirmwareInformation(const StructArray<FirmwareInfo>& firmware);
   NXSL_Value* getSoftwarePackagesForNXSL(NXSL_VM* vm);
   NXSL_Value* getInstalledPackagesForNXSL(NXSL_VM* vm, const wchar_t *filter = nullptr, bool useRegex = false);
   NXSL_Value *getOSPFAreasForNXSL(NXSL_VM *vm);
   NXSL_Value *getOSPFNeighborsForNXSL(NXSL_VM *vm);

   json_t *getHardwareComponentsAsJSON();
   json_t *getSoftwarePackagesAsJSON(const wchar_t *filter = nullptr);

   ObjectArray<AgentParameterDefinition> *openParamList(int origin);
   void closeParamList() { unlockProperties(); }

   ObjectArray<AgentTableDefinition> *openTableList();
   void closeTableList() { unlockProperties(); }

   ObjectArray<AgentListDefinition> *openListList();
   void closeListList() { unlockProperties(); }

   void getSmclpMetrics(StringSet *metrics) const;

   shared_ptr<AgentConnectionEx> createAgentConnection(bool sendServerId = false);
   void updateTlsTunnelCapability(bool supported);
   shared_ptr<AgentTunnel> establishReverseAgentTunnel(bool *legacyAllowed);
   shared_ptr<AgentConnectionEx> getAgentConnection(bool forcePrimary = false);
   shared_ptr<AgentConnectionEx> acquireProxyConnection(ProxyType type, bool validate = false);
   SNMP_Transport *createSnmpTransport(uint16_t port = 0, SNMP_Version version = SNMP_VERSION_DEFAULT, const char *context = nullptr, const char *community = nullptr, bool pollerMessageOnFailure = false, uint32_t *proxyNodeId = nullptr, bool *proxyConnectionFailed = nullptr);
   SNMP_Transport *createSnmpTransportForPoller(uint32_t *proxyNodeId = nullptr, bool *proxyConnectionFailed = nullptr) { return createSnmpTransport(0, SNMP_VERSION_DEFAULT, nullptr, nullptr, true, proxyNodeId, proxyConnectionFailed); }
   SNMP_Transport *createSnmpTransportForAgent(const wchar_t *agentName, bool *agentNotFound = nullptr);
   SNMP_SecurityContext getSnmpSecurityContext() const;
   SNMP_SecurityContext getSnmpTrapSecurityContext() const;
   AdditionalSnmpAgent *getAdditionalSnmpAgent(const wchar_t *name) const;
   void getAdditionalSnmpAgentNames(StringList *names) const;
   ObjectArray<SNMP_SecurityContext> *getAdditionalSnmpSecurityContexts() const;
   void reportSnmpTrapAuthFailure(TrapCredentialCheckResult reason, const SNMP_PDU& pdu, const InetAddress& sourceAddress);

   shared_ptr<SSHInteractiveChannel> openInteractiveSSHChannel(const wchar_t *login, const wchar_t *password, uint32_t keyId);

   ModbusTransport *createModbusTransport(uint16_t unitId, uint32_t *proxyNodeId = nullptr, bool *proxyConnectionFailed = nullptr);

   InetAddress getEffectiveEtherNetIPAddress() const { return m_eipAddress.isValidUnicast() ? m_eipAddress : m_ipAddress; }

   uint32_t getEffectiveSnmpProxy(ProxySelection proxySelection = ProxySelection::AVAILABLE);
   uint32_t getEffectiveEtherNetIPProxy(ProxySelection proxySelection = ProxySelection::AVAILABLE);
   uint32_t getEffectiveMqttProxy();
   uint32_t getEffectiveModbusProxy(ProxySelection proxySelection = ProxySelection::AVAILABLE);
   uint32_t getEffectiveBACnetProxy(ProxySelection proxySelection = ProxySelection::AVAILABLE);
   uint32_t getEffectiveSshProxy();
   uint32_t getEffectiveNetconfProxy();
   uint32_t getEffectiveVncProxy();
   uint32_t getEffectiveIcmpProxy();
   uint32_t getEffectiveAgentProxy();
   uint32_t getEffectiveTcpProxy();

   uint32_t pingAddress(const InetAddress& addr, const wchar_t *indent);

   void writeParamListToMessage(NXCPMessage *pMsg, int origin, WORD flags);
   void writeListListToMessage(NXCPMessage *msg);
   void writeWinPerfObjectsToMessage(NXCPMessage *msg);
   void writePackageListToMessage(NXCPMessage *msg);
   void writeWsListToMessage(NXCPMessage *msg, uint32_t apId = 0);
   void writeHardwareListToMessage(NXCPMessage *msg);
   void writeOSPFDataToMessage(NXCPMessage *msg);

   shared_ptr<Table> wsListAsTable();

   uint32_t wakeUp();

   UINT32 checkNetworkService(UINT32 *pdwStatus, const InetAddress& ipAddr, int iServiceType, WORD wPort = 0,
                              WORD wProto = 0, TCHAR *pszRequest = nullptr, TCHAR *pszResponse = nullptr, UINT32 *responseTime = nullptr);

   uint64_t getLastEventId(int index) const { return ((index >= 0) && (index < MAX_LAST_EVENTS)) ? m_lastEvents[index] : 0; }
   void setLastEventId(int index, uint64_t eventId) { if ((index >= 0) && (index < MAX_LAST_EVENTS)) m_lastEvents[index] = eventId; }
   void setRoutingLoopEvent(const InetAddress& address, uint32_t nodeId, uint64_t eventId);

   uint32_t callSnmpEnumerate(const TCHAR *rootOid, uint32_t (*handler)(SNMP_Variable*, SNMP_Transport*, void*), void *callerData,
         const char *context = nullptr, bool failOnShutdown = false);
   template<typename T> uint32_t callSnmpEnumerate(const TCHAR *rootOid, uint32_t (*handler)(SNMP_Variable*, SNMP_Transport*, T*),
         T *callerData, const char *context = nullptr, bool failOnShutdown = false)
   {
      return callSnmpEnumerate(rootOid, reinterpret_cast<uint32_t (*)(SNMP_Variable*, SNMP_Transport*, void*)>(handler), callerData, context, failOnShutdown);
   }
   uint32_t callSnmpEnumerate(const wchar_t *agentName, const TCHAR *rootOid, uint32_t (*handler)(SNMP_Variable*, SNMP_Transport*, void*),
         void *callerData, const char *context = nullptr, bool failOnShutdown = false);
   template<typename T> uint32_t callSnmpEnumerate(const wchar_t *agentName, const TCHAR *rootOid,
         uint32_t (*handler)(SNMP_Variable*, SNMP_Transport*, T*), T *callerData, const char *context = nullptr, bool failOnShutdown = false)
   {
      return callSnmpEnumerate(agentName, rootOid, reinterpret_cast<uint32_t (*)(SNMP_Variable*, SNMP_Transport*, void*)>(handler), callerData, context, failOnShutdown);
   }

   shared_ptr<NetworkMapObjectList> getAndUpdateL2Topology(uint32_t *status, int radius, bool useL1Topology);
   shared_ptr<NetworkMapObjectList> buildL2Topology(int radius, bool includeEndNodes, bool useL1Topology, bool includeWiFiClients, NetworkMap *filterProvider);
   shared_ptr<ForwardingDatabase> getSwitchForwardingDatabase();
   shared_ptr<ForwardingDatabase> getCachedSwitchForwardingDatabase() const { return GetAttributeWithLock(m_fdb, m_topologyMutex); }
   shared_ptr<NetObj> findConnectionPoint(UINT32 *localIfId, BYTE *localMacAddr, int *type);
   void addHostConnections(LinkLayerNeighbors *nbs);
   void addExistingConnections(LinkLayerNeighbors *nbs);
   void getL2Connections(uint32_t secondNodeId, ObjectArray<ObjLink> *links);

   bool getIcmpStatistics(const TCHAR *target, uint32_t *last, uint32_t *min, uint32_t *max, uint32_t *avg, uint32_t *loss, uint32_t *jitter) const;
   DataCollectionError getIcmpStatistic(const wchar_t *param, IcmpStatFunction function, wchar_t *value) const;
   StringList *getIcmpStatCollectors() const;
   void updateIcmpStatisticPeriod(uint32_t period);

   NetworkDeviceDriver *getDriver() const { return m_driver; }
   /**
    * Get network device driver together with its data in one consistent read. Callers outside of node's
    * poller lock must use this method, as configuration poll can replace both at any time.
    */
   std::pair<NetworkDeviceDriver*, shared_ptr<DriverData>> getDriverWithData() const
   {
      lockProperties();
      std::pair<NetworkDeviceDriver*, shared_ptr<DriverData>> result(m_driver, m_driverData);
      unlockProperties();
      return result;
   }
   std::pair<NetworkDeviceDriver*, shared_ptr<DriverData>> getUsableDriverWithData(DeviceContext *context) const;
   const char *getAgentAIToolsSchema() const { return m_agentAIToolsSchema; }
   bool hasAgentAITools() const { return m_agentAIToolsSchema != nullptr; }

   void incSyslogMessageCount();
   void incSnmpTrapCount();
   void updateAgentTrafficCounters(uint64_t bytesSent, uint64_t bytesReceived)
   {
      if (bytesSent > 0)
         InterlockedAdd64(&m_agentTrafficBytesSent, bytesSent);
      if (bytesReceived > 0)
         InterlockedAdd64(&m_agentTrafficBytesReceived, bytesReceived);
   }
   bool checkTrapShouldBeProcessed();

   static const TCHAR *typeName(NodeType type);
};

/**
 * Concrete DeviceContext implementation backed by a Node object. Provides SNMP and SSH
 * access using the node's configured credentials. SNMP transport can be supplied by the
 * caller (not owned by the context) or created lazily on first use; SSH channels are
 * always opened lazily. Availability can be further restricted to given set of transports
 * (bit mask of NDD_TRANSPORT_* constants), e.g. to those confirmed during current poll.
 */
class NXCORE_EXPORTABLE NodeDeviceContext : public DeviceContext
{
private:
   shared_ptr<Node> m_node;
   shared_ptr<SSHInteractiveChannel> m_sshChannel;
   SNMP_Transport *m_snmpTransport;
   bool m_ownSnmpTransport;
   uint32_t m_allowedTransports;

public:
   NodeDeviceContext(const shared_ptr<Node>& node, SNMP_Transport *snmpTransport = nullptr, uint32_t allowedTransports = 0xFFFFFFFF);
   ~NodeDeviceContext();

   bool isSSHCommandChannelAvailable() override;
   bool isSSHInteractiveChannelAvailable() override;
   bool isSNMPAvailable() override;
   bool isNETCONFAvailable() override;

   SSHInteractiveChannel *getInteractiveSSH() override;
   bool executeSSHCommand(const char *command, ByteStream *output) override;
   SNMP_Transport *getSNMPTransport() override;
   int executeNETCONFRequests(int count, const char * const *requests, char **replies, uint32_t timeout) override;
};

/**
 * Subnet
 */
class NXCORE_EXPORTABLE Subnet : public NetObj
{
private:
   typedef NetObj super;

protected:
   InetAddress m_ipAddress;
   int32_t m_zoneUIN;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;

public:
   Subnet();
   Subnet(const InetAddress& addr, int32_t zoneUIN, bool bSyntheticMask);
   Subnet(const TCHAR *name, const InetAddress& addr, int32_t zoneUIN);
   virtual ~Subnet();

   shared_ptr<Subnet> self() { return static_pointer_cast<Subnet>(NObject::self()); }
   shared_ptr<const Subnet> self() const { return static_pointer_cast<const Subnet>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_SUBNET; }
   virtual InetAddress getPrimaryIpAddress() const override { return getIpAddress(); }
   virtual uint32_t getDeleteEventCode() const override;
   virtual bool isContainerObject() const override { return true; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }

   virtual json_t *toJson(uint32_t flags = 0) override;

   void addNode(const shared_ptr<Node>& node)
   {
      linkObjects(self(), node);
      calculateCompoundStatus(true);
   }

   virtual bool showThresholdSummary() const override;
   virtual bool isMaintenanceApplicable() const override { return true; }

   InetAddress getIpAddress() const { return GetAttributeWithLock(m_ipAddress, m_mutexProperties); }
   bool isSyntheticMask() const { return (m_flags & SF_SYNTETIC_MASK) > 0; }
   bool isManuallyCreated() const { return (m_flags & SF_MANUALLY_CREATED) > 0; }
   bool isPointToPoint() const;

   void setCorrectMask(const InetAddress& addr);

   MacAddress findMacAddress(const InetAddress& ipAddr);

   UINT32 *buildAddressMap(int *length);
};

/**
 * Universal root object
 */
class NXCORE_EXPORTABLE UniversalRoot : public NetObj
{
   using NetObj::loadFromDatabase;

private:
   typedef NetObj super;

public:
   UniversalRoot();
   virtual ~UniversalRoot();

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   void loadFromDatabase(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
   virtual void postLoad() override;
};

/**
 * Service root
 */
class NXCORE_EXPORTABLE ServiceRoot : public UniversalRoot
{
private:
   typedef UniversalRoot super;

public:
   ServiceRoot();

   shared_ptr<ServiceRoot> self() { return static_pointer_cast<ServiceRoot>(NObject::self()); }
   shared_ptr<const ServiceRoot> self() const { return static_pointer_cast<const ServiceRoot>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_SERVICEROOT; }

   virtual bool showThresholdSummary() const override;
   virtual bool isMaintenanceApplicable() const override { return true; }
   virtual bool isContainerObject() const override { return true; }

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;
};

/**
 * Template root
 */
class NXCORE_EXPORTABLE TemplateRoot : public UniversalRoot
{
private:
   typedef UniversalRoot super;

public:
   TemplateRoot();

   virtual int getObjectClass() const override { return OBJECT_TEMPLATEROOT; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Generic container object
 */
class NXCORE_EXPORTABLE ContainerBase
{
private:
   NetObj *m_this;
   uint32_t *m_childIdList;

protected:
   void postLoad();

public:
   ContainerBase(NetObj *_this)
   {
      m_this = _this;
      m_childIdList = nullptr;
   }
   virtual ~ContainerBase();

   bool saveToDatabase(DB_HANDLE hdb);
   bool deleteFromDatabase(DB_HANDLE hdb);
   void loadFromDatabase(DB_HANDLE hdb, uint32_t id);
};

/**
 * Generic container object
 */
class NXCORE_EXPORTABLE AbstractContainer : public NetObj, ContainerBase
{
private:
   typedef NetObj super;

public:
   AbstractContainer() : super(), ContainerBase(this) {}
   AbstractContainer(const TCHAR *name);

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual void postLoad() override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Object container
 */
class NXCORE_EXPORTABLE Container : public AbstractContainer, public AutoBindTarget, public Pollable
{
protected:
   typedef AbstractContainer super;

   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   Container() : super(), AutoBindTarget(this), Pollable(this, Pollable::AUTOBIND) {}
   Container(const TCHAR *name) : super(name), AutoBindTarget(this), Pollable(this, Pollable::AUTOBIND) {}

   shared_ptr<Container> self() { return static_pointer_cast<Container>(NObject::self()); }
   shared_ptr<const Container> self() const { return static_pointer_cast<const Container>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CONTAINER; }
   virtual bool isContainerObject() const override { return true; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool showThresholdSummary() const override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual bool isMaintenanceApplicable() const override { return true; }
};

/**
 * Template group object
 */
class NXCORE_EXPORTABLE TemplateGroup : public AbstractContainer
{
protected:
   typedef AbstractContainer super;

public:
   TemplateGroup() : AbstractContainer() { }
   TemplateGroup(const TCHAR *name) : super(name) { m_status = STATUS_NORMAL; }

   virtual int getObjectClass() const override { return OBJECT_TEMPLATEGROUP; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual void postLoad() override;

   virtual bool showThresholdSummary() const override;
};

/**
 * Rack element type
 */
enum class RackElementType
{
   PATCH_PANEL = 0,
   FILLER_PANEL = 1,
   ORGANISER = 2,
   PDU = 3
};

/**
 * Passive rack element
 */
class NXCORE_EXPORTABLE RackPassiveElement
{
private:
   uint32_t m_id;
   TCHAR *m_name;
   RackElementType m_type;
   uint16_t m_position;
   uint16_t m_height;
   RackOrientation m_orientation;
   uint32_t m_portCount;
   uuid m_imageFront;
   uuid m_imageRear;

public:
   RackPassiveElement(DB_RESULT hResult, int row);
   RackPassiveElement(const NXCPMessage& request, uint32_t base);
   RackPassiveElement(json_t *json);
   ~RackPassiveElement()
   {
      MemFree(m_name);
   }

   bool deleteChildren(DB_HANDLE hdb, uint32_t parentId);

   bool saveToDatabase(DB_HANDLE hdb, uint32_t parentId) const;
   void fillMessage(NXCPMessage *pMsg, uint32_t base) const;
   void updateFromJson(json_t *json);
   json_t *toJson() const;

   uint32_t getId() const { return m_id; }
   RackElementType getType() const { return m_type; }

   String toString() const;
};

/**
 * Rack object
 */
class NXCORE_EXPORTABLE Rack : public DataCollectionTarget, public ContainerBase
{
protected:
   typedef DataCollectionTarget super;

protected:
   int m_height;   // Rack height in units
   bool m_topBottomNumbering;
   int32_t m_width;        // External cabinet width in mm
   int32_t m_depth;        // External cabinet depth in mm
   int32_t m_roomX;        // Position of footprint reference corner in room coordinates, mm
   int32_t m_roomY;
   int32_t m_roomRotation; // Rotation in degrees (front direction)
   ObjectArray<RackPassiveElement> m_passiveElements;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void prepareForDeletion() override;
   virtual void onObjectDelete(const NetObj& object) override;
   virtual void onParentRemove(const NetObj& parent) override;

   bool hasRoomParent(uint32_t ignoredRoomId) const;

   virtual StringMap *getInstanceList(DCObject *dco) override;

public:
   Rack();
   Rack(const TCHAR *name, int height, int32_t width = DEFAULT_RACK_WIDTH, int32_t depth = DEFAULT_RACK_DEPTH);

   shared_ptr<Rack> self() { return static_pointer_cast<Rack>(NObject::self()); }
   shared_ptr<const Rack> self() const { return static_pointer_cast<const Rack>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_RACK; }
   virtual uint32_t validateParent(const NetObj& parent, const NetObj *replacedParent) const override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual void postLoad() override;
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual bool showThresholdSummary() const override;

   virtual void enterMaintenanceMode(uint32_t userId, const TCHAR *comments) override;
   virtual void leaveMaintenanceMode(uint32_t userId) override;

   int getHeight() const { return m_height; }
   bool isTopBottomNumbering() const { return m_topBottomNumbering; }
   int32_t getWidth() const { return m_width; }
   int32_t getDepth() const { return m_depth; }
   int32_t getRoomX() const { return m_roomX; }
   int32_t getRoomY() const { return m_roomY; }
   int32_t getRoomRotation() const { return m_roomRotation; }
   bool isPlacedInRoom() const { return (m_flags & RKF_PLACED_IN_ROOM) != 0; }

   json_t *roomPlacementToJson();

   String getRackPasiveElementDescription(uint32_t id);

   json_t *getRackLayout(uint32_t userId);

   uint32_t createPassiveElementFromJson(json_t *json, json_t **element);
   uint32_t updatePassiveElementFromJson(uint32_t elementId, json_t *json, json_t **element);
   uint32_t deletePassiveElement(uint32_t elementId);

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;
};

/**
 * Zone proxy information
 */
struct ZoneProxy
{
   uint32_t nodeId;
   bool isAvailable;    // True if proxy is available
   VolatileCounter assignments;  // Number of objects where this proxy is assigned
   int64_t rawDataSenderLoad;
   double cpuLoad;
   double dataCollectorLoad;
   double dataSenderLoad;
   double dataSenderLoadTrend;
   time_t loadBalanceTimestamp;

   ZoneProxy(uint32_t _nodeId)
   {
      nodeId = _nodeId;
      isAvailable = false;
      assignments = 0;
      rawDataSenderLoad = 0;
      cpuLoad = 0;
      dataCollectorLoad = 0;
      dataSenderLoad = 0;
      dataSenderLoadTrend = 0;
      loadBalanceTimestamp = TIMESTAMP_NEVER;
   }

   int compareLoad(const ZoneProxy *p)
   {
      if (dataSenderLoadTrend == 0)
         return (p->dataSenderLoadTrend != 0) ? -1 : 0;

      if (p->dataSenderLoadTrend == 0)
         return (dataSenderLoadTrend != 0) ? 1 : 0;

      if ((dataSenderLoadTrend < 0) && (p->dataSenderLoadTrend > 0))
         return -1;

      if ((dataSenderLoadTrend > 0) && (p->dataSenderLoadTrend < 0))
         return 1;

      double d = fabs(dataSenderLoadTrend) - fabs(p->dataSenderLoadTrend);
      if (fabs(d) > 0.1)
         return (d < 0) ? -1 : 1;

      d = dataSenderLoad - p->dataSenderLoad;
      if (fabs(d) > 0.1)
         return (d < 0) ? -1 : 1;

      d = dataCollectorLoad - p->dataCollectorLoad;
      if (fabs(d) > 0.1)
         return (d < 0) ? -1 : 1;

      d = cpuLoad - p->cpuLoad;
      if (fabs(d) > 0.1)
         return (d < 0) ? -1 : 1;

      return 0;
   }

   json_t *toJson() const
   {
      json_t *root = json_object();
      json_object_set_new(root, "nodeId", json_integer(nodeId));
      return root;
   }
};

/**
 * Zone object
 */
class NXCORE_EXPORTABLE Zone : public NetObj, public Pollable
{
protected:
   typedef NetObj super;

protected:
   int32_t m_uin;
   SharedPointerIndex<ZoneProxy> m_proxyNodes;
   BYTE m_proxyAuthKey[ZONE_PROXY_KEY_LENGTH];
   InetAddressIndex *m_idxNodeByAddr;
   InetAddressIndex *m_idxInterfaceByAddr;
   InetAddressIndex *m_idxSubnetByAddr;
   time_t m_lastHealthCheck;
   bool m_lockedForHealthCheck;

   virtual void fillMessageLockedEssential(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromMessageInternalStage2(const NXCPMessage& msg, ClientSession *session) override;

   void updateProxyLoadData(shared_ptr<Node> node);
   void migrateProxyLoad(ZoneProxy *source, ZoneProxy *target);
   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   Zone();
   Zone(int32_t uin, const TCHAR *name);
   virtual ~Zone();

   shared_ptr<Zone> self() { return static_pointer_cast<Zone>(NObject::self()); }
   shared_ptr<const Zone> self() const { return static_pointer_cast<const Zone>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_ZONE; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual void onObjectDelete(const NetObj& object) override;

   virtual bool showThresholdSummary() const override;
   virtual bool isMaintenanceApplicable() const override { return true; }
   virtual bool isContainerObject() const override { return true; }

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   int32_t getUIN() const { return m_uin; }

   uint32_t getProxyNodeId(NetObj *object, bool backup = false);
   uint32_t getAvailableProxyNodeId(NetObj *object);
   bool isProxyNode(uint32_t nodeId) const { return m_proxyNodes.contains(nodeId); }
   uint32_t getProxyNodeAssignments(uint32_t nodeId) const;
   bool isProxyNodeAvailable(uint32_t nodeId) const;
   IntegerArray<uint32_t> getAllProxyNodes() const;
   void fillAgentConfigurationMessage(NXCPMessage *msg) const;

   shared_ptr<AgentConnectionEx> acquireConnectionToProxy(bool validate = false);

   void addProxy(const Node& node);
   void updateProxyStatus(const shared_ptr<Node>& node, bool activeMode);

   virtual bool lockForStatusPoll() override;

   void addToIndex(const shared_ptr<Subnet>& subnet) { m_idxSubnetByAddr->put(subnet->getIpAddress(), subnet); }
   void addToIndex(const InetAddress& addr, const shared_ptr<Subnet>& subnet) { m_idxSubnetByAddr->put(addr, subnet); }
   void addToIndex(const shared_ptr<Interface>& iface) { m_idxInterfaceByAddr->put(iface->getIpAddressList(), iface); }
   void addToIndex(const InetAddress& addr, const shared_ptr<Interface>& iface) { m_idxInterfaceByAddr->put(addr, iface); }
   void addToIndex(const shared_ptr<Node>& node) { m_idxNodeByAddr->put(node->getIpAddress(), node); }
   void addToIndex(const InetAddress& addr, const shared_ptr<Node>& node) { m_idxNodeByAddr->put(addr, node); }
   void removeFromIndex(const Subnet& subnet) { m_idxSubnetByAddr->remove(subnet.getIpAddress()); }
   void removeFromSubnetIndex(const InetAddress& addr) { m_idxSubnetByAddr->remove(addr); }
   void removeFromIndex(const Interface& iface);
   void removeFromInterfaceIndex(const InetAddress& addr) { m_idxInterfaceByAddr->remove(addr); }
   void removeFromIndex(const Node& node) { m_idxNodeByAddr->remove(node.getIpAddress()); }
   void removeFromNodeIndex(const InetAddress& addr) { m_idxNodeByAddr->remove(addr); }
   void updateInterfaceIndex(const InetAddress& oldIp, const InetAddress& newIp, const shared_ptr<Interface>& iface);
   void takeAddressIndexes(Zone *source);
   void updateNodeIndex(const InetAddress& oldIp, const InetAddress& newIp, const shared_ptr<Node>& node);
   shared_ptr<Subnet> getSubnetByAddr(const InetAddress& ipAddr) const { return static_pointer_cast<Subnet>(m_idxSubnetByAddr->get(ipAddr)); }
   shared_ptr<Interface> getInterfaceByAddr(const InetAddress& ipAddr) const { return static_pointer_cast<Interface>(m_idxInterfaceByAddr->get(ipAddr)); }
   shared_ptr<Node> getNodeByAddr(const InetAddress& ipAddr) const { return static_pointer_cast<Node>(m_idxNodeByAddr->get(ipAddr)); }
   shared_ptr<Subnet> findSubnet(bool (*comparator)(NetObj *, void *), void *context) const { return static_pointer_cast<Subnet>(m_idxSubnetByAddr->find(comparator, context)); }
   shared_ptr<Interface> findInterface(bool (*comparator)(NetObj *, void *), void *context) const { return static_pointer_cast<Interface>(m_idxInterfaceByAddr->find(comparator, context)); }
   shared_ptr<Node> findNode(bool (*comparator)(NetObj *, void *), void *context) const { return static_pointer_cast<Node>(m_idxNodeByAddr->find(comparator, context)); }
   void forEachSubnet(void (*callback)(const InetAddress& addr, NetObj *, void *), void *context) const { m_idxSubnetByAddr->forEach(callback, context); }
   unique_ptr<SharedObjectArray<NetObj>> getSubnets() const { return m_idxSubnetByAddr->getObjects(); }

   void dumpState(ServerConsole *console) const;
   void dumpInterfaceIndex(ServerConsole *console) const;
   void dumpNodeIndex(ServerConsole *console) const;
   void dumpSubnetIndex(ServerConsole *console) const;
};

/**
 * Entire network
 */
class NXCORE_EXPORTABLE Network : public NetObj
{
   using NetObj::loadFromDatabase;

protected:
   typedef NetObj super;

public:
   Network();
   virtual ~Network();

   virtual int getObjectClass() const override { return OBJECT_NETWORK; }
   virtual bool saveToDatabase(DB_HANDLE hdb) override;

   virtual bool showThresholdSummary() const override;
   virtual bool isMaintenanceApplicable() const override { return true; }
   virtual bool isContainerObject() const override { return true; }

   void loadFromDatabase(DB_HANDLE hdb, DB_STATEMENT *prepartedStatements);
};

/**
 * Condition
 */
class NXCORE_EXPORTABLE ConditionObject : public NetObj, public Pollable
{
protected:
   typedef NetObj super;

protected:
   StructArray<INPUT_DCI> m_dciList;
   TCHAR *m_scriptSource;
   NXSL_Program *m_script;
   uint32_t m_activationEventCode;
   uint32_t m_deactivationEventCode;
   uint32_t m_sourceObject;
   int m_activeStatus;
   int m_inactiveStatus;
   bool m_isActive;
   time_t m_lastPoll;
   bool m_queuedForPolling;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   void check();

public:
   ConditionObject();
   ConditionObject(bool hidden);
   virtual ~ConditionObject();

   shared_ptr<ConditionObject> self() { return static_pointer_cast<ConditionObject>(NObject::self()); }
   shared_ptr<const ConditionObject> self() const { return static_pointer_cast<const ConditionObject>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CONDITION; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual bool lockForStatusPoll() override;
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   int getCacheSizeForDCI(uint32_t itemId);

   bool isUsingEvent(uint32_t eventCode) const { return (eventCode == m_activationEventCode || eventCode == m_deactivationEventCode); }
};

/**
 * Network map root
 */
class NXCORE_EXPORTABLE NetworkMapRoot : public UniversalRoot
{
protected:
   typedef UniversalRoot super;

public:
   NetworkMapRoot();

   virtual int getObjectClass() const override { return OBJECT_NETWORKMAPROOT; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Network map group object
 */
class NXCORE_EXPORTABLE NetworkMapGroup : public AbstractContainer
{
protected:
   typedef AbstractContainer super;

public:
   NetworkMapGroup() : super() { }
   NetworkMapGroup(const TCHAR *name) : super(name) { }

   virtual int getObjectClass() const override { return OBJECT_NETWORKMAPGROUP; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual bool showThresholdSummary() const override;
};

/**
 * Network map object location
 */
struct NetworkMapObjectLocation
{
   uint32_t objectId;
   int32_t posX;
   int32_t posY;
};

/**
 * Content of network map
 */
struct NXCORE_EXPORTABLE NetworkMapContent
{
   ObjectArray<NetworkMapElement> m_elements;
   ObjectArray<NetworkMapLink> m_links;

   NetworkMapContent();
   NetworkMapContent(const NetworkMapContent& src);

   uint32_t objectIdFromElementId(uint32_t eid) const;
   uint32_t elementIdFromObjectId(uint32_t eid) const;
};

class NetworkMapLinkContainer;

/**
 * Network map object
 */
class NXCORE_EXPORTABLE NetworkMap : public NetObj, public AutoBindTarget, public Pollable, public DelegateObject
{
protected:
   typedef NetObj super;

protected:
   uint16_t m_mapType;
   IntegerArray<uint32_t> m_seedObjects;
   uint16_t m_discoveryRadius;
   uint16_t m_layout;
   uint32_t m_backgroundColor;
   uint32_t m_defaultLinkColor;
   uint16_t m_defaultLinkColorSource;
   uint16_t m_defaultLinkRouting;
   uint16_t m_defaultLinkWidth;
   uint16_t m_defaultLinkStyle;
   uint16_t m_objectDisplayMode;
   int16_t m_backgroundZoom;
   double m_backgroundLatitude;
   double m_backgroundLongitude;
   uuid m_background;
   int32_t m_width;
   int32_t m_height;
   TCHAR *m_filterSource;
   NXSL_Program *m_filter;
   TCHAR *m_linkStylingScriptSource;
   NXSL_Program *m_linkStylingScript;
   uint32_t m_nextElementId;
   uint32_t m_nextLinkId;
   NetworkMapContent m_mapContent;
   StructArray<NetworkMapObjectLocation> m_deletedObjects;
   bool m_updateFailed;
   int m_displayPriority;
   MapCanvasType m_canvasType;
   MapInitialViewMode m_initialViewMode;
   int32_t m_linkMergeThreshold;  // 0 = do not merge, N = merge when more than N parallel links

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void mapUpdatePoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

   void reconcileElementChanges(const ObjectArray<NetworkMapElement>& newElements);

   bool buildTopologyGraph(NetworkMapObjectList *graph, int mapType);
   bool buildTopologyGraphFromSeed(const shared_ptr<Node>& seed, NetworkMapObjectList *graph, int mapType);
   bool connectTopologySubgraphs(NetworkMapObjectList *graph, int mapType, const ObjectArray<IntegerArray<uint32_t>>& unconnectedSubgraphs);
   void updateObjects(const NetworkMapObjectList& objects);
   void updateLinks();
   bool mergeLinks(NetworkMapContent *content, const ObjectArray<ObjLink>& links);

   void setFilter(const TCHAR *filter);
   void setLinkStylingScript(const TCHAR *script);
   void updateLinkDataSource(NetworkMapLinkContainer *linkContainer);

public:
   NetworkMap();
   NetworkMap(const NetworkMap &src);
   NetworkMap(int type, const IntegerArray<uint32_t>& seeds);
   virtual ~NetworkMap();

   shared_ptr<NetworkMap> self() { return static_pointer_cast<NetworkMap>(NObject::self()); }
   shared_ptr<const NetworkMap> self() const { return static_pointer_cast<const NetworkMap>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_NETWORKMAP; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual void onObjectDelete(const NetObj& object) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   uint16_t getMapType() const { return m_mapType; }
   uint16_t getDiscoveryRadius() const { return m_discoveryRadius; }
   uint16_t getLayout() const { return m_layout; }
   uint32_t getBackgroundColor() const { return m_backgroundColor; }
   int16_t getBackgroundZoom() const { return m_backgroundZoom; }
   double getBackgroundLatitude() const { return m_backgroundLatitude; }
   double getBackgroundLongitude() const { return m_backgroundLongitude; }
   uuid getBackgroundImageId() const { return m_background; }
   uint32_t getDefaultLinkColor() const { return m_defaultLinkColor; }
   uint16_t getDefaultLinkRouting() const { return m_defaultLinkRouting; }
   uint16_t getDefaultLinkWidth() const { return m_defaultLinkWidth; }
   uint16_t getDefaultLinkStyle() const { return m_defaultLinkStyle; }
   uint16_t getObjectDisplayMode() const { return m_objectDisplayMode; }
   MapCanvasType getCanvasType() const { return m_canvasType; }
   MapInitialViewMode getInitialViewMode() const { return m_initialViewMode; }
   int32_t getLinkMergeThreshold() const { return m_linkMergeThreshold; }
   void setCanvasType(MapCanvasType canvasType) { m_canvasType = canvasType; }
   void setInitialViewMode(MapInitialViewMode mode) { m_initialViewMode = mode; }
   int32_t getWidth() const { return m_width; }
   int32_t getHeight() const { return m_height; }
   bool isUpdateFailed() const { return m_updateFailed; }
   bool isShowTraffic() const { return (m_flags & MF_SHOW_TRAFFIC) > 0; }

   NXSL_Array *getSeedObjectsForNXSL(NXSL_VM *vm) const;

   void updateContent();
   void clone(const wchar_t *name, const wchar_t *alias, const shared_ptr<NetObj>& parent);
   void updateObjectLocation(const NXCPMessage& msg);

   void setBackgroundColor(uint32_t color) { m_backgroundColor = color; }

   bool isAllowedOnMap(const shared_ptr<NetObj>& object);
   void autoConnectNodes(const IntegerArray<uint32_t> &nodeList);
};

/**
 * Wireless domain class
 */
class NXCORE_EXPORTABLE WirelessDomain : public AbstractContainer, public Pollable
{
private:
   typedef AbstractContainer super;

protected:
   int m_apCount[4];
   int32_t m_zoneUIN;            // -1 = inherit from controller, >= 0 = explicit zone

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   WirelessDomain();
   WirelessDomain(const TCHAR *name);
   virtual ~WirelessDomain();

   shared_ptr<WirelessDomain> self() { return static_pointer_cast<WirelessDomain>(NObject::self()); }
   shared_ptr<const WirelessDomain> self() const { return static_pointer_cast<const WirelessDomain>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_WIRELESSDOMAIN; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   virtual int32_t getZoneUIN() const override { return m_zoneUIN; }

   virtual json_t *toJson(uint32_t flags = 0) override;

   int32_t getEffectiveZoneUIN() const;

   unique_ptr<SharedObjectArray<Node>> getControllers() const;
   unique_ptr<SharedObjectArray<AccessPoint>> getAccessPoints() const;

   shared_ptr<AccessPoint> findAccessPointByMAC(const MacAddress& macAddr) const;
   shared_ptr<AccessPoint> findAccessPointByBSSID(const BYTE *bssid) const;
   shared_ptr<AccessPoint> findAccessPointByRadioId(uint32_t rfIndex) const;
   shared_ptr<AccessPoint> findAccessPointBySerial(const TCHAR *serial) const;
   shared_ptr<AccessPoint> findAccessPointForStation(const WirelessStationInfo& ws) const;

   ObjectArray<WirelessStationInfo> *getWirelessStations();

   int getApCountUp() const { return m_apCount[AP_UP]; }
   int getApCountDown() const { return m_apCount[AP_DOWN]; }
   int getApCountUnprovisioned() const { return m_apCount[AP_UNPROVISIONED]; }
   int getApCountUnknown() const { return m_apCount[AP_UNKNOWN]; }

   void addController(const shared_ptr<Node>& node)
   {
      linkObjects(self(), node);
      calculateCompoundStatus(true);
   }

   WirelessControllerBridge *getBridgeInterface() const;

   virtual bool isMaintenanceApplicable() const override { return true; }
   virtual bool isContainerObject() const override { return true; }
};

/**
 * Base class for data collection targets that are also containers with automatic binding
 * (collector, facility, power domain, cooling zone)
 */
class NXCORE_EXPORTABLE DataCollectionContainer : public DataCollectionTarget, public ContainerBase, public AutoBindTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   DataCollectionContainer() : super(Pollable::AUTOBIND), ContainerBase(this), AutoBindTarget(this) {}
   DataCollectionContainer(const TCHAR *name) : super(name, Pollable::AUTOBIND), ContainerBase(this), AutoBindTarget(this)
   {
      setCreationTime();
   }

   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

   virtual StringMap *getInstanceList(DCObject *dco) override;

public:
   virtual bool isContainerObject() const override { return true; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual void enterMaintenanceMode(uint32_t userId, const TCHAR *comments) override;
   virtual void leaveMaintenanceMode(uint32_t userId) override;

   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;
   virtual bool showThresholdSummary() const override;
   virtual void postLoad() override;

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Collector object
 */
class NXCORE_EXPORTABLE Collector : public DataCollectionContainer
{
private:
   typedef DataCollectionContainer super;

public:
   Collector() : super() {}
   Collector(const TCHAR *name) : super(name) {}

   shared_ptr<Collector> self() { return static_pointer_cast<Collector>(NObject::self()); }
   shared_ptr<const Collector> self() const { return static_pointer_cast<const Collector>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_COLLECTOR; }

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;
};

/**
 * Facility object - reporting boundary for data center energy monitoring
 */
class NXCORE_EXPORTABLE Facility : public DataCollectionContainer
{
private:
   typedef DataCollectionContainer super;

protected:
   int32_t m_settlementLag;   // Days a provisional day waits before settlement
   SharedString m_providerId; // Selected computation provider; empty = engine disabled
   Mutex m_kpiComputationLock;   // Held while daily KPI records of this facility are computed or snapshot is frozen

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

public:
   Facility();
   Facility(const TCHAR *name);
   Facility(const TCHAR *name, const NXCPMessage& request);
   Facility(const TCHAR *name, json_t *json);

   static bool validateAttributes(const NXCPMessage& msg);
   static bool validateAttributes(json_t *json);

   shared_ptr<Facility> self() { return static_pointer_cast<Facility>(NObject::self()); }
   shared_ptr<const Facility> self() const { return static_pointer_cast<const Facility>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_FACILITY; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
   json_t *facilityConfigToJson();

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   int32_t getSettlementLag() const { return m_settlementLag; }
   SharedString getProviderId() const { return GetAttributeWithLock(m_providerId, NetObj::m_mutexProperties); }
   bool isEngineEnabled() const { return !getProviderId().isEmpty(); }

   bool lockKpiComputation(uint32_t timeout) const { return m_kpiComputationLock.timedLock(timeout); }
   void unlockKpiComputation() const { m_kpiComputationLock.unlock(); }
};

/**
 * Power domain object - electrical distribution node within a facility
 */
class NXCORE_EXPORTABLE PowerDomain : public DataCollectionContainer
{
private:
   typedef DataCollectionContainer super;

protected:
   PowerDomainType m_domainType;
   TCHAR m_feedTag[16];    // Free label, conventionally "A" / "B"
   int32_t m_ratedPower;   // Nameplate power in watts; 0 = undeclared
   PowerSourceKind m_sourceKind;   // Kind of energy source; meaningful for generator domains

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

public:
   PowerDomain();
   PowerDomain(const TCHAR *name, const NXCPMessage& request);
   PowerDomain(const TCHAR *name, json_t *json);

   static bool validateAttributes(const NXCPMessage& msg);
   static bool validateAttributes(json_t *json);

   shared_ptr<PowerDomain> self() { return static_pointer_cast<PowerDomain>(NObject::self()); }
   shared_ptr<const PowerDomain> self() const { return static_pointer_cast<const PowerDomain>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_POWERDOMAIN; }
   virtual uint32_t validateParent(const NetObj& parent, const NetObj *replacedParent) const override;

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
   json_t *powerDomainConfigToJson();

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   PowerDomainType getDomainType() const { return m_domainType; }
   String getFeedTag() const { return GetStringAttributeWithLock(m_feedTag, NetObj::m_mutexProperties); }
   int32_t getRatedPower() const { return m_ratedPower; }
   PowerSourceKind getSourceKind() const { return m_sourceKind; }
};

/**
 * Power domain type conversion helpers (symbolic names are used in JSON)
 */
const char NXCORE_EXPORTABLE *PowerDomainTypeName(PowerDomainType type);
bool NXCORE_EXPORTABLE PowerDomainTypeFromName(const char *name, PowerDomainType *type);
static inline PowerDomainType PowerDomainTypeFromInt(int n)
{
   return ((n >= POWER_DOMAIN_GRID_ENTRY) && (n <= POWER_DOMAIN_OTHER)) ? static_cast<PowerDomainType>(n) : POWER_DOMAIN_OTHER;
}

/**
 * Power source kind conversion helpers (symbolic names are used in JSON)
 */
const char NXCORE_EXPORTABLE *PowerSourceKindName(PowerSourceKind kind);
static inline PowerSourceKind PowerSourceKindFromInt(int n)
{
   return ((n >= POWER_SOURCE_UNDECLARED) && (n <= POWER_SOURCE_NUCLEAR)) ? static_cast<PowerSourceKind>(n) : POWER_SOURCE_UNDECLARED;
}

/**
 * Cooling zone type conversion helpers (symbolic names are used in JSON)
 */
const char NXCORE_EXPORTABLE *CoolingZoneTypeName(CoolingZoneType type);
bool NXCORE_EXPORTABLE CoolingZoneTypeFromName(const char *name, CoolingZoneType *type);
static inline CoolingZoneType CoolingZoneTypeFromInt(int n)
{
   return ((n >= COOLING_ZONE_PLANT) && (n <= COOLING_ZONE_OTHER)) ? static_cast<CoolingZoneType>(n) : COOLING_ZONE_OTHER;
}

/**
 * Cooling zone object - cooling plant or thermal zone within a facility
 */
class NXCORE_EXPORTABLE CoolingZone : public DataCollectionContainer
{
private:
   typedef DataCollectionContainer super;

protected:
   CoolingZoneType m_zoneType;
   int32_t m_ratedCapacity;   // Thermal capacity in watts; 0 = undeclared

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

public:
   CoolingZone();
   CoolingZone(const TCHAR *name, const NXCPMessage& request);
   CoolingZone(const TCHAR *name, json_t *json);

   static bool validateAttributes(const NXCPMessage& msg);
   static bool validateAttributes(json_t *json);

   shared_ptr<CoolingZone> self() { return static_pointer_cast<CoolingZone>(NObject::self()); }
   shared_ptr<const CoolingZone> self() const { return static_pointer_cast<const CoolingZone>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_COOLINGZONE; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
   json_t *coolingZoneConfigToJson();

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   CoolingZoneType getZoneType() const { return m_zoneType; }
   int32_t getRatedCapacity() const { return m_ratedCapacity; }
};

/**
 * Room type conversion helpers (symbolic names are used in JSON)
 */
const char NXCORE_EXPORTABLE *RoomTypeName(RoomType type);
bool NXCORE_EXPORTABLE RoomTypeFromName(const char *name, RoomType *type);
static inline RoomType RoomTypeFromInt(int n)
{
   return ((n >= ROOM_COMPUTER_ROOM) && (n <= ROOM_OTHER)) ? static_cast<RoomType>(n) : ROOM_OTHER;
}
const char NXCORE_EXPORTABLE *RoomGridLabelsName(RoomGridLabels labels);
bool NXCORE_EXPORTABLE RoomGridLabelsFromName(const char *name, RoomGridLabels *labels);
static inline RoomGridLabels RoomGridLabelsFromInt(int n)
{
   return ((n >= ROOM_GRID_LABELS_NONE) && (n <= ROOM_GRID_LABELS_NUMBERS_NUMBERS)) ? static_cast<RoomGridLabels>(n) : ROOM_GRID_LABELS_NONE;
}
const char NXCORE_EXPORTABLE *RoomElementTypeName(RoomElementType type);
bool NXCORE_EXPORTABLE RoomElementTypeFromName(const char *name, RoomElementType *type);
static inline RoomElementType RoomElementTypeFromInt(int n)
{
   return ((n >= ROOM_ELEMENT_COLUMN) && (n <= ROOM_ELEMENT_OTHER)) ? static_cast<RoomElementType>(n) : ROOM_ELEMENT_OTHER;
}

/**
 * Point in room-local coordinates (millimetres)
 */
struct RoomPoint
{
   int32_t x;
   int32_t y;
};

/**
 * Calculate area of simple polygon in square metres (vertices in millimetres)
 */
double NXCORE_EXPORTABLE CalculateRoomOutlineArea(const StructArray<RoomPoint>& outline);

/**
 * Passive room element (column, ramp, stairs, etc. placed on floor plan)
 */
class NXCORE_EXPORTABLE RoomPassiveElement
{
private:
   uint32_t m_id;
   wchar_t *m_name;
   RoomElementType m_type;
   int32_t m_x;
   int32_t m_y;
   int32_t m_rotation;
   int32_t m_width;
   int32_t m_depth;

public:
   RoomPassiveElement(DB_RESULT hResult, int row);
   RoomPassiveElement(const NXCPMessage& request, uint32_t base);
   RoomPassiveElement(json_t *json);
   ~RoomPassiveElement()
   {
      MemFree(m_name);
   }

   bool saveToDatabase(DB_HANDLE hdb, uint32_t roomId) const;
   void fillMessage(NXCPMessage *msg, uint32_t base) const;
   void updateFromJson(json_t *json);
   json_t *toJson() const;

   uint32_t getId() const { return m_id; }
   RoomElementType getType() const { return m_type; }
};

/**
 * Room object - physical room with floor plan where racks are placed at their real location
 */
class NXCORE_EXPORTABLE Room : public DataCollectionContainer
{
private:
   typedef DataCollectionContainer super;

protected:
   RoomType m_roomType;
   StructArray<RoomPoint> m_outline;   // Room outline as ordered list of polygon vertices
   int32_t m_height;                   // Room height in mm; 0 = undeclared
   int32_t m_gridOriginX;              // Floor tile grid origin, mm
   int32_t m_gridOriginY;
   int32_t m_gridTileSize;             // Tile size in mm; 0 = no grid
   RoomGridLabels m_gridLabels;
   uuid m_backgroundImage;             // Image library UUID of floor plan backdrop
   int32_t m_backgroundScale;          // Backdrop calibration, micrometres per pixel
   int32_t m_backgroundX;              // Backdrop offset in room coordinates, mm
   int32_t m_backgroundY;
   ObjectArray<RoomPassiveElement> m_passiveElements;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   void setRectangularOutline(int32_t width, int32_t depth);

public:
   Room();
   Room(const TCHAR *name, const NXCPMessage& request);
   Room(const TCHAR *name, json_t *json);

   shared_ptr<Room> self() { return static_pointer_cast<Room>(NObject::self()); }
   shared_ptr<const Room> self() const { return static_pointer_cast<const Room>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_ROOM; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
   json_t *roomConfigToJson();
   json_t *getFloorPlan(uint32_t userId);

   uint32_t createPassiveElementFromJson(json_t *json, json_t **element);
   uint32_t updatePassiveElementFromJson(uint32_t elementId, json_t *json, json_t **element);
   uint32_t deletePassiveElement(uint32_t elementId);

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   RoomType getRoomType() const { return m_roomType; }
   int32_t getHeight() const { return m_height; }
   int32_t getGridOriginX() const { return m_gridOriginX; }
   int32_t getGridOriginY() const { return m_gridOriginY; }
   int32_t getGridTileSize() const { return m_gridTileSize; }
   RoomGridLabels getGridLabels() const { return m_gridLabels; }
   uuid getBackgroundImage() const;
   StructArray<RoomPoint> getOutline() const;
   double getArea() const;
};

/**
 * Circuit class
 */
class NXCORE_EXPORTABLE Circuit : public DataCollectionTarget, public ContainerBase, public AutoBindTarget
{
private:
   typedef DataCollectionTarget super;

protected:
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

   virtual StringMap *getInstanceList(DCObject *dco) override;

public:
   Circuit() : super(Pollable::AUTOBIND), ContainerBase(this), AutoBindTarget(this) {}
   Circuit(const TCHAR *name) : super(name, Pollable::AUTOBIND), ContainerBase(this), AutoBindTarget(this)
   {
      setCreationTime();
   }

   shared_ptr<Circuit> self() { return static_pointer_cast<Circuit>(NObject::self()); }
   shared_ptr<const Circuit> self() const { return static_pointer_cast<const Circuit>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_CIRCUIT; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual bool showThresholdSummary() const override;
   virtual void postLoad() override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   NXSL_Array *getInterfacesForNXSL(NXSL_VM *vm);
};

/**
 * Asset representation
 */
class NXCORE_EXPORTABLE Asset : public NetObj
{
private:
   typedef NetObj super;

   StringMap m_properties;
   uint32_t m_linkedObjectId;
   wchar_t m_componentSerial[64];   // Serial number of linked component of the object (empty if asset is linked to the object itself)
   time_t m_lastUpdateTimestamp;
   uint32_t m_lastUpdateUserId;

protected:
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

public:
   Asset();
   Asset(const TCHAR *name, const StringMap& properties);
   virtual ~Asset();

   shared_ptr<Asset> self() { return static_pointer_cast<Asset>(NObject::self()); }
   shared_ptr<const Asset> self() const { return static_pointer_cast<const Asset>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_ASSET; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;
   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
   virtual void prepareForDeletion() override;

   void autoFillProperties();

   time_t getLastUpdateTimestamp() const { return m_lastUpdateTimestamp; }
   uint32_t getLastUpdateUserId() const { return m_lastUpdateUserId; }

   void setLinkedObject(uint32_t objectId, const wchar_t *componentSerial);
   uint32_t getLinkedObjectId() const { return m_linkedObjectId; }
   String getComponentSerial() const { lockProperties(); String serial(m_componentSerial); unlockProperties(); return serial; }
   bool isComponent() const { return m_componentSerial[0] != 0; }
   bool isLinkedToComponent(uint32_t objectId, const wchar_t *componentSerial) const;
   SharedString getProperty(const TCHAR *attr);
   json_t *getPropertiesAsJson() const;

   std::pair<uint32_t, String> setProperty(const TCHAR *attr, const TCHAR *value, uint32_t userId);
   uint32_t deleteProperty(const TCHAR *attr, uint32_t userId);
   void deleteCachedProperty(const TCHAR *attr);

   bool isSamePropertyValue(const TCHAR *attr, const TCHAR *value) const;
   NXSL_Value *getPropertyValueForNXSL(NXSL_VM *vm, const TCHAR *name) const;
   void dumpProperties(ServerConsole *console) const;
};

/**
 * Asset group object
 */
class NXCORE_EXPORTABLE AssetGroup : public AbstractContainer
{
protected:
   typedef AbstractContainer super;

public:
   AssetGroup() : super() { }
   AssetGroup(const TCHAR *name) : super(name) { }

   virtual int getObjectClass() const override { return OBJECT_ASSETGROUP; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual bool showThresholdSummary() const override;
};

/**
 * Asset tree root
 */
class NXCORE_EXPORTABLE AssetRoot : public UniversalRoot
{
protected:
   typedef UniversalRoot super;

public:
   AssetRoot();

   virtual int getObjectClass() const override { return OBJECT_ASSETROOT; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Dashboard tree root
 */
class NXCORE_EXPORTABLE DashboardRoot : public UniversalRoot
{
protected:
   typedef UniversalRoot super;

public:
   DashboardRoot();

   virtual int getObjectClass() const override { return OBJECT_DASHBOARDROOT; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Dashboard element
 */
struct NXCORE_EXPORTABLE DashboardElement
{
   uuid m_guid;
   int m_type;
   json_t *m_data;
   json_t *m_layout;

   DashboardElement()
   {
      m_guid = uuid::generate();
      m_type = 0;
      m_data = nullptr;
      m_layout = nullptr;
   }

   DashboardElement(const DashboardElement &element)
   {
      m_guid = uuid::generate();   // copy is a distinct element (e.g. template instance) and gets its own identity
      m_type = element.m_type;
      m_data = json_deep_copy(element.m_data);
      m_layout = json_deep_copy(element.m_layout);
   }

   ~DashboardElement()
   {
      json_decref(m_data);
      json_decref(m_layout);
   }

   json_t *toJson()
   {
      json_t *root = json_object();
      json_object_set_new(root, "guid", m_guid.toJson());
      json_object_set_new(root, "type", json_integer(m_type));
      json_object_set_new(root, "data", json_deep_copy(m_data));
      json_object_set_new(root, "layout", json_deep_copy(m_layout));
      return root;
   }
};

/**
 * Dashboard object
 */
class NXCORE_EXPORTABLE DashboardBase : public AbstractContainer, public Pollable, public AutoBindTarget, public DelegateObject
{
protected:
   typedef AbstractContainer super;

protected:
   int m_numColumns;
   ObjectArray<DashboardElement> m_elements;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   void updateObjectAndDciList(DashboardElement *e);

public:
   DashboardBase();
   DashboardBase(const TCHAR *name);
   DashboardBase(const TCHAR *name, DashboardBase *source);

   void updateFromTemplate(DashboardBase *source);

   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual bool showThresholdSummary() const override;
   String getElementScript(int index) const;
   bool isElementContextObject(int index, uint32_t contextObject) const;

   // Element editing API for AI assistant dashboard-building skill (issue #3344)
   int getColumnCount() const { return m_numColumns; }
   void setColumnCount(int columns);
   uuid addElement(int type, json_t *data, json_t *layout, int position = -1);
   bool updateElement(const uuid& guid, json_t *dataChanges, json_t *layoutChanges);
   bool removeElement(const uuid& guid);
   bool moveElement(const uuid& guid, int newPosition);
   json_t *getElementsAsJson();
};

/**
 * Dashboard object
 */
class NXCORE_EXPORTABLE Dashboard : public DashboardBase
{
protected:
   typedef DashboardBase super;

protected:
   int m_displayPriority;
   uint32_t m_forcedContextObjectId;// For Dashboards create form Dashboard Template

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   Dashboard();
   Dashboard(const TCHAR *name);
   Dashboard(const TCHAR *name, uint32_t contextId, DashboardBase *source);

   shared_ptr<Dashboard> self() { return static_pointer_cast<Dashboard>(NObject::self()); }
   shared_ptr<const Dashboard> self() const { return static_pointer_cast<const Dashboard>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_DASHBOARD; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Dashboard object
 */
class NXCORE_EXPORTABLE DashboardTemplate : public DashboardBase
{
protected:
   typedef DashboardBase super;

private:
#ifdef _WIN32
#pragma warning( push )
#pragma warning( disable: 4251 )
#endif
   std::unordered_map<uint32_t, uint32_t> m_instanceDashboards;
#ifdef _WIN32
#pragma warning( pop )
#endif
   SharedString m_nameTemplate;

protected:
   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;

   virtual void autobindPoll(PollerInfo *poller, PollOutputWriter *output) override;

public:
   DashboardTemplate();
   DashboardTemplate(const TCHAR *name);

   shared_ptr<DashboardTemplate> self() { return static_pointer_cast<DashboardTemplate>(NObject::self()); }
   shared_ptr<const DashboardTemplate> self() const { return static_pointer_cast<const DashboardTemplate>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_DASHBOARDTEMPLATE; }

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;
   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;

   virtual json_t *toJson(uint32_t flags = 0) override;
};

/**
 * Dashboard group object
 */
class NXCORE_EXPORTABLE DashboardGroup : public AbstractContainer
{
protected:
   typedef AbstractContainer super;

public:
   DashboardGroup() : super() { }
   DashboardGroup(const TCHAR *name) : super(name) { }

   virtual int getObjectClass() const override { return OBJECT_DASHBOARDGROUP; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;

   virtual void postLoad() override;

   virtual bool showThresholdSummary() const override;
};

/**
 * Business service ticket data
 */
struct BusinessServiceTicketData
{
   uint32_t ticketId;
   uint32_t checkId;
   uint32_t serviceId;
   time_t timestamp;
   TCHAR reason[256];
   TCHAR description[1024];
};

/**
 * Business service check type
 */
enum class BusinessServiceCheckType
{
   NONE = 0,
   SCRIPT = 1,
   DCI = 2,
   OBJECT = 3
};

/**
 * Get business service check type from integer
 */
static inline BusinessServiceCheckType BusinessServiceCheckTypeFromInt(int i)
{
   switch(i)
   {
      case 1:
         return BusinessServiceCheckType::SCRIPT;
      case 2:
         return BusinessServiceCheckType::DCI;
      case 3:
         return BusinessServiceCheckType::OBJECT;
      default:
         return BusinessServiceCheckType::NONE;
   }
}

/**
 * Business service check object
 */
class NXCORE_EXPORTABLE BusinessServiceCheck
{
protected:
   uint32_t m_id;
   uint32_t m_serviceId;
   uint32_t m_prototypeServiceId;
   uint32_t m_prototypeCheckId;
   SharedString m_description;
   BusinessServiceCheckType m_type;
   uint32_t m_relatedObject;
   uint32_t m_relatedDCI;
   int m_status;
   int m_statusThreshold;
   TCHAR *m_script;
   NXSL_Program *m_compiledScript;
   TCHAR m_reason[256];
   uint32_t m_currentTicket;
   Mutex m_mutex;

   void insertTicket(const shared_ptr<BusinessServiceTicketData>& ticket);
   void closeTicket();
   void compileScript();

   void lock() const { m_mutex.lock(); }
   void unlock() const { m_mutex.unlock(); }

public:
   BusinessServiceCheck(uint32_t serviceId);
   BusinessServiceCheck(uint32_t serviceId, BusinessServiceCheckType type, uint32_t relatedObject, uint32_t relatedDCI, const TCHAR* description, int threshhold);
   BusinessServiceCheck(uint32_t serviceId, const BusinessServiceCheck& prototype);
   BusinessServiceCheck(DB_RESULT hResult, int row);
   virtual ~BusinessServiceCheck();

   uint32_t getId() const { return m_id; }
   uint32_t getPrototypeServiceId() const { return m_prototypeServiceId; }
   uint32_t getPrototypeCheckId() const { return m_prototypeCheckId; }
   BusinessServiceCheckType getType() const { return m_type; }
   int getStatus() const { return m_status; }
   const TCHAR *getFailureReason() const { return m_reason; }
   uint32_t getCurrentTicket() const { return m_currentTicket; }
   uint32_t getRelatedObject() const { return m_relatedObject; }
   uint32_t getRelatedDCI() const { return m_relatedDCI; }
   SharedString getDescription() const { return GetStringAttributeWithLock(m_description, m_mutex); }

   int execute(const shared_ptr<BusinessServiceTicketData>& ticket);

   void modifyFromMessage(const NXCPMessage& request);
   uint32_t modifyFromJSON(json_t *data, MutableString *errorText);
   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
   bool saveToDatabase(DB_HANDLE hdb) const;

   void updateFromPrototype(const BusinessServiceCheck& prototype);
   void setThreshold(int statusThreshold) { m_statusThreshold = statusThreshold; }
};

/**
 * Business service root
 */
class NXCORE_EXPORTABLE BusinessServiceRoot : public UniversalRoot
{
protected:
  typedef UniversalRoot super;

public:
   BusinessServiceRoot();

   virtual int getObjectClass() const override { return OBJECT_BUSINESSSERVICEROOT; }
   virtual void calculateCompoundStatus(bool forcedRecalc = false) override;
};

/**
 * Business service base class
 */
class NXCORE_EXPORTABLE BaseBusinessService : public AbstractContainer, public AutoBindTarget
{
  typedef AbstractContainer super;

protected:
   SharedObjectArray<BusinessServiceCheck> m_checks;
   IntegerArray<uint32_t> m_deletedChecks;
   bool m_pollingDisabled;
   uint32_t m_objectStatusThreshhold;
   uint32_t m_dciStatusThreshhold;
   Mutex m_checkMutex;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual void fillMessageUnlocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void onCheckModify(const shared_ptr<BusinessServiceCheck>& check);
   virtual void onCheckDelete(uint32_t checkId);

   void checksLock() const { m_checkMutex.lock(); }
   void checksUnlock() const { m_checkMutex.unlock(); }

   bool loadChecksFromDatabase(DB_HANDLE hdb);

public:
   BaseBusinessService(const wchar_t *name);
   BaseBusinessService(const BaseBusinessService& prototype, const wchar_t *name);
   BaseBusinessService();
   virtual ~BaseBusinessService();

   shared_ptr<BaseBusinessService> self() { return static_pointer_cast<BaseBusinessService>(NObject::self()); }
   shared_ptr<const BaseBusinessService> self() const { return static_pointer_cast<const BaseBusinessService>(NObject::self()); }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   unique_ptr<SharedObjectArray<BusinessServiceCheck>> getChecks() const;
   shared_ptr<BusinessServiceCheck> getCheck(uint32_t checkId) const;
   uint32_t getObjectStatusThreshhold() const { return m_objectStatusThreshhold; }
   uint32_t getDciStatusThreshhold() const { return m_dciStatusThreshhold; }

   uint32_t modifyCheckFromMessage(const NXCPMessage& request);
   uint32_t createCheckFromJSON(json_t *data, shared_ptr<BusinessServiceCheck> *check, MutableString *errorText);
   uint32_t modifyCheckFromJSON(uint32_t checkId, json_t *data, MutableString *errorText);
   uint32_t deleteCheck(uint32_t checkId);
};

class BusinessService;

/**
 * Business service prototype
 */
class NXCORE_EXPORTABLE BusinessServicePrototype : public BaseBusinessService, public Pollable
{
   typedef BaseBusinessService super;

protected:
   uint32_t m_instanceDiscoveryMethod;
   uint32_t m_instanceSource;
   TCHAR* m_instanceDiscoveryData;
   TCHAR* m_instanceDiscoveryFilter;
   NXSL_Program *m_compiledInstanceDiscoveryFilter;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromMessageInternalStage2(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;
   virtual uint32_t modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session) override;

   virtual void instanceDiscoveryPoll(PollerInfo *poller, PollOutputWriter *output) override;

   virtual void onCheckModify(const shared_ptr<BusinessServiceCheck>& check) override;
   virtual void onCheckDelete(uint32_t checkId) override;

   void compileInstanceDiscoveryFilterScript();
   unique_ptr<StringMap> getInstancesFromAgentList();
   unique_ptr<StringMap> getInstancesFromAgentTable();
   unique_ptr<StringMap> getInstancesFromScript();
   unique_ptr<StringMap> getInstances();
   unique_ptr<SharedObjectArray<BusinessService>> getServices();
   void processRelatedServices(std::function<void (BusinessServicePrototype*, BusinessService*)> callback);

public:
   BusinessServicePrototype();
   BusinessServicePrototype(const TCHAR *name, uint32_t method);
   virtual ~BusinessServicePrototype();

   shared_ptr<BusinessServicePrototype> self() { return static_pointer_cast<BusinessServicePrototype>(NObject::self()); }
   shared_ptr<const BusinessServicePrototype> self() const { return static_pointer_cast<const BusinessServicePrototype>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_BUSINESSSERVICEPROTO; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual bool lockForInstanceDiscoveryPoll() override;
};

/**
 * Business service object
 */
class NXCORE_EXPORTABLE BusinessService : public BaseBusinessService, public Pollable
{
   typedef BaseBusinessService super;

protected:
   int m_serviceState; // State of service - operational/degraded/failed
   uint32_t m_prototypeId;
   TCHAR *m_instance;
   Mutex m_stateChangeMutex;

   virtual void fillMessageLocked(NXCPMessage *msg, uint32_t userId) override;
   virtual uint32_t modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session) override;
   virtual uint32_t modifyFromJSONInternal(json_t *json, GenericClientSession *session) override;

   virtual void configurationPoll(PollerInfo *poller, PollOutputWriter *output) override;
   virtual void statusPoll(PollerInfo *poller, PollOutputWriter *output) override;

   virtual int getAdditionalMostCriticalStatus(StringBuffer *explanation = nullptr) override;

   virtual void prepareForDeletion() override;

   void changeState(int newState);
   void onChildStateChange();

   int getMostCriticalCheckStatus();
   int getMostCriticalChildServiceState() const;

   void validateAutomaticObjectChecks();
   void validateAutomaticDCIChecks();

   void addTicketToParents(shared_ptr<BusinessServiceTicketData> data);
   void addChildTicket(DB_STATEMENT hStmt, const shared_ptr<BusinessServiceTicketData>& data);

   void updateThresholds(int statusThreshold, BusinessServiceCheckType type);

public:
   BusinessService();
   BusinessService(const TCHAR *name);
   BusinessService(const BaseBusinessService& prototype, const TCHAR *name, const TCHAR *instance);
   virtual ~BusinessService();

   shared_ptr<BusinessService> self() { return static_pointer_cast<BusinessService>(NObject::self()); }
   shared_ptr<const BusinessService> self() const { return static_pointer_cast<const BusinessService>(NObject::self()); }

   virtual int getObjectClass() const override { return OBJECT_BUSINESSSERVICE; }
   virtual bool isEventSource() const override { return true; }

   virtual bool loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements) override;
   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual bool deleteFromDatabase(DB_HANDLE hdb) override;

   virtual json_t *toJson(uint32_t flags = 0) override;

   virtual NXSL_Value *createNXSLObject(NXSL_VM *vm) override;

   int getServiceState() const { return m_serviceState; }
   uint32_t getPrototypeId() const { return m_prototypeId; }
   const TCHAR* getInstance() const { return m_instance; }
   shared_ptr<BusinessService> getParentService() const;

   void updateFromPrototype(const BusinessServicePrototype& prototype);
   void updateCheckFromPrototype(const BusinessServiceCheck& prototype);
   void deleteCheckFromPrototype(uint32_t prototypeCheckId);
};

/**
 * Object index
 */
class NXCORE_EXPORTABLE ObjectIndex : public SharedPointerIndex<NetObj>
{
public:
   ObjectIndex() : SharedPointerIndex<NetObj>() { }
   ObjectIndex(const ObjectIndex& src) = delete;

   unique_ptr<SharedObjectArray<NetObj>> getObjects(std::function<bool (NetObj*)> filter);
   unique_ptr<SharedObjectArray<NetObj>> getObjects(bool (*filter)(NetObj*, void*) = nullptr, void *context = nullptr);

   template<typename C>
   unique_ptr<SharedObjectArray<NetObj>> getObjects(bool (*filter)(NetObj*, C*), C *context)
   {
      return getObjects(reinterpret_cast<bool (*)(NetObj*, void*)>(filter), context);
   }

   unique_ptr<SharedObjectArray<NetObj>> getObjects(int classFilter)
   {
      return getObjects([] (NetObj *o, void *c) -> bool
         {
            return o->getObjectClass() == *static_cast<int*>(c);
         }, &classFilter);
   }

   void getObjects(SharedObjectArray<NetObj> *destination, std::function<bool (NetObj*)> filter);
   void getObjects(SharedObjectArray<NetObj> *destination, bool (*filter)(NetObj*, void*) = nullptr, void *context = nullptr);

   template<typename C>
   void getObjects(SharedObjectArray<NetObj> *destination, bool (*filter)(NetObj*, C*), C *context)
   {
      getObjects(destination, reinterpret_cast<bool (*)(NetObj*, void*)>(filter), context);
   }
};

/**
 * Node dependency types
 */
#define NODE_DEP_AGENT_PROXY  0x01
#define NODE_DEP_SNMP_PROXY   0x02
#define NODE_DEP_ICMP_PROXY   0x04
#define NODE_DEP_DC_SOURCE    0x08

/**
 * Dependent node information
 */
struct DependentNode
{
   uint32_t nodeId;
   uint32_t dependencyType;
};

/**
 * Password input field type
 */
#define INPUT_FIELD_TYPE_PASSWORD   1

/**
 * Input field
 */
struct InputField
{
   TCHAR name[32];
   TCHAR displayName[128];
   TCHAR defaultValue[256];
   uint32_t flags;
   int16_t type;
   int16_t orderNumber;
};

/**
 * Object query result
 */
struct ObjectQueryResult
{
   shared_ptr<NetObj> object;
   StringMap *values;

   ObjectQueryResult(const shared_ptr<NetObj>& _object, StringMap *_values) : object(_object)
   {
      values = _values;
   }

   ~ObjectQueryResult()
   {
      delete values;
   }
};

/**
 * Predefined object query
 */
class ObjectQuery
{
private:
   uint32_t m_id;
   uuid m_guid;
   TCHAR m_name[MAX_OBJECT_NAME];
   String m_description;
   String m_source;
   NXSL_Program *m_script;
   StructArray<InputField> m_inputFields;

   void compile();

public:
   ObjectQuery(const NXCPMessage& msg);
   ObjectQuery(DB_HANDLE hdb, DB_RESULT hResult, int row);
   ~ObjectQuery()
   {
      delete m_script;
   }

   bool saveToDatabase(DB_HANDLE hdb) const;
   bool deleteFromDatabase(DB_HANDLE hdb);

   uint32_t fillMessage(NXCPMessage *msg, uint32_t baseId) const;

   uint32_t getId() const { return m_id; }
   const TCHAR *getName() const { return m_name; }
   String getScript() const { return m_source; }
};

#define MAX_USER_AGENT_MESSAGE_SIZE 1024

/**
 * User agent message list
 */
class UserAgentNotificationItem
{
private:
   uint32_t m_id;
   TCHAR m_message[MAX_USER_AGENT_MESSAGE_SIZE];
   IntegerArray<uint32_t> m_objects;
   time_t m_startTime;
   time_t m_endTime;
   bool m_recall;
   bool m_onStartup;
   VolatileCounter m_refCount;
   time_t m_creationTime;
   uint32_t m_creatorId;

public:
   UserAgentNotificationItem(DB_RESULT result, int row);
   UserAgentNotificationItem(const TCHAR *message, const IntegerArray<uint32_t>& objects, time_t startTime, time_t endTime, bool startup, uint32_t userId);
   ~UserAgentNotificationItem() { }

   uint32_t getId() const { return m_id; }
   time_t getEndTime() const { return m_endTime; }
   time_t getStartTime() const { return m_startTime; }
   time_t getCreationTime() const { return m_creationTime; }
   bool isRecalled() const { return m_recall; }
   const TCHAR *getMessage() const { return m_message; }

   void recall()
   {
      m_recall = true;
      processUpdate();
   }

   void processUpdate();
   bool isApplicable(uint32_t nodeId) const;
   void fillMessage(uint32_t base, NXCPMessage *msg, bool fullInfo = true) const;
   void saveToDatabase();
   void incRefCount() { InterlockedIncrement(&m_refCount); }
   void decRefCount() { InterlockedDecrement(&m_refCount); }
   bool hasNoRef() const { return m_refCount == 0; }

   json_t *toJson() const;
};

/**
 * Helper function to clear peer information from interface or access point
 */
static inline void ClearPeer(uint32_t objectId)
{
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_INTERFACE)
         static_cast<Interface&>(*object).clearPeer();
      else if (object->getObjectClass() == OBJECT_ACCESSPOINT)
         static_cast<AccessPoint&>(*object).clearPeer();
   }
}

/**
 * Establish a manual bidirectional peer link between two interfaces. Any
 * pre-existing conflicting peer on either side is cleared first. Both
 * interfaces must have parent nodes; access rights are the caller's
 * responsibility. Returns false if the link cannot be made (same interface
 * or an interface without a parent node).
 */
bool LinkInterfaces(Interface *iface1, Interface *iface2);

/**
 * Functions
 */
void ObjectsInit();

void NXCORE_EXPORTABLE NetObjInsert(const shared_ptr<NetObj>& object, bool newObject, bool importedObject);
void NetObjDeleteFromIndexes(const NetObj& object);

void UpdateInterfaceIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<Interface>& iface);
void UpdateNodeIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<Node>& node);

void NXCORE_EXPORTABLE MacDbAddAccessPoint(const shared_ptr<AccessPoint>& ap);
void NXCORE_EXPORTABLE MacDbAddInterface(const shared_ptr<Interface>& iface);
void NXCORE_EXPORTABLE MacDbAddObject(const MacAddress& macAddr, const shared_ptr<NetObj>& object);
void NXCORE_EXPORTABLE MacDbRemoveAccessPoint(const AccessPoint& ap);
void NXCORE_EXPORTABLE MacDbRemoveInterface(const Interface& iface);
void NXCORE_EXPORTABLE MacDbRemoveObject(const MacAddress& macAddr, const uint32_t objectId);
shared_ptr<NetObj> NXCORE_EXPORTABLE MacDbFind(const BYTE *macAddr);
shared_ptr<NetObj> NXCORE_EXPORTABLE MacDbFind(const MacAddress& macAddr);
shared_ptr<NetObj> NXCORE_EXPORTABLE MacDbFind(const MacAddress& macAddr, int objectClass);
const TCHAR NXCORE_EXPORTABLE *FindVendorByMac(const MacAddress& macAddr);
void FindVendorByMacList(const NXCPMessage& request, NXCPMessage* response);

const wchar_t NXCORE_EXPORTABLE *GetObjectName(uint32_t id, const wchar_t *defaultName);
shared_ptr<Template> NXCORE_EXPORTABLE FindTemplateByName(const TCHAR *pszName);
shared_ptr<DataCollectionTarget> NXCORE_EXPORTABLE FindDataCollectionTargetByName(const TCHAR *name);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, const InetAddress& ipAddr);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, bool allZones, const InetAddress& ipAddr);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, const InetAddressList *ipAddrList);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByMAC(const BYTE *macAddr);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByMAC(const MacAddress& macAddr);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByBridgeId(const BYTE *bridgeId);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByLLDPId(const TCHAR *lldpId);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeBySysName(const TCHAR *sysName);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByAgentId(const uuid& agentId);
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByHardwareId(const NodeHardwareId& hardwareId);
unique_ptr<SharedObjectArray<NetObj>> NXCORE_EXPORTABLE FindNodesByHostname(int32_t zoneUIN, const TCHAR *hostname);
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByIP(int32_t zoneUIN, const InetAddress& ipAddr);
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByMAC(const BYTE *macAddr);
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByMAC(const MacAddress& macAddr);
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByDescription(const TCHAR *description);
shared_ptr<Subnet> NXCORE_EXPORTABLE FindSubnetByIP(int32_t zoneUIN, const InetAddress& ipAddr);
shared_ptr<Subnet> NXCORE_EXPORTABLE FindSubnetForNode(int32_t zoneUIN, const InetAddress& nodeAddr);
bool AdjustSubnetBaseAddress(InetAddress& baseAddr, int32_t zoneUIN);
shared_ptr<MobileDevice> NXCORE_EXPORTABLE FindMobileDeviceByDeviceID(const TCHAR *deviceId);
shared_ptr<MobileDevice> NXCORE_EXPORTABLE FindMobileDeviceByToken(const UserAuthenticationToken& token);
uint32_t NXCORE_EXPORTABLE IssueMobileDeviceToken(uint32_t objectId, GenericClientSession *session, UserAuthenticationToken *token, time_t *issueTime);
uint32_t NXCORE_EXPORTABLE RevokeMobileDeviceToken(uint32_t objectId, GenericClientSession *session);
shared_ptr<AccessPoint> NXCORE_EXPORTABLE FindAccessPointByMAC(const MacAddress& macAddr);
shared_ptr<AccessPoint> NXCORE_EXPORTABLE FindAccessPointByIP(int32_t zoneUIN, const InetAddress& ipAddr);
void UpdateAccessPointIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<AccessPoint>& ap);
shared_ptr<Node> NXCORE_EXPORTABLE GetParentNodeForObjectTool(const shared_ptr<NetObj>& object);
uint32_t NXCORE_EXPORTABLE FindLocalMgmtNode();
shared_ptr<Zone> NXCORE_EXPORTABLE FindZoneByUIN(int32_t zoneUIN);
shared_ptr<Zone> NXCORE_EXPORTABLE FindZoneByProxyId(uint32_t proxyId);
uint32_t NXCORE_EXPORTABLE ChangeObjectZone(const shared_ptr<NetObj>& object, int32_t zoneUIN);
int32_t FindUnusedZoneUIN();
bool NXCORE_EXPORTABLE IsClusterIP(int32_t zoneUIN, const InetAddress& ipAddr, uint32_t *clusterId = nullptr, bool *isResource = nullptr);
void NXCORE_EXPORTABLE ScheduleClusterInstanceDiscovery(const DCObject& root);
bool NXCORE_EXPORTABLE IsParentObject(uint32_t object1, uint32_t object2);
unique_ptr<StructArray<DependentNode>> GetNodeDependencies(uint32_t nodeId);
IntegerArray<uint32_t> CheckSubnetOverlap(const InetAddress &addr, int32_t uin);

unique_ptr<ObjectArray<ObjectQueryResult>> NXCORE_EXPORTABLE QueryObjects(const wchar_t *query, uint32_t rootObjectId, uint32_t userId, wchar_t *errorMessage, size_t errorMessageLen,
         std::function<void(int)> progressCallback = nullptr, bool readAllComputedFields = false, const StringList *fields = nullptr, const StringList *orderBy = nullptr,
         const StringMap *inputFields = nullptr, uint32_t contextObjectId = 0, uint32_t limit = 0, StringMap *metadata = nullptr,
         std::function<void(const TCHAR*)> outputCallback = nullptr);
unique_ptr<ObjectArray<ObjectQueryResult>> NXCORE_EXPORTABLE FindAndExecuteObjectQueries(uint32_t queryId, uint32_t rootObjectId, uint32_t userId, wchar_t *errorMessage, size_t errorMessageLen,
   std::function<void(int)> progressCallback, bool readAllComputedFields, const StringList *fields, const StringList *orderBy,
   const StringMap *inputFields, uint32_t contextObjectId = 0, uint32_t limit = 0);
uint32_t GetObjectQueries(NXCPMessage *msg);
uint32_t ModifyObjectQuery(const NXCPMessage& msg, uint32_t *queryId);
uint32_t DeleteObjectQuery(uint32_t queryId);
json_t NXCORE_EXPORTABLE *GetObjectQueriesList();

bool LoadObjects();
void ActivateObjectStore();
void DumpObjects(ServerConsole *console, const TCHAR *filter);
void DumpObjectParentTree(ServerConsole *console, const TCHAR *objectSpec);

bool NXCORE_EXPORTABLE CreateObjectAccessSnapshot(uint32_t userId, int objClass);

void DeleteUserFromAllObjects(uint32_t userId);
uint64_t GetAccessChangeSequence();

/**
 * Raise atomic value to given one; never lowers it
 */
static inline void AtomicStoreMax(std::atomic<uint64_t>& target, uint64_t value)
{
   uint64_t current = target.load();
   while((current < value) && !target.compare_exchange_weak(current, value))
      ;
}

bool IsValidParentClass(int childClass, int parentClass);
uint32_t NXCORE_EXPORTABLE ValidateObjectBinding(const NetObj& child, const NetObj& parent, const NetObj *replacedParent = nullptr);
uint32_t NXCORE_EXPORTABLE ValidateObjectDeletion(const NetObj& object);

uint32_t NXCORE_EXPORTABLE ChangeObjectBinding(const shared_ptr<NetObj>& parent, const shared_ptr<NetObj>& child, bool bind,
         bool forceApply, bool removeDataCollection, GenericClientSession *session, SharedString *conflictingTemplateName);
uint32_t NXCORE_EXPORTABLE MoveObject(const shared_ptr<NetObj>& object, const shared_ptr<NetObj>& oldParent, const shared_ptr<NetObj>& newParent,
         GenericClientSession *session);
bool NXCORE_EXPORTABLE IsEventSource(int objectClass);
bool NXCORE_EXPORTABLE IsValidAssetLinkTargetClass(int objectClass);

int DefaultPropagatedStatus(int iObjectStatus);
int GetDefaultStatusCalculation(int *pnSingleThreshold, int **ppnThresholds);

PollerInfo NXCORE_EXPORTABLE *RegisterPoller(PollerType type, const shared_ptr<NetObj>& object);
int NXCORE_EXPORTABLE PollTypeFromName(const char *name);
const char NXCORE_EXPORTABLE *PollTypeToName(int pollType);
json_t NXCORE_EXPORTABLE *GetPollTypeNames();
uint32_t NXCORE_EXPORTABLE ValidateForcedPoll(const NetObj& object, int pollType, uint32_t userId);
void NXCORE_EXPORTABLE ExecuteForcedPoll(const shared_ptr<NetObj>& object, int pollType, PollOutputWriter *output);
void ShowPollers(ServerConsole *console);
void ShowPollerSummary(ServerConsole *console);
int GetTotalPollerCount();
int GetPollerCount(PollerType type);

void InitUserAgentNotifications();
void DeleteExpiredUserAgentNotifications(DB_HANDLE hdb, uint32_t retentionTime);
void FillUserAgentNotificationsAll(NXCPMessage *msg, Node *node);
UserAgentNotificationItem *CreateNewUserAgentNotification(const TCHAR *message, const IntegerArray<uint32_t>& objects, time_t startTime, time_t endTime, bool onStartup, uint32_t userId);

void DeleteObjectFromPhysicalLinks(uint32_t id);
void DeletePatchPanelFromPhysicalLinks(uint32_t rackId, uint32_t patchPanelId);
ObjectArray<L1_NEIGHBOR_INFO> GetL1Neighbors(const Node *root);

uint32_t NXCORE_EXPORTABLE ReadBACnetDeviceObjects(NetObj& object, ObjectArray<BACnetObjectInfo> *objects);
int NXCORE_EXPORTABLE GetBACnetObjectDataType(uint32_t objectType);

shared_ptr<ObjectCategory> NXCORE_EXPORTABLE GetObjectCategory(uint32_t id);
shared_ptr<ObjectCategory> NXCORE_EXPORTABLE FindObjectCategoryByName(const TCHAR *name);
uint32_t ModifyObjectCategory(const NXCPMessage& msg, uint32_t *categoryId);
uint32_t NXCORE_EXPORTABLE ModifyObjectCategory(uint32_t id, json_t *json, uint32_t *categoryId);
uint32_t NXCORE_EXPORTABLE DeleteObjectCategory(uint32_t id, bool forceDelete);
json_t NXCORE_EXPORTABLE *GetObjectCategoriesAsJson();
json_t NXCORE_EXPORTABLE *GetObjectCategoryAsJson(uint32_t id);
void ObjectCategoriesToMessage(NXCPMessage *msg);
void LoadObjectCategories();

shared_ptr<GeoArea> NXCORE_EXPORTABLE GetGeoArea(uint32_t id);
uint32_t ModifyGeoArea(const NXCPMessage& msg, uint32_t *areaId);
uint32_t NXCORE_EXPORTABLE ModifyGeoArea(uint32_t id, json_t *json, uint32_t *areaId);
uint32_t NXCORE_EXPORTABLE DeleteGeoArea(uint32_t id, bool forceDelete);
json_t NXCORE_EXPORTABLE *GetGeoAreasAsJson();
json_t NXCORE_EXPORTABLE *GetGeoAreaAsJson(uint32_t id);
void GeoAreasToMessage(NXCPMessage *msg);
void LoadGeoAreas();

void FillMessageWithSshKeys(NXCPMessage *msg, bool withPublicKey);
uint32_t NXCORE_EXPORTABLE GenerateSshKey(const wchar_t *name, uint32_t *newKeyId = nullptr);
uint32_t NXCORE_EXPORTABLE CreateOrEditSshKey(const NXCPMessage& request, uint32_t *keyId = nullptr);
uint32_t NXCORE_EXPORTABLE CreateOrEditSshKey(uint32_t id, json_t *json, uint32_t *keyId = nullptr);
uint32_t NXCORE_EXPORTABLE DeleteSshKey(uint32_t id, bool forceDelete, SharedObjectArray<NetObj> **references);
void NXCORE_EXPORTABLE FindSshKeyById(uint32_t id, NXCPMessage *msg);
bool NXCORE_EXPORTABLE ParseOpenSshPrivateKey(const char *text, const wchar_t *name, char **privateKey, char **publicKey);
json_t NXCORE_EXPORTABLE *GetSshKeysAsJson(bool includePublicKey);
json_t NXCORE_EXPORTABLE *GetSshKeyByIdAsJson(uint32_t id);

double NXCORE_EXPORTABLE GetServiceUptime(uint32_t serviceId, time_t from, time_t to);
void GetServiceTickets(uint32_t serviceId, time_t from, time_t to, NXCPMessage* msg);
json_t NXCORE_EXPORTABLE *GetServiceTicketsAsJson(uint32_t serviceId, time_t from, time_t to);

void CheckNodeCountRestrictions();
int GetMaxAllowedNodeCount();

/**
 * Global variables
 */
extern shared_ptr<Network> NXCORE_EXPORTABLE g_entireNetwork;
extern shared_ptr<ServiceRoot> NXCORE_EXPORTABLE g_infrastructureServiceRoot;
extern shared_ptr<TemplateRoot> NXCORE_EXPORTABLE g_templateRoot;
extern shared_ptr<NetworkMapRoot> NXCORE_EXPORTABLE g_mapRoot;
extern shared_ptr<DashboardRoot> NXCORE_EXPORTABLE g_dashboardRoot;
extern shared_ptr<AssetRoot> NXCORE_EXPORTABLE g_assetRoot;
extern shared_ptr<BusinessServiceRoot> NXCORE_EXPORTABLE g_businessServiceRoot;

extern uint32_t NXCORE_EXPORTABLE g_dwMgmtNode;
extern uint32_t NXCORE_EXPORTABLE g_serverClusterObjectId;
extern wchar_t NXCORE_EXPORTABLE g_mgmtAgentAddress[];

/**
 * Source object for server-generated events. By default returns the server
 * cluster object when running in cluster mode (stable across failovers) and
 * the local management node otherwise. Pass clusterLevel = false for events
 * that describe the state of this particular server host rather than the
 * service as a whole (for example, network connectivity loss detected by
 * the beacon poller) - such events are always sourced from the local
 * management node, so that node-level correlation applies to them.
 */
inline uint32_t GetServerEventSourceId(bool clusterLevel = true)
{
   return (clusterLevel && (g_serverClusterObjectId != 0)) ? g_serverClusterObjectId : g_dwMgmtNode;
}
extern bool g_modificationsLocked;
extern ObjectQueue<TemplateUpdateTask> g_templateUpdateQueue;

extern ObjectIndex NXCORE_EXPORTABLE g_idxObjectById;
extern HashIndex<uuid> g_idxObjectByGUID;
extern InetAddressIndex NXCORE_EXPORTABLE g_idxSubnetByAddr;
extern InetAddressIndex NXCORE_EXPORTABLE g_idxInterfaceByAddr;
extern InetAddressIndex NXCORE_EXPORTABLE g_idxNodeByAddr;
extern ObjectIndex NXCORE_EXPORTABLE g_idxZoneByUIN;
extern ObjectIndex NXCORE_EXPORTABLE g_idxNodeById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxAssetById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxNetMapById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxChassisById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxCircuitById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxClusterById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxCollectorById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxFacilityById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxPowerDomainById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxCoolingZoneById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxRoomById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxRackById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxMobileDeviceById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxAccessPointById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxConditionById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxBusinessServicesById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxSensorById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxCloudDomainById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxResourceById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxTrafficObserverById;
extern ObjectIndex NXCORE_EXPORTABLE g_idxObservationPointById;

// User agent messages
extern Mutex g_userAgentNotificationListMutex;
extern ObjectArray<UserAgentNotificationItem> g_userAgentNotificationList;

#endif   /* _nms_objects_h_ */
