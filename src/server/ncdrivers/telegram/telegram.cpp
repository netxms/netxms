/* 
** NetXMS - Network Management System
** Notification channel driver for Telegram messenger
** Copyright (C) 2014-2026 Raden Solutions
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
** File: telegram.cpp
**
**/

#include <ncdrv.h>
#include <chatdrv.h>
#include <nms_util.h>
#include <netxms-version.h>
#include <nxlibcurl.h>
#include <nxmarkdown.h>

#define DEBUG_TAG _T("ncd.telegram")

#define DISABLE_IP_V4      1
#define DISABLE_IP_V6      2
#define LONG_POLLING       4
#define USE_LOCAL_RESOLVER 8

/**
 * Chat information
 */
struct Chat
{
   int64_t id;
   TCHAR *userName;     // Name used for registration: title for groups and channels, user name for private chats
   TCHAR *publicName;   // Public user name (can be used as recipient with leading @), empty if chat does not have one
   TCHAR *firstName;
   TCHAR *lastName;
   StringMap topics;

   /**
    * Create from Telegram server message
    */
   Chat(json_t *json, const TCHAR *name)
   {
      id = json_object_get_int64(json, "id", -1);
      firstName = json_object_get_string_t(json, "first_name", _T(""));
      lastName = json_object_get_string_t(json, "last_name", _T(""));
      userName = MemCopyString(name);
      publicName = json_object_get_string_t(json, "username", _T(""));
   }

   /**
    * Create from channel persistent storage entry
    */
   Chat(const TCHAR *key, const TCHAR *value)
   {
      const TCHAR *p = _tcschr(key, _T('.'));
      if (p != nullptr)
      {
         p++;
         id = _tcstoll(p, nullptr, 10);
      }
      else
      {
         id = 0;
      }

      p = value;
      firstName = extractSubstring(&p);
      lastName = extractSubstring(&p);
      userName = extractSubstring(&p);
      // Entry without public name was written by older version, which could store public name as user name
      publicName = (*p != 0) ? extractSubstring(&p) : MemCopyString(userName);
   }

   /**
    * Destructor
    */
   ~Chat()
   {
      MemFree(userName);
      MemFree(publicName);
      MemFree(firstName);
      MemFree(lastName);
   }

   /**
    * Save to channel persistent storage
    */
   void save(NCDriverStorageManager *storageManager)
   {
      char key[64];
      snprintf(key, 64, "Chat." INT64_FMTA, id);
      TCHAR value[2000];
      _sntprintf(value, 2000, _T("%d/%s%d/%s%d/%s%d/%s"), static_cast<int>(_tcslen(firstName)), firstName,
            static_cast<int>(_tcslen(lastName)), lastName, static_cast<int>(_tcslen(userName)), userName,
            static_cast<int>(_tcslen(publicName)), publicName);
      char *utf8Value = UTF8StringFromTString(value);
      storageManager->set(key, utf8Value);
      MemFree(utf8Value);

      topics.forEach(
         [this, storageManager] (const TCHAR *key, const void *value) -> EnumerationCallbackResult
         {
            char skey[64];
            int64_t topicId = _tcstoll(static_cast<const TCHAR*>(value), nullptr, 10);
            snprintf(skey, 64, "Topic." INT64_FMTA "." INT64_FMTA, id, topicId);
            char *utf8Name = UTF8StringFromTString(key);
            storageManager->set(skey, utf8Name);
            MemFree(utf8Name);
            return _CONTINUE;
         });
   }

   /**
    * Remove channel from persistent storage
    */
   void remove(NCDriverStorageManager *storageManager)
   {
      char key[64];
      snprintf(key, 64, "Chat." INT64_FMTA, id);
      storageManager->clear(key);
      topics.forEach(
         [this, storageManager] (const TCHAR *key, const void *value) -> EnumerationCallbackResult
         {
            char skey[64];
            int64_t topicId = _tcstoll(static_cast<const TCHAR*>(value), nullptr, 10);
            snprintf(skey, 64, "Topic." INT64_FMTA "." INT64_FMTA, id, topicId);
            storageManager->clear(skey);
            return _CONTINUE;
         });
   }

   /**
    * Extract substring from given position
    */
   static TCHAR *extractSubstring(const TCHAR **start)
   {
      TCHAR *eptr;
      int l = _tcstol(*start, &eptr, 10);
      if (*eptr != _T('/'))
         return MemCopyString(_T(""));
      eptr++;
      if ((l < 0) || (static_cast<size_t>(l) > _tcslen(eptr)))
         return MemCopyString(_T(""));   // Malformed entry - length prefix exceeds remaining data
      TCHAR *s = MemAllocString(l + 1);
      memcpy(s, eptr, l * sizeof(TCHAR));
      s[l] = 0;
      *start = eptr + l;
      return s;
   }
};

/**
 * Find forum topic ID by topic name for recipient given as numeric chat ID or as public user name with leading @.
 * Same chat can be registered twice (after title change, or when restored from persistent storage entry written by
 * older version), so all matching entries are checked and most recently registered one takes priority.
 */
static int64_t FindTopicId(const StringObjectMap<Chat>& chats, const char *recipient, const TCHAR *topicName)
{
   TCHAR *userName = (recipient[0] == '@') ? TStringFromUTF8String(&recipient[1]) : nullptr;
   int64_t chatId = (userName == nullptr) ? strtoll(recipient, nullptr, 10) : 0;

   int64_t topicId = 0;
   chats.forEach(
      [userName, chatId, topicName, &topicId] (const TCHAR *key, const Chat *chat) -> EnumerationCallbackResult
      {
         // Telegram user names are case-insensitive
         if ((userName != nullptr) ? (_tcsicmp(chat->publicName, userName) == 0) : (chat->id == chatId))
         {
            const TCHAR *id = chat->topics.get(topicName);
            if (id != nullptr)
               topicId = _tcstoll(id, nullptr, 10);
         }
         return _CONTINUE;
      });

   MemFree(userName);
   return topicId;
}

/**
 * Proxy info structure
 */
struct ProxyInfo
{
   char hostname[256];
   uint16_t port;
   uint16_t protocol;
   char user[128];
   char password[256];
};

/**
 * API call response
 */
struct CallResponse
{
   int statusCode;
   bool allowRetry;
   json_t *data;

   CallResponse()
   {
      statusCode = 400;
      allowRetry = false;
      data = nullptr;
   }
};

/**
 * Telegram driver class
 */
class TelegramDriver : public NCDriver
{
private:
   THREAD m_updateHandlerThread;
   char m_authToken[64];
   long m_ipVersion;
   StructArray<ProxyInfo> m_proxies;
   TCHAR *m_botName;
   StringObjectMap<Chat> m_chats;
   Mutex m_chatsLock;
   Condition m_shutdownCondition;
   bool m_shutdownFlag;
   int64_t m_nextUpdateId;
   NCDriverStorageManager *m_storageManager;   
   char m_parseMode[32];
   bool m_longPollingMode;
   bool m_useLocalResolver;
   uint32_t m_pollingInterval;
   ChatBotMessageSink *m_sink;

