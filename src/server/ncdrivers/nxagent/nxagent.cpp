/* 
** SMS Driver for sending SMS via NetXMS agent
** Copyright (C) 2007-2026 Raden Solutions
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
** File: nxagent.cpp
**/

#include <ncdrv.h>
#include <nxsrvapi.h>

#define DEBUG_TAG L"ncd.nxagent"

/**
 * NXAgent driver class
 */
class NXAgentDriver : public NCDriver
{
private:
   wchar_t m_hostName[256];
   uint16_t m_port;
   wchar_t m_secret[256];
   uint32_t m_timeout;
   RSA_KEY m_serverKey;

   NXAgentDriver();

public:
   virtual ~NXAgentDriver();

   virtual int send(const NotificationContext& context) override;

   static NXAgentDriver *createInstance(Config *config);
};

/**
 * Driver constructor
 */
NXAgentDriver::NXAgentDriver()
{
   wcscpy(m_hostName, L"localhost");
   m_secret[0] = 0;
   m_port = 4700;
   m_timeout = 30;   // Default timeout is 30 seconds
   m_serverKey = nullptr;
}

/**
 * Driver destructor
 */
NXAgentDriver::~NXAgentDriver()
{
   if (m_serverKey != nullptr)
      RSAFree(m_serverKey);
}

/**
 * Create driver instance. Server RSA key used for setting up encryption with the agent is loaded
 * from key file, or generated when key file cannot be read, and is kept for the driver's lifetime.
 */
NXAgentDriver *NXAgentDriver::createInstance(Config *config)
{
   NXAgentDriver *driver = new NXAgentDriver();

   wchar_t keyFile[MAX_PATH];
   GetNetXMSDirectory(nxDirData, keyFile);
   wcslcat(keyFile, DFILE_KEYS, MAX_PATH);

   NX_CFG_TEMPLATE configTemplate[] =
   {
      { L"Hostname", CT_STRING, 0, 0, sizeof(driver->m_hostName) / sizeof(wchar_t), 0, driver->m_hostName },
      { L"Port", CT_WORD, 0, 0, 0, 0, &driver->m_port },
      { L"Timeout", CT_LONG, 0, 0, 0, 0, &driver->m_timeout },
      { L"Secret", CT_STRING, 0, 0, sizeof(driver->m_secret) / sizeof(wchar_t), 0, driver->m_secret },
      { L"KeyFile", CT_STRING, 0, 0, MAX_PATH, 0, keyFile },
      { L"", CT_END_OF_LIST, 0, 0, 0, 0, nullptr }
   };
   config->parseTemplate(L"NXAgent", configTemplate);
   driver->m_timeout *= 1000;

   driver->m_serverKey = RSALoadKey(keyFile);
   if (driver->m_serverKey != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"Server RSA key loaded from \"%s\"", keyFile);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"Cannot load server RSA key from \"%s\", generating new key", keyFile);
      driver->m_serverKey = RSAGenerateKey(NETXMS_RSA_KEYLEN);
      if (driver->m_serverKey == nullptr)
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Cannot load server RSA key from \"%s\" or generate new key", keyFile);
         delete driver;
         return nullptr;
      }
   }
   return driver;
}

/**
 * Send SMS
 */
int NXAgentDriver::send(const NotificationContext& context)
{
   InetAddress addr = InetAddress::resolveHostName(m_hostName);
   if (!addr.isValid())
   {
      nxlog_debug_tag(DEBUG_TAG, 2, L"Cannot resolve host name \"%s\"", m_hostName);
      return -1;
   }

   auto conn = make_shared<AgentConnection>(addr, m_port, m_secret);
   conn->setCommandTimeout(m_timeout);
   conn->setEncryptionPolicy(ENCRYPTION_REQUIRED);
   uint32_t rcc;
   if (!conn->connect(m_serverKey, &rcc))
   {
      nxlog_debug_tag(DEBUG_TAG, 2, L"Cannot connect to agent at %s:%u (%u: %s)", m_hostName, m_port, rcc, AgentErrorCodeToText(rcc));
      return -1;
   }

   StringList list;
   list.add(context.recipientW);
   list.add(context.bodyW);
   rcc = conn->executeCommand(L"SMS.Send", list);
   nxlog_debug_tag(DEBUG_TAG, 4, L"Agent action execution result: %u (%s)", rcc, AgentErrorCodeToText(rcc));
   switch (rcc)
   {
      case ERR_SUCCESS:
         return 0;
      case ERR_REQUEST_TIMEOUT:
      case ERR_NOT_CONNECTED:
      case ERR_CONNECTION_BROKEN:
         return 30;
      default:
         return -1;
   }
}

/**
 * Configuration template
 */
static const NCConfigurationTemplate s_config(false, true);

/**
 * Driver entry point
 */
DECLARE_NCD_ENTRY_POINT(NXAgent, &s_config)
{
   return NXAgentDriver::createInstance(config);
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
