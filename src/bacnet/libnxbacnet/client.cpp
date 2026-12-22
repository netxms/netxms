/*
** NetXMS - Network Management System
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
** File: client.cpp
**
**/

#include "libnxbacnet.h"

/**
 * Time limit for reception of complete segmented response, as multiple of request timeout
 */
#define SEGMENTED_RESPONSE_TIMEOUT_FACTOR 10

/**
 * Maximum number of devices reported by one Who-Is or range scan
 */
#define MAX_COLLECTED_DEVICES 65536

/**
 * Pending confirmed request
 */
struct BACnetTransaction
{
   BACnetAddress peer;
   uint8_t invokeId;
   uint8_t service;
   Condition completed;
   bool done;
   uint8_t pduType;
   uint8_t reason;
   ByteStream data;
   bool segmented;         // Reception of segmented response has started
   uint8_t nextSequence;
   uint8_t windowSize;
   uint8_t windowStart;
   int64_t receptionStart; // Time when first segment was received
   int64_t lastActivity;   // Time when last expected segment was received

   BACnetTransaction(const BACnetAddress& _peer, uint8_t _service) : peer(_peer), completed(false), data(256)
   {
      invokeId = 0;
      service = _service;
      done = false;
      pduType = 0;
      reason = 0;
      segmented = false;
      nextSequence = 0;
      windowSize = 1;
      windowStart = 0;
      receptionStart = 0;
      lastActivity = 0;
   }
};

/**
 * Collector of I-Am messages
 */
struct BACnetIAmCollector
{
   uint32_t lowLimit;
   uint32_t highLimit;
   StructArray<BACnetDeviceBinding> *results;
   Condition *found;
   const BACnetAddress *source;  // If set, only messages from this address or from devices behind it are accepted

   BACnetIAmCollector(uint32_t _lowLimit, uint32_t _highLimit, Condition *_found, const BACnetAddress *_source)
   {
      lowLimit = _lowLimit;
      highLimit = _highLimit;
      results = new StructArray<BACnetDeviceBinding>(0, 16);
      found = _found;
      source = _source;
   }

   /**
    * Check if I-Am message should be added to results. Device at loopback address can respond from any local address, so
    * only port is checked in that case. Devices with same instance at different addresses are reported separately.
    */
   bool accept(const BACnetDeviceBinding& binding) const
   {
      if ((binding.instance < lowLimit) || (binding.instance > highLimit) || (results->size() >= MAX_COLLECTED_DEVICES))
         return false;
      if ((source != nullptr) && ((source->port != binding.address.port) || (!source->ip.isLoopback() && !source->ip.equals(binding.address.ip))))
         return false;
      for(int i = 0; i < results->size(); i++)
      {
         const BACnetDeviceBinding *curr = results->get(i);
         if ((curr->instance == binding.instance) && curr->address.equals(binding.address))
            return false;
      }
      return true;
   }
};

/**
 * Encode NPDU header for given destination
 */
static void EncodeNPDUHeader(ByteStream *out, const BACnetAddress& destination, bool expectingReply)
{
   out->write(static_cast<BYTE>(NPDU_PROTOCOL_VERSION));
   BYTE control = expectingReply ? NPDU_EXPECTING_REPLY : 0;
   if (destination.network != 0)
      control |= NPDU_DNET_PRESENT;
   out->write(control);
   if (destination.network != 0)
   {
      out->writeB(destination.network);
      out->write(destination.macLength);
      out->write(destination.mac, destination.macLength);
      out->write(static_cast<BYTE>(255));  // hop count
   }
}

/**
 * Client constructor
 */
BACnetClient::BACnetClient() : m_mutex(MutexType::FAST), m_transactions(16, 16, Ownership::False), m_collectors(0, 8, Ownership::False)
{
   m_socket = INVALID_SOCKET;
   m_localPort = 0;
   m_receiverThread = INVALID_THREAD_HANDLE;
   m_stop = false;
   m_nextInvokeId = static_cast<uint8_t>(GetCurrentTimeMs());
   m_timeout = 3000;
   m_retries = 3;
}

/**
 * Client destructor
 */
BACnetClient::~BACnetClient()
{
   stop();
}

/**
 * Open socket and start receiver thread. Local port 0 selects ephemeral port.
 */