   TelegramDriver(NCDriverStorageManager *storageManager) : NCDriver(), m_chats(Ownership::True), m_chatsLock(MutexType::FAST), m_shutdownCondition(true)
   {
      m_updateHandlerThread = INVALID_THREAD_HANDLE;
      memset(m_authToken, 0, sizeof(m_authToken));
      m_ipVersion = CURL_IPRESOLVE_WHATEVER;
      m_botName = nullptr;
      m_shutdownFlag = false;
      m_nextUpdateId = 0;
      m_storageManager = storageManager;
      m_longPollingMode = true;
      m_useLocalResolver = false;
      m_pollingInterval = 300;
      m_sink = nullptr;
   }

   static void updateHandler(TelegramDriver *driver);

public:
   virtual ~TelegramDriver();

   virtual int send(const NotificationContext& context) override;

   virtual bool checkHealth() override;

   void sendLocation(const char *recipient, bool useRecipientName, int64_t chatId, int64_t topicId, const GeoLocation& location);

   bool isShutdown() const { return m_shutdownFlag; }
   void processUpdate(json_t *data);
   void processCallbackQuery(json_t *callbackQuery);

   void setSink(ChatBotMessageSink *sink) { m_sink = sink; }
   void shutdown();
   int sendMessageToChat(const char *peerId, const char *text, bool isMarkdown, const GeoLocation& location);
   bool sendQuestionToChat(const char *peerId, const char *text, const StringList& options, uint64_t questionId);

   static TelegramDriver *createInstance(Config *config, NCDriverStorageManager *storageManager, bool chatBot);
};

/**
 * Stop update handler thread
 */
void TelegramDriver::shutdown()
{
   m_shutdownFlag = true;
   m_shutdownCondition.set();
   if (m_updateHandlerThread != INVALID_THREAD_HANDLE)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Waiting for update handler thread completion for bot %s"), m_botName);
      ThreadJoin(m_updateHandlerThread);
      m_updateHandlerThread = INVALID_THREAD_HANDLE;
   }
}

/**
 * Driver destructor
 */
TelegramDriver::~TelegramDriver()
{
   shutdown();
   MemFree(m_botName);
}

/**
 * Get address family from CURL IP version
 */
static int AddressFamilyFromIPVersion(long ipVersion)
{
   switch(ipVersion)
   {
      case CURL_IPRESOLVE_V4:
         return AF_INET;
      case CURL_IPRESOLVE_V6:
         return AF_INET6;
      default:
         return AF_UNSPEC;
   }
}

#if HAVE_DECL_CURLOPT_CONNECT_TO

/**
 * Create CURLOPT_CONNECT_TO list for local hostname resolution.
 * Caller is responsible for freeing the returned list with curl_slist_free_all().
 * Returns nullptr if resolution fails or feature is not needed.
 */
static struct curl_slist *CreateConnectToList(long ipVersion)
{
   InetAddress addr = InetAddress::resolveHostName("api.telegram.org", AddressFamilyFromIPVersion(ipVersion));
   if (!addr.isValidUnicast())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("CreateConnectToList: failed to resolve api.telegram.org"));
      return nullptr;
   }

   char addrText[64], entry[256];
   addr.toStringA(addrText);
   snprintf(entry, sizeof(entry), "api.telegram.org:443:%s:443", addrText);
   nxlog_debug_tag(DEBUG_TAG, 6, _T("CreateConnectToList: using resolved address %hs for api.telegram.org"), addrText);

   return curl_slist_append(nullptr, entry);
}

#endif

/**
 * Set proxy options on CURL handle
 */
static void SetCurlProxy(CURL *curl, const ProxyInfo *proxy)
{
   curl_easy_setopt(curl, CURLOPT_PROXY, proxy->hostname);
   if (proxy->port != 0)
      curl_easy_setopt(curl, CURLOPT_PROXYPORT, (long)proxy->port);
   if (proxy->protocol != 0x7FFF)
      curl_easy_setopt(curl, CURLOPT_PROXYTYPE, (long)proxy->protocol);
   if (proxy->user[0] != 0)
      curl_easy_setopt(curl, CURLOPT_PROXYUSERNAME, proxy->user);
   if (proxy->password[0] != 0)
      curl_easy_setopt(curl, CURLOPT_PROXYPASSWORD, proxy->password);
}

/**
 * Send request to Telegram API
 */
static CallResponse SendTelegramRequest(const char *token, const StructArray<ProxyInfo> *proxies, long ipVersion, bool useLocalResolver, const char *method, json_t *data)
{
   int proxyCount = (proxies != nullptr) ? proxies->size() : 0;
   // When proxies are configured, iterate through them; when none configured, make one direct attempt
   int totalAttempts = (proxyCount > 0) ? proxyCount : 1;

   CallResponse response;

   for (int attempt = 0; attempt < totalAttempts; attempt++)
   {
      const ProxyInfo *proxy = (proxyCount > 0) ? proxies->get(attempt) : nullptr;

      CURL *curl = curl_easy_init();
      if (curl == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Call to curl_easy_init() failed"));
         return CallResponse();
      }

#if HAVE_DECL_CURLOPT_NOSIGNAL
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, (long)1);
#endif

#if HAVE_DECL_CURLOPT_PROTOCOLS_STR
      curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
#else
      curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
#endif

      curl_easy_setopt(curl, CURLOPT_HEADER, (long)0); // do not include header in data
      curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ByteStream::curlWriteFunction);
      curl_easy_setopt(curl, CURLOPT_USERAGENT, "NetXMS Telegram Driver/" NETXMS_VERSION_STRING_A);

      ByteStream responseData(32768);
      responseData.setAllocationStep(32768);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseData);
      curl_easy_setopt(curl, CURLOPT_IPRESOLVE, ipVersion);

#if HAVE_DECL_CURLOPT_CONNECT_TO
      struct curl_slist *connectTo = nullptr;
      if (useLocalResolver && (proxy != nullptr))
      {
         connectTo = CreateConnectToList(ipVersion);
         if (connectTo != nullptr)
            curl_easy_setopt(curl, CURLOPT_CONNECT_TO, connectTo);
      }
