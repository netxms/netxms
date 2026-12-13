/*
** NetXMS - Network Management System
** NetXMS Foundation Library
** Copyright (C) 2003-2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published
** by the Free Software Foundation; either version 3 of the License, or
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
** File: zipreader.cpp
**
**/

#include "libnetxms.h"
#include <nxzip.h>
#include <nxcrypto.h>
#include <zlib.h>
#include <set>
#include <algorithm>

#define IO_BUFFER_SIZE              65536

#define SIGNATURE_LOCAL_HEADER      0x04034B50
#define SIGNATURE_DIRECTORY_ENTRY   0x02014B50
#define SIGNATURE_END_OF_DIRECTORY  0x06054B50
#define SIGNATURE_ZIP64_END         0x06064B50
#define SIGNATURE_ZIP64_LOCATOR     0x07064B50

#define LOCAL_HEADER_SIZE           30
#define DIRECTORY_ENTRY_SIZE        46
#define END_OF_DIRECTORY_SIZE       22
#define ZIP64_END_SIZE              56
#define ZIP64_LOCATOR_SIZE          20
#define MAX_COMMENT_SIZE            65535

#define ZIP_FLAG_ENCRYPTED          0x0001
#define ZIP_FLAG_DATA_DESCRIPTOR    0x0008
#define ZIP_FLAG_PATCHED_DATA       0x0020
#define ZIP_FLAG_STRONG_ENCRYPTION  0x0040
#define ZIP_FLAG_MASKED_HEADERS     0x2000
#define ZIP_UNSUPPORTED_FLAGS       (ZIP_FLAG_ENCRYPTED | ZIP_FLAG_PATCHED_DATA | ZIP_FLAG_STRONG_ENCRYPTION | ZIP_FLAG_MASKED_HEADERS)

#define ZIP_METHOD_STORED           0
#define ZIP_METHOD_DEFLATE          8

#define ZIP_EXTRA_ZIP64             0x0001

/**
 * Read little-endian 16 bit integer
 */