bool BACnetClient::start(const InetAddress& localAddress, uint16_t localPort)
{
   if (m_socket != INVALID_SOCKET)
      return true;

   m_socket = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   if (m_socket == INVALID_SOCKET)
   {
      TCHAR buffer[256];
      nxlog_debug_tag(DEBUG_TAG_BACNET, 3, _T("BACnetClient::start: cannot create socket (%s)"), GetLastSocketErrorText(buffer, 256));
      return false;
   }

   SetSocketBroadcast(m_socket);

   SockAddrBuffer sa;
   memset(&sa, 0, sizeof(sa));
   sa.sa4.sin_family = AF_INET;
   sa.sa4.sin_addr.s_addr = (localAddress.getFamily() == AF_INET) ? htonl(localAddress.getAddressV4()) : htonl(INADDR_ANY);
   sa.sa4.sin_port = htons(localPort);
   if (bind(m_socket, &sa.sa, sizeof(struct sockaddr_in)) != 0)
   {
      TCHAR buffer[256];
      nxlog_debug_tag(DEBUG_TAG_BACNET, 3, _T("BACnetClient::start: cannot bind socket to port %u (%s)"), localPort, GetLastSocketErrorText(buffer, 256));
      closesocket(m_socket);
      m_socket = INVALID_SOCKET;
      return false;
   }

   socklen_t len = sizeof(sa);
   if (getsockname(m_socket, &sa.sa, &len) == 0)
      m_localPort = ntohs(sa.sa4.sin_port);
   else
      m_localPort = localPort;

   m_stop = false;
   m_receiverThread = ThreadCreateEx(this, &BACnetClient::receiverThread);
   nxlog_debug_tag(DEBUG_TAG_BACNET, 4, _T("BACnetClient::start: client started on UDP port %u"), m_localPort);
   return true;
}

/**
 * Stop receiver thread and close socket
 */
void BACnetClient::stop()
{
   if (m_socket == INVALID_SOCKET)
      return;
   m_stop = true;
   ThreadJoin(m_receiverThread);
   m_receiverThread = INVALID_THREAD_HANDLE;
   closesocket(m_socket);
   m_socket = INVALID_SOCKET;
}

/**
 * Receiver thread
 */
void BACnetClient::receiverThread()
{
   BYTE buffer[2048];
   SocketPoller sp;
   while(!m_stop)
   {
      sp.reset();
      sp.add(m_socket);
      if (sp.poll(500) <= 0)
         continue;

      SockAddrBuffer sa;
      socklen_t len = sizeof(sa);
      int bytes = recvfrom(m_socket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, &sa.sa, &len);
      if ((bytes <= 0) || (sa.sa.sa_family != AF_INET))
         continue;

      processPDU(buffer, bytes, InetAddress::createFromSockaddr(&sa.sa), ntohs(sa.sa4.sin_port));
   }
}

/**
 * Process received BVLC message
 */
