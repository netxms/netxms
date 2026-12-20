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
** File: codec.cpp
**
**/

#include "libnxbacnet.h"

/**
 * Read tag header
 */
bool BACnetReader::readTag(BACnetTag *tag)
{
   uint8_t b;
   if (!readByte(&b))
      return false;

   tag->context = (b & 0x08) != 0;
   tag->number = b >> 4;
   if (tag->number == 15)
   {
      if (!readByte(&tag->number) || (tag->number == 255))
         return false;
   }

   uint8_t lvt = b & 0x07;
   tag->opening = false;
   tag->closing = false;
   if (tag->context && (lvt == 6))
   {
      tag->opening = true;
      tag->length = 0;
      return true;
   }
   if (tag->context && (lvt == 7))
   {
      tag->closing = true;
      tag->length = 0;
      return true;
   }

   if (!tag->context && (tag->number == static_cast<uint8_t>(BACnetValueType::BOOLEAN)))
   {
      // Application Boolean carries value in LVT field and has no content octets
      tag->length = lvt;
      return true;
   }

   if (lvt < 5)
   {
      tag->length = lvt;
   }
   else
   {
      uint8_t ext;
      if (!readByte(&ext))
         return false;
      if (ext == 254)
      {
         uint64_t v;
         if (!readUnsigned(2, &v))
            return false;
         tag->length = static_cast<uint32_t>(v);
      }
      else if (ext == 255)
      {
         uint64_t v;
         if (!readUnsigned(4, &v))
            return false;
         tag->length = static_cast<uint32_t>(v);
      }
      else
      {
         tag->length = ext;
      }
   }

   // Content of non-Boolean tag must be present in buffer
   return tag->length <= remaining();
}

/**
 * Read tag header without advancing position
 */
bool BACnetReader::peekTag(BACnetTag *tag)
{
   size_t savedPos = m_pos;
   bool success = readTag(tag);
   m_pos = savedPos;
   return success;
}

/**
 * Read big endian unsigned integer of given length (1..8 octets)
 */
bool BACnetReader::readUnsigned(uint32_t length, uint64_t *value)
{
   if ((length == 0) || (length > 8) || (length > remaining()))
      return false;
   uint64_t v = 0;
   for(uint32_t i = 0; i < length; i++)
      v = (v << 8) | m_data[m_pos++];
   *value = v;
   return true;
}

/**
 * Read big endian two's complement signed integer of given length (1..8 octets)
 */
bool BACnetReader::readSigned(uint32_t length, int64_t *value)
{
   uint64_t v;
   if (!readUnsigned(length, &v))
      return false;
   if ((length < 8) && (v & (_ULL(1) << (length * 8 - 1))))
      v |= ~((_ULL(1) << (length * 8)) - 1);   // sign extension
   *value = static_cast<int64_t>(v);
   return true;
}

/**
 * Read context tagged unsigned value with given tag number
 */
bool BACnetReader::readContextUnsigned(uint8_t tagNumber, uint64_t *value)
{
   BACnetTag tag;
   if (!readTag(&tag) || !tag.context || tag.opening || tag.closing || (tag.number != tagNumber))
      return false;
   return readUnsigned(tag.length, value);
}

/**
 * Read context tagged object identifier with given tag number
 */
bool BACnetReader::readContextObjectId(uint8_t tagNumber, BACnetObjectId *oid)
{
   BACnetTag tag;
   if (!readTag(&tag) || !tag.context || tag.opening || tag.closing || (tag.number != tagNumber) || (tag.length != 4))
      return false;
   uint64_t v;
   if (!readUnsigned(4, &v))
      return false;
   *oid = BACnetObjectId::decode(static_cast<uint32_t>(v));
   return true;
}

/**
 * Read application tagged unsigned value
 */
bool BACnetReader::readApplicationUnsigned(uint64_t *value)
{
   BACnetTag tag;
   if (!readTag(&tag) || tag.context || (tag.number != static_cast<uint8_t>(BACnetValueType::UNSIGNED)))
      return false;
   return readUnsigned(tag.length, value);
}

/**
 * Read application tagged enumerated value
 */
bool BACnetReader::readApplicationEnumerated(uint32_t *value)
{
   BACnetTag tag;
   if (!readTag(&tag) || tag.context || (tag.number != static_cast<uint8_t>(BACnetValueType::ENUMERATED)) || (tag.length > 4))
      return false;
   uint64_t v;
   if (!readUnsigned(tag.length, &v))
      return false;
   *value = static_cast<uint32_t>(v);
   return true;
}