static inline uint16_t ReadU16(const BYTE *p)
{
   return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

/**
 * Read little-endian 32 bit integer
 */
static inline uint32_t ReadU32(const BYTE *p)
{
   return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

/**
 * Read little-endian 64 bit integer
 */
static inline uint64_t ReadU64(const BYTE *p)
{
   return static_cast<uint64_t>(ReadU32(p)) | (static_cast<uint64_t>(ReadU32(p + 4)) << 32);
}

/**
 * Seek to absolute position in file (64 bit)
 */
static inline bool SeekTo(int fd, uint64_t position)
{
#ifdef _WIN32
   return _lseeki64(fd, static_cast<int64_t>(position), SEEK_SET) == static_cast<int64_t>(position);
#else
   return lseek(fd, static_cast<off_t>(position), SEEK_SET) == static_cast<off_t>(position);
#endif
}

/**
 * Get size of open file (64 bit). Returns -1 on error.
 */
static inline int64_t GetFileSize(int fd)
{
#ifdef _WIN32
   return _lseeki64(fd, 0, SEEK_END);
#else
   return static_cast<int64_t>(lseek(fd, 0, SEEK_END));
#endif
}

/**
 * Read sizes and offset that do not fit into 32 bit fields from ZIP64 extended information. Extra field block is
 * a sequence of (ID, size, data) records; ZIP64 record has 64 bit values only for the fields set to 0xFFFFFFFF in
 * the header, in fixed order. Returns false if block is malformed or ZIP64 record does not have a value that is needed.
 */
static bool ReadZip64Extra(const BYTE *extra, size_t extraSize, uint64_t *uncompressedSize, uint64_t *compressedSize, uint64_t *localHeaderOffset)
{
   bool needUncompressedSize = (*uncompressedSize == 0xFFFFFFFF);
   bool needCompressedSize = (*compressedSize == 0xFFFFFFFF);
   bool needOffset = (localHeaderOffset != nullptr) && (*localHeaderOffset == 0xFFFFFFFF);
   bool found = false;

   size_t pos = 0;
   while(pos < extraSize)
   {
      if (extraSize - pos < 4)
         return false;
      uint16_t id = ReadU16(extra + pos);
      size_t size = ReadU16(extra + pos + 2);
      pos += 4;
      if (extraSize - pos < size)
         return false;

      if (id == ZIP_EXTRA_ZIP64)
      {
         if (found)
            return false;
         found = true;

         const BYTE *p = extra + pos;
         size_t left = size;
         if (needUncompressedSize)
         {
            if (left < 8)
               return false;
            *uncompressedSize = ReadU64(p);
            p += 8;
            left -= 8;
         }
         if (needCompressedSize)
         {
            if (left < 8)
               return false;
            *compressedSize = ReadU64(p);
            p += 8;
            left -= 8;
         }
         if (needOffset)
         {
            if (left < 8)
               return false;
            *localHeaderOffset = ReadU64(p);
         }
      }
      pos += size;
   }
   return found || !(needUncompressedSize || needCompressedSize || needOffset);
}

/**
 * Constructor
 */
ZipArchiveReader::ZipArchiveReader()
{
   m_fd = -1;
   m_directoryOffset = 0;
   m_errorText = _T("");
}

/**
 * Destructor
 */
ZipArchiveReader::~ZipArchiveReader()
{
   close();
}

/**
 * Open archive and read its central directory. Returns false if file cannot be read or is not an archive
 * this reader accepts.
 */
bool ZipArchiveReader::open(const TCHAR *fileName)
{
   close();
   m_errorText = _T("");

   m_fd = _topen(fileName, O_RDONLY | O_BINARY);
   if (m_fd == -1)
   {
      m_errorText = _T("cannot open file");
      return false;
   }

   if (!readDirectory())
   {
      close();
      return false;
   }
   return true;
}

/**
 * Close archive
 */
void ZipArchiveReader::close()
{
   if (m_fd != -1)
   {
      _close(m_fd);
      m_fd = -1;
   }
   m_entries.clear();
   m_directoryOffset = 0;
}

/**
 * Read exactly given number of bytes at given position
 */
bool ZipArchiveReader::readAt(uint64_t offset, void *buffer, size_t size)
{
   if (!SeekTo(m_fd, offset))
      return false;

   BYTE *p = static_cast<BYTE*>(buffer);
   while(size > 0)
   {
      int bytes = _read(m_fd, p, static_cast<unsigned int>(std::min(size, static_cast<size_t>(0x40000000))));
      if (bytes <= 0)
         return false;
      p += bytes;
      size -= bytes;
   }
   return true;
}

/**
 * Locate and read central directory
 */
bool ZipArchiveReader::readDirectory()
{
   int64_t fileSize = GetFileSize(m_fd);
   if (fileSize < END_OF_DIRECTORY_SIZE)
   {
      m_errorText = _T("file is too short to be ZIP archive");
      return false;
   }

   // End of central directory record is the last thing in the file and can be followed only by its own comment
   size_t tailSize = static_cast<size_t>(std::min(fileSize, static_cast<int64_t>(END_OF_DIRECTORY_SIZE + MAX_COMMENT_SIZE)));
   Buffer<BYTE, 4096> tailBuffer(tailSize);
   BYTE *tail = tailBuffer;
   uint64_t tailOffset = static_cast<uint64_t>(fileSize) - tailSize;
   if (!readAt(tailOffset, tail, tailSize))
   {
      m_errorText = _T("read error");
      return false;
   }

   const BYTE *end = nullptr;
   for(size_t i = tailSize - END_OF_DIRECTORY_SIZE + 1; i-- > 0;)
   {
      if ((ReadU32(tail + i) == SIGNATURE_END_OF_DIRECTORY) && (static_cast<size_t>(ReadU16(tail + i + 20)) == tailSize - i - END_OF_DIRECTORY_SIZE))
      {
         end = tail + i;
         break;
      }
   }
   if (end == nullptr)
   {
      m_errorText = _T("end of central directory record not found");
      return false;
   }

   uint64_t directoryEnd = tailOffset + (end - tail);
   uint64_t diskNumber = ReadU16(end + 4);
   uint64_t directoryDisk = ReadU16(end + 6);
   uint64_t entryCountOnDisk = ReadU16(end + 8);
   uint64_t entryCount = ReadU16(end + 10);
   uint64_t directorySize = ReadU32(end + 12);
   uint64_t directoryOffset = ReadU32(end + 16);

   if ((diskNumber == 0xFFFF) || (directoryDisk == 0xFFFF) || (entryCountOnDisk == 0xFFFF) || (entryCount == 0xFFFF) ||
       (directorySize == 0xFFFFFFFF) || (directoryOffset == 0xFFFFFFFF))
   {
      // ZIP64: locator precedes end of central directory record, ZIP64 end of central directory record precedes locator
      BYTE locator[ZIP64_LOCATOR_SIZE];
      if ((directoryEnd < ZIP64_LOCATOR_SIZE + ZIP64_END_SIZE) || !readAt(directoryEnd - ZIP64_LOCATOR_SIZE, locator, ZIP64_LOCATOR_SIZE) ||
          (ReadU32(locator) != SIGNATURE_ZIP64_LOCATOR))
      {
         m_errorText = _T("ZIP64 end of central directory locator not found");
         return false;
      }
      uint64_t zip64EndOffset = ReadU64(locator + 8);
      if ((ReadU32(locator + 4) != 0) || (ReadU32(locator + 16) > 1))
      {
         m_errorText = _T("multi-part archives are not supported");
         return false;
      }

      BYTE zip64End[ZIP64_END_SIZE];
      if ((zip64EndOffset > directoryEnd - ZIP64_LOCATOR_SIZE - ZIP64_END_SIZE) || !readAt(zip64EndOffset, zip64End, ZIP64_END_SIZE) ||
          (ReadU32(zip64End) != SIGNATURE_ZIP64_END) ||
          (ReadU64(zip64End + 4) != directoryEnd - ZIP64_LOCATOR_SIZE - zip64EndOffset - 12))
      {
         m_errorText = _T("invalid ZIP64 end of central directory record");
         return false;
      }

      diskNumber = ReadU32(zip64End + 16);
      directoryDisk = ReadU32(zip64End + 20);
      entryCountOnDisk = ReadU64(zip64End + 24);
      entryCount = ReadU64(zip64End + 32);
      directorySize = ReadU64(zip64End + 40);
      directoryOffset = ReadU64(zip64End + 48);
      directoryEnd = zip64EndOffset;
   }

   if ((diskNumber != 0) || (directoryDisk != 0) || (entryCountOnDisk != entryCount))
   {
      m_errorText = _T("multi-part archives are not supported");
      return false;
   }

   if ((directoryOffset > directoryEnd) || (directorySize != directoryEnd - directoryOffset))
   {
      m_errorText = _T("central directory is not where end of central directory record says it is");
      return false;
   }

   if ((entryCount > directorySize / DIRECTORY_ENTRY_SIZE) || (entryCount > 0x7FFFFFFF) || (directorySize > 0x7FFFFFFF))
   {
      m_errorText = _T("invalid number of entries in central directory");
      return false;
   }

   m_directoryOffset = directoryOffset;
   if (directorySize == 0)
   {
      // No entries (number of entries cannot be larger than size of the directory allows)
      if (directoryOffset != 0)
      {
         m_errorText = _T("archive has data before first entry");
         return false;
      }
      return true;
   }

   BYTE *directory = MemAllocArrayNoInit<BYTE>(static_cast<size_t>(directorySize));
   bool success = readAt(directoryOffset, directory, static_cast<size_t>(directorySize));
   if (success)
      success = parseDirectory(directory, static_cast<size_t>(directorySize), entryCount);
   else
      m_errorText = _T("read error");
   MemFree(directory);
   return success;
}

/**
 * Parse central directory
 */
bool ZipArchiveReader::parseDirectory(const BYTE *directory, size_t size, uint64_t entryCount)
{
   std::set<std::string> names;
   size_t pos = 0;
   for(uint64_t i = 0; i < entryCount; i++)
   {
      if ((size - pos < DIRECTORY_ENTRY_SIZE) || (ReadU32(directory + pos) != SIGNATURE_DIRECTORY_ENTRY))
      {
         m_errorText = _T("invalid central directory record");
         return false;
      }

      const BYTE *p = directory + pos;
      Entry entry;
      entry.flags = ReadU16(p + 8);
      entry.method = ReadU16(p + 10);
      entry.crc = ReadU32(p + 16);
      entry.compressedSize = ReadU32(p + 20);
      entry.uncompressedSize = ReadU32(p + 24);
      size_t nameLength = ReadU16(p + 28);
      size_t extraLength = ReadU16(p + 30);
      size_t commentLength = ReadU16(p + 32);
      uint16_t diskNumber = ReadU16(p + 34);
      entry.localHeaderOffset = ReadU32(p + 42);
      if (size - pos - DIRECTORY_ENTRY_SIZE < nameLength + extraLength + commentLength)
      {
         m_errorText = _T("invalid central directory record");
         return false;
      }

      if ((entry.flags & ZIP_UNSUPPORTED_FLAGS) != 0)
      {
         m_errorText = _T("encrypted entries are not supported");
         return false;
      }
      if ((entry.method != ZIP_METHOD_STORED) && (entry.method != ZIP_METHOD_DEFLATE))
      {
         m_errorText = _T("unsupported compression method");
         return false;
      }

      const char *name = reinterpret_cast<const char*>(p + DIRECTORY_ENTRY_SIZE);
      if ((nameLength == 0) || (memchr(name, 0, nameLength) != nullptr))
      {
         m_errorText = _T("invalid entry name");
         return false;
      }
      entry.name.assign(name, nameLength);
      if (!names.insert(entry.name).second)
      {
         m_errorText = _T("duplicate entry name");
         return false;
      }

      if (!ReadZip64Extra(p + DIRECTORY_ENTRY_SIZE + nameLength, extraLength, &entry.uncompressedSize, &entry.compressedSize, &entry.localHeaderOffset))
      {
         m_errorText = _T("invalid extra field in central directory record");
         return false;
      }
      if (diskNumber != 0)
      {
         m_errorText = _T("multi-part archives are not supported");
         return false;
      }
      if ((entry.method == ZIP_METHOD_STORED) && (entry.compressedSize != entry.uncompressedSize))
      {
         m_errorText = _T("sizes of stored entry do not match");
         return false;
      }
      if ((entry.localHeaderOffset > m_directoryOffset) || (m_directoryOffset - entry.localHeaderOffset < LOCAL_HEADER_SIZE + nameLength) ||
          (m_directoryOffset - entry.localHeaderOffset - LOCAL_HEADER_SIZE - nameLength < entry.compressedSize))
      {
         m_errorText = _T("entry is outside of the archive");
         return false;
      }

      m_entries.push_back(entry);
      pos += DIRECTORY_ENTRY_SIZE + nameLength + extraLength + commentLength;
   }

   if (pos != size)
   {
      m_errorText = _T("size of central directory does not match number of entries");
      return false;
   }

   // Entries cannot share any part of the archive: in order of their positions, first one starts where the archive
   // starts and each one ends before the next one (central directory for the last one) starts
   std::vector<size_t> order(m_entries.size());
   for(size_t i = 0; i < order.size(); i++)
      order[i] = i;
   std::sort(order.begin(), order.end(),
      [this] (size_t e1, size_t e2) -> bool
      {
         return m_entries[e1].localHeaderOffset < m_entries[e2].localHeaderOffset;
      });
   if (m_entries[order[0]].localHeaderOffset != 0)
   {
      m_errorText = _T("archive has data before first entry");
      return false;
   }
   for(size_t i = 0; i < order.size(); i++)
   {
      Entry& entry = m_entries[order[i]];
      entry.endOffset = (i + 1 < order.size()) ? m_entries[order[i + 1]].localHeaderOffset : m_directoryOffset;
      uint64_t space = entry.endOffset - entry.localHeaderOffset;
      if ((space < LOCAL_HEADER_SIZE + entry.name.size()) || (space - LOCAL_HEADER_SIZE - entry.name.size() < entry.compressedSize))
      {
         m_errorText = _T("entries overlap");
         return false;
      }
   }
   return true;
}

/**
 * Find entry by name. Returns index of the entry or -1 if there is no such entry.
 */
int ZipArchiveReader::findEntry(const char *name) const
{
   for(size_t i = 0; i < m_entries.size(); i++)
      if (m_entries[i].name == name)
         return static_cast<int>(i);
   return -1;
}

/**
 * Get name of entry with given index (nullptr if index is invalid)
 */
const char *ZipArchiveReader::getEntryName(int index) const
{
   return ((index >= 0) && (static_cast<size_t>(index) < m_entries.size())) ? m_entries[index].name.c_str() : nullptr;
}

/**
 * Get uncompressed size of entry with given index (0 if index is invalid)
 */
uint64_t ZipArchiveReader::getEntrySize(int index) const
{
   return ((index >= 0) && (static_cast<size_t>(index) < m_entries.size())) ? m_entries[index].uncompressedSize : 0;
}

/**
 * Check local header of the entry against its central directory record and get position of entry data
 */
bool ZipArchiveReader::locateEntryData(const Entry& entry, uint64_t *dataOffset)
{
   BYTE header[LOCAL_HEADER_SIZE];
   if (!readAt(entry.localHeaderOffset, header, LOCAL_HEADER_SIZE))
   {
      m_errorText = _T("read error");
      return false;
   }

   size_t nameLength = ReadU16(header + 26);
   size_t extraLength = ReadU16(header + 28);
   if ((ReadU32(header) != SIGNATURE_LOCAL_HEADER) || (ReadU16(header + 6) != entry.flags) || (ReadU16(header + 8) != entry.method) ||
       (nameLength != entry.name.size()))
   {
      m_errorText = _T("local header does not match central directory record");
      return false;
   }

   *dataOffset = entry.localHeaderOffset + LOCAL_HEADER_SIZE + nameLength + extraLength;
   if ((*dataOffset > entry.endOffset) || (entry.endOffset - *dataOffset < entry.compressedSize))
   {
      m_errorText = _T("entry data overlaps next entry or central directory");
      return false;
   }

   Buffer<BYTE, 1024> variablePartBuffer(nameLength + extraLength);
   BYTE *variablePart = variablePartBuffer;
   if (!readAt(entry.localHeaderOffset + LOCAL_HEADER_SIZE, variablePart, nameLength + extraLength))
   {
      m_errorText = _T("read error");
      return false;
   }
   if (memcmp(variablePart, entry.name.data(), nameLength) != 0)
   {
      m_errorText = _T("local header does not match central directory record");
      return false;
   }

   // Entry written with data descriptor has no CRC and sizes in local header; what is read is checked
   // against central directory in any case
   if ((entry.flags & ZIP_FLAG_DATA_DESCRIPTOR) == 0)
   {
      uint64_t compressedSize = ReadU32(header + 18);
      uint64_t uncompressedSize = ReadU32(header + 22);
      if (!ReadZip64Extra(variablePart + nameLength, extraLength, &uncompressedSize, &compressedSize, nullptr) ||
          (ReadU32(header + 14) != entry.crc) || (compressedSize != entry.compressedSize) || (uncompressedSize != entry.uncompressedSize))
      {
         m_errorText = _T("local header does not match central directory record");
         return false;
      }
   }
   return true;
}

/**
 * Read content of entry with given index into byte stream. Stream is cleared first and is left empty on failure.
 * Fails without reading anything if entry is larger than given maximum size, and stops as soon as entry data
 * turns out to be larger than its declared size. Size and CRC of what was read are checked against central
 * directory. If digest buffer is provided, it is filled with SHA-256 digest of entry content.
 */
bool ZipArchiveReader::readEntry(int index, uint64_t maxSize, ByteStream *output, BYTE *digest)
{
   output->clear();

   if ((m_fd == -1) || (index < 0) || (static_cast<size_t>(index) >= m_entries.size()))
   {
      m_errorText = _T("invalid entry index");
      return false;
   }

   const Entry& entry = m_entries[index];
   if (entry.uncompressedSize > maxSize)
   {
      m_errorText = _T("entry is larger than allowed");
      return false;
   }

   uint64_t dataOffset;
   if (!locateEntryData(entry, &dataOffset))
      return false;
   if (!SeekTo(m_fd, dataOffset))
   {
      m_errorText = _T("read error");
      return false;
   }

   SHA256_STATE digestState;
   SHA256Init(&digestState);
   uint32_t crc = static_cast<uint32_t>(crc32(0, nullptr, 0));
   uint64_t compressedLeft = entry.compressedSize;
   uint64_t uncompressedSize = 0;
   BYTE *input = MemAllocArrayNoInit<BYTE>(IO_BUFFER_SIZE);
   const TCHAR *errorText = nullptr;

   if (entry.method == ZIP_METHOD_STORED)
   {
      while((compressedLeft > 0) && (errorText == nullptr))
      {
         int bytes = _read(m_fd, input, static_cast<unsigned int>(std::min(compressedLeft, static_cast<uint64_t>(IO_BUFFER_SIZE))));
         if (bytes <= 0)
         {
            errorText = _T("read error");
            break;
         }
         crc = static_cast<uint32_t>(crc32(crc, input, static_cast<uInt>(bytes)));
         SHA256Update(&digestState, input, bytes);
         output->write(input, bytes);
         compressedLeft -= bytes;
         uncompressedSize += bytes;
      }
   }
   else
   {
      z_stream zs;
      memset(&zs, 0, sizeof(zs));
      if (inflateInit2(&zs, -MAX_WBITS) == Z_OK)
      {
         BYTE *inflated = MemAllocArrayNoInit<BYTE>(IO_BUFFER_SIZE);
         bool endOfStream = false;
         while(!endOfStream && (errorText == nullptr))
         {
            if ((zs.avail_in == 0) && (compressedLeft > 0))
            {
               int bytes = _read(m_fd, input, static_cast<unsigned int>(std::min(compressedLeft, static_cast<uint64_t>(IO_BUFFER_SIZE))));
               if (bytes <= 0)
               {
                  errorText = _T("read error");
                  break;
               }
               compressedLeft -= bytes;
               zs.next_in = input;
               zs.avail_in = static_cast<uInt>(bytes);
            }

            zs.next_out = inflated;
            zs.avail_out = IO_BUFFER_SIZE;
            int rc = inflate(&zs, Z_NO_FLUSH);
            if (rc == Z_BUF_ERROR)
            {
               // No progress is possible: all compressed data was consumed and there is no end of stream
               errorText = _T("entry data is truncated");
               break;
            }
            if ((rc != Z_OK) && (rc != Z_STREAM_END))
            {
               errorText = _T("entry data is corrupted");
               break;
            }

            size_t produced = IO_BUFFER_SIZE - zs.avail_out;
            if (produced > entry.uncompressedSize - uncompressedSize)
            {
               errorText = _T("entry data is larger than declared size");
               break;
            }
            if (produced > 0)
            {
               crc = static_cast<uint32_t>(crc32(crc, inflated, static_cast<uInt>(produced)));
               SHA256Update(&digestState, inflated, produced);
               output->write(inflated, produced);
               uncompressedSize += produced;
            }
            endOfStream = (rc == Z_STREAM_END);
         }
         if ((errorText == nullptr) && ((compressedLeft > 0) || (zs.avail_in > 0)))
            errorText = _T("compressed size of entry does not match central directory record");
         inflateEnd(&zs);
         MemFree(inflated);
      }
      else
      {
         errorText = _T("cannot initialize decompression");
      }
   }
   MemFree(input);

   BYTE hash[SHA256_DIGEST_SIZE];
   SHA256Final(&digestState, hash);   // Finalized even on error to release hash context

   if ((errorText == nullptr) && (uncompressedSize != entry.uncompressedSize))
      errorText = _T("size of entry does not match central directory record");
   if ((errorText == nullptr) && (crc != entry.crc))
      errorText = _T("CRC of entry does not match central directory record");
   if (errorText != nullptr)
   {
      output->clear();   // Content that failed the checks is not given to the caller
      m_errorText = errorText;
      return false;
   }

   if (digest != nullptr)
      memcpy(digest, hash, SHA256_DIGEST_SIZE);
   return true;
}