void BACnetClient::processPDU(const BYTE *pdu, size_t size, const InetAddress& sourceIp, uint16_t sourcePort)
{
   TCHAR ipText[64];
   if ((size < BVLC_HEADER_SIZE) || (pdu[0] != BVLC_TYPE_BACNET_IP) || ((static_cast<size_t>(pdu[2]) << 8 | pdu[3]) != size))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Malformed BVLC message (%u bytes) from %s"), static_cast<unsigned int>(size), sourceIp.toString(ipText));
      return;
   }

   BACnetAddress source(sourceIp, sourcePort);
   bool forwarded = false;
   BACnetReader reader(pdu, size);
   reader.skip(BVLC_HEADER_SIZE);
   switch(pdu[1])
   {
      case BVLC_ORIGINAL_UNICAST_NPDU:
      case BVLC_ORIGINAL_BROADCAST_NPDU:
         break;
      case BVLC_FORWARDED_NPDU:
      {
         // Original source B/IP address follows header
         uint64_t ip, port;
         if (!reader.readUnsigned(4, &ip) || !reader.readUnsigned(2, &port))
            return;
         source.ip = InetAddress(static_cast<uint32_t>(ip));
         source.port = static_cast<uint16_t>(port);
         forwarded = true;
         break;
      }
      case BVLC_RESULT:
         if (size >= 6)
            nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("BVLC-Result %u from %s"), (static_cast<uint32_t>(pdu[4]) << 8) | pdu[5], sourceIp.toString(ipText));
         return;
      default:
         nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("Ignored BVLC function 0x%02X from %s"), pdu[1], sourceIp.toString(ipText));
         return;
   }

   // NPDU
   uint8_t version, control;
   if (!reader.readByte(&version) || (version != NPDU_PROTOCOL_VERSION) || !reader.readByte(&control))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Malformed NPDU from %s"), sourceIp.toString(ipText));
      return;
   }
   if (control & NPDU_DNET_PRESENT)
   {
      uint8_t dlen;
      if (!reader.skip(2) || !reader.readByte(&dlen) || !reader.skip(dlen))
         return;
   }
   if (control & NPDU_SNET_PRESENT)
   {
      uint64_t snet;
      uint8_t slen;
      if (!reader.readUnsigned(2, &snet) || !reader.readByte(&slen) || (slen == 0) || (slen > reader.remaining()))
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Malformed NPDU source address from %s"), sourceIp.toString(ipText));
         return;
      }
      source.setRemote(static_cast<uint16_t>(snet), reader.current(), slen);
      reader.skip(slen);
   }
   if (control & NPDU_DNET_PRESENT)
   {
      if (!reader.skip(1))  // hop count
         return;
   }
   if (control & NPDU_NETWORK_LAYER_MESSAGE)
   {
      uint8_t messageType = 0;
      reader.readByte(&messageType);
      nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("Ignored network layer message 0x%02X from %s"), messageType, source.toString().cstr());
      return;
   }

   if (reader.eof())
      return;

   const BYTE *apdu = reader.current();
   size_t apduSize = reader.remaining();
   switch(apdu[0] & 0xF0)
   {
      case PDU_TYPE_UNCONFIRMED_REQUEST:
         processUnconfirmedRequest(apdu, apduSize, source);
         break;
      case PDU_TYPE_SIMPLE_ACK:
      case PDU_TYPE_COMPLEX_ACK:
      case PDU_TYPE_ERROR:
      case PDU_TYPE_REJECT:
      case PDU_TYPE_ABORT:
         // Only broadcasts are forwarded, and source address in forwarded message is not verified
         if (!forwarded)
            processConfirmedResponse(apdu, apduSize, source);
         else
            nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Ignored forwarded response to confirmed request from %s"), sourceIp.toString(ipText));
         break;
      default:
         nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("Ignored APDU type 0x%02X from %s"), apdu[0] >> 4, source.toString().cstr());
         break;
   }
}

/**
 * Process unconfirmed request. Only I-Am is processed; this client does not act as a device. I-Am that no one waits
 * for is ignored.
 */
void BACnetClient::processUnconfirmedRequest(const BYTE *apdu, size_t size, const BACnetAddress& source)
{
   if ((size < 2) || (apdu[1] != SERVICE_UNCONFIRMED_I_AM))
      return;

   BACnetReader reader(apdu + 2, size - 2);
   BACnetObjectId oid;
   uint64_t maxApdu, vendorId;
   uint32_t segmentation;
   if (!reader.readApplicationObjectId(&oid) || (oid.type != BACNET_OBJECT_DEVICE) ||
       !reader.readApplicationUnsigned(&maxApdu) || !reader.readApplicationEnumerated(&segmentation) ||
       !reader.readApplicationUnsigned(&vendorId))
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Malformed I-Am from %s"), source.toString().cstr());
      return;
   }

   BACnetDeviceBinding binding;
   binding.instance = oid.instance;
   binding.address = source;
   binding.maxApdu = static_cast<uint32_t>(maxApdu);
   binding.segmentation = static_cast<uint8_t>(segmentation);
   binding.vendorId = static_cast<uint16_t>(vendorId);
   nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("I-Am from device %u at %s"), binding.instance, source.toString().cstr());

   LockGuard lockGuard(m_mutex);
   for(int i = 0; i < m_collectors.size(); i++)
   {
      BACnetIAmCollector *collector = m_collectors.get(i);
      if (collector->accept(binding))
      {
         collector->results->add(&binding);
         if (collector->found != nullptr)
            collector->found->set();
      }
   }
}

/**
 * Process response to confirmed request
 */