/**
 * Read application tagged object identifier
 */
bool BACnetReader::readApplicationObjectId(BACnetObjectId *oid)
{
   BACnetTag tag;
   if (!readTag(&tag) || tag.context || (tag.number != static_cast<uint8_t>(BACnetValueType::OBJECT_ID)) || (tag.length != 4))
      return false;
   uint64_t v;
   if (!readUnsigned(4, &v))
      return false;
   *oid = BACnetObjectId::decode(static_cast<uint32_t>(v));
   return true;
}

/**
 * Check if next tag is opening tag with given number
 */
bool BACnetReader::isOpeningTag(uint8_t tagNumber)
{
   BACnetTag tag;
   return peekTag(&tag) && tag.opening && (tag.number == tagNumber);
}

/**
 * Check if next tag is closing tag with given number
 */
bool BACnetReader::isClosingTag(uint8_t tagNumber)
{
   BACnetTag tag;
   return peekTag(&tag) && tag.closing && (tag.number == tagNumber);
}

/**
 * Check if next tag is primitive context tag with given number
 */
bool BACnetReader::isContextTag(uint8_t tagNumber)
{
   BACnetTag tag;
   return peekTag(&tag) && tag.context && !tag.opening && !tag.closing && (tag.number == tagNumber);
}

/**
 * Find closing tag matching opening tag that was just read. On success returns size of content
 * between current position and closing tag, without changing position.
 */
bool BACnetReader::findClosingTag(uint8_t tagNumber, size_t *contentSize)
{
   size_t savedPos = m_pos;
   int depth = 0;
   while(!eof())
   {
      size_t tagPos = m_pos;
      BACnetTag tag;
      if (!readTag(&tag))
         break;
      if (tag.opening)
      {
         depth++;
      }
      else if (tag.closing)
      {
         if (depth == 0)
         {
            if (tag.number != tagNumber)
               break;
            *contentSize = tagPos - savedPos;
            m_pos = savedPos;
            return true;
         }
         depth--;
      }
      else if (tag.context || (tag.number != static_cast<uint8_t>(BACnetValueType::BOOLEAN)))
      {
         m_pos += tag.length;
      }
   }
   m_pos = savedPos;
   return false;
}

/**
 * Encode tag header
 */
void BACnetEncodeTag(ByteStream *out, uint8_t number, bool context, uint32_t length)
{
   uint8_t first = context ? 0x08 : 0x00;
   if (number < 15)
      first |= number << 4;
   else
      first |= 0xF0;
   first |= (length < 5) ? length : 5;
   out->write(first);
   if (number >= 15)
      out->write(number);
   if (length >= 5)
   {
      if (length < 254)
      {
         out->write(static_cast<BYTE>(length));
      }
      else if (length < 65536)
      {
         out->write(static_cast<BYTE>(254));
         out->writeB(static_cast<uint16_t>(length));
      }
      else
      {
         out->write(static_cast<BYTE>(255));
         out->writeB(length);
      }
   }
}

/**
 * Encode opening tag
 */
void BACnetEncodeOpeningTag(ByteStream *out, uint8_t number)
{
   if (number < 15)
   {
      out->write(static_cast<BYTE>((number << 4) | 0x0E));
   }
   else
   {
      out->write(static_cast<BYTE>(0xFE));
      out->write(number);
   }
}

/**
 * Encode closing tag
 */
void BACnetEncodeClosingTag(ByteStream *out, uint8_t number)
{
   if (number < 15)
   {
      out->write(static_cast<BYTE>((number << 4) | 0x0F));
   }
   else
   {
      out->write(static_cast<BYTE>(0xFF));
      out->write(number);
   }
}

/**
 * Get minimal number of octets for unsigned value
 */
static uint32_t UnsignedLength(uint64_t value)
{
   uint32_t length = 1;
   while((length < 8) && (value >> (length * 8)) != 0)
      length++;
   return length;
}

/**
 * Get minimal number of octets for signed value
 */
static uint32_t SignedLength(int64_t value)
{
   uint32_t length = 1;
   while(length < 8)
   {
      int64_t limit = static_cast<int64_t>(1) << (length * 8 - 1);
      if ((value >= -limit) && (value < limit))
         break;
      length++;
   }
   return length;
}

/**
 * Write big endian integer of given length
 */
static void WriteInteger(ByteStream *out, uint64_t value, uint32_t length)
{
   for(int shift = (length - 1) * 8; shift >= 0; shift -= 8)
      out->write(static_cast<BYTE>(value >> shift));
}

/**
 * Encode context tagged unsigned
 */
