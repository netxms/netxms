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
** File: libnxbacnet.h
**
**/

#ifndef _libnxbacnet_h_
#define _libnxbacnet_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxsocket.h>
#include <nxbacnet.h>

#define DEBUG_TAG_BACNET   _T("bacnet")

/**
 * BVLC (Annex J) constants
 */
#define BVLC_TYPE_BACNET_IP                  0x81
#define BVLC_RESULT                          0x00
#define BVLC_FORWARDED_NPDU                  0x04
#define BVLC_ORIGINAL_UNICAST_NPDU           0x0A
#define BVLC_ORIGINAL_BROADCAST_NPDU         0x0B
#define BVLC_HEADER_SIZE                     4

/**
 * NPDU control bits
 */
#define NPDU_PROTOCOL_VERSION                0x01
#define NPDU_NETWORK_LAYER_MESSAGE           0x80
#define NPDU_DNET_PRESENT                    0x20
#define NPDU_SNET_PRESENT                    0x08
#define NPDU_EXPECTING_REPLY                 0x04

/**
 * APDU types (high nibble of first octet)
 */
#define PDU_TYPE_CONFIRMED_REQUEST           0x00
#define PDU_TYPE_UNCONFIRMED_REQUEST         0x10
#define PDU_TYPE_SIMPLE_ACK                  0x20
#define PDU_TYPE_COMPLEX_ACK                 0x30
#define PDU_TYPE_SEGMENT_ACK                 0x40
#define PDU_TYPE_ERROR                       0x50
#define PDU_TYPE_REJECT                      0x60
#define PDU_TYPE_ABORT                       0x70

/**
 * APDU header flags
 */
#define APDU_SEGMENTED_MESSAGE               0x08
#define APDU_MORE_FOLLOWS                    0x04
#define APDU_SEGMENTED_RESPONSE_ACCEPTED     0x02
#define APDU_NEGATIVE_ACK                    0x02
#define APDU_SENT_BY_SERVER                  0x01

/**
 * Service choices
 */
#define SERVICE_CONFIRMED_READ_PROPERTY            12
#define SERVICE_CONFIRMED_READ_PROPERTY_MULTIPLE   14
#define SERVICE_UNCONFIRMED_I_AM                   0
#define SERVICE_UNCONFIRMED_WHO_IS                 8

/**
 * Max APDU length accepted by this client (code 5 = 1476 octets) and max segments accepted
 * (code 7 = more than 64 segments)
 */
#define CLIENT_MAX_APDU_CODE                 5
#define CLIENT_MAX_SEGMENTS_CODE             7

/**
 * Upper limit for reassembled segmented response
 */
#define MAX_REASSEMBLED_SIZE                 (1024 * 1024)

/**
 * Tag header
 */
struct BACnetTag
{
   uint8_t number;
   bool context;
   bool opening;
   bool closing;
   uint32_t length;     // Content length; for application Boolean holds the value
};

/**
 * Bounds-checked reader of BACnet encoded data
 */
class BACnetReader
{
private:
   const BYTE *m_data;
   size_t m_size;
   size_t m_pos;

public:
   BACnetReader(const BYTE *data, size_t size)
   {
      m_data = data;
      m_size = size;
      m_pos = 0;
   }

   size_t pos() const { return m_pos; }
   size_t remaining() const { return m_size - m_pos; }
   bool eof() const { return m_pos >= m_size; }
   const BYTE *current() const { return m_data + m_pos; }

   bool skip(size_t count)
   {
      if (count > remaining())
         return false;
      m_pos += count;
      return true;
   }

   bool readByte(uint8_t *value)
   {
      if (m_pos >= m_size)
         return false;
      *value = m_data[m_pos++];
      return true;
   }

   bool readTag(BACnetTag *tag);
   bool peekTag(BACnetTag *tag);
   bool readUnsigned(uint32_t length, uint64_t *value);
   bool readSigned(uint32_t length, int64_t *value);

   bool readContextUnsigned(uint8_t tagNumber, uint64_t *value);
   bool readContextObjectId(uint8_t tagNumber, BACnetObjectId *oid);
   bool readApplicationUnsigned(uint64_t *value);
   bool readApplicationEnumerated(uint32_t *value);
   bool readApplicationObjectId(BACnetObjectId *oid);
   bool isOpeningTag(uint8_t tagNumber);
   bool isClosingTag(uint8_t tagNumber);
   bool isContextTag(uint8_t tagNumber);
   bool findClosingTag(uint8_t tagNumber, size_t *contentSize);
};

/**
 * Encoding helpers
 */
void BACnetEncodeTag(ByteStream *out, uint8_t number, bool context, uint32_t length);
void BACnetEncodeOpeningTag(ByteStream *out, uint8_t number);
void BACnetEncodeClosingTag(ByteStream *out, uint8_t number);
void BACnetEncodeContextUnsigned(ByteStream *out, uint8_t number, uint64_t value);
void BACnetEncodeContextObjectId(ByteStream *out, uint8_t number, const BACnetObjectId& oid);
void BACnetEncodeApplicationUnsigned(ByteStream *out, uint64_t value);
void BACnetEncodeApplicationEnumerated(ByteStream *out, uint32_t value);
void BACnetEncodeApplicationObjectId(ByteStream *out, const BACnetObjectId& oid);
void BACnetEncodeApplicationCharacterString(ByteStream *out, const char *utf8);

/**
 * Decode APDU Error service data (error class and code, optionally wrapped in context tag 0)
 */
bool BACnetDecodeError(const BYTE *data, size_t size, uint32_t *errorClass, uint32_t *errorCode);

#endif