void BACnetClient::processConfirmedResponse(const BYTE *apdu, size_t size, const BACnetAddress& source)
{
   if (size < 3)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Truncated APDU from %s"), source.toString().cstr());
      return;
   }

   uint8_t type = apdu[0] & 0xF0;
   uint8_t invokeId = apdu[1];

   LockGuard lockGuard(m_mutex);

   BACnetTransaction *t = nullptr;
   for(int i = 0; i < m_transactions.size(); i++)
   {
      BACnetTransaction *curr = m_transactions.get(i);
      if ((curr->invokeId == invokeId) && !curr->done && curr->peer.ip.equals(source.ip) &&
          source.sameRemoteAddress(curr->peer.network, curr->peer.mac, curr->peer.macLength))
      {
         t = curr;
         break;
      }
   }
   if (t == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("Response with invoke ID %u from %s does not match any pending request"), invokeId, source.toString().cstr());
      return;
   }

   switch(type)
   {
      case PDU_TYPE_SIMPLE_ACK:
         t->pduType = type;
         t->done = true;
         break;
      case PDU_TYPE_COMPLEX_ACK:
         if (apdu[0] & APDU_SEGMENTED_MESSAGE)
         {
            processSegment(t, apdu, size, source);
         }
         else if (apdu[2] == t->service)
         {
            t->pduType = type;
            t->data.clear();
            t->data.write(apdu + 3, size - 3);
            t->done = true;
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Complex-ACK from %s has service choice %u, expected %u"), source.toString().cstr(), apdu[2], t->service);
         }
         break;
      case PDU_TYPE_ERROR:
         t->pduType = type;
         t->data.clear();
         t->data.write(apdu + 3, size - 3);
         t->done = true;
         break;
      case PDU_TYPE_REJECT:
      case PDU_TYPE_ABORT:
         t->pduType = type;
         t->reason = apdu[2];
         t->done = true;
         break;
   }

   if (t->done)
      t->completed.set();
}

/**
 * Process segment of segmented Complex-ACK. Called with mutex locked.
 */
void BACnetClient::processSegment(BACnetTransaction *t, const BYTE *apdu, size_t size, const BACnetAddress& source)
{
   if (size < 5)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Truncated segment from %s"), source.toString().cstr());
      return;
   }

   uint8_t sequence = apdu[2];
   uint8_t proposedWindow = apdu[3];
   bool moreFollows = (apdu[0] & APDU_MORE_FOLLOWS) != 0;
   if (apdu[4] != t->service)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Segment from %s has service choice %u, expected %u"), source.toString().cstr(), apdu[4], t->service);
      return;
   }

   int64_t now = GetMonotonicClockTime();
   if (!t->segmented)
   {
      if (sequence != 0)
         return;  // Wait for first segment
      t->segmented = true;
      t->receptionStart = now;
      t->lastActivity = now;
      t->nextSequence = 0;
      t->windowStart = 0;
      t->windowSize = std::max(static_cast<uint8_t>(1), std::min(proposedWindow, static_cast<uint8_t>(127)));
      t->data.clear();
   }

   if (sequence == t->nextSequence)
   {
      t->lastActivity = now;
      if (t->data.size() + size - 5 > MAX_REASSEMBLED_SIZE)
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 5, _T("Segmented response from %s exceeds size limit"), source.toString().cstr());
         sendAbort(source, t->invokeId, BACNET_ABORT_BUFFER_OVERFLOW);
         t->pduType = PDU_TYPE_ABORT;
         t->reason = BACNET_ABORT_BUFFER_OVERFLOW;
         t->done = true;
         return;
      }

      t->data.write(apdu + 5, size - 5);
      t->nextSequence++;
      if (!moreFollows)
      {
         sendSegmentAck(source, t->invokeId, sequence, t->windowSize, false);
         t->pduType = PDU_TYPE_COMPLEX_ACK;
         t->done = true;
      }
      else if (static_cast<uint8_t>(sequence - t->windowStart + 1) == t->windowSize)
      {
         sendSegmentAck(source, t->invokeId, sequence, t->windowSize, false);
         t->windowStart = t->nextSequence;
      }
   }
   else
   {
      // Duplicate or out of order segment - request retransmission after last correctly received one
      nxlog_debug_tag(DEBUG_TAG_BACNET, 7, _T("Segment %u from %s out of order (expected %u)"), sequence, source.toString().cstr(), t->nextSequence);
      sendSegmentAck(source, t->invokeId, static_cast<uint8_t>(t->nextSequence - 1), t->windowSize, true);
      t->windowStart = t->nextSequence;
   }
}

/**
 * Send NPDU (with APDU) wrapped into BVLC header
 */
