/*
** NetXMS SSH subagent
** Copyright (C) 2004-2026 Raden Solutions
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
** File: ssh.h
**
**/

#ifndef _ssh_subagent_h_
#define _ssh_subagent_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <libssh/libssh.h>

#define DEBUG_TAG _T("ssh")

/**
 * Key pair for SSH authentication
 */
struct KeyPair
{
   char *publicKey;
   char *pubKeySource;
   enum ssh_keytypes_e type;
   char *privateKey;

   KeyPair(char *privateKey, char *publicKey);
   KeyPair(const KeyPair& src) = delete;
   ~KeyPair();
};

/**
 * SSH session
 */
class SSHSession
{
private:
   int32_t m_id;
   StringBuffer m_name;
   InetAddress m_addr;
   uint16_t m_port;
   StringBuffer m_login;
   ssh_session m_session;
   time_t m_lastAccess;
   bool m_busy;
   bool m_nonReusable;

   bool execute(const char *command, StringList *output, ActionExecutionContext *context, ByteStream *rawOutput);

public:
   SSHSession(const InetAddress& addr, uint16_t port, int32_t id = 0);
   ~SSHSession();

   bool connect(const TCHAR *user, const TCHAR *password, const shared_ptr<KeyPair>& keys);
   void disconnect();
   bool isConnected() const { return (m_session != nullptr) && ssh_is_connected(m_session); }

   const TCHAR *getName() const { return m_name.cstr(); }
   time_t getLastAccessTime() const { return m_lastAccess; }
   bool isBusy() const { return m_busy; }
   bool isNonReusable() const { return m_nonReusable; }
   void setNonReusable() { m_nonReusable = true; }

   bool match(const InetAddress& addr, uint16_t port, const TCHAR *login) const;

   bool acquire();
   void release();

   /**
    * Execute command and capture output
    */
   StringList *execute(const char *command)
   {
      auto output = new StringList();
      if (!execute(command, output, nullptr, nullptr))
      {
         delete_and_null(output);
      }
      return output;
   }

   /**
    * Execute command and feed output to provided action context
    */
   bool execute(const char *command, const shared_ptr<ActionExecutionContext>& context)
   {
      return execute(command, nullptr, context.get(), nullptr);
   }

   /**
    * Execute command and write raw output to provided byte stream
    */
   bool execute(const char *command, ByteStream *rawOutput)
   {
      return execute(command, nullptr, nullptr, rawOutput);
   }

#ifdef UNICODE
   /**
    * Execute command and capture output
    */
   StringList *execute(const wchar_t *command)
   {
      char *utf8Command = UTF8StringFromWideString(command);
      StringList *output = execute(utf8Command);
      MemFree(utf8Command);
      return output;
   }

   /**
    * Execute command and feed output to provided action context
    */
   bool execute(const wchar_t *command, const shared_ptr<ActionExecutionContext>& context)
   {
      char *utf8Command = UTF8StringFromWideString(command);
      bool result = execute(utf8Command, context);
      MemFree(utf8Command);
      return result;
   }
#endif

   /**
    * Open interactive channel with PTY and shell for network device CLI access
    * @param terminalType Terminal type for PTY (e.g., "xterm", "vt100", "dumb"), defaults to "xterm"
    * @param columns PTY width in columns
    * @param rows PTY height in rows
    * @return SSH channel handle on success, nullptr on failure
    */
   ssh_channel openInteractiveChannel(const char *terminalType = "xterm", int columns = 200, int rows = 24);

   /**
    * Test if command execution channel is available
    * @return true if command execution works, false otherwise
    */
   bool testCommandChannel(const char *command = nullptr);
};

/**
 * SSH channel proxy - forwards raw data between server and SSH PTY channel.
 * libssh session is not thread-safe, so after start() all channel I/O is done by the I/O thread, with libssh session in
 * non-blocking mode. Other threads only queue data and resize requests for it, and never wait for the network.
 */
class SSHChannelProxy
{
private:
   uint32_t m_channelId;
   ssh_channel m_sshChannel;
   SSHSession *m_sshSession;
   shared_ptr<AbstractCommSession> m_commSession;
   THREAD m_ioThread;
   bool m_running;
   SOCKET m_controlSockets[2];   // used to wake up I/O thread waiting on SSH socket
   BYTE *m_activeBlock;          // data being written to the channel, accessed only by I/O thread
   size_t m_activeBlockSize;
   size_t m_activeBlockOffset;
   Mutex m_queueLock;            // protects all members below
   ByteStream m_writeQueue;
   bool m_writeQueueOverflow;
   bool m_wakeupPending;
   int m_requestedColumns;       // requested PTY size, 0 if there is no pending resize request
   int m_requestedRows;

   void ioThread();
   void wakeup();
   void waitForEvents();
   bool processResizeRequest();
   bool writePendingData();

public:
   SSHChannelProxy(uint32_t channelId, ssh_channel channel, SSHSession *sshSession, AbstractCommSession *session);
   ~SSHChannelProxy();

   void start();
   void stop();

   uint32_t getChannelId() const { return m_channelId; }
   AbstractCommSession *getCommSession() const { return m_commSession.get(); }

   void queueWrite(const BYTE *data, size_t size);
   void queueResize(int columns, int rows);
};

/* Channel proxy management */
void InitializeSSHChannelProxyManager();
void ShutdownSSHChannelProxyManager();
void DeleteSSHChannelProxies(AbstractCommSession *session);
bool HandleSSHChannelCommand(uint32_t command, NXCPMessage *request, NXCPMessage *response, AbstractCommSession *session);

/* Key functions */
shared_ptr<KeyPair> GetSshKey(AbstractCommSession *session, uint32_t id);

/* Session pool */
void InitializeSessionPool();
void ShutdownSessionPool();
SSHSession *AcquireSession(const InetAddress& addr, uint16_t port, const TCHAR *user, const TCHAR *password, const shared_ptr<KeyPair>& keys, bool nonReusable = false);
void ReleaseSession(SSHSession *session, bool invalidate = false);

/* handlers */
LONG H_SSHCommand(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_SSHCommandList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session);
uint32_t H_SSHCommandAction(const shared_ptr<ActionExecutionContext>& context);
LONG H_SSHConnection(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_SSHCheckCommandMode(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_SSHCheckShellChannel(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);

/* message processing */
void ExecuteSSHCommand(const NXCPMessage& request, NXCPMessage *response, AbstractCommSession *session);

/* globals */
extern uint32_t g_sshConnectTimeout;
extern uint32_t g_sshSessionIdleTimeout;
extern char g_sshConfigFile[];
extern bool g_sshChannelReadBugWorkaround;

#endif