void BACnetEncodeContextUnsigned(ByteStream *out, uint8_t number, uint64_t value)
{
   uint32_t length = UnsignedLength(value);
   BACnetEncodeTag(out, number, true, length);
   WriteInteger(out, value, length);
}

/**
 * Encode context tagged object identifier
 */
void BACnetEncodeContextObjectId(ByteStream *out, uint8_t number, const BACnetObjectId& oid)
{
   BACnetEncodeTag(out, number, true, 4);
   out->writeB(oid.encode());
}

/**
 * Encode application tagged unsigned
 */
void BACnetEncodeApplicationUnsigned(ByteStream *out, uint64_t value)
{
   uint32_t length = UnsignedLength(value);
   BACnetEncodeTag(out, static_cast<uint8_t>(BACnetValueType::UNSIGNED), false, length);
   WriteInteger(out, value, length);
}

/**
 * Encode application tagged enumerated
 */
void BACnetEncodeApplicationEnumerated(ByteStream *out, uint32_t value)
{
   uint32_t length = UnsignedLength(value);
   BACnetEncodeTag(out, static_cast<uint8_t>(BACnetValueType::ENUMERATED), false, length);
   WriteInteger(out, value, length);
}

/**
 * Encode application tagged object identifier
 */
void BACnetEncodeApplicationObjectId(ByteStream *out, const BACnetObjectId& oid)
{
   BACnetEncodeTag(out, static_cast<uint8_t>(BACnetValueType::OBJECT_ID), false, 4);
   out->writeB(oid.encode());
}

/**
 * Encode application tagged character string in UTF-8
 */
void BACnetEncodeApplicationCharacterString(ByteStream *out, const char *utf8)
{
   size_t len = strlen(utf8);
   BACnetEncodeTag(out, static_cast<uint8_t>(BACnetValueType::CHARACTER_STRING), false, static_cast<uint32_t>(len + 1));
   out->write(static_cast<BYTE>(BACNET_CHARSET_UTF8));
   out->write(utf8, len);
}

/**
 * Decode Error PDU service data
 */
bool BACnetDecodeError(const BYTE *data, size_t size, uint32_t *errorClass, uint32_t *errorCode)
{
   BACnetReader reader(data, size);
   if (reader.isOpeningTag(0))
   {
      BACnetTag tag;
      reader.readTag(&tag);
   }
   return reader.readApplicationEnumerated(errorClass) && reader.readApplicationEnumerated(errorCode);
}

/**
 * Create value of given type
 */
BACnetValue::BACnetValue(BACnetValueType type)
{
   m_type = type;
   m_tag = 0;
   memset(&m_value, 0, sizeof(m_value));
   m_data = nullptr;
   m_dataSize = 0;
   m_elements = nullptr;
}

/**
 * Destructor
 */
BACnetValue::~BACnetValue()
{
   MemFree(m_data);
   delete m_elements;
}

/**
 * Create Boolean value
 */
BACnetValue *BACnetValue::createBoolean(bool value)
{
   auto v = new BACnetValue(BACnetValueType::BOOLEAN);
   v->m_value.b = value;
   return v;
}

/**
 * Create Unsigned value
 */
BACnetValue *BACnetValue::createUnsigned(uint64_t value)
{
   auto v = new BACnetValue(BACnetValueType::UNSIGNED);
   v->m_value.u = value;
   return v;
}

/**
 * Create Signed value
 */
BACnetValue *BACnetValue::createSigned(int64_t value)
{
   auto v = new BACnetValue(BACnetValueType::SIGNED);
   v->m_value.i = value;
   return v;
}

/**
 * Create Real value
 */
BACnetValue *BACnetValue::createReal(float value)
{
   auto v = new BACnetValue(BACnetValueType::REAL);
   v->m_value.d = value;
   return v;
}

/**
 * Create Double value
 */
BACnetValue *BACnetValue::createDouble(double value)
{
   auto v = new BACnetValue(BACnetValueType::DOUBLE);
   v->m_value.d = value;
   return v;
}

/**
 * Create OctetString value
 */
BACnetValue *BACnetValue::createOctetString(const void *data, size_t size)
{
   auto v = new BACnetValue(BACnetValueType::OCTET_STRING);
   v->m_data = static_cast<BYTE*>(MemCopyBlock(data, size));
   v->m_dataSize = size;
   return v;
}

/**
 * Create CharacterString value (encoded as UTF-8)
 */