bool BACnetClient::sendPDU(const BACnetAddress& destination, const ByteStream& npdu)
{
   if (destination.ip.getFamily() != AF_INET)
      return false;

   ByteStream msg(npdu.size() + BVLC_HEADER_SIZE);
   msg.write(static_cast<BYTE>(BVLC_TYPE_BACNET_IP));
   msg.write(static_cast<BYTE>(destination.ipBroadcast ? BVLC_ORIGINAL_BROADCAST_NPDU : BVLC_ORIGINAL_UNICAST_NPDU));
   msg.writeB(static_cast<uint16_t>(npdu.size() + BVLC_HEADER_SIZE));
   msg.write(npdu.buffer(), npdu.size());

   SockAddrBuffer sa;
   destination.ip.fillSockAddr(&sa, destination.port);
   if (sendto(m_socket, reinterpret_cast<const char*>(msg.buffer()), static_cast<int>(msg.size()), 0, &sa.sa, SA_LEN(&sa.sa)) != static_cast<int>(msg.size()))
   {
      TCHAR buffer[256];
      nxlog_debug_tag(DEBUG_TAG_BACNET, 5, _T("Cannot send message to %s (%s)"), destination.toString().cstr(), GetLastSocketErrorText(buffer, 256));
      return false;
   }
   return true;
}

/**
 * Send Segment-ACK
 */
void BACnetClient::sendSegmentAck(const BACnetAddress& destination, uint8_t invokeId, uint8_t sequenceNumber, uint8_t windowSize, bool negative)
{
   ByteStream npdu(32);
   EncodeNPDUHeader(&npdu, destination, false);
   npdu.write(static_cast<BYTE>(PDU_TYPE_SEGMENT_ACK | (negative ? APDU_NEGATIVE_ACK : 0)));
   npdu.write(invokeId);
   npdu.write(sequenceNumber);
   npdu.write(windowSize);
   sendPDU(destination, npdu);
}

/**
 * Send Abort (as client)
 */
void BACnetClient::sendAbort(const BACnetAddress& destination, uint8_t invokeId, uint8_t reason)
{
   ByteStream npdu(32);
   EncodeNPDUHeader(&npdu, destination, false);
   npdu.write(static_cast<BYTE>(PDU_TYPE_ABORT));
   npdu.write(invokeId);
   npdu.write(reason);
   sendPDU(destination, npdu);
}

/**
 * Execute confirmed request and wait for response. Request is retransmitted given number of times if there is no
 * response within timeout. Reception of segmented response is aborted if next segment does not arrive within timeout or
 * complete response does not arrive within SEGMENTED_RESPONSE_TIMEOUT_FACTOR timeouts. On success response contains
 * service data of Complex-ACK (empty for Simple-ACK).
 */