#endif

      if (proxy != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("SendTelegramRequest: using proxy %hs:%u (attempt %d/%d)"), proxy->hostname, proxy->port, attempt + 1, totalAttempts);
         SetCurlProxy(curl, proxy);
      }

      struct curl_slist *headers = nullptr;
      char *json;
      if (data != nullptr)
      {
         json = json_dumps(data, 0);
         curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json);
         headers = curl_slist_append(headers, "Content-Type: application/json");
         curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
         nxlog_debug_tag(DEBUG_TAG, 7, _T("Request to send: %hs"), json);
      }
      else
      {
         json = nullptr;
      }

      char errorBuffer[CURL_ERROR_SIZE];
      curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuffer);

      response = CallResponse();

      char url[256];
      snprintf(url, 256, "https://api.telegram.org/bot%s/%s", token, method);
      if (curl_easy_setopt(curl, CURLOPT_URL, url) == CURLE_OK)
      {
         CURLcode rc = curl_easy_perform(curl);
         if (rc == CURLE_OK)
         {
            long responseCode;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &responseCode);
            nxlog_debug_tag(DEBUG_TAG, 6, _T("HTTP response %03d, %d bytes"), static_cast<int>(responseCode), static_cast<int>(responseData.size()));
            response.statusCode = static_cast<int>(responseCode);
            response.allowRetry = ((responseCode >= 500) && (responseCode <= 599));

            if (responseData.size() > 0)
            {
               responseData.write('\0');
               json_error_t error;
               response.data = json_loads(reinterpret_cast<const char*>(responseData.buffer()), 0, &error);
               if (response.data == nullptr)
               {
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot parse API response (%hs)"), error.text);
               }
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Empty API response (HTTP response status code %03d)"), static_cast<int>(responseCode));
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Call to curl_easy_perform() failed (%d: %hs)"), rc, errorBuffer);
            response.allowRetry = (rc == CURLE_COULDNT_RESOLVE_PROXY) || (rc == CURLE_COULDNT_RESOLVE_HOST) || (rc == CURLE_COULDNT_CONNECT) ||
                     (rc == CURLE_OPERATION_TIMEDOUT) || (rc == CURLE_SSL_CONNECT_ERROR) || (rc == CURLE_SEND_ERROR) || (rc == CURLE_RECV_ERROR);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Call to curl_easy_setopt(CURLOPT_URL) failed"));
      }
      curl_slist_free_all(headers);
#if HAVE_DECL_CURLOPT_CONNECT_TO
      curl_slist_free_all(connectTo);
#endif
      curl_easy_cleanup(curl);
      MemFree(json);

      if (!response.allowRetry)
         break;   // Success or non-transport error - stop trying

      // Transport failure - log and try next proxy
      nxlog_debug_tag(DEBUG_TAG, 4, _T("SendTelegramRequest: transport failure via %hs, trying next proxy"), (proxy != nullptr) ? proxy->hostname : "direct connection");
      json_decref(response.data);
      response.data = nullptr;
   }

   return response;
}

/**
 * Restore chat from persistent storage entry
 */
static void RestoreChat(const TCHAR *key, const TCHAR *value, StringObjectMap<Chat> *chats)
{
   if (_tcsncmp(key, _T("Chat."), 5))
      return; // Not a chat record

   auto chat = new Chat(key, value);
   if ((chat->id != 0) && (chat->userName != nullptr) && (chat->userName[0] != 0))
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Loaded chat object %s = ") INT64_FMT, chat->userName, chat->id);
      chats->set(chat->userName, chat);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Error loading chat object from storage entry \"%s\" = \"%s\""), key, value);
      delete chat;
   }
}

/**
 * Restore topic from persistent storage entry
 */
static void RestoreTopic(const TCHAR *key, const TCHAR *value, StringObjectMap<Chat> *chats)
{
   if (_tcsncmp(key, _T("Topic."), 6))
      return; // Not a topic record

   const TCHAR *p = _tcschr(&key[6], _T('.'));
   if (p == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Error loading topic object from storage entry \"%s\" = \"%s\""), key, value);
      return;
   }

   TCHAR *eptr;
   int64_t chatId = _tcstoll(&key[6], &eptr, 10);
   if (eptr != p)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Error loading topic object from storage entry \"%s\" = \"%s\""), key, value);
      return;
   }

   Chat *chat = (Chat*)chats->findElement(
      [chatId] (const TCHAR *name, const void *object) -> bool
      {
         return static_cast<const Chat*>(object)->id == chatId;
      });
   if (chat == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Error loading topic object from storage entry \"%s\" = \"%s\" (chat object not found)"), key, value);
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("Loaded topic object %s = %s for chat %s"), value, p + 1, chat->userName);
   chat->topics.set(value, p + 1);
}

/**
 * Get supported IP version from options
 */
static long IPVersionFromOptions(uint32_t options)
{
   if (options & DISABLE_IP_V4)
      return CURL_IPRESOLVE_V6;
   if (options & DISABLE_IP_V6)
      return CURL_IPRESOLVE_V4;
   return CURL_IPRESOLVE_WHATEVER;
}

/**
 * Get proxy protocol code from name
 */
uint16_t ProxyProtocolCodeFromName(const char *protocolName)
{
   if (!stricmp(protocolName, "http"))
      return CURLPROXY_HTTP;
#if HAVE_DECL_CURLPROXY_HTTPS
   if (!stricmp(protocolName, "https"))
      return CURLPROXY_HTTPS;
#endif
   if (!stricmp(protocolName, "socks4"))
      return CURLPROXY_SOCKS4;
   if (!stricmp(protocolName, "socks4a"))
      return CURLPROXY_SOCKS4A;
   if (!stricmp(protocolName, "socks5"))
      return CURLPROXY_SOCKS5;
   if (!stricmp(protocolName, "socks5h"))
      return CURLPROXY_SOCKS5_HOSTNAME;
   return 0xFFFF;
}

/**
 * Parse fallback proxy configuration entry
 */
static bool ParseProxyEntry(ConfigEntry *entry, ProxyInfo *proxy)
{
   memset(proxy, 0, sizeof(ProxyInfo));
   proxy->protocol = 0x7FFF;

   const wchar_t *hostname = entry->getSubEntryValue(L"Hostname");
   if ((hostname == nullptr) || (*hostname == 0))
   {
      // Use entry name as hostname if not explicitly set
      wchar_to_utf8(entry->getName(), -1, proxy->hostname, 256);
   }
   else
   {
      wchar_to_utf8(hostname, -1, proxy->hostname, 256);
   }
   proxy->port = static_cast<uint16_t>(entry->getSubEntryValueAsUInt(L"Port", 0, 0));

   const wchar_t *proxyType = entry->getSubEntryValue(L"Type", 0, L"http");
   char protocol[8];
   wchar_to_utf8(proxyType, -1, protocol, sizeof(protocol));
   proxy->protocol = ProxyProtocolCodeFromName(protocol);
   if (proxy->protocol == 0xFFFF)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Unsupported proxy type %s for fallback proxy %s", proxyType, hostname);
      proxy->protocol = 0x7FFF;
   }

   const wchar_t *user = entry->getSubEntryValue(L"User");
   if (user != nullptr)
      wchar_to_utf8(user, -1, proxy->user, sizeof(proxy->user));

   const wchar_t *password = entry->getSubEntryValue(L"Password");
   if (password != nullptr)
      wchar_to_utf8(password, -1, proxy->password, sizeof(proxy->password));

   return true;
}

