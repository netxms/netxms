#include <nms_common.h>
#include <nms_util.h>
#include <nxzip.h>
#include <testtools.h>
#include <zlib.h>
#include <string>
#include <vector>

/**
 * Read little-endian integer from buffer
 */
static uint64_t ReadLE(const BYTE *p, int bytes)
{
   uint64_t v = 0;
   for(int i = bytes - 1; i >= 0; i--)
      v = (v << 8) | p[i];
   return v;
}

/**
 * Entry as read back from archive
 */
struct ReadEntry
{
   std::string name;
   uint32_t crc;
   uint64_t compressedSize;
   uint64_t uncompressedSize;
   uint64_t localHeaderOffset;
};

/**
 * Parse central directory of archive (non-ZIP64 variant, sufficient for test archives)
 */
static std::vector<ReadEntry> ReadCentralDirectory(const BYTE *archive, size_t size)
{
   std::vector<ReadEntry> entries;
   AssertTrue(size >= 22);
   const BYTE *eocd = archive + size - 22;
   AssertEquals(static_cast<uint32_t>(ReadLE(eocd, 4)), 0x06054B50u);
   uint64_t count = ReadLE(eocd + 10, 2);
   uint64_t directoryOffset = ReadLE(eocd + 16, 4);
   AssertTrue(directoryOffset < size);

   const BYTE *p = archive + directoryOffset;
   for(uint64_t i = 0; i < count; i++)
   {
      AssertEquals(static_cast<uint32_t>(ReadLE(p, 4)), 0x02014B50u);
      ReadEntry e;
      e.crc = static_cast<uint32_t>(ReadLE(p + 16, 4));
      e.compressedSize = ReadLE(p + 20, 4);
      e.uncompressedSize = ReadLE(p + 24, 4);
      uint64_t nameLength = ReadLE(p + 28, 2);
      uint64_t extraLength = ReadLE(p + 30, 2);
      uint64_t commentLength = ReadLE(p + 32, 2);
      e.localHeaderOffset = ReadLE(p + 42, 4);
      e.name.assign(reinterpret_cast<const char*>(p + 46), nameLength);
      entries.push_back(e);
      p += 46 + nameLength + extraLength + commentLength;
   }
   AssertEquals(static_cast<uint64_t>(p - archive), directoryOffset + ReadLE(eocd + 12, 4));
   return entries;
}

/**
 * Inflate entry data and check CRC and size against central directory
 */
static std::string ExtractEntry(const BYTE *archive, const ReadEntry& entry)
{
   const BYTE *header = archive + entry.localHeaderOffset;
   AssertEquals(static_cast<uint32_t>(ReadLE(header, 4)), 0x04034B50u);
   AssertEquals(static_cast<uint32_t>(ReadLE(header + 8, 2)), 8u);   // deflate
   AssertEquals(static_cast<uint32_t>(ReadLE(header + 14, 4)), entry.crc);
   uint64_t nameLength = ReadLE(header + 26, 2);
   uint64_t extraLength = ReadLE(header + 28, 2);
   AssertEquals(nameLength, static_cast<uint64_t>(entry.name.size()));
   AssertEquals(static_cast<int32_t>(memcmp(header + 30, entry.name.data(), nameLength)), 0);

   // ZIP64 extra in local header must carry real sizes
   const BYTE *extra = header + 30 + nameLength;
   AssertEquals(static_cast<uint32_t>(ReadLE(extra, 2)), 1u);
   AssertEquals(ReadLE(extra + 4, 8), entry.uncompressedSize);
   AssertEquals(ReadLE(extra + 12, 8), entry.compressedSize);

   const BYTE *data = extra + extraLength;
   std::string output;
   output.resize(entry.uncompressedSize);

   z_stream zs;
   memset(&zs, 0, sizeof(zs));
   AssertEquals(inflateInit2(&zs, -MAX_WBITS), static_cast<int32_t>(Z_OK));
   zs.next_in = const_cast<Bytef*>(data);
   zs.avail_in = static_cast<uInt>(entry.compressedSize);
   zs.next_out = reinterpret_cast<Bytef*>(&output[0]);
   zs.avail_out = static_cast<uInt>(entry.uncompressedSize);
   int rc = inflate(&zs, Z_FINISH);
   AssertTrue((rc == Z_STREAM_END) || ((rc == Z_BUF_ERROR) && (entry.uncompressedSize == 0)));
   AssertEquals(static_cast<uint64_t>(zs.total_out), entry.uncompressedSize);
   inflateEnd(&zs);

   AssertEquals(static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(output.data()), static_cast<uInt>(output.size()))), entry.crc);
   return output;
}