BACnetResult BACnetClient::executeConfirmedRequest(const BACnetAddress& destination, uint8_t service, const ByteStream& request, ByteStream *response, uint32_t timeout, int retries)
{
   if (m_socket == INVALID_SOCKET)
      return BACnetResult(BACnetStatus::COMM_FAILURE);
   if ((destination.ip.getFamily() != AF_INET) || destination.ipBroadcast)
      return BACnetResult(BACnetStatus::INVALID_ARGUMENT);

   auto t = new BACnetTransaction(destination, service);

   // Allocate invoke ID unique among pending requests to same IP address
   m_mutex.lock();
   bool allocated = false;
   for(int attempt = 0; (attempt < 256) && !allocated; attempt++)
   {
      uint8_t id = m_nextInvokeId++;
      allocated = true;
      for(int i = 0; i < m_transactions.size(); i++)
      {
         BACnetTransaction *curr = m_transactions.get(i);
         if ((curr->invokeId == id) && curr->peer.ip.equals(destination.ip))
         {
            allocated = false;
            break;
         }
      }
      if (allocated)
         t->invokeId = id;
   }
   if (allocated)
      m_transactions.add(t);
   m_mutex.unlock();

   if (!allocated)
   {
      nxlog_debug_tag(DEBUG_TAG_BACNET, 5, _T("No free invoke ID for request to %s"), destination.toString().cstr());
      delete t;
      return BACnetResult(BACnetStatus::COMM_FAILURE);
   }

   ByteStream npdu(request.size() + 32);
   EncodeNPDUHeader(&npdu, destination, true);
   npdu.write(static_cast<BYTE>(PDU_TYPE_CONFIRMED_REQUEST | APDU_SEGMENTED_RESPONSE_ACCEPTED));
   npdu.write(static_cast<BYTE>((CLIENT_MAX_SEGMENTS_CODE << 4) | CLIENT_MAX_APDU_CODE));
   npdu.write(t->invokeId);
   npdu.write(service);
   npdu.write(request.buffer(), request.size());

   BACnetResult result(BACnetStatus::TIMEOUT);
   bool done = false;
   int retransmissions = 0;
   bool sent = sendPDU(destination, npdu);
   while(sent)
   {
      if (t->completed.wait(timeout))
      {
         done = true;
         break;
      }

      m_mutex.lock();
      done = t->done;
      bool segmented = t->segmented;
      int64_t now = GetMonotonicClockTime();
      bool receiving = segmented && (now - t->lastActivity < static_cast<int64_t>(timeout)) &&
            (now - t->receptionStart < static_cast<int64_t>(timeout) * SEGMENTED_RESPONSE_TIMEOUT_FACTOR);
      m_mutex.unlock();

      if (done)
         break;
      if (receiving)
         continue;   // Segments are still arriving
      if (segmented)
      {
         nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Timeout receiving segmented response from %s"), destination.toString().cstr());
         sendAbort(destination, t->invokeId, 10);   // tsm-timeout
         break;
      }
      if (++retransmissions > retries)
         break;
      sent = sendPDU(destination, npdu);
   }

   m_mutex.lock();
   m_transactions.remove(t);
   m_mutex.unlock();

   if (!sent)
   {
      result.status = BACnetStatus::COMM_FAILURE;
   }
   else if (done)
   {
      switch(t->pduType)
      {
         case PDU_TYPE_SIMPLE_ACK:
            result.status = BACnetStatus::SUCCESS;
            response->clear();
            break;
         case PDU_TYPE_COMPLEX_ACK:
            result.status = BACnetStatus::SUCCESS;
            response->clear();
            response->write(t->data.buffer(), t->data.size());
            break;
         case PDU_TYPE_ERROR:
            if (BACnetDecodeError(t->data.buffer(), t->data.size(), &result.errorClass, &result.errorCode))
               result.status = BACnetStatus::DEVICE_ERROR;
            else
               result.status = BACnetStatus::MALFORMED_RESPONSE;
            break;
         case PDU_TYPE_REJECT:
            result.status = BACnetStatus::REJECT;
            result.reason = t->reason;
            break;
         case PDU_TYPE_ABORT:
            result.status = BACnetStatus::ABORT;
            result.reason = t->reason;
            break;
      }
   }

   if (!result.isSuccess())
      nxlog_debug_tag(DEBUG_TAG_BACNET, 6, _T("Request (service %u) to %s failed: %s"), service, destination.toString().cstr(), result.toString().cstr());

   delete t;
   return result;
}

/**
 * Create key for binding cache. Device instance is unique only within one BACnet internetwork, so the same instance
 * resolved through different addresses can be different devices.
 */
static inline std::pair<uint64_t, uint32_t> BindingKey(const BACnetAddress& target, uint32_t instance)
{
   return std::pair<uint64_t, uint32_t>((static_cast<uint64_t>(target.ip.getAddressV4()) << 16) | target.port, instance);
}

/**
 * Get cached binding for device instance resolved through given address
 */
bool BACnetClient::getCachedBinding(const BACnetAddress& target, uint32_t instance, BACnetDeviceBinding *binding)
{
   LockGuard lockGuard(m_mutex);
   auto it = m_bindings.find(BindingKey(target, instance));
   if (it == m_bindings.end())
      return false;
   *binding = it->second;
   return true;
}

/**
 * Remove binding of device instance resolved through given address from cache
 */
void BACnetClient::invalidateBinding(const BACnetAddress& target, uint32_t instance)
{
   LockGuard lockGuard(m_mutex);
   m_bindings.erase(BindingKey(target, instance));
}

/**
 * Send Who-Is to given target (broadcast, unicast, or remote network through router) and collect
 * I-Am responses for given time. Limits 0 and BACNET_WILDCARD_INSTANCE mean all devices.
 */