/**
 * Create driver instance. Chat bot instance ignores ParseMode, because chat bot messages carry their
 * own format (markdown is rendered as HTML, literal text must be displayed as written).
 */
TelegramDriver *TelegramDriver::createInstance(Config *config, NCDriverStorageManager *storageManager, bool chatBot)
{
   nxlog_debug_tag(DEBUG_TAG, 5, _T("Creating new driver instance"));

   ProxyInfo proxy;
   memset(&proxy, 0, sizeof(ProxyInfo));
   proxy.protocol = 0x7FFF;   // "unset" indicator

   char authToken[64] = "";
   char protocol[8] = "http";
   uint32_t options = LONG_POLLING;
   uint32_t pollingInterval = 300;
   char parseMode[32] = "";
   NX_CFG_TEMPLATE configTemplate[] =
	{
		{ _T("AuthToken"), CT_UTF8_STRING, 0, 0, sizeof(authToken), 0, authToken, nullptr },
		{ _T("DisableIPv4"), CT_BOOLEAN_FLAG_32, 0, 0, DISABLE_IP_V4, 0, &options, nullptr },
		{ _T("DisableIPv6"), CT_BOOLEAN_FLAG_32, 0, 0, DISABLE_IP_V6, 0, &options, nullptr },
      { _T("LongPolling"), CT_BOOLEAN_FLAG_32, 0, 0, LONG_POLLING, 0, &options, nullptr },
      { _T("ParseMode"), CT_UTF8_STRING, 0, 0, sizeof(parseMode), 0, parseMode, nullptr },
      { _T("PollingInterval"), CT_LONG, 0, 0, 0, 0, &pollingInterval, nullptr },
		{ _T("Proxy"), CT_UTF8_STRING, 0, 0, sizeof(proxy.hostname), 0, proxy.hostname, nullptr },
		{ _T("ProxyPort"), CT_WORD, 0, 0, 0, 0, &proxy.port, nullptr },
		{ _T("ProxyType"), CT_UTF8_STRING, 0, 0, sizeof(protocol), 0, protocol, nullptr },
		{ _T("ProxyUser"), CT_UTF8_STRING, 0, 0, sizeof(proxy.user), 0, proxy.user, nullptr },
		{ _T("ProxyPassword"), CT_UTF8_STRING, 0, 0, sizeof(proxy.password), 0, proxy.password, nullptr },
      { _T("UseLocalResolver"), CT_BOOLEAN_FLAG_32, 0, 0, USE_LOCAL_RESOLVER, 0, &options, nullptr },
		{ _T(""), CT_END_OF_LIST, 0, 0, 0, 0, nullptr, nullptr }
	};

   if (!config->parseTemplate(_T("Telegram"), configTemplate))
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Error parsing driver configuration"));
      return nullptr;
   }

   if (authToken[0] == 0)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Authentication token not provided"));
      return nullptr;
   }

   if (chatBot && (parseMode[0] != 0))
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("ParseMode setting \"%hs\" is ignored for chat bot"), parseMode);
      parseMode[0] = 0;
   }

   if ((options & (DISABLE_IP_V4 | DISABLE_IP_V6)) == (DISABLE_IP_V4 | DISABLE_IP_V6))
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Inconsistent configuration - both IPv4 and IPv6 are disabled"));
      return nullptr;
   }

   proxy.protocol = ProxyProtocolCodeFromName(protocol);
   if (proxy.protocol == 0xFFFF)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Unsupported proxy type %hs"), protocol);
      return nullptr;
   }

   StructArray<ProxyInfo> proxies;

   // Add legacy flat proxy as primary if configured
   if (proxy.hostname[0] != 0)
   {
      proxies.add(proxy);
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Added primary proxy %hs"), proxy.hostname);
   }

   // Parse FallbackProxy sub-entries (FallbackProxy/name)
   unique_ptr<ObjectArray<ConfigEntry>> proxyEntries = config->getOrderedSubEntries(L"/FallbackProxy", L"*");
   if (proxyEntries != nullptr)
   {
      for (int i = 0; i < proxyEntries->size(); i++)
      {
         ProxyInfo additionalProxy;
         if (ParseProxyEntry(proxyEntries->get(i), &additionalProxy))
         {
            proxies.add(additionalProxy);
            nxlog_debug_tag(DEBUG_TAG, 5, _T("Added fallback proxy %hs"), additionalProxy.hostname);
         }
         else
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Invalid fallback proxy entry (missing hostname)"));
         }
      }
   }

   nxlog_debug_tag(DEBUG_TAG, 4, _T("Configured %d proxy(ies)"), proxies.size());

   TelegramDriver *driver = nullptr;
   CallResponse response = SendTelegramRequest(authToken, proxies.size() > 0 ? &proxies : nullptr, IPVersionFromOptions(options), (options & USE_LOCAL_RESOLVER) && (proxies.size() > 0), "getMe", nullptr);
   json_t *info = response.data;
	if (info != nullptr)
	{
	   json_t *ok = json_object_get(info, "ok");
	   if (json_is_true(ok))
	   {
	      nxlog_debug_tag(DEBUG_TAG, 2, _T("Received valid API response"));
	      json_t *result = json_object_get(info, "result");
	      if (json_is_object(result))
	      {
	         json_t *name = json_object_get(result, "first_name");
	         if (json_is_string(name))
	         {
	            driver = new TelegramDriver(storageManager);
	            strcpy(driver->m_authToken, authToken);
	            driver->m_longPollingMode = (options & LONG_POLLING) ? true : false;
	            driver->m_useLocalResolver = (options & USE_LOCAL_RESOLVER) ? true : false;
	            driver->m_pollingInterval = pollingInterval;
	            for (int i = 0; i < proxies.size(); i++)
	               driver->m_proxies.add(*proxies.get(i));
	            driver->m_ipVersion = IPVersionFromOptions(options);
	            driver->m_botName = WideStringFromUTF8String(json_string_value(name));
               nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Telegram driver instantiated for bot %s"), driver->m_botName);

               // Restore chats first, then topics (topic entries reference chat objects).
               // Storage entries are UTF-8; legacy parsing logic works on wide strings.
               StringObjectMap<Chat> *chats = &driver->m_chats;
               storageManager->getAll(
                  [chats] (const char *key, const char *value)
                  {
                     TCHAR *tkey = TStringFromUTF8String(key);
                     TCHAR *tvalue = TStringFromUTF8String(value);
                     RestoreChat(tkey, tvalue, chats);
                     MemFree(tkey);
                     MemFree(tvalue);
                  });
               storageManager->getAll(
                  [chats] (const char *key, const char *value)
                  {
                     TCHAR *tkey = TStringFromUTF8String(key);
                     TCHAR *tvalue = TStringFromUTF8String(value);
                     RestoreTopic(tkey, tvalue, chats);
                     MemFree(tkey);
                     MemFree(tvalue);
                  });

               driver->m_updateHandlerThread = ThreadCreateEx(TelegramDriver::updateHandler, driver);
               strlcpy(driver->m_parseMode, parseMode, 32);
	         }
	         else
	         {
	            nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Malformed response from Telegram API"));
	         }
	      }
	      else
	      {
	         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Malformed response from Telegram API"));
	      }
	   }
	   else
	   {
	      json_t *d = json_object_get(info, "description");
	      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Telegram API call failed (%hs), driver configuration could be incorrect"),
	               json_is_string(d) ? json_string_value(d) : "Unknown reason");
	   }
	   json_decref(info);
	}
	else
	{
	   nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Telegram API call failed, driver configuration could be incorrect"));
	}
   return driver;
}