/**
 * Get name of temporary archive file (buffer of MAX_PATH characters)
 */
static void GetTestFileName(TCHAR *fileName)
{
#ifdef _WIN32
   TCHAR tempDir[MAX_PATH];
   GetTempPath(MAX_PATH, tempDir);
   _sntprintf(fileName, MAX_PATH, _T("%snxtest-%u.zip"), tempDir, static_cast<unsigned int>(GetCurrentProcessId()));
#else
   _sntprintf(fileName, MAX_PATH, _T("/tmp/nxtest-%u.zip"), static_cast<unsigned int>(getpid()));
#endif
}

/**
 * Test ZIP archive writer
 */
void TestZipArchiveWriter()
{
   StartTest(_T("ZipArchiveWriter"));

   TCHAR fileName[MAX_PATH];
   GetTestFileName(fileName);

   std::string largeText;
   for(int i = 0; i < 200000; i++)
   {
      char line[64];
      snprintf(line, sizeof(line), "%d,2026-01-01T00:%02d:00Z,%.3f\n", i, i % 60, i * 0.125);
      largeText.append(line);
   }
   AssertTrue(largeText.size() > 5000000);   // several deflate output buffers

   ZipArchiveWriter writer;
   AssertFalse(writer.isOpen());
   AssertTrue(writer.open(fileName));
   AssertTrue(writer.isOpen());

   AssertTrue(writer.beginEntry("manifest.json"));
   AssertTrue(writer.write("{\"format\":1}"));
   AssertTrue(writer.endEntry());

   AssertTrue(writer.beginEntry("data/values.csv"));
   size_t offset = 0;
   while(offset < largeText.size())
   {
      size_t chunk = std::min(static_cast<size_t>(7777), largeText.size() - offset);
      AssertTrue(writer.write(largeText.data() + offset, chunk));
      offset += chunk;
   }
   AssertTrue(writer.endEntry());

   AssertTrue(writer.beginEntry("empty.txt"));
   BYTE digest[SHA256_DIGEST_SIZE], expectedDigest[SHA256_DIGEST_SIZE];
   AssertFalse(writer.getEntryDigest("empty.txt", digest));   // entry still open
   AssertTrue(writer.endEntry());

   AssertFalse(writer.write("x", 1));   // no open entry
   AssertFalse(writer.endEntry());

   AssertEquals(writer.getEntryCount(), 3);
   AssertTrue(writer.close());

   AssertTrue(writer.getEntryDigest("data/values.csv", digest));
   CalculateSHA256Hash(largeText.data(), largeText.size(), expectedDigest);
   AssertTrue(memcmp(digest, expectedDigest, SHA256_DIGEST_SIZE) == 0);
   AssertTrue(writer.getEntryDigest("empty.txt", digest));
   CalculateSHA256Hash("", 0, expectedDigest);
   AssertTrue(memcmp(digest, expectedDigest, SHA256_DIGEST_SIZE) == 0);
   AssertFalse(writer.getEntryDigest("missing.txt", digest));
   AssertFalse(writer.isOpen());
   AssertFalse(writer.isError());

   size_t archiveSize;
   BYTE *archive = LoadFile(fileName, &archiveSize);
   AssertNotNull(archive);
   AssertEquals(static_cast<uint64_t>(archiveSize), writer.getArchiveSize());

   std::vector<ReadEntry> entries = ReadCentralDirectory(archive, archiveSize);
   AssertEquals(entries.size(), 3);
   AssertEquals(entries[0].name.c_str(), "manifest.json");
   AssertEquals(entries[1].name.c_str(), "data/values.csv");
   AssertEquals(entries[2].name.c_str(), "empty.txt");

   AssertEquals(ExtractEntry(archive, entries[0]).c_str(), "{\"format\":1}");
   AssertTrue(ExtractEntry(archive, entries[1]) == largeText);
   AssertTrue(entries[1].compressedSize < largeText.size() / 2);
   AssertTrue(ExtractEntry(archive, entries[2]).empty());

   MemFree(archive);
   _tremove(fileName);

   // Archive without entries is still valid
   AssertTrue(writer.open(fileName));
   AssertTrue(writer.close());
   archive = LoadFile(fileName, &archiveSize);
   AssertNotNull(archive);
   AssertEquals(archiveSize, 22);
   AssertEquals(ReadCentralDirectory(archive, archiveSize).size(), 0);
   MemFree(archive);
   _tremove(fileName);

   // Entry timestamp set by the caller is recorded as UTC: 2026-10-18 03:00:58
   AssertTrue(writer.open(fileName));
   writer.setEntryTimestamp(1792292458);
   AssertTrue(writer.beginEntry("a.txt"));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.close());
   archive = LoadFile(fileName, &archiveSize);
   AssertNotNull(archive);
   AssertEquals(static_cast<uint32_t>(ReadLE(archive + 10, 2)), static_cast<uint32_t>((3 << 11) | (0 << 5) | 29));
   AssertEquals(static_cast<uint32_t>(ReadLE(archive + 12, 2)), static_cast<uint32_t>(((2026 - 1980) << 9) | (10 << 5) | 18));
   MemFree(archive);
   _tremove(fileName);

   EndTest();
}

