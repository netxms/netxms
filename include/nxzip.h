/*
** NetXMS - Network Management System
** Utility Library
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
** File: nxzip.h
**
**/

#ifndef _nxzip_h_
#define _nxzip_h_

#include <nms_common.h>
#include <nms_util.h>
#include <vector>
#include <string>

/**
 * Streaming ZIP archive writer. Entries are written sequentially: beginEntry(), any number of write() calls,
 * endEntry(). Entry data is deflated on the fly, so entry size does not need to be known in advance.
 * Archive is ZIP64 capable (entries and archives larger than 4 GB, more than 65535 entries).
 * Entry names are UTF-8 with forward slashes as path separators. SHA-256 digest of uncompressed content is
 * calculated for each entry and is available via getEntryDigest() once the entry is finished.
 */
class LIBNETXMS_EXPORTABLE ZipArchiveWriter
{
private:
   struct Entry
   {
      std::string name;
      uint32_t crc;
      uint64_t compressedSize;
      uint64_t uncompressedSize;
      uint64_t localHeaderOffset;
      uint16_t dosTime;
      uint16_t dosDate;
      BYTE sha256[SHA256_DIGEST_SIZE];
   };

   int m_fd;
   uint64_t m_position;
   std::vector<Entry> m_entries;
   bool m_entryOpen;
   bool m_error;
   time_t m_entryTimestamp;   // 0 = current time
   void *m_zstream;        // z_stream*, kept opaque to avoid zlib.h in the header
   BYTE *m_outputBuffer;
   void *m_digestState;    // SHA256_STATE*, kept opaque to avoid nxcrypto.h in the header

   bool writeRaw(const void *data, size_t size);
   bool flushDeflate(int flush);
   bool writeEntryHeader(const Entry& entry);
   bool patchEntryHeader(const Entry& entry);
   bool writeCentralDirectory();

public:
   ZipArchiveWriter();
   ~ZipArchiveWriter();

   bool open(const TCHAR *fileName);
   void setEntryTimestamp(time_t t) { m_entryTimestamp = t; }   // Modification time for entries started after this call (recorded as UTC), 0 = current local time
   bool beginEntry(const char *name);
   bool write(const void *data, size_t size);
   bool write(const char *text) { return write(text, strlen(text)); }
   bool write(const std::string& text) { return write(text.data(), text.size()); }
   bool endEntry();
   bool close();

   bool isOpen() const { return m_fd != -1; }
   bool isError() const { return m_error; }
   int getEntryCount() const { return static_cast<int>(m_entries.size()); }
   uint64_t getArchiveSize() const { return m_position; }
   bool getEntryDigest(const char *name, BYTE *digest) const;
};

/**
 * ZIP archive reader for archives received from outside. It accepts a restricted subset of the format and fails
 * on anything else, so that an archive cannot be read in two different ways:
 *  - entries are located through the central directory only, which has to end exactly where the end of central
 *    directory record starts (no data appended or prepended to the archive);
 *  - archive starts with local header of an entry and entries do not overlap each other or the central directory;
 *  - local header of an entry has to agree with its central directory record (name, flags, method, and also CRC
 *    and sizes unless the entry was written with data descriptor);
 *  - compression method is "stored" or "deflate"; no encryption, no multi-part archives;
 *  - entry names are unique.
 * ZIP64 is supported. Content of an entry is checked against CRC and size from central directory when it is read.
 * Entry names are returned as stored in the archive (UTF-8 for archives created by ZipArchiveWriter).
 */
class LIBNETXMS_EXPORTABLE ZipArchiveReader
{
private:
   struct Entry
   {
      std::string name;
      uint16_t flags;
      uint16_t method;
      uint32_t crc;
      uint64_t compressedSize;
      uint64_t uncompressedSize;
      uint64_t localHeaderOffset;
      uint64_t endOffset;   // Where next entry (central directory for the last one) starts
   };

   int m_fd;
   uint64_t m_directoryOffset;
   std::vector<Entry> m_entries;
   const TCHAR *m_errorText;

   bool readAt(uint64_t offset, void *buffer, size_t size);
   bool readDirectory();
   bool parseDirectory(const BYTE *directory, size_t size, uint64_t entryCount);
   bool locateEntryData(const Entry& entry, uint64_t *dataOffset);

public:
   ZipArchiveReader();
   ~ZipArchiveReader();

   bool open(const TCHAR *fileName);
   void close();

   bool isOpen() const { return m_fd != -1; }
   const TCHAR *getErrorText() const { return m_errorText; }   // Reason of last failure, empty string if there was none

   int getEntryCount() const { return static_cast<int>(m_entries.size()); }
   int findEntry(const char *name) const;
   const char *getEntryName(int index) const;
   uint64_t getEntrySize(int index) const;   // Uncompressed size as declared in central directory

   bool readEntry(int index, uint64_t maxSize, ByteStream *output, BYTE *digest = nullptr);
};

#endif   /* _nxzip_h_ */
