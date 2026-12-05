/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
**/

#include "netsvc.h"

/**
 * Reader for FTP control connection replies (RFC 959, section 4.2)
 */
class FTPReplyReader
{
private:
   SOCKET m_socket;
   int64_t m_deadline;
   char m_buffer[4096];
   size_t m_size;

   bool readLine(char *line, size_t size);

public:
   FTPReplyReader(SOCKET s, uint32_t timeout)
   {
      m_socket = s;
      m_deadline = GetCurrentTimeMs() + timeout;
      m_size = 0;
   }

   int readReply();
};

/**
 * Read one line terminated by LF (CR is stripped). Lines longer than the internal buffer are truncated.
 */
bool FTPReplyReader::readLine(char *line, size_t size)
{
   while(true)
   {
      char *eol = static_cast<char*>(memchr(m_buffer, '\n', m_size));
      if ((eol != nullptr) || (m_size == sizeof(m_buffer)))
      {
         size_t lineLen = (eol != nullptr) ? eol - m_buffer : m_size;
         size_t consumed = (eol != nullptr) ? lineLen + 1 : m_size;
         if ((lineLen > 0) && (m_buffer[lineLen - 1] == '\r'))
            lineLen--;
         size_t copyLen = std::min<size_t>(lineLen, size - 1);
         memcpy(line, m_buffer, copyLen);
         line[copyLen] = 0;
         m_size -= consumed;
         memmove(m_buffer, &m_buffer[consumed], m_size);
         return true;
      }

      int64_t remaining = m_deadline - GetCurrentTimeMs();
      if (remaining <= 0)
         return false;
      ssize_t bytes = RecvEx(m_socket, &m_buffer[m_size], sizeof(m_buffer) - m_size, 0, static_cast<uint32_t>(remaining));
      if (bytes <= 0)
         return false;
      m_size += bytes;
   }
}

/**
 * Read complete (possibly multi-line) reply and return its code, or -1 on error
 */
int FTPReplyReader::readReply()
{
   char line[512];
   if (!readLine(line, sizeof(line)))
      return -1;

   if (!isdigit(static_cast<unsigned char>(line[0])) || !isdigit(static_cast<unsigned char>(line[1])) || !isdigit(static_cast<unsigned char>(line[2])) || ((line[3] != ' ') && (line[3] != '-') && (line[3] != 0)))
      return -1;

   int code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
   if (line[3] != '-')
      return code;

   // Multi-line reply ends with a line that starts with the same code followed by space (or nothing)
   char codeText[4];
   memcpy(codeText, line, 3);
   codeText[3] = 0;
   while(true)
   {
      if (!readLine(line, sizeof(line)))
         return -1;
      if (!strncmp(line, codeText, 3) && ((line[3] == ' ') || (line[3] == 0)))
         return code;
   }
}

/**
 * Send FTP command
 */
static bool SendFTPCommand(SOCKET s, const char *command, const char *argument)
{
   char buffer[1024];
   int len = snprintf(buffer, sizeof(buffer), "%s %s\r\n", command, argument);
   if ((len < 0) || (len >= static_cast<int>(sizeof(buffer))))
      return false;
   return NetWrite(s, buffer, len);
}

/**
 * Check FTP service. Without credentials (username is nullptr) only the server greeting is checked,
 * otherwise login is performed with given username and password.
 */
int CheckFTP(const InetAddress& addr, uint16_t port, const char *username, const char *password, uint32_t timeout)
{
   // Prevent injection of additional commands
   if (((username != nullptr) && (strpbrk(username, "\r\n") != nullptr)) || ((password != nullptr) && (strpbrk(password, "\r\n") != nullptr)))
      return PC_ERR_BAD_PARAMS;

   SOCKET s = NetConnectTCP(nullptr, addr, port, timeout);
   if (s == INVALID_SOCKET)
      return PC_ERR_CONNECT;

   FTPReplyReader reader(s, timeout);

   // Server may send 120 (service ready in nnn minutes) before 220
   int reply;
   do
   {
      reply = reader.readReply();
   } while((reply >= 100) && (reply < 200));

   int status;
   if (reply == 220)
   {
      if (username != nullptr)
      {
         status = PC_ERR_HANDSHAKE;
         if (SendFTPCommand(s, "USER", username))
         {
            reply = reader.readReply();
            if ((reply == 331) && SendFTPCommand(s, "PASS", password))
               reply = reader.readReply();
            if ((reply == 230) || (reply == 202))
               status = PC_ERR_NONE;
         }
         if (status != PC_ERR_NONE)
         {
            TCHAR addrText[64];
            nxlog_debug_tag(DEBUG_TAG, 6, _T("CheckFTP(%s:%d): login failed (reply code %d)"), addr.toString(addrText), port, reply);
         }
      }
      else
      {
         status = PC_ERR_NONE;
      }
      NetWrite(s, "QUIT\r\n", 6);
   }
   else
   {
      TCHAR addrText[64];
      nxlog_debug_tag(DEBUG_TAG, 6, _T("CheckFTP(%s:%d): invalid or missing server greeting (reply code %d)"), addr.toString(addrText), port, reply);
      status = PC_ERR_HANDSHAKE;
   }

   NetClose(s);
   return status;
}
