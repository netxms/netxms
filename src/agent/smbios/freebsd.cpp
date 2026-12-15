/* 
** NetXMS - Network Management System
** SMBIOS reader implementation for FreeBSD
** Copyright (C) 2004-2020 Raden Solutions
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
** File: freebsd.cpp
**/

#include <kenv.h>

/**
 * Scan memory for SMBIOS header
 */
static off_t ScanMemory()
{
   int fd = _open("/dev/mem", O_RDONLY);
   if (fd == -1)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot open /dev/mem (%s)"), _tcserror(errno));
      return -1;
   }

   if (_lseek(fd, 0xF0000, SEEK_SET) == -1)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot seek /dev/mem to beginning of BIOS memory (%s)"), _tcserror(errno));
      close(fd);
      return -1;
   }

   bool found = false;
   off_t offset = 0;
   for(; offset < 0x10000; offset += 16)
   {
      BYTE buffer[16];
      if (_read(fd, buffer, 16) < 16)
         break;
      if (!memcmp(buffer, "_SM_", 4) || !memcmp(buffer, "_SM3_", 5))
      {
         found = true;
	 break;
      }
   }

   _close(fd);
   return found ? offset + 0xF0000 : -1;
}

/**
 * Read SMBIOS tables from physical memory (requires root access)
 */
static BYTE *ReadSMBIOSFromMemory(size_t *size)
{
   off_t offset;
   char addrstr[KENV_MVALLEN + 1];
   if (kenv(KENV_GET, "hint.smbios.0.mem", addrstr, sizeof(addrstr)) > 0)
   {
      offset = static_cast<off_t>(strtoull(addrstr, nullptr, 0));
      nxlog_debug_tag(_T("smbios"), 5, _T("SMBIOS offset obtained from kernel environment: %lld"), static_cast<long long>(offset));
   }
   else
   {
      offset = ScanMemory();
      if (offset == -1)
      {
         nxlog_debug_tag(_T("smbios"), 5, _T("SMBIOS offset not found"));
         return nullptr;
      }
      nxlog_debug_tag(_T("smbios"), 5, _T("SMBIOS offset obtained from memory scan: %lld"), static_cast<long long>(offset));
   }

   int fd = _open("/dev/mem", O_RDONLY);
   if (fd == -1)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot open /dev/mem (%s)"), _tcserror(errno));
      return nullptr;
   }

   if (_lseek(fd, offset, SEEK_SET) == -1)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot seek /dev/mem to offset %lld (%s)"),
            static_cast<long long>(offset), _tcserror(errno));
      _close(fd);
      return nullptr;
   }

   BYTE biosHeader[32];
   if (_read(fd, biosHeader, 32) < 20)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot read at least 20 bytes from /dev/mem at offset %lld (%s)"),
            static_cast<long long>(offset), _tcserror(errno));
      _close(fd);
      return nullptr;
   }

   size_t dataSize;
   if (!memcmp(biosHeader, "_SM_", 4))
   {
      dataSize = *reinterpret_cast<uint16_t*>(&biosHeader[0x16]);
      offset = *reinterpret_cast<uint32_t*>(&biosHeader[0x18]);
   }
   else if (!memcmp(biosHeader, "_SM3_", 5))
   {
      dataSize = *reinterpret_cast<uint32_t*>(&biosHeader[0x0C]);
      offset = *reinterpret_cast<uint64_t*>(&biosHeader[0x10]);
   }
   else
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Invalid SMBIOS signature at offset %lld"), static_cast<long long>(offset));
      _close(fd);
      return nullptr;
   }

   if (_lseek(fd, offset, SEEK_SET) == -1)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot seek /dev/mem to offset %lld (%s)"),
            static_cast<long long>(offset), _tcserror(errno));
      _close(fd);
      return nullptr;
   }

   auto bios = MemAllocArray<BYTE>(dataSize);
   ssize_t bytes = _read(fd, bios, dataSize);
   if (bytes <= 0)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("Cannot read SMBIOS structures from /dev/mem at offset %lld (%s)"),
            static_cast<long long>(offset), _tcserror(errno));
      MemFreeAndNull(bios);
   }
   else
   {
      nxlog_debug_tag(_T("smbios"), 5, _T("Read %lld bytes of SMBIOS tables from /dev/mem"), static_cast<long long>(bytes));
   }
   _close(fd);
   
   *size = bytes;
   return bios;
}

/**
 * Synthetic SMBIOS structure builder
 */
struct SMBIOSStructureBuilder
{
   BYTE fixed[32];
   char strings[1024];
   size_t stringsLength;
   int stringCount;