/**
 * cURL progress callback
 */
static int ProgressCallback(void *context, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
   return static_cast<TelegramDriver*>(context)->isShutdown();
}

#if LIBCURL_VERSION_NUM < 0x072000

/**
 * cURL progress callback - wrapper for cURL older than 7.32
 */
static int ProgressCallbackPreV_7_32(void *context, double dltotal, double dlnow, double ultotal, double ulnow)
{
   return ProgressCallback(context, (curl_off_t)dltotal, (curl_off_t)dlnow, (curl_off_t)ultotal, (curl_off_t)ulnow);
}

#endif

/**
 * Handler for incoming updates
 */
void TelegramDriver::updateHandler(TelegramDriver *driver)
{
   // Main loop
   int proxyCount = driver->m_proxies.size();
   int totalAttempts = (proxyCount > 0) ? proxyCount : 1;
   ByteStream responseData(32768);
   responseData.setAllocationStep(32768);
   while(!driver->m_shutdownFlag)
   {
      // Proxy iteration loop - try each configured proxy before waiting and restarting
      for (int proxyIndex = 0; proxyIndex < totalAttempts && !driver->m_shutdownFlag; proxyIndex++)
      {
         const ProxyInfo *proxy = (proxyCount > 0) ? driver->m_proxies.get(proxyIndex) : nullptr;

         CURL *curl = curl_easy_init();
         if (curl == nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("UpdateHandler(%s): Call to curl_easy_init() failed"), driver->m_botName);
            if (driver->m_shutdownCondition.wait(60000))
               break;
            continue;
         }

#if HAVE_DECL_CURLOPT_NOSIGNAL
         curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
#endif

#if HAVE_DECL_CURLOPT_PROTOCOLS_STR
         curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
#else
         curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
#endif

         curl_easy_setopt(curl, CURLOPT_HEADER, 0L); // do not include header in data
         curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);
         curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, ByteStream::curlWriteFunction);
         curl_easy_setopt(curl, CURLOPT_USERAGENT, "NetXMS Telegram Driver/" NETXMS_VERSION_STRING_A);

         curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseData);

         curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
#if LIBCURL_VERSION_NUM < 0x072000
         curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, ProgressCallbackPreV_7_32);
         curl_easy_setopt(curl, CURLOPT_PROGRESSDATA, driver);
#else
         curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, ProgressCallback);
         curl_easy_setopt(curl, CURLOPT_XFERINFODATA, driver);
#endif
         curl_easy_setopt(curl, CURLOPT_IPRESOLVE, driver->m_ipVersion);

#if HAVE_DECL_CURLOPT_CONNECT_TO
         struct curl_slist *connectTo = nullptr;
         if (driver->m_useLocalResolver && (proxy != nullptr))
         {
            connectTo = CreateConnectToList(driver->m_ipVersion);
            if (connectTo != nullptr)
               curl_easy_setopt(curl, CURLOPT_CONNECT_TO, connectTo);
         }
#endif

         if (proxy != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("UpdateHandler(%s): using proxy %hs (%d/%d)"), driver->m_botName, proxy->hostname, proxyIndex + 1, totalAttempts);
            SetCurlProxy(curl, proxy);
         }

         // Inner loop while connection is active
         while(!driver->m_shutdownFlag)
         {
            if (!driver->m_longPollingMode)
            {
               if (SleepAndCheckForShutdown(driver->m_pollingInterval))
                  break;
            }

            char url[256];
            snprintf(url, 256, "https://api.telegram.org/bot%s/getUpdates?timeout=%u&offset=" INT64_FMTA,
                  driver->m_authToken, driver->m_longPollingMode ? driver->m_pollingInterval : 0, driver->m_nextUpdateId);
            if (curl_easy_setopt(curl, CURLOPT_URL, url) == CURLE_OK)
            {
               if (curl_easy_perform(curl) == CURLE_OK)
               {
                  nxlog_debug_tag(DEBUG_TAG, 6, _T("UpdateHandler(%s): got %d bytes"), driver->m_botName, static_cast<int>(responseData.size()));
                  if (responseData.size() > 0)
                  {
                     responseData.write('\0');
                     json_error_t error;
                     json_t *data = json_loads(reinterpret_cast<const char*>(responseData.buffer()), 0, &error);
                     if (data != nullptr)
                     {
                        nxlog_debug_tag(DEBUG_TAG, 6, _T("UpdateHandler(%s): valid JSON document received"), driver->m_botName);
                        driver->processUpdate(data);
                        json_decref(data);
                     }
                     else
                     {
                        nxlog_debug_tag(DEBUG_TAG, 4, _T("UpdateHandler(%s): Cannot parse API response (%hs)"), driver->m_botName, error.text);
                     }
                  }
               }
               else
               {
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("UpdateHandler(%s): Call to curl_easy_perform() failed, trying next proxy"), driver->m_botName);
                  break;
               }
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("UpdateHandler(%s): Call to curl_easy_setopt(CURLOPT_URL) failed"), driver->m_botName);
               break;
            }
            responseData.clear();
         }

#if HAVE_DECL_CURLOPT_CONNECT_TO
         curl_slist_free_all(connectTo);
#endif
         curl_easy_cleanup(curl);
         responseData.clear();
      }

      // All proxies exhausted (or no proxies), wait before retrying from the beginning
      if (!driver->m_shutdownFlag)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("UpdateHandler(%s): all proxies exhausted, waiting 30 seconds before retry"), driver->m_botName);
         if (driver->m_shutdownCondition.wait(30000))
            break;
      }
   }

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Update handler thread for Telegram bot %s stopped"), driver->m_botName);
}

/**
 * Process update message from Telegram server
 */