BACnetValue *BACnetValue::createCharacterString(const TCHAR *value)
{
   auto v = new BACnetValue(BACnetValueType::CHARACTER_STRING);
   v->m_tag = BACNET_CHARSET_UTF8;
#ifdef UNICODE
   v->m_data = reinterpret_cast<BYTE*>(UTF8StringFromWideString(value));
#else
   v->m_data = reinterpret_cast<BYTE*>(UTF8StringFromMBString(value));
#endif
   v->m_dataSize = strlen(reinterpret_cast<char*>(v->m_data));
   return v;
}

/**
 * Create BitString value
 */
BACnetValue *BACnetValue::createBitString(const bool *bits, size_t count)
{
   auto v = new BACnetValue(BACnetValueType::BIT_STRING);
   v->m_dataSize = (count + 7) / 8;
   v->m_data = MemAllocArray<BYTE>(std::max(v->m_dataSize, static_cast<size_t>(1)));
   for(size_t i = 0; i < count; i++)
      if (bits[i])
         v->m_data[i / 8] |= 0x80 >> (i % 8);
   v->m_tag = static_cast<uint8_t>(v->m_dataSize * 8 - count);
   return v;
}

/**
 * Create Enumerated value
 */
BACnetValue *BACnetValue::createEnumerated(uint32_t value)
{
   auto v = new BACnetValue(BACnetValueType::ENUMERATED);
   v->m_value.u = value;
   return v;
}

/**
 * Create Date value. Use -1 for unspecified field. Year is full year (1900..2154).
 */
BACnetValue *BACnetValue::createDate(int year, int month, int day, int weekday)
{
   auto v = new BACnetValue(BACnetValueType::DATE);
   v->m_value.dt[0] = (year >= 1900) ? static_cast<uint8_t>(year - 1900) : 255;
   v->m_value.dt[1] = (month >= 0) ? static_cast<uint8_t>(month) : 255;
   v->m_value.dt[2] = (day >= 0) ? static_cast<uint8_t>(day) : 255;
   v->m_value.dt[3] = (weekday >= 0) ? static_cast<uint8_t>(weekday) : 255;
   return v;
}

/**
 * Create Time value. Use -1 for unspecified field.
 */
BACnetValue *BACnetValue::createTime(int hour, int minute, int second, int hundredths)
{
   auto v = new BACnetValue(BACnetValueType::TIME);
   v->m_value.dt[0] = (hour >= 0) ? static_cast<uint8_t>(hour) : 255;
   v->m_value.dt[1] = (minute >= 0) ? static_cast<uint8_t>(minute) : 255;
   v->m_value.dt[2] = (second >= 0) ? static_cast<uint8_t>(second) : 255;
   v->m_value.dt[3] = (hundredths >= 0) ? static_cast<uint8_t>(hundredths) : 255;
   return v;
}

/**
 * Create ObjectIdentifier value
 */
BACnetValue *BACnetValue::createObjectId(const BACnetObjectId& oid)
{
   auto v = new BACnetValue(BACnetValueType::OBJECT_ID);
   v->m_value.oid.type = oid.type;
   v->m_value.oid.instance = oid.instance;
   return v;
}

/**
 * Create empty list
 */
BACnetValue *BACnetValue::createList()
{
   auto v = new BACnetValue(BACnetValueType::LIST);
   v->m_elements = new ObjectArray<BACnetValue>(0, 16, Ownership::True);
   return v;
}

/**
 * Create empty constructed value with given context tag
 */
BACnetValue *BACnetValue::createConstructed(uint8_t tag)
{
   auto v = new BACnetValue(BACnetValueType::CONSTRUCTED);
   v->m_tag = tag;
   v->m_elements = new ObjectArray<BACnetValue>(0, 16, Ownership::True);
   return v;
}

/**
 * Add element to list or constructed value. Takes ownership of element.
 */
void BACnetValue::addElement(BACnetValue *element)
{
   if (m_elements != nullptr)
      m_elements->add(element);
   else
      delete element;
}

/**
 * Append code point to UTF-8 buffer
 */
static void AppendUtf8CodePoint(ByteStream *out, uint32_t cp)
{
   if (cp < 0x80)
   {
      out->write(static_cast<BYTE>(cp));
   }
   else if (cp < 0x800)
   {
      out->write(static_cast<BYTE>(0xC0 | (cp >> 6)));
      out->write(static_cast<BYTE>(0x80 | (cp & 0x3F)));
   }
   else if (cp < 0x10000)
   {
      out->write(static_cast<BYTE>(0xE0 | (cp >> 12)));
      out->write(static_cast<BYTE>(0x80 | ((cp >> 6) & 0x3F)));
      out->write(static_cast<BYTE>(0x80 | (cp & 0x3F)));
   }
   else if (cp < 0x110000)
   {
      out->write(static_cast<BYTE>(0xF0 | (cp >> 18)));
      out->write(static_cast<BYTE>(0x80 | ((cp >> 12) & 0x3F)));
      out->write(static_cast<BYTE>(0x80 | ((cp >> 6) & 0x3F)));
      out->write(static_cast<BYTE>(0x80 | (cp & 0x3F)));
   }
   else
   {
      out->write(static_cast<BYTE>('?'));
   }
}