/**
 * Append little-endian 16 bit integer
 */
static void Put16(std::vector<BYTE>& out, uint32_t v)
{
   out.push_back(static_cast<BYTE>(v & 0xFF));
   out.push_back(static_cast<BYTE>((v >> 8) & 0xFF));
}

/**
 * Append little-endian 32 bit integer
 */
static void Put32(std::vector<BYTE>& out, uint32_t v)
{
   Put16(out, v & 0xFFFF);
   Put16(out, v >> 16);
}

/**
 * Write little-endian integer into buffer
 */
static void WriteLE(BYTE *p, uint64_t v, int bytes)
{
   for(int i = 0; i < bytes; i++)
   {
      p[i] = static_cast<BYTE>(v & 0xFF);
      v >>= 8;
   }
}

/**
 * Entry of archive built by BuildArchive()
 */
struct RawEntry
{
   const char *name;
   std::string data;
   bool deflate;
   bool dataDescriptor;   // CRC and sizes follow entry data, local header has zeroes instead
};

/**
 * Build archive in the form most tools write it (32 bit sizes and offsets, no extra fields), which ZipArchiveWriter
 * does not produce
 */
static std::vector<BYTE> BuildArchive(const std::vector<RawEntry>& entries, const char *comment = "")
{
   std::vector<BYTE> out;
   std::vector<BYTE> directory;
   for(const RawEntry& e : entries)
   {
      uint32_t crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(e.data.data()), static_cast<uInt>(e.data.size())));
      std::string content;
      if (e.deflate)
      {
         content.resize(e.data.size() + 64);
         z_stream zs;
         memset(&zs, 0, sizeof(zs));
         AssertEquals(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY), static_cast<int32_t>(Z_OK));
         zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(e.data.data()));
         zs.avail_in = static_cast<uInt>(e.data.size());
         zs.next_out = reinterpret_cast<Bytef*>(&content[0]);
         zs.avail_out = static_cast<uInt>(content.size());
         AssertEquals(deflate(&zs, Z_FINISH), static_cast<int32_t>(Z_STREAM_END));
         content.resize(zs.total_out);
         deflateEnd(&zs);
      }
      else
      {
         content = e.data;
      }

      uint32_t flags = e.dataDescriptor ? 0x0008 : 0;
      uint32_t method = e.deflate ? 8 : 0;
      uint32_t nameLength = static_cast<uint32_t>(strlen(e.name));
      uint32_t offset = static_cast<uint32_t>(out.size());

      Put32(out, 0x04034B50);
      Put16(out, 20);
      Put16(out, flags);
      Put16(out, method);
      Put16(out, 0);
      Put16(out, 0x0021);
      Put32(out, e.dataDescriptor ? 0 : crc);
      Put32(out, e.dataDescriptor ? 0 : static_cast<uint32_t>(content.size()));
      Put32(out, e.dataDescriptor ? 0 : static_cast<uint32_t>(e.data.size()));
      Put16(out, nameLength);
      Put16(out, 0);
      out.insert(out.end(), e.name, e.name + nameLength);
      out.insert(out.end(), content.begin(), content.end());
      if (e.dataDescriptor)
      {
         Put32(out, 0x08074B50);
         Put32(out, crc);
         Put32(out, static_cast<uint32_t>(content.size()));
         Put32(out, static_cast<uint32_t>(e.data.size()));
      }

      Put32(directory, 0x02014B50);
      Put16(directory, 20);
      Put16(directory, 20);
      Put16(directory, flags);
      Put16(directory, method);
      Put16(directory, 0);
      Put16(directory, 0x0021);
      Put32(directory, crc);
      Put32(directory, static_cast<uint32_t>(content.size()));
      Put32(directory, static_cast<uint32_t>(e.data.size()));
      Put16(directory, nameLength);
      Put16(directory, 0);
      Put16(directory, 0);
      Put16(directory, 0);
      Put16(directory, 0);
      Put32(directory, 0);
      Put32(directory, offset);
      directory.insert(directory.end(), e.name, e.name + nameLength);
   }

   uint32_t directoryOffset = static_cast<uint32_t>(out.size());
   out.insert(out.end(), directory.begin(), directory.end());
   Put32(out, 0x06054B50);
   Put16(out, 0);
   Put16(out, 0);
   Put16(out, static_cast<uint32_t>(entries.size()));
   Put16(out, static_cast<uint32_t>(entries.size()));
   Put32(out, static_cast<uint32_t>(directory.size()));
   Put32(out, directoryOffset);
   Put16(out, static_cast<uint32_t>(strlen(comment)));
   out.insert(out.end(), comment, comment + strlen(comment));
   return out;
}

