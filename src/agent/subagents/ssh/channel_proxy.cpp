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
** File: ssh_proxy.cpp
**
**/

#include "ssh_subagent.h"

/**
 * Maximum size of data waiting to be written to single channel. Channel is closed with error if remote side does not
 * accept data and more is received from server.
 */
#define MAX_WRITE_QUEUE_SIZE  (16 * 1024 * 1024)

/**
 * Maximum number of bytes passed to libssh by single write call
 */
#define MAX_WRITE_BLOCK_SIZE  32768

/**
 * Channel proxy list and lock
 */
static ObjectArray<SSHChannelProxy> s_channelProxies(16, 16, Ownership::True);
static Mutex s_channelProxyLock;

/**
 * Initialize SSH channel proxy manager
 */
void InitializeSSHChannelProxyManager()
{
   nxlog_debug_tag(DEBUG_TAG, 2, _T("SSH channel proxy manager initialized"));
}

/**
 * Shutdown SSH channel proxy manager
 */
void ShutdownSSHChannelProxyManager()
{
   // Proxies are deleted outside the lock: destructor joins the I/O thread, which may itself be waiting for the lock
   ObjectArray<SSHChannelProxy> proxies(0, 16, Ownership::True);
   s_channelProxyLock.lock();
   while(s_channelProxies.size() > 0)
   {
      proxies.add(s_channelProxies.get(0));
      s_channelProxies.unlink(0);
   }
   s_channelProxyLock.unlock();
   proxies.clear();
   nxlog_debug_tag(DEBUG_TAG, 2, _T("SSH channel proxy manager shut down"));
}

/**
 * Create new SSH channel proxy
 */
static void CreateSSHChannelProxy(uint32_t channelId, ssh_channel channel, SSHSession *sshSession, AbstractCommSession *session)
{
   SSHChannelProxy *proxy = new SSHChannelProxy(channelId, channel, sshSession, session);
   s_channelProxyLock.lock();
   s_channelProxies.add(proxy);
   proxy->start();   // Under lock, because I/O thread can delete the proxy as soon as it can get the lock
   s_channelProxyLock.unlock();
   nxlog_debug_tag(DEBUG_TAG, 5, _T("SSH channel proxy %u created"), channelId);
}

/**
 * Find SSH channel proxy by owning communication session and channel ID. Channel IDs are allocated by the server
 * per connection, so the same ID can be in use by channels of different sessions at the same time; a session can
 * only reach channels it has opened itself. Caller must hold s_channelProxyLock for the whole time the returned
 * pointer is in use, because proxy can be deleted by its own I/O thread when remote side closes the channel.
 */
static SSHChannelProxy *FindSSHChannelProxy(AbstractCommSession *session, uint32_t channelId)
{
   for(int i = 0; i < s_channelProxies.size(); i++)
   {
      SSHChannelProxy *proxy = s_channelProxies.get(i);
      if ((proxy->getChannelId() == channelId) && (proxy->getCommSession() == session))
         return proxy;
   }
   return nullptr;
}

/**
 * Remove SSH channel proxy from the list without deleting it. Returns false if proxy is not in the list.
 */
static bool UnlinkSSHChannelProxy(SSHChannelProxy *proxy)
{
   s_channelProxyLock.lock();
   bool unlinked = s_channelProxies.unlink(proxy);
   s_channelProxyLock.unlock();
   return unlinked;
}

/**
 * Delete SSH channel proxy (server-initiated close)
 */
static void DeleteSSHChannelProxy(AbstractCommSession *session, uint32_t channelId)
{
   s_channelProxyLock.lock();
   SSHChannelProxy *proxy = FindSSHChannelProxy(session, channelId);
   if (proxy != nullptr)
      s_channelProxies.unlink(proxy);
   s_channelProxyLock.unlock();

   // Deleted outside the lock: destructor joins the I/O thread, which may itself be waiting for the lock
   if (proxy != nullptr)
   {
      delete proxy;
      nxlog_debug_tag(DEBUG_TAG, 5, _T("SSH channel proxy %u deleted"), channelId);
   }
}

/**
 * Delete all SSH channel proxies opened by given communication session (called when session is closed)
 */