/**
 * Convert character string content to UTF-8. Returns false for unsupported character set.
 */
static bool DecodeCharacterString(uint8_t charset, const BYTE *data, size_t size, ByteStream *out)
{
   switch(charset)
   {
      case BACNET_CHARSET_UTF8:
         out->write(data, size);
         return true;
      case BACNET_CHARSET_ISO8859_1:
         for(size_t i = 0; i < size; i++)
            AppendUtf8CodePoint(out, data[i]);
         return true;
      case BACNET_CHARSET_UCS2:
         for(size_t i = 0; i + 1 < size; i += 2)
         {
            uint32_t cp = (static_cast<uint32_t>(data[i]) << 8) | data[i + 1];
            if ((cp >= 0xD800) && (cp < 0xDC00) && (i + 3 < size))
            {
               uint32_t low = (static_cast<uint32_t>(data[i + 2]) << 8) | data[i + 3];
               if ((low >= 0xDC00) && (low < 0xE000))
               {
                  cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                  i += 2;
               }
            }
            AppendUtf8CodePoint(out, cp);
         }
         return true;
      case BACNET_CHARSET_UCS4:
         for(size_t i = 0; i + 3 < size; i += 4)
         {
            uint32_t cp = (static_cast<uint32_t>(data[i]) << 24) | (static_cast<uint32_t>(data[i + 1]) << 16) |
                  (static_cast<uint32_t>(data[i + 2]) << 8) | data[i + 3];
            AppendUtf8CodePoint(out, cp);
         }
         return true;
      default:
         return false;
   }
}


/**
 * Decode one value at reader's position
 */