void TelegramDriver::processUpdate(json_t *data)
{
   if (nxlog_get_debug_level_tag(DEBUG_TAG) > 7)
   {
      char *s = json_dumps(data, JSON_INDENT(3));
      nxlog_debug_tag(DEBUG_TAG, 8, _T("Received document: %hs"), s);
      MemFree(s);
   }

   json_t *ok = json_object_get(data, "ok");
   if (!json_is_true(ok))
      return;

   json_t *result = json_object_get(data, "result");
   if (!json_is_array(result))
      return;

   size_t count = json_array_size(result);
   for(size_t i = 0; i < count; i++)
   {
      json_t *update = json_array_get(result, i);
      if (!json_is_object(update))
         continue;

      int64_t id = json_object_get_int64(update, "update_id", -1);
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Received update_id=") INT64_FMT, id);
      if (id >= m_nextUpdateId)
         m_nextUpdateId = id + 1;

      json_t *callbackQuery = json_object_get(update, "callback_query");
      if (json_is_object(callbackQuery))
      {
         processCallbackQuery(callbackQuery);
         continue;
      }

      json_t *message = json_object_get(update, "message");
      if (!json_is_object(message))
      {
         message = json_object_get(update, "channel_post");
         if (!json_is_object(message))
            continue;
      }

      json_t *chat = json_object_get(message, "chat");
      if (!json_is_object(chat))
         continue;

      const char *type = json_object_get_string_utf8(chat, "type", "unknown");

      // Dispatch direct messages to chat bot message sink if attached. Done before username
      // check because private chats are identified by chat ID and sender may have no username.
      if ((m_sink != nullptr) && !strcmp(type, "private"))
      {
         const char *messageText = json_object_get_string_utf8(message, "text", nullptr);
         int64_t privateChatId = json_object_get_int64(chat, "id", 0);
         if ((messageText != nullptr) && (*messageText != 0) && (privateChatId != 0))
         {
            char peerId[32];
            snprintf(peerId, sizeof(peerId), INT64_FMTA, privateChatId);
            const char *displayName = json_object_get_string_utf8(chat, "username", nullptr);
            if (displayName == nullptr)
               displayName = json_object_get_string_utf8(chat, "first_name", "");
            m_sink->onMessage(peerId, displayName, messageText);
         }
      }

      TCHAR *username = json_object_get_string_t(chat, (!strcmp(type, "group") || !strcmp(type, "channel") || !strcmp(type, "supergroup")) ? "title" : "username", nullptr);
      if (username == nullptr)
         continue;

      m_chatsLock.lock();
      Chat *chatObject = m_chats.get(username);
      if (chatObject != nullptr)
      {
         int64_t id = json_object_get_int64(chat, "id", -1);
         int64_t newId = json_object_get_int64(message, "migrate_to_chat_id", 0);
         if ((newId != 0) || (chatObject->id != id)) // newId != 0 means group migration to supergroup
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Chat ID change for %s: ") INT64_FMT _T(" -> ") INT64_FMT, username, chatObject->id, (newId != 0) ? newId : id);
            chatObject->remove(m_storageManager);
            chatObject->id = (newId != 0) ? newId : id;
            chatObject->save(m_storageManager);
         }

         TCHAR *publicName = json_object_get_string_t(chat, "username", _T(""));
         if (_tcscmp(chatObject->publicName, publicName))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Public name change for %s: \"%s\" -> \"%s\""), username, chatObject->publicName, publicName);
            MemFree(chatObject->publicName);
            chatObject->publicName = publicName;
            chatObject->save(m_storageManager);
         }
         else
         {
            MemFree(publicName);
         }
      }
      else // Create chat object
      {
         chatObject = new Chat(chat, username);
         m_chats.set(username, chatObject);
         chatObject->save(m_storageManager);
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Chat ID registered: %s = ") INT64_FMT, username, chatObject->id);
      }
      uint64_t chatId = chatObject->id;

      int64_t topicId = json_object_get_int64(message, "message_thread_id", 0);
      if (topicId != 0)
      {
         json_t *topicName = json_object_get_by_path_a(message, "reply_to_message/forum_topic_created/name");
         if (json_is_string(topicName))
         {
            TCHAR key[256];
            utf8_to_tchar(json_string_value(topicName), -1, key, 256);
            const TCHAR *topicIdText = chatObject->topics.get(key);
            if (topicIdText != nullptr)
            {
               int64_t storedTopicId = _tcstoll(topicIdText, nullptr, 10);
               if (storedTopicId != topicId)
               {
                  TCHAR buffer[64];
                  IntegerToString(topicId, buffer);
                  chatObject->topics.set(key, buffer);
                  chatObject->save(m_storageManager);
                  nxlog_debug_tag(DEBUG_TAG, 4, _T("Chat ID change for %s/%s: ") INT64_FMT _T(" -> ") INT64_FMT, username, key, storedTopicId, topicId);
               }
            }
            else
            {
               TCHAR buffer[64];
               IntegerToString(topicId, buffer);
               chatObject->topics.set(key, buffer);
               chatObject->save(m_storageManager);
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Topic ID registered: %s/%s = ") INT64_FMT, username, key, topicId);
            }
         }
      }

      m_chatsLock.unlock();

      TCHAR *text = json_object_get_string_t(message, "text", _T(""));
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Received %hs message from %s (") INT64_FMT _T("): %s"), type, username, chatId, text);
      MemFree(text);

      MemFree(username);
   }
}

/**
 * Process callback query (response to inline keyboard button press)
 */
void TelegramDriver::processCallbackQuery(json_t *callbackQuery)
{
   const char *data = json_object_get_string_utf8(callbackQuery, "data", nullptr);
   json_t *chat = json_object_get_by_path_a(callbackQuery, "message/chat");
   int64_t chatId = json_object_get_int64(chat, "id", 0);

   if ((m_sink != nullptr) && (data != nullptr) && (chatId != 0))
   {
      char *eptr;
      uint64_t questionId = strtoull(data, &eptr, 10);
      if (*eptr == ':')
      {
         int selectedOption = static_cast<int>(strtol(eptr + 1, nullptr, 10));
         char peerId[32];
         snprintf(peerId, sizeof(peerId), INT64_FMTA, chatId);
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Callback query from chat ") INT64_FMT _T(": question ") UINT64_FMT _T(", option %d"), chatId, questionId, selectedOption);
         m_sink->onChoiceResponse(peerId, questionId, selectedOption);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Malformed callback query data \"%hs\" from chat ") INT64_FMT, data, chatId);
      }
   }

   // Acknowledge callback query to stop client-side progress indicator
   const char *queryId = json_object_get_string_utf8(callbackQuery, "id", nullptr);
   if (queryId != nullptr)
   {
      json_t *request = json_object();
      json_object_set_new(request, "callback_query_id", json_string(queryId));
      CallResponse response = SendTelegramRequest(m_authToken, m_proxies.size() > 0 ? &m_proxies : nullptr, m_ipVersion,
            m_useLocalResolver && (m_proxies.size() > 0), "answerCallbackQuery", request);
      json_decref(request);
      json_decref(response.data);
   }
}