/**
 * Find position of n-th record with given signature
 */
static size_t FindRecord(const std::vector<BYTE>& archive, uint32_t signature, int n)
{
   for(size_t i = 0; i + 4 <= archive.size(); i++)
   {
      if ((ReadLE(&archive[i], 4) == signature) && (n-- == 0))
         return i;
   }
   AssertTrueEx(false, _T("Record not found in test archive"));
   return 0;
}

/**
 * Save archive to file and open it with given reader
 */
static bool OpenArchive(ZipArchiveReader& reader, const TCHAR *fileName, const std::vector<BYTE>& archive)
{
   AssertTrue(SaveFile(fileName, archive.data(), archive.size()) == SaveFileStatus::SUCCESS);
   return reader.open(fileName);
}

/**
 * Check that given archive is not accepted, with given reason
 */
static void AssertOpenFails(const TCHAR *fileName, const std::vector<BYTE>& archive, const TCHAR *reason)
{
   ZipArchiveReader reader;
   AssertFalse(OpenArchive(reader, fileName, archive));
   AssertFalse(reader.isOpen());
   AssertEquals(reader.getErrorText(), reason);
}

/**
 * Check that given archive is accepted, but entry with given index cannot be read from it, with given reason
 */
static void AssertReadFails(const TCHAR *fileName, const std::vector<BYTE>& archive, int index, const TCHAR *reason)
{
   ZipArchiveReader reader;
   AssertTrue(OpenArchive(reader, fileName, archive));
   ByteStream content;
   content.write("leftover", 8);
   AssertFalse(reader.readEntry(index, 0x100000, &content));
   AssertEquals(reader.getErrorText(), reason);
   AssertEquals(content.size(), 0);
}

/**
 * Test ZIP archive reader
 */