   SMBIOSStructureBuilder(BYTE type, BYTE length, uint16_t handle)
   {
      memset(fixed, 0, sizeof(fixed));
      fixed[0] = type;
      fixed[1] = length;
      memcpy(&fixed[2], &handle, 2);
      stringsLength = 0;
      stringCount = 0;
   }

   /**
    * Set string field at given offset from kernel environment variable (field is left empty if variable is not set)
    */
   void setString(int offset, const char *variable)
   {
      char value[KENV_MVALLEN + 1];
      if ((kenv(KENV_GET, variable, value, sizeof(value)) <= 0) || (value[0] == 0))
         return;
      size_t len = strlen(value) + 1;
      if (stringsLength + len >= sizeof(strings))
         return;
      memcpy(&strings[stringsLength], value, len);
      stringsLength += len;
      fixed[offset] = static_cast<BYTE>(++stringCount);
   }

   /**
    * Write structure to buffer, returns number of bytes written
    */
   size_t write(BYTE *buffer) const
   {
      memcpy(buffer, fixed, fixed[1]);
      size_t pos = fixed[1];
      memcpy(&buffer[pos], strings, stringsLength);
      pos += stringsLength;
      if (stringCount == 0)
         buffer[pos++] = 0;
      buffer[pos++] = 0;
      return pos;
   }
};

/**
 * Build SMBIOS tables (BIOS, system, and baseboard information) from values that loader places into kernel environment.
 * Used when SMBIOS tables cannot be read from physical memory (when agent is not running as root).
 */
static BYTE *BuildSMBIOSFromKernelEnvironment(size_t *size)
{
   char value[KENV_MVALLEN + 1];
   if (kenv(KENV_GET, "smbios.system.maker", value, sizeof(value)) <= 0)
   {
      nxlog_debug_tag(_T("smbios"), 3, _T("SMBIOS information is not available in kernel environment"));
      return nullptr;
   }

   SMBIOSStructureBuilder bios(0, 0x12, 0);
   bios.setString(0x04, "smbios.bios.vendor");
   bios.setString(0x05, "smbios.bios.version");
   bios.setString(0x08, "smbios.bios.reldate");

   SMBIOSStructureBuilder system(1, 0x1B, 1);
   system.setString(0x04, "smbios.system.maker");
   system.setString(0x05, "smbios.system.product");
   system.setString(0x06, "smbios.system.version");
   system.setString(0x07, "smbios.system.serial");
   system.setString(0x19, "smbios.system.sku");
   system.setString(0x1A, "smbios.system.family");

   // Raw UUID is stored with first three fields in little endian byte order since SMBIOS 2.6,
   // loader formats it accordingly. Earlier versions store all fields in network byte order.
   memset(&system.fixed[0x08], 0xFF, 16);
   uuid_t uuid;
   if ((kenv(KENV_GET, "smbios.system.uuid", value, sizeof(value)) > 0) && (_uuid_parseA(value, uuid) == 0))
   {
      memcpy(&system.fixed[0x08], uuid, 16);
      int major = 0, minor = 0;
      if (kenv(KENV_GET, "smbios.version", value, sizeof(value)) > 0)
         sscanf(value, "%d.%d", &major, &minor);
      if ((major > 2) || ((major == 2) && (minor >= 6)))
      {
         BYTE *u = &system.fixed[0x08];
         std::swap(u[0], u[3]);
         std::swap(u[1], u[2]);
         std::swap(u[4], u[5]);
         std::swap(u[6], u[7]);
      }
   }

   SMBIOSStructureBuilder baseboard(2, 0x0F, 2);
   baseboard.setString(0x04, "smbios.planar.maker");
   baseboard.setString(0x05, "smbios.planar.product");
   baseboard.setString(0x06, "smbios.planar.version");
   baseboard.setString(0x07, "smbios.planar.serial");
   baseboard.setString(0x08, "smbios.planar.tag");

   SMBIOSStructureBuilder end(127, 4, 3);

   BYTE *data = MemAllocArray<BYTE>(4096);
   size_t pos = bios.write(data);
   pos += system.write(&data[pos]);
   pos += baseboard.write(&data[pos]);
   pos += end.write(&data[pos]);
   *size = pos;
   nxlog_debug_tag(_T("smbios"), 5, _T("SMBIOS tables built from kernel environment"));
   return data;
}

/**
 * SMBIOS reader
 */
static BYTE *SMBIOS_Reader(size_t *size)
{
   BYTE *data = ReadSMBIOSFromMemory(size);
   return (data != nullptr) ? data : BuildSMBIOSFromKernelEnvironment(size);
}