/**
 * Send message to given chat (chat bot interface). Markdown text is rendered as HTML by send(),
 * literal text is passed as plain body so that it is sent without parse mode. Location, if set,
 * is sent after the text by send().
 */
int TelegramDriver::sendMessageToChat(const char *peerId, const char *text, bool isMarkdown, const GeoLocation& location)
{
   NotificationContext context;
   context.recipient = peerId;
   context.subject = "";
   context.location = location;
   if (!isMarkdown)
   {
      context.body = text;
      return send(context);
   }

   char *plainText = MarkdownToPlainText(text);
   context.body = plainText;
   context.markdownBody = text;
   int result = send(context);
   MemFree(plainText);
   return result;
}

/**
 * Send question with inline keyboard to given chat (chat bot interface). Question text is
 * markdown (chat bot messages are produced by LLM); on HTML mode rejection question is
 * resent once as plain text.
 */
bool TelegramDriver::sendQuestionToChat(const char *peerId, const char *text, const StringList& options, uint64_t questionId)
{
   char *htmlText = MarkdownToHTML(text, MarkdownHTMLDialect::TELEGRAM);
   char *plainText = nullptr;

   bool success = false;
   for(int attempt = 0; attempt < 2; attempt++)
   {
      bool htmlMode = (attempt == 0);
      if (!htmlMode)
         plainText = MarkdownToPlainText(text);

      json_t *request = json_object();
      json_object_set_new(request, "chat_id", json_string(peerId));
      json_object_set_new(request, "text", json_string(htmlMode ? htmlText : plainText));
      if (htmlMode)
         json_object_set_new(request, "parse_mode", json_string("HTML"));

      json_t *keyboard = json_array();
      for(int i = 0; i < options.size(); i++)
      {
         json_t *button = json_object();
         char *label = UTF8StringFromTString(options.get(i));
         json_object_set_new(button, "text", json_string(label));
         MemFree(label);
         char callbackData[64];
         snprintf(callbackData, sizeof(callbackData), UINT64_FMTA ":%d", questionId, i);
         json_object_set_new(button, "callback_data", json_string(callbackData));
         json_t *row = json_array();
         json_array_append_new(row, button);
         json_array_append_new(keyboard, row);
      }
      json_t *markup = json_object();
      json_object_set_new(markup, "inline_keyboard", keyboard);
      json_object_set_new(request, "reply_markup", markup);

      CallResponse response = SendTelegramRequest(m_authToken, m_proxies.size() > 0 ? &m_proxies : nullptr, m_ipVersion,
            m_useLocalResolver && (m_proxies.size() > 0), "sendMessage", request);
      json_decref(request);

      success = json_is_object(response.data) && json_is_true(json_object_get(response.data, "ok"));
      if (!success && htmlMode && (json_object_get_int32(response.data, "error_code", response.statusCode) == 400))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Question to chat %hs rejected in HTML mode, resending as plain text"), peerId);
         json_decref(response.data);
         continue;
      }
      if (!success)
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot send question to chat %hs (HTTP response status code %03d)"), peerId, response.statusCode);
      json_decref(response.data);
      break;
   }

   MemFree(htmlText);
   MemFree(plainText);
   return success;
}

/**
 * Send notification
 */
int TelegramDriver::send(const NotificationContext& context)
{
   const char *recipient = context.recipient;
   const char *subject = context.subject;
   const char *body = context.body;
   int result = -1;

   nxlog_debug_tag(DEBUG_TAG, 4, _T("Sending to %hs: \"%hs\""), recipient, body);

   // Recipient name started with @ indicates public channel
   // In that case use channel name instead of chat ID
   int64_t chatId = 0;
   bool useRecipientName = recipient[0] == '@';
   if (!useRecipientName)
   {
      size_t numCount = strspn((recipient[0] != '-') ? recipient : (recipient + 1), "0123456789");
      size_t textLen = strlen(recipient);
      useRecipientName = (recipient[0] == '-') ? (numCount == (textLen - 1)) : (numCount == textLen);
   }

   int64_t topicId = 0;
   if ((subject != nullptr) && (*subject != 0))
   {
      topicId = strtoll(subject, nullptr, 10);
   }

   if (!useRecipientName)
   {
      TCHAR *recipientKey = TStringFromUTF8String(recipient);
      m_chatsLock.lock();
      Chat *chatObject = m_chats.get(recipientKey);
      if (chatObject != nullptr)
      {
         chatId = chatObject->id;
         if ((subject != nullptr) && (*subject != 0) && (topicId == 0))
         {
            TCHAR *topicKey = TStringFromUTF8String(subject);
            const TCHAR *id = chatObject->topics.get(topicKey);
            if (id != nullptr)
               topicId = _tcstoll(id, nullptr, 10);
            MemFree(topicKey);
         }
      }
      m_chatsLock.unlock();
      MemFree(recipientKey);
   }
   else if ((subject != nullptr) && (*subject != 0) && (topicId == 0))
   {
      TCHAR *topicName = TStringFromUTF8String(subject);
      m_chatsLock.lock();
      topicId = FindTopicId(m_chats, recipient, topicName);
      m_chatsLock.unlock();
      MemFree(topicName);
   }

   if ((subject != nullptr) && (*subject != 0) && (topicId == 0))
      nxlog_debug_tag(DEBUG_TAG, 4, _T("No known topic \"%hs\" for recipient %hs and bot %s, message will be sent without topic"), subject, recipient, m_botName);

   if ((chatId != 0) || useRecipientName)
   {
      char *htmlBody = (context.markdownBody != nullptr) ? MarkdownToHTML(context.markdownBody, MarkdownHTMLDialect::TELEGRAM) : nullptr;

      // First attempt uses HTML rendering of markdown body if provided; if Telegram rejects
      // the message with HTTP 400 (malformed entities), it is resent once as plain text so
      // a rendering problem degrades formatting instead of losing the notification
      for(int attempt = 0; attempt < 2; attempt++)
      {
         bool htmlMode = (htmlBody != nullptr) && (attempt == 0);

         json_t *request = json_object();
         json_object_set_new(request, "chat_id", useRecipientName ? json_string(recipient) : json_integer(chatId));
         json_object_set_new(request, "text", json_string(htmlMode ? htmlBody : body));
         if (htmlMode)
         {
            json_object_set_new(request, "parse_mode", json_string("HTML"));
         }
         else if ((context.markdownBody == nullptr) && (*m_parseMode != 0))
         {
            json_object_set_new(request, "parse_mode", json_string(m_parseMode));
         }
         if (topicId != 0)
         {
            json_object_set_new(request, "message_thread_id", json_integer(topicId));
         }

         CallResponse response = SendTelegramRequest(m_authToken, m_proxies.size() > 0 ? &m_proxies : nullptr, m_ipVersion, m_useLocalResolver && (m_proxies.size() > 0), "sendMessage", request);
         json_decref(request);

         if (json_is_object(response.data))
         {
            if (json_is_true(json_object_get(response.data, "ok")))
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("Message from bot %s to recipient %hs successfully sent"), m_botName, recipient);
               result = 0;
               if (context.location.isValid() && (context.location.getType() != GL_UNSET))
                  sendLocation(recipient, useRecipientName, chatId, topicId, context.location);
            }
            else
            {
               int errorCode = json_object_get_int32(response.data, "error_code", response.statusCode);
               switch (errorCode)
               {
                  case 420: // FLOOD
                  case 429: // Too many requests
                     result = json_object_get_int32(json_object_get(response.data, "parameters"), "retry_after", 15);
                     nxlog_debug_tag(DEBUG_TAG, 4, _T("Too many requests, retry is allowed in %d seconds (message from bot %s to recipient %hs)"), result, m_botName, recipient);
                     break;
                  case 400:
                     if (htmlMode)
                     {
                        nxlog_debug_tag(DEBUG_TAG, 4, _T("Message from bot %s to recipient %hs rejected in HTML mode (%hs), resending as plain text"),
                                 m_botName, recipient, json_object_get_string_utf8(response.data, "description", "Unknown reason"));
                        json_decref(response.data);
                        continue;
                     }
                     /* fallthrough */
                  default:
                     result = -1;
                     nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot send message from bot %s to recipient %hs: API error (%hs)"),
                              m_botName, recipient, json_object_get_string_utf8(response.data, "description", "Unknown reason"));
                     break;
               }
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot send message from bot %s to recipient %hs: invalid API response (HTTP response status code %03d)"), m_botName, recipient, response.statusCode);
            if (response.allowRetry)
               result = 60;   // Retry in 60 seconds if allowed by SendTelegramRequest
         }
         json_decref(response.data);
         break;
      }

      MemFree(htmlBody);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot find chat ID for recipient %hs and bot %s"), recipient, m_botName);
   }
   return result;
}