void DeleteSSHChannelProxies(AbstractCommSession *session)
{
   // Deleted outside the lock: destructor joins the I/O thread, which may itself be waiting for the lock
   ObjectArray<SSHChannelProxy> proxies(0, 16, Ownership::True);
   s_channelProxyLock.lock();
   for(int i = s_channelProxies.size() - 1; i >= 0; i--)
   {
      SSHChannelProxy *proxy = s_channelProxies.get(i);
      if (proxy->getCommSession() == session)
      {
         proxies.add(proxy);
         s_channelProxies.unlink(i);
      }
   }
   s_channelProxyLock.unlock();

   if (!proxies.isEmpty())
   {
      session->debugPrintf(5, _T("Deleting %d SSH channel proxies because of session termination"), proxies.size());
      proxies.clear();
   }
}

/**
 * SSHChannelProxy constructor
 */
SSHChannelProxy::SSHChannelProxy(uint32_t channelId, ssh_channel channel, SSHSession *sshSession, AbstractCommSession *session) :
         m_commSession(session->self()), m_queueLock(MutexType::FAST), m_writeQueue(0)
{
   m_channelId = channelId;
   m_sshChannel = channel;
   m_sshSession = sshSession;
   m_ioThread = INVALID_THREAD_HANDLE;
   m_running = false;
   m_activeBlock = nullptr;
   m_activeBlockSize = 0;
   m_activeBlockOffset = 0;
   m_writeQueueOverflow = false;
   m_wakeupPending = false;
   m_requestedColumns = 0;
   m_requestedRows = 0;

   // Without control sockets I/O thread still picks up requests on poll timeout
#ifdef _WIN32
   m_controlSockets[0] = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   m_controlSockets[1] = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   if ((m_controlSockets[0] != INVALID_SOCKET) && (m_controlSockets[1] != INVALID_SOCKET))
   {
      struct sockaddr_in addr;
      memset(&addr, 0, sizeof(addr));
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = 0;  // Dynamic port assignment
      if (bind(m_controlSockets[0], reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0)
      {
         int len = sizeof(addr);
         if (getsockname(m_controlSockets[0], reinterpret_cast<struct sockaddr*>(&addr), &len) == 0)
            connect(m_controlSockets[1], reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
      }
   }
#else
   if (pipe(m_controlSockets) != 0)
   {
      m_controlSockets[0] = INVALID_SOCKET;
      m_controlSockets[1] = INVALID_SOCKET;
   }
#endif

   ssh_set_blocking(ssh_channel_get_session(m_sshChannel), 0);
}

/**
 * SSHChannelProxy destructor
 */
SSHChannelProxy::~SSHChannelProxy()
{
   stop();
   ssh_channel_close(m_sshChannel);
   ssh_channel_free(m_sshChannel);
   ReleaseSession(m_sshSession);
   if (m_controlSockets[0] != INVALID_SOCKET)
      closesocket(m_controlSockets[0]);
   if (m_controlSockets[1] != INVALID_SOCKET)
      closesocket(m_controlSockets[1]);
   MemFree(m_activeBlock);
}

/**
 * Wake up I/O thread. Must be called with queue lock held. At most one byte is outstanding at any time, so write to
 * control socket cannot block.
 */
void SSHChannelProxy::wakeup()
{
   if (m_wakeupPending || (m_controlSockets[1] == INVALID_SOCKET))
      return;

   char command = 'W';
#ifdef _WIN32
   m_wakeupPending = (send(m_controlSockets[1], &command, 1, 0) == 1);
#else
   m_wakeupPending = (write(m_controlSockets[1], &command, 1) == 1);
#endif
}

/**
 * Wait until SSH socket is readable or I/O thread is woken up by another thread
 */
void SSHChannelProxy::waitForEvents()
{
   ssh_session session = ssh_channel_get_session(m_sshChannel);

   SocketPoller sp;
   sp.add(ssh_get_fd(session));
   sp.add(m_controlSockets[0]);

   // Only readability is checked, so if libssh has unsent data in its output buffer poll with short interval
   sp.poll((ssh_get_poll_flags(session) & SSH_WRITE_PENDING) ? 10 : 100);

   if ((m_controlSockets[0] != INVALID_SOCKET) && sp.isSet(m_controlSockets[0]))
   {
      LockGuard lockGuard(m_queueLock);
      char command;
#ifdef _WIN32
      recv(m_controlSockets[0], &command, 1, 0);
#else
      if (read(m_controlSockets[0], &command, 1) < 0)
         nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u control pipe read error (%s)"), m_channelId, _tcserror(errno));
#endif
      m_wakeupPending = false;
   }
}

/**
 * Process pending PTY resize request. Returns true if there was one.
 */
bool SSHChannelProxy::processResizeRequest()
{
   m_queueLock.lock();
   int columns = m_requestedColumns;
   int rows = m_requestedRows;
   m_requestedColumns = 0;
   m_requestedRows = 0;
   m_queueLock.unlock();

   if (columns == 0)
      return false;

   if (ssh_channel_change_pty_size(m_sshChannel, columns, rows) != SSH_OK)
      nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u PTY resize to %dx%d failed"), m_channelId, columns, rows);
   return true;
}

/**
 * Write next block of queued data to the channel, as much as remote side can accept without waiting. Remainder is kept
 * for the next call. Returns true if some data was written.
 */
bool SSHChannelProxy::writePendingData()
{
   if (m_activeBlockOffset == m_activeBlockSize)
   {
      MemFree(m_activeBlock);
      m_activeBlockOffset = 0;

      LockGuard lockGuard(m_queueLock);
      m_activeBlockSize = m_writeQueue.size();
      m_activeBlock = m_writeQueue.takeBuffer();
   }

   if (m_activeBlockSize == 0)
      return false;

   int written = ssh_channel_write(m_sshChannel, &m_activeBlock[m_activeBlockOffset],
         static_cast<uint32_t>(std::min(m_activeBlockSize - m_activeBlockOffset, static_cast<size_t>(MAX_WRITE_BLOCK_SIZE))));
   if (written > 0)
   {
      m_activeBlockOffset += written;
      return true;
   }

   if ((written < 0) && (written != SSH_AGAIN))
   {
      // Channel or session is not usable for writing anymore. Remaining output, if any, is still delivered to server,
      // and then read reports end of stream or error.
      nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u write error (%hs), ") UINT64_FMT _T(" bytes discarded"), m_channelId,
            ssh_get_error(ssh_channel_get_session(m_sshChannel)), static_cast<uint64_t>(m_activeBlockSize - m_activeBlockOffset));
      m_activeBlockOffset = m_activeBlockSize;
   }
   return false;
}

/**
 * I/O thread
 */
void SSHChannelProxy::ioThread()
{
   BYTE buffer[65536];

   nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u I/O thread started"), m_channelId);

   bool eof = false;
   bool idle = true;
   while(m_running)
   {
      // Data already buffered by libssh (it can read incoming packets while writing) is picked up by the read below
      // before waiting on the socket
      if (idle)
         waitForEvents();

      m_queueLock.lock();
      bool overflow = m_writeQueueOverflow;
      m_queueLock.unlock();
      if (overflow)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("SSH channel proxy %u closed because remote side does not accept data (write queue limit reached)"), m_channelId);
         break;
      }

      idle = !processResizeRequest();
      if (writePendingData())
         idle = false;

      int nbytes = ssh_channel_read_nonblocking(m_sshChannel, buffer + NXCP_HEADER_SIZE, sizeof(buffer) - NXCP_HEADER_SIZE, 0);
      if (nbytes > 0)
      {
         idle = false;

         // Build and send NXCP message (same pattern as TcpProxy)
         NXCP_MESSAGE *header = reinterpret_cast<NXCP_MESSAGE*>(buffer);
         header->code = htons(CMD_SSH_CHANNEL_DATA);
         header->id = htonl(m_channelId);
         header->flags = htons(MF_BINARY);
         header->numFields = htonl(static_cast<uint32_t>(nbytes));

         uint32_t size = NXCP_HEADER_SIZE + nbytes;
         if ((size % 8) != 0)
            size += 8 - size % 8;
         header->size = htonl(size);

         m_commSession->postRawMessage(header);
      }
      else if ((nbytes < 0) && (nbytes != SSH_AGAIN))
      {
         // SSH_EOF when remote side closed the channel (e.g. shell exit)
         eof = ssh_channel_is_eof(m_sshChannel);
         if (eof)
            nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u reached end of stream"), m_channelId);
         else
            nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u read error (%hs)"), m_channelId, ssh_get_error(ssh_channel_get_session(m_sshChannel)));
         break;
      }
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("SSH channel proxy %u I/O thread stopped"), m_channelId);

   if (!m_running)
   {
      // Stopped by server-initiated close, communication session termination, or subagent shutdown; owner deletes this
      // object. Data received from server before that is sent if remote side can accept it without waiting.
      while(writePendingData())
         ;
      return;
   }

   // Remote side closed the channel or channel failed: notify server and dispose of this proxy right away, so that libssh
   // channel and the session it belongs to are released without waiting for the server. Deletion happens on the I/O
   // thread itself, so the thread handle is detached. If server-initiated close is running concurrently, proxy
   // is already unlinked by that thread, which will delete it after this thread exits.
   NXCPMessage msg(CMD_CLOSE_SSH_CHANNEL, 0, m_commSession->getProtocolVersion());
   msg.setField(VID_CHANNEL_ID, m_channelId);
   msg.setField(VID_ERROR_INDICATOR, !eof);
   m_commSession->postMessage(&msg);

   if (UnlinkSSHChannelProxy(this))
   {
      m_running = false;
      ThreadDetach(m_ioThread);
      m_ioThread = INVALID_THREAD_HANDLE;
      nxlog_debug_tag(DEBUG_TAG, 5, _T("SSH channel proxy %u deleted (%s)"), m_channelId, eof ? _T("channel closed by remote side") : _T("channel failure"));
      delete this;
   }
}