BACnetValue *BACnetValue::decodeElement(BACnetReader *reader, int depth)
{
   if (depth > 16)
      return nullptr;   // Nesting deeper than any standard property needs

   BACnetTag tag;
   if (!reader->readTag(&tag) || tag.closing)
      return nullptr;

   if (tag.opening)
   {
      BACnetValue *value = createConstructed(tag.number);
      while(true)
      {
         if (reader->isClosingTag(tag.number))
         {
            reader->readTag(&tag);
            return value;
         }
         BACnetValue *element = decodeElement(reader, depth + 1);
         if (element == nullptr)
         {
            delete value;
            return nullptr;
         }
         value->addElement(element);
      }
   }

   if (tag.context)
   {
      // Type of context tagged primitive is defined by property schema, keep raw bytes
      auto value = new BACnetValue(BACnetValueType::CONTEXT);
      value->m_tag = tag.number;
      value->m_data = static_cast<BYTE*>(MemCopyBlock(reader->current(), tag.length));
      value->m_dataSize = tag.length;
      reader->skip(tag.length);
      return value;
   }

   switch(static_cast<BACnetValueType>(tag.number))
   {
      case BACnetValueType::NULL_VALUE:
         return (tag.length == 0) ? createNull() : nullptr;
      case BACnetValueType::BOOLEAN:
         return createBoolean(tag.length != 0);
      case BACnetValueType::UNSIGNED:
      {
         uint64_t v;
         return reader->readUnsigned(tag.length, &v) ? createUnsigned(v) : nullptr;
      }
      case BACnetValueType::SIGNED:
      {
         int64_t v;
         return reader->readSigned(tag.length, &v) ? createSigned(v) : nullptr;
      }
      case BACnetValueType::REAL:
      {
         uint64_t v;
         if ((tag.length != 4) || !reader->readUnsigned(4, &v))
            return nullptr;
         uint32_t bits = static_cast<uint32_t>(v);
         float f;
         memcpy(&f, &bits, 4);
         return createReal(f);
      }
      case BACnetValueType::DOUBLE:
      {
         uint64_t v;
         if ((tag.length != 8) || !reader->readUnsigned(8, &v))
            return nullptr;
         double d;
         memcpy(&d, &v, 8);
         return createDouble(d);
      }
      case BACnetValueType::OCTET_STRING:
      {
         BACnetValue *value = createOctetString(reader->current(), tag.length);
         reader->skip(tag.length);
         return value;
      }
      case BACnetValueType::CHARACTER_STRING:
      {
         if (tag.length < 1)
            return nullptr;
         uint8_t charset;
         reader->readByte(&charset);
         const BYTE *content = reader->current();
         size_t contentSize = tag.length - 1;
         reader->skip(contentSize);
         if (charset == BACNET_CHARSET_DBCS)
         {
            // Two octets of code page follow character set
            if (contentSize < 2)
               return nullptr;
            content += 2;
            contentSize -= 2;
         }
         ByteStream utf8(contentSize + 16);
         if (!DecodeCharacterString(charset, content, contentSize, &utf8))
            return createOctetString(content, contentSize);   // Unsupported character set; text form will be hex
         utf8.write(static_cast<BYTE>(0));
         auto value = new BACnetValue(BACnetValueType::CHARACTER_STRING);
         value->m_tag = charset;
         value->m_dataSize = utf8.size() - 1;
         value->m_data = utf8.takeBuffer();
         return value;
      }
      case BACnetValueType::BIT_STRING:
      {
         if (tag.length < 1)
            return nullptr;
         uint8_t unusedBits;
         reader->readByte(&unusedBits);
         if ((unusedBits > 7) || ((tag.length == 1) && (unusedBits != 0)))
            return nullptr;
         auto value = new BACnetValue(BACnetValueType::BIT_STRING);
         value->m_tag = unusedBits;
         value->m_dataSize = tag.length - 1;
         value->m_data = static_cast<BYTE*>(MemCopyBlock(reader->current(), value->m_dataSize));
         reader->skip(value->m_dataSize);
         return value;
      }
      case BACnetValueType::ENUMERATED:
      {
         uint64_t v;
         return ((tag.length <= 4) && reader->readUnsigned(tag.length, &v)) ? createEnumerated(static_cast<uint32_t>(v)) : nullptr;
      }
      case BACnetValueType::DATE:
      case BACnetValueType::TIME:
      {
         if (tag.length != 4)
            return nullptr;
         auto value = new BACnetValue(static_cast<BACnetValueType>(tag.number));
         memcpy(value->m_value.dt, reader->current(), 4);
         reader->skip(4);
         return value;
      }
      case BACnetValueType::OBJECT_ID:
      {
         uint64_t v;
         if ((tag.length != 4) || !reader->readUnsigned(4, &v))
            return nullptr;
         return createObjectId(BACnetObjectId::decode(static_cast<uint32_t>(v)));
      }
      default:
         // Reserved application tags 13..15
         return nullptr;
   }
}

/**
 * Decode property value (sequence of zero or more encoded elements). Single element is returned as is,
 * any other number of elements as list. Returns nullptr if data is malformed.
 */
BACnetValue *BACnetValue::decode(const BYTE *data, size_t size)
{
   BACnetReader reader(data, size);
   BACnetValue *list = createList();
   while(!reader.eof())
   {
      BACnetValue *element = decodeElement(&reader, 0);
      if (element == nullptr)
      {
         delete list;
         return nullptr;
      }
      list->addElement(element);
   }

   if (list->m_elements->size() != 1)
      return list;

   BACnetValue *value = list->m_elements->get(0);
   list->m_elements->setOwner(Ownership::False);
   delete list;
   return value;
}

/**
 * Encode value (application tagged for application types)
 */