void TestZipArchiveReader()
{
   TCHAR fileName[MAX_PATH];
   GetTestFileName(fileName);

   StartTest(_T("ZipArchiveReader - archive created by ZipArchiveWriter"));

   std::string largeText;
   for(int i = 0; i < 200000; i++)
   {
      char line[64];
      snprintf(line, sizeof(line), "%d,2026-01-01T00:%02d:00Z,%.3f\n", i, i % 60, i * 0.125);
      largeText.append(line);
   }

   ZipArchiveWriter writer;
   AssertTrue(writer.open(fileName));
   AssertTrue(writer.beginEntry("manifest.json"));
   AssertTrue(writer.write("{\"format\":1}"));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.beginEntry("data/values.csv"));
   AssertTrue(writer.write(largeText));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.beginEntry("empty.txt"));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.close());

   ZipArchiveReader reader;
   AssertFalse(reader.isOpen());
   AssertEquals(reader.getErrorText(), _T(""));
   AssertTrue(reader.open(fileName));
   AssertTrue(reader.isOpen());
   AssertEquals(reader.getEntryCount(), 3);
   AssertEquals(reader.getEntryName(0), "manifest.json");
   AssertEquals(reader.getEntryName(1), "data/values.csv");
   AssertEquals(reader.getEntryName(2), "empty.txt");
   AssertNull(reader.getEntryName(3));
   AssertNull(reader.getEntryName(-1));
   AssertEquals(reader.findEntry("data/values.csv"), 1);
   AssertEquals(reader.findEntry("missing.txt"), -1);
   AssertEquals(reader.getEntrySize(0), static_cast<uint64_t>(12));
   AssertEquals(reader.getEntrySize(1), static_cast<uint64_t>(largeText.size()));
   AssertEquals(reader.getEntrySize(2), static_cast<uint64_t>(0));

   ByteStream content;
   BYTE digest[SHA256_DIGEST_SIZE], expectedDigest[SHA256_DIGEST_SIZE];
   AssertTrue(reader.readEntry(0, 1024, &content, digest));
   AssertEquals(content.size(), 12);
   AssertTrue(memcmp(content.buffer(), "{\"format\":1}", 12) == 0);
   AssertTrue(writer.getEntryDigest("manifest.json", expectedDigest));
   AssertTrue(memcmp(digest, expectedDigest, SHA256_DIGEST_SIZE) == 0);

   AssertTrue(reader.readEntry(1, largeText.size(), &content, digest));
   AssertEquals(static_cast<uint64_t>(content.size()), static_cast<uint64_t>(largeText.size()));
   AssertTrue(memcmp(content.buffer(), largeText.data(), largeText.size()) == 0);
   AssertTrue(writer.getEntryDigest("data/values.csv", expectedDigest));
   AssertTrue(memcmp(digest, expectedDigest, SHA256_DIGEST_SIZE) == 0);

   AssertTrue(reader.readEntry(2, 0, &content));
   AssertEquals(content.size(), 0);

   // Entry larger than the caller allows is not read at all
   AssertFalse(reader.readEntry(1, largeText.size() - 1, &content));
   AssertEquals(reader.getErrorText(), _T("entry is larger than allowed"));
   AssertFalse(reader.readEntry(3, 1024, &content));
   AssertEquals(reader.getErrorText(), _T("invalid entry index"));
   AssertTrue(reader.readEntry(0, 1024, &content));

   reader.close();
   AssertFalse(reader.isOpen());
   AssertEquals(reader.getEntryCount(), 0);
   AssertFalse(reader.readEntry(0, 1024, &content));

   // Archive without entries
   AssertTrue(writer.open(fileName));
   AssertTrue(writer.close());
   AssertTrue(reader.open(fileName));
   AssertEquals(reader.getEntryCount(), 0);
   reader.close();

   // Writer does not check entry names, reader does
   AssertTrue(writer.open(fileName));
   AssertTrue(writer.beginEntry("same.txt"));
   AssertTrue(writer.write("1"));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.beginEntry("same.txt"));
   AssertTrue(writer.write("2"));
   AssertTrue(writer.endEntry());
   AssertTrue(writer.close());
   AssertFalse(reader.open(fileName));
   AssertEquals(reader.getErrorText(), _T("duplicate entry name"));

   _tremove(fileName);
   AssertFalse(reader.open(fileName));
   AssertEquals(reader.getErrorText(), _T("cannot open file"));
   EndTest();

   StartTest(_T("ZipArchiveReader - ZIP64 central directory"));
   AssertTrue(writer.open(fileName));
   for(int i = 0; i < 66000; i++)
   {
      char name[32];
      snprintf(name, sizeof(name), "entries/%d.txt", i);
      AssertTrue(writer.beginEntry(name));
      AssertTrue(writer.write(name));
      AssertTrue(writer.endEntry());
   }
   AssertTrue(writer.close());
   AssertTrue(reader.open(fileName));
   AssertEquals(reader.getEntryCount(), 66000);
   AssertEquals(reader.getEntryName(65999), "entries/65999.txt");
   AssertTrue(reader.readEntry(65999, 1024, &content));
   AssertEquals(content.size(), 17);
   AssertTrue(memcmp(content.buffer(), "entries/65999.txt", 17) == 0);
   AssertTrue(reader.readEntry(reader.findEntry("entries/0.txt"), 1024, &content));
   AssertTrue(memcmp(content.buffer(), "entries/0.txt", 13) == 0);
   reader.close();

   // Number of entries that is ZIP64 marker in end of central directory record
   AssertTrue(writer.open(fileName));
   for(int i = 0; i < 65535; i++)
   {
      char name[32];
      snprintf(name, sizeof(name), "%d", i);
      AssertTrue(writer.beginEntry(name));
      AssertTrue(writer.endEntry());
   }
   AssertTrue(writer.close());
   AssertTrue(reader.open(fileName));
   AssertEquals(reader.getEntryCount(), 65535);
   reader.close();
   EndTest();

   StartTest(_T("ZipArchiveReader - archive in the form other tools write"));
   std::string text;
   for(int i = 0; i < 2000; i++)
      text.append("0123456789 ");
   std::vector<RawEntry> entries;
   entries.push_back({ "a.txt", "stored content", false, false });
   entries.push_back({ "b.txt", text, true, true });
   entries.push_back({ "c.txt", text, true, false });
   const std::vector<BYTE> good = BuildArchive(entries);

   AssertTrue(OpenArchive(reader, fileName, good));
   AssertEquals(reader.getEntryCount(), 3);
   AssertTrue(reader.readEntry(0, 1024, &content, digest));
   AssertEquals(content.size(), 14);
   AssertTrue(memcmp(content.buffer(), "stored content", 14) == 0);
   CalculateSHA256Hash("stored content", 14, expectedDigest);
   AssertTrue(memcmp(digest, expectedDigest, SHA256_DIGEST_SIZE) == 0);
   AssertTrue(reader.readEntry(1, text.size(), &content));
   AssertEquals(static_cast<uint64_t>(content.size()), static_cast<uint64_t>(text.size()));
   AssertTrue(memcmp(content.buffer(), text.data(), text.size()) == 0);
   AssertTrue(reader.readEntry(2, text.size(), &content));
   AssertTrue(memcmp(content.buffer(), text.data(), text.size()) == 0);
   reader.close();

   AssertTrue(OpenArchive(reader, fileName, BuildArchive(entries, "archive comment")));
   AssertEquals(reader.getEntryCount(), 3);
   reader.close();
   EndTest();

   StartTest(_T("ZipArchiveReader - archives that are not accepted"));
   const size_t local0 = FindRecord(good, 0x04034B50, 0);
   const size_t central0 = FindRecord(good, 0x02014B50, 0);
   const size_t central1 = FindRecord(good, 0x02014B50, 1);
   const size_t central2 = FindRecord(good, 0x02014B50, 2);
   const size_t local2 = FindRecord(good, 0x04034B50, 2);
   const size_t end = FindRecord(good, 0x06054B50, 0);

   std::vector<BYTE> bad(4, 'x');
   AssertOpenFails(fileName, bad, _T("file is too short to be ZIP archive"));
   bad.assign(1000, 'x');
   AssertOpenFails(fileName, bad, _T("end of central directory record not found"));

   // Data after end of central directory record, and archive cut short
   bad = good;
   bad.push_back(0);
   AssertOpenFails(fileName, bad, _T("end of central directory record not found"));
   bad = good;
   bad.pop_back();
   AssertOpenFails(fileName, bad, _T("end of central directory record not found"));

   // Data before the archive
   bad = good;
   bad.insert(bad.begin(), 16, 'x');
   AssertOpenFails(fileName, bad, _T("central directory is not where end of central directory record says it is"));
   WriteLE(&bad[end + 16 + 16], central0 + 16, 4);
   WriteLE(&bad[central0 + 16 + 42], local0 + 16, 4);
   WriteLE(&bad[central1 + 16 + 42], FindRecord(good, 0x04034B50, 1) + 16, 4);
   WriteLE(&bad[central2 + 16 + 42], local2 + 16, 4);
   AssertOpenFails(fileName, bad, _T("archive has data before first entry"));

   bad = BuildArchive(std::vector<RawEntry>());
   bad.insert(bad.begin(), 16, 'x');
   WriteLE(&bad[16 + 16], 16, 4);
   AssertOpenFails(fileName, bad, _T("archive has data before first entry"));

   bad = good;
   WriteLE(&bad[end + 4], 1, 2);
   AssertOpenFails(fileName, bad, _T("multi-part archives are not supported"));

   bad = good;
   WriteLE(&bad[end + 8], 4, 2);
   WriteLE(&bad[end + 10], 4, 2);
   AssertOpenFails(fileName, bad, _T("invalid number of entries in central directory"));

   bad = good;
   WriteLE(&bad[end + 8], 2, 2);
   WriteLE(&bad[end + 10], 2, 2);
   AssertOpenFails(fileName, bad, _T("size of central directory does not match number of entries"));

   bad = good;
   WriteLE(&bad[end + 8], 0, 2);
   WriteLE(&bad[end + 10], 0, 2);
   AssertOpenFails(fileName, bad, _T("size of central directory does not match number of entries"));

   bad = good;
   WriteLE(&bad[central1 + 10], 12, 2);   // bzip2
   AssertOpenFails(fileName, bad, _T("unsupported compression method"));

   bad = good;
   WriteLE(&bad[central0 + 8], 0x0001, 2);
   AssertOpenFails(fileName, bad, _T("encrypted entries are not supported"));

   bad = good;
   bad[central0 + 46] = 'b';   // a.txt -> b.txt
   AssertOpenFails(fileName, bad, _T("duplicate entry name"));

   bad = good;
   bad[central0 + 46 + 1] = 0;
   AssertOpenFails(fileName, bad, _T("invalid entry name"));

   bad = good;
   WriteLE(&bad[central0 + 24], 15, 4);
   AssertOpenFails(fileName, bad, _T("sizes of stored entry do not match"));

   bad = good;
   WriteLE(&bad[central2 + 42], central0, 4);
   AssertOpenFails(fileName, bad, _T("entry is outside of the archive"));

   bad = good;
   WriteLE(&bad[central2 + 30], 4, 2);   // extra field that is not there
   AssertOpenFails(fileName, bad, _T("invalid central directory record"));

   // Central directory record and local header that disagree
   bad = good;
   bad[central0 + 46] = 'd';
   AssertReadFails(fileName, bad, 0, _T("local header does not match central directory record"));
   bad = good;
   WriteLE(&bad[local0 + 14], 0x12345678, 4);
   AssertReadFails(fileName, bad, 0, _T("local header does not match central directory record"));
   bad = good;
   WriteLE(&bad[central2 + 24], text.size() - 1, 4);
   AssertReadFails(fileName, bad, 2, _T("local header does not match central directory record"));

   // Entries that share part of the archive
   bad = good;
   WriteLE(&bad[central2 + 42], local0, 4);
   AssertOpenFails(fileName, bad, _T("entries overlap"));
   bad = good;
   WriteLE(&bad[central0 + 20], 100, 4);   // a.txt takes local header of b.txt as part of its content
   WriteLE(&bad[central0 + 24], 100, 4);
   AssertOpenFails(fileName, bad, _T("entries overlap"));
   bad = good;
   WriteLE(&bad[local0 + 28], 8, 2);   // extra field in local header of a.txt moves its content into b.txt
   AssertReadFails(fileName, bad, 0, _T("entry data overlaps next entry or central directory"));

   // Content that does not match what central directory declares
   bad = good;
   WriteLE(&bad[central0 + 16], 0x12345678, 4);
   WriteLE(&bad[local0 + 14], 0x12345678, 4);
   AssertReadFails(fileName, bad, 0, _T("CRC of entry does not match central directory record"));
   bad = good;
   WriteLE(&bad[central1 + 24], text.size() - 1, 4);
   AssertReadFails(fileName, bad, 1, _T("entry data is larger than declared size"));
   bad = good;
   WriteLE(&bad[central2 + 24], 16, 4);
   WriteLE(&bad[local2 + 22], 16, 4);
   AssertReadFails(fileName, bad, 2, _T("entry data is larger than declared size"));
   bad = good;
   WriteLE(&bad[central1 + 24], text.size() + 1, 4);
   AssertReadFails(fileName, bad, 1, _T("size of entry does not match central directory record"));
   bad = good;
   WriteLE(&bad[central1 + 20], ReadLE(&good[central1 + 20], 4) - 1, 4);
   AssertReadFails(fileName, bad, 1, _T("entry data is truncated"));
   bad = good;
   WriteLE(&bad[central1 + 20], ReadLE(&good[central1 + 20], 4) + 4, 4);
   AssertReadFails(fileName, bad, 1, _T("compressed size of entry does not match central directory record"));
   bad = good;
   bad[local2 + 30 + 5] = 0xFF;   // first byte of deflate stream: invalid block type
   AssertReadFails(fileName, bad, 2, _T("entry data is corrupted"));

   // Failed read does not prevent reading of other entries
   AssertTrue(OpenArchive(reader, fileName, bad));
   AssertFalse(reader.readEntry(2, text.size(), &content));
   AssertTrue(reader.readEntry(1, text.size(), &content));
   AssertTrue(memcmp(content.buffer(), text.data(), text.size()) == 0);
   reader.close();

   _tremove(fileName);
   EndTest();
}