/**
 * Start the I/O thread
 */
void SSHChannelProxy::start()
{
   m_running = true;
   m_ioThread = ThreadCreateEx(this, &SSHChannelProxy::ioThread);
}

/**
 * Stop the I/O thread
 */
void SSHChannelProxy::stop()
{
   m_running = false;
   if (m_ioThread != INVALID_THREAD_HANDLE)
   {
      m_queueLock.lock();
      wakeup();
      m_queueLock.unlock();
      ThreadJoin(m_ioThread);
      m_ioThread = INVALID_THREAD_HANDLE;
   }
}

/**
 * Queue data for writing to the SSH channel
 */
void SSHChannelProxy::queueWrite(const BYTE *data, size_t size)
{
   LockGuard lockGuard(m_queueLock);
   if (m_writeQueueOverflow)
      return;

   if (m_writeQueue.size() + size <= MAX_WRITE_QUEUE_SIZE)
      m_writeQueue.write(data, size);
   else
      m_writeQueueOverflow = true;  // Part of the data cannot be dropped silently, so I/O thread will close the channel
   wakeup();
}

/**
 * Queue change of PTY size of the SSH channel. Only last requested size matters.
 */
void SSHChannelProxy::queueResize(int columns, int rows)
{
   LockGuard lockGuard(m_queueLock);
   m_requestedColumns = columns;
   m_requestedRows = rows;
   wakeup();
}