void BACnetValue::encode(ByteStream *out) const
{
   uint8_t tagNumber = static_cast<uint8_t>(m_type);
   switch(m_type)
   {
      case BACnetValueType::NULL_VALUE:
         BACnetEncodeTag(out, tagNumber, false, 0);
         break;
      case BACnetValueType::BOOLEAN:
         BACnetEncodeTag(out, tagNumber, false, m_value.b ? 1 : 0);
         break;
      case BACnetValueType::UNSIGNED:
         BACnetEncodeApplicationUnsigned(out, m_value.u);
         break;
      case BACnetValueType::ENUMERATED:
         BACnetEncodeApplicationEnumerated(out, static_cast<uint32_t>(m_value.u));
         break;
      case BACnetValueType::SIGNED:
      {
         uint32_t length = SignedLength(m_value.i);
         BACnetEncodeTag(out, tagNumber, false, length);
         WriteInteger(out, static_cast<uint64_t>(m_value.i), length);
         break;
      }
      case BACnetValueType::REAL:
      {
         float f = static_cast<float>(m_value.d);
         uint32_t bits;
         memcpy(&bits, &f, 4);
         BACnetEncodeTag(out, tagNumber, false, 4);
         out->writeB(bits);
         break;
      }
      case BACnetValueType::DOUBLE:
      {
         uint64_t bits;
         memcpy(&bits, &m_value.d, 8);
         BACnetEncodeTag(out, tagNumber, false, 8);
         out->writeB(bits);
         break;
      }
      case BACnetValueType::OCTET_STRING:
         BACnetEncodeTag(out, tagNumber, false, static_cast<uint32_t>(m_dataSize));
         out->write(m_data, m_dataSize);
         break;
      case BACnetValueType::CHARACTER_STRING:
         BACnetEncodeApplicationCharacterString(out, reinterpret_cast<const char*>(m_data));
         break;
      case BACnetValueType::BIT_STRING:
         BACnetEncodeTag(out, tagNumber, false, static_cast<uint32_t>(m_dataSize + 1));
         out->write(m_tag);
         out->write(m_data, m_dataSize);
         break;
      case BACnetValueType::DATE:
      case BACnetValueType::TIME:
         BACnetEncodeTag(out, tagNumber, false, 4);
         out->write(m_value.dt, 4);
         break;
      case BACnetValueType::OBJECT_ID:
         BACnetEncodeApplicationObjectId(out, BACnetObjectId(m_value.oid.type, m_value.oid.instance));
         break;
      case BACnetValueType::CONTEXT:
         BACnetEncodeTag(out, m_tag, true, static_cast<uint32_t>(m_dataSize));
         out->write(m_data, m_dataSize);
         break;
      case BACnetValueType::CONSTRUCTED:
         BACnetEncodeOpeningTag(out, m_tag);
         for(int i = 0; i < m_elements->size(); i++)
            m_elements->get(i)->encode(out);
         BACnetEncodeClosingTag(out, m_tag);
         break;
      case BACnetValueType::LIST:
         for(int i = 0; i < m_elements->size(); i++)
            m_elements->get(i)->encode(out);
         break;
   }
}

/**
 * Get value as boolean
 */
bool BACnetValue::getAsBoolean() const
{
   switch(m_type)
   {
      case BACnetValueType::BOOLEAN:
         return m_value.b;
      case BACnetValueType::UNSIGNED:
      case BACnetValueType::ENUMERATED:
         return m_value.u != 0;
      case BACnetValueType::SIGNED:
         return m_value.i != 0;
      case BACnetValueType::REAL:
      case BACnetValueType::DOUBLE:
         return m_value.d != 0;
      default:
         return false;
   }
}

/**
 * Get value as unsigned 64 bit integer
 */
uint64_t BACnetValue::getAsUInt64() const
{
   switch(m_type)
   {
      case BACnetValueType::BOOLEAN:
         return m_value.b ? 1 : 0;
      case BACnetValueType::UNSIGNED:
      case BACnetValueType::ENUMERATED:
         return m_value.u;
      case BACnetValueType::SIGNED:
         return static_cast<uint64_t>(m_value.i);
      case BACnetValueType::REAL:
      case BACnetValueType::DOUBLE:
         return static_cast<uint64_t>(m_value.d);
      case BACnetValueType::BIT_STRING:
      {
         uint64_t v = 0;
         size_t count = std::min(getBitCount(), static_cast<size_t>(64));
         for(size_t i = 0; i < count; i++)
            if (getBit(i))
               v |= _ULL(1) << i;
         return v;
      }
      default:
         return 0;
   }
}

/**
 * Get value as signed 64 bit integer
 */
int64_t BACnetValue::getAsInt64() const
{
   switch(m_type)
   {
      case BACnetValueType::SIGNED:
         return m_value.i;
      case BACnetValueType::REAL:
      case BACnetValueType::DOUBLE:
         return static_cast<int64_t>(m_value.d);
      default:
         return static_cast<int64_t>(getAsUInt64());
   }
}

/**
 * Get value as double
 */
double BACnetValue::getAsDouble() const
{
   switch(m_type)
   {
      case BACnetValueType::REAL:
      case BACnetValueType::DOUBLE:
         return m_value.d;
      case BACnetValueType::SIGNED:
         return static_cast<double>(m_value.i);
      default:
         return static_cast<double>(getAsUInt64());
   }
}

/**
 * Get value as object identifier
 */
BACnetObjectId BACnetValue::getAsObjectId() const
{
   return (m_type == BACnetValueType::OBJECT_ID) ? BACnetObjectId(m_value.oid.type, m_value.oid.instance) : BACnetObjectId();
}

/**
 * Get number of bits in bit string
 */