/**
 * Send location message to already resolved chat. Failure is logged but not reported
 * to caller: text message was already delivered and retrying it would duplicate the text.
 */
void TelegramDriver::sendLocation(const char *recipient, bool useRecipientName, int64_t chatId, int64_t topicId, const GeoLocation& location)
{
   json_t *request = json_object();
   json_object_set_new(request, "chat_id", useRecipientName ? json_string(recipient) : json_integer(chatId));
   json_object_set_new(request, "latitude", json_real(location.getLatitude()));
   json_object_set_new(request, "longitude", json_real(location.getLongitude()));
   if ((location.getAccuracy() > 0) && (location.getAccuracy() <= 1500))   // Range accepted by Telegram API
      json_object_set_new(request, "horizontal_accuracy", json_integer(location.getAccuracy()));
   if (topicId != 0)
      json_object_set_new(request, "message_thread_id", json_integer(topicId));

   CallResponse response = SendTelegramRequest(m_authToken, m_proxies.size() > 0 ? &m_proxies : nullptr, m_ipVersion, m_useLocalResolver && (m_proxies.size() > 0), "sendLocation", request);
   json_decref(request);

   if (json_is_object(response.data))
   {
      if (json_is_true(json_object_get(response.data, "ok")))
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Location %s %s from bot %s to recipient %hs successfully sent"), location.getLatitudeAsString(), location.getLongitudeAsString(), m_botName, recipient);
      else
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot send location from bot %s to recipient %hs: API error (%hs)"),
                  m_botName, recipient, json_object_get_string_utf8(response.data, "description", "Unknown reason"));
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot send location from bot %s to recipient %hs: invalid API response (HTTP response status code %03d)"), m_botName, recipient, response.statusCode);
   }
   json_decref(response.data);
}

/**
 * Returns driver health status
 */
bool TelegramDriver::checkHealth()
{
   bool status = false;
   CallResponse response = SendTelegramRequest(m_authToken, m_proxies.size() > 0 ? &m_proxies : nullptr, m_ipVersion, m_useLocalResolver && (m_proxies.size() > 0), "getMe", nullptr);
   if (response.data != nullptr)
   {
      json_t *ok = json_object_get(response.data, "ok");
      if (json_is_true(ok))
      {
         status = true;
      }
      json_decref(response.data);
   }
   return status;
}

/**
 * Configuration template
 */
static const NCConfigurationTemplate s_config(true, true);

/**
 * Driver entry point
 */
DECLARE_NCD_ENTRY_POINT(Telegram, &s_config)
{
   if (!InitializeLibCURL())
   {
      nxlog_debug_tag(DEBUG_TAG, 1, _T("cURL initialization failed"));
      return nullptr;
   }
   return TelegramDriver::createInstance(config, storageManager, false);
}

/**
 * Chat bot driver - wraps Telegram driver instance, dispatching inbound private messages
 * and inline keyboard responses into the server-provided message sink
 */
class TelegramChatBot : public ChatBotDriver
{
private:
   TelegramDriver *m_driver;

public:
   TelegramChatBot(TelegramDriver *driver) : ChatBotDriver()
   {
      m_driver = driver;
   }

   virtual ~TelegramChatBot()
   {
      delete m_driver;
   }

   virtual bool start(ChatBotMessageSink *sink) override
   {
      m_driver->setSink(sink);
      return true;
   }

   virtual void stop() override
   {
      m_driver->shutdown();
   }

   virtual bool sendMessage(const char *peerId, const char *text, bool isMarkdown, const GeoLocation& location) override
   {
      return m_driver->sendMessageToChat(peerId, text, isMarkdown, location) == 0;
   }

   virtual bool sendQuestion(const char *peerId, const char *text, const StringList& options, uint64_t questionId) override
   {
      return m_driver->sendQuestionToChat(peerId, text, options, questionId);
   }

   virtual bool checkHealth() override
   {
      return m_driver->checkHealth();
   }
};

/**
 * Chat bot entry point
 */
DECLARE_CHATBOT_ENTRY_POINT
{
   if (!InitializeLibCURL())
   {
      nxlog_debug_tag(DEBUG_TAG, 1, _T("cURL initialization failed"));
      return nullptr;
   }
   TelegramDriver *driver = TelegramDriver::createInstance(config, storageManager, true);
   return (driver != nullptr) ? new TelegramChatBot(driver) : nullptr;
}

#ifdef _WIN32

/**
 * DLL Entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
	if (dwReason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(hInstance);
	return TRUE;
}

#endif