/**
 * Handle SSH channel command from server
 * Called for CMD_SETUP_SSH_CHANNEL, CMD_SSH_CHANNEL_DATA, CMD_RESIZE_SSH_CHANNEL, CMD_CLOSE_SSH_CHANNEL
 * For binary messages (CMD_SSH_CHANNEL_DATA), response will be nullptr
 */
bool HandleSSHChannelCommand(uint32_t command, NXCPMessage *request, NXCPMessage *response, AbstractCommSession *session)
{
   switch(command)
   {
      case CMD_SETUP_SSH_CHANNEL:
         {
            if (response == nullptr)
               return false;

            InetAddress addr = request->getFieldAsInetAddress(VID_IP_ADDRESS);
            uint16_t port = request->getFieldAsUInt16(VID_PORT);
            if (port == 0)
               port = SSH_PORT;
            uint32_t channelId = request->getFieldAsUInt32(VID_CHANNEL_ID);

            TCHAR user[256], password[256];
            request->getFieldAsString(VID_USER_NAME, user, 256);
            request->getFieldAsString(VID_PASSWORD, password, 256);

            uint32_t keyId = request->getFieldAsUInt32(VID_SSH_KEY_ID);
            shared_ptr<KeyPair> keys;
            if (keyId != 0)
            {
               keys = GetSshKey(session, keyId);
            }

            char terminalType[32] = "";
            request->getFieldAsUtf8String(VID_TERMINAL_TYPE, terminalType, 32);
            if (terminalType[0] == 0)
               strcpy(terminalType, "vt100");

            // PTY size; 200x24 if not provided by server (wide enough for parsing long output lines)
            int columns = request->getFieldAsInt32(VID_WIDTH);
            int rows = request->getFieldAsInt32(VID_HEIGHT);
            if ((columns < 1) || (columns > 1024))
               columns = 200;
            if ((rows < 1) || (rows > 1024))
               rows = 24;

            // Get or create SSH session - always create new session for interactive channels
            // because some devices (like Cisco) don't support multiple channels per session
            SSHSession *sshSession = AcquireSession(addr, port, user, password, keys, true);
            if (sshSession == nullptr)
            {
               TCHAR ipAddrText[64];
               nxlog_debug_tag(DEBUG_TAG, 5, _T("CMD_SETUP_SSH_CHANNEL: cannot create SSH session to %s:%u"),
                               addr.toString(ipAddrText), port);
               response->setField(VID_RCC, ERR_REMOTE_CONNECT_FAILED);
               return true;
            }

            // Open interactive channel
            ssh_channel channel = sshSession->openInteractiveChannel(terminalType, columns, rows);
            if (channel == nullptr)
            {
               TCHAR ipAddrText[64];
               nxlog_debug_tag(DEBUG_TAG, 5, _T("CMD_SETUP_SSH_CHANNEL: cannot open interactive channel on %s:%u"),
                               addr.toString(ipAddrText), port);
               ReleaseSession(sshSession);
               response->setField(VID_RCC, ERR_SSH_CHANNEL_OPEN_FAILED);
               return true;
            }

            CreateSSHChannelProxy(channelId, channel, sshSession, session);
            response->setField(VID_RCC, ERR_SUCCESS);
            response->setField(VID_CHANNEL_ID, channelId);

            TCHAR ipAddrText[64];
            nxlog_debug_tag(DEBUG_TAG, 5, _T("CMD_SETUP_SSH_CHANNEL: channel %u opened to %s:%u"), channelId, addr.toString(ipAddrText), port);

            // Note: We don't release the SSH session - it stays acquired while the channel is open
            // The session will be released when the channel is closed
            return true;
         }

      case CMD_SSH_CHANNEL_DATA:
         {
            // Binary message - response is nullptr
            uint32_t channelId = request->getId();
            s_channelProxyLock.lock();
            SSHChannelProxy *proxy = FindSSHChannelProxy(session, channelId);
            if (proxy != nullptr)
            {
               proxy->queueWrite(request->getBinaryData(), request->getBinaryDataSize());
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("CMD_SSH_CHANNEL_DATA: channel %u not found"), channelId);
            }
            s_channelProxyLock.unlock();
            return true;
         }

      case CMD_RESIZE_SSH_CHANNEL:
         {
            if (response == nullptr)
               return false;

            uint32_t channelId = request->getFieldAsUInt32(VID_CHANNEL_ID);
            int columns = request->getFieldAsInt32(VID_WIDTH);
            int rows = request->getFieldAsInt32(VID_HEIGHT);
            if ((columns < 1) || (columns > 1024) || (rows < 1) || (rows > 1024))
            {
               response->setField(VID_RCC, ERR_BAD_ARGUMENTS);
               return true;
            }

            s_channelProxyLock.lock();
            SSHChannelProxy *proxy = FindSSHChannelProxy(session, channelId);
            if (proxy != nullptr)
            {
               proxy->queueResize(columns, rows);
               response->setField(VID_RCC, ERR_SUCCESS);
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("CMD_RESIZE_SSH_CHANNEL: channel %u not found"), channelId);
               response->setField(VID_RCC, ERR_INVALID_OBJECT);
            }
            s_channelProxyLock.unlock();
            return true;
         }

      case CMD_CLOSE_SSH_CHANNEL:
         {
            if (response == nullptr)
               return false;

            uint32_t channelId = request->getFieldAsUInt32(VID_CHANNEL_ID);
            DeleteSSHChannelProxy(session, channelId);
            response->setField(VID_RCC, ERR_SUCCESS);
            return true;
         }

      default:
         return false;
   }
}