size_t BACnetValue::getBitCount() const
{
   return (m_type == BACnetValueType::BIT_STRING) ? m_dataSize * 8 - m_tag : 0;
}

/**
 * Get bit from bit string. Bit 0 is the most significant bit of the first octet.
 */
bool BACnetValue::getBit(size_t index) const
{
   if (index >= getBitCount())
      return false;
   return (m_data[index / 8] & (0x80 >> (index % 8))) != 0;
}

/**
 * Append date in ISO 8601 form, with * for unspecified fields
 */
void BACnetValue::appendDate(StringBuffer *sb, const uint8_t *dt)
{
   if (dt[0] != 255)
      sb->append(static_cast<uint32_t>(dt[0]) + 1900);
   else
      sb->append(_T('*'));
   sb->append(_T('-'));
   if (dt[1] != 255)
      sb->append(static_cast<uint32_t>(dt[1]), _T("%02u"));
   else
      sb->append(_T('*'));
   sb->append(_T('-'));
   if (dt[2] != 255)
      sb->append(static_cast<uint32_t>(dt[2]), _T("%02u"));
   else
      sb->append(_T('*'));
}

/**
 * Append time in ISO 8601 form, with * for unspecified fields
 */
void BACnetValue::appendTime(StringBuffer *sb, const uint8_t *dt)
{
   for(int i = 0; i < 3; i++)
   {
      if (i > 0)
         sb->append(_T(':'));
      if (dt[i] != 255)
         sb->append(static_cast<uint32_t>(dt[i]), _T("%02u"));
      else
         sb->append(_T('*'));
   }
   if ((dt[3] != 255) && (dt[3] != 0))
   {
      sb->append(_T('.'));
      sb->append(static_cast<uint32_t>(dt[3]), _T("%02u"));
   }
}

/**
 * Append text form of value
 */
void BACnetValue::appendText(StringBuffer *sb) const
{
   switch(m_type)
   {
      case BACnetValueType::NULL_VALUE:
         sb->append(_T("null"));
         break;
      case BACnetValueType::BOOLEAN:
         sb->append(m_value.b ? _T('1') : _T('0'));
         break;
      case BACnetValueType::UNSIGNED:
      case BACnetValueType::ENUMERATED:
         sb->append(m_value.u);
         break;
      case BACnetValueType::SIGNED:
         sb->append(m_value.i);
         break;
      case BACnetValueType::REAL:
         sb->append(m_value.d, _T("%.7g"));
         break;
      case BACnetValueType::DOUBLE:
         sb->append(m_value.d, _T("%.15g"));
         break;
      case BACnetValueType::OCTET_STRING:
         sb->appendAsHexString(m_data, m_dataSize);
         break;
      case BACnetValueType::CHARACTER_STRING:
         sb->appendUtf8String(reinterpret_cast<const char*>(m_data), m_dataSize);
         break;
      case BACnetValueType::BIT_STRING:
         if (getBitCount() <= 64)
         {
            sb->append(getAsUInt64());
         }
         else
         {
            size_t count = getBitCount();
            for(size_t i = 0; i < count; i++)
               sb->append(getBit(i) ? _T('1') : _T('0'));
         }
         break;
      case BACnetValueType::DATE:
         appendDate(sb, m_value.dt);
         break;
      case BACnetValueType::TIME:
         appendTime(sb, m_value.dt);
         break;
      case BACnetValueType::OBJECT_ID:
         sb->append(BACnetObjectId(m_value.oid.type, m_value.oid.instance).toString());
         break;
      case BACnetValueType::CONTEXT:
         sb->append(_T('['));
         sb->append(static_cast<uint32_t>(m_tag));
         sb->append(_T(']'));
         sb->appendAsHexString(m_data, m_dataSize);
         break;
      case BACnetValueType::CONSTRUCTED:
         sb->append(_T('['));
         sb->append(static_cast<uint32_t>(m_tag));
         sb->append(_T("]{"));
         for(int i = 0; i < m_elements->size(); i++)
         {
            if (i > 0)
               sb->append(_T(','));
            m_elements->get(i)->appendText(sb);
         }
         sb->append(_T('}'));
         break;
      case BACnetValueType::LIST:
         for(int i = 0; i < m_elements->size(); i++)
         {
            if (i > 0)
               sb->append(_T(','));
            m_elements->get(i)->appendText(sb);
         }
         break;
   }
}

/**
 * Get text form of value
 */
String BACnetValue::toString() const
{
   StringBuffer sb;
   appendText(&sb);
   return sb;
}