StructArray<BACnetDeviceBinding> *BACnetClient::whoIs(const BACnetAddress& target, uint32_t lowLimit, uint32_t highLimit, uint32_t waitTime)
{
   auto collector = new BACnetIAmCollector(lowLimit, highLimit, nullptr, nullptr);
   m_mutex.lock();
   m_collectors.add(collector);
   m_mutex.unlock();

   ByteStream npdu(32);
   EncodeNPDUHeader(&npdu, target, false);
   npdu.write(static_cast<BYTE>(PDU_TYPE_UNCONFIRMED_REQUEST));
   npdu.write(static_cast<BYTE>(SERVICE_UNCONFIRMED_WHO_IS));
   if ((lowLimit != 0) || (highLimit < BACNET_WILDCARD_INSTANCE))
   {
      BACnetEncodeContextUnsigned(&npdu, 0, lowLimit);
      BACnetEncodeContextUnsigned(&npdu, 1, highLimit);
   }
   if (sendPDU(target, npdu))
      ThreadSleepMs(waitTime);

   m_mutex.lock();
   m_collectors.remove(collector);
   m_mutex.unlock();

   StructArray<BACnetDeviceBinding> *results = collector->results;
   delete collector;
   return results;
}

/**
 * Send unicast Who-Is to every IPv4 address in given range and collect I-Am responses for given time. Responses
 * coming from addresses outside the range (for example broadcast I-Am of unrelated devices) are ignored. Device
 * that answers with broadcast I-Am is found only if it is on the same subnet and client listens on standard port.
 */
StructArray<BACnetDeviceBinding> *BACnetClient::scanRange(const InetAddress& from, const InetAddress& to, uint16_t port, uint32_t waitTime)
{
   auto devices = new StructArray<BACnetDeviceBinding>(0, 16);
   if ((from.getFamily() != AF_INET) || (to.getFamily() != AF_INET) || (from.getAddressV4() > to.getAddressV4()))
      return devices;

   auto collector = new BACnetIAmCollector(0, BACNET_WILDCARD_INSTANCE, nullptr, nullptr);
   m_mutex.lock();
   m_collectors.add(collector);
   m_mutex.unlock();

   ByteStream npdu(32);
   EncodeNPDUHeader(&npdu, BACnetAddress(), false);
   npdu.write(static_cast<BYTE>(PDU_TYPE_UNCONFIRMED_REQUEST));
   npdu.write(static_cast<BYTE>(SERVICE_UNCONFIRMED_WHO_IS));

   uint32_t first = from.getAddressV4();
   uint32_t last = to.getAddressV4();
   for(uint32_t addr = first; !m_stop; addr++)
   {
      sendPDU(BACnetAddress(InetAddress(addr), port), npdu);
      if (addr == last)
         break;
   }
   ThreadSleepMs(waitTime);

   m_mutex.lock();
   m_collectors.remove(collector);
   m_mutex.unlock();

   for(int i = 0; i < collector->results->size(); i++)
   {
      BACnetDeviceBinding *d = collector->results->get(i);
      uint32_t addr = d->address.ip.getAddressV4();
      if ((addr >= first) && (addr <= last))
         devices->add(d);
   }
   delete collector->results;
   delete collector;
   return devices;
}

/**
 * Resolve address of device with given instance located at given target or behind it. Uses cached binding if available,
 * otherwise sends Who-Is for that instance to the target and waits for I-Am from the target (from any address if the
 * target is broadcast address). Result is cached. This is the only place where bindings are added to the cache, so
 * unsolicited I-Am messages cannot change addresses of devices.
 */
bool BACnetClient::resolveDevice(uint32_t instance, const BACnetAddress& target, uint32_t timeout, BACnetDeviceBinding *binding)
{
   if (getCachedBinding(target, instance, binding))
      return true;

   Condition found(false);
   auto collector = new BACnetIAmCollector(instance, instance, &found, target.ipBroadcast ? nullptr : &target);
   m_mutex.lock();
   m_collectors.add(collector);
   m_mutex.unlock();

   ByteStream npdu(32);
   EncodeNPDUHeader(&npdu, target, false);
   npdu.write(static_cast<BYTE>(PDU_TYPE_UNCONFIRMED_REQUEST));
   npdu.write(static_cast<BYTE>(SERVICE_UNCONFIRMED_WHO_IS));
   BACnetEncodeContextUnsigned(&npdu, 0, instance);
   BACnetEncodeContextUnsigned(&npdu, 1, instance);
   if (sendPDU(target, npdu))
      found.wait(timeout);

   m_mutex.lock();
   m_collectors.remove(collector);
   bool success = !collector->results->isEmpty();
   if (success)
   {
      *binding = *collector->results->get(0);
      m_bindings[BindingKey(target, instance)] = *binding;
   }
   m_mutex.unlock();

   delete collector->results;
   delete collector;
   return success;
}
