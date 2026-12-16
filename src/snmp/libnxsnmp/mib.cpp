/* 
** NetXMS - Network Management System
** SNMP support library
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
** File: mib.cpp
**
**/

#include "libnxsnmp.h"
#include <algorithm>

/**
 * Default constructor for SNMP_MIBObject
 */
SNMP_MIBObject::SNMP_MIBObject()
{
   initialize();

   m_dwOID = 0;
   m_name = nullptr;
   m_description = nullptr;
   m_textualConvention = nullptr;
   m_displayHint = nullptr;
   m_enumValues = nullptr;
   m_index = nullptr;
   m_iStatus = -1;
   m_iAccess = -1;
   m_iType = -1;
}

/**
 * Construct object with all data
 */
SNMP_MIBObject::SNMP_MIBObject(uint32_t oid, const char *name, int type, int status, int access,
      const char *description, const char *textualConvention, const char *displayHint, const char *index,
      const char *enumValues)
{
   initialize();

   m_dwOID = oid;
   m_name = MemCopyStringA(name);
   m_description = MemCopyStringA(description);
   m_textualConvention = MemCopyStringA(textualConvention);
   m_displayHint = MemCopyStringA(displayHint);
   m_enumValues = MemCopyStringA(enumValues);
   m_index = MemCopyStringA(index);
   m_iStatus = status;
   m_iAccess = access;
   m_iType = type;
}

/**
 * Construct object with only ID and name
 */
SNMP_MIBObject::SNMP_MIBObject(uint32_t oid, const char *name)
{
   initialize();

   m_dwOID = oid;
   m_name = MemCopyStringA(name);
   m_description = nullptr;
   m_textualConvention = nullptr;
   m_displayHint = nullptr;
   m_enumValues = nullptr;
   m_index = nullptr;
   m_iStatus = -1;
   m_iAccess = -1;
   m_iType = -1;
}

/**
 * Common initialization
 */
void SNMP_MIBObject::initialize()
{
   m_pParent = nullptr;
   m_pNext = nullptr;
   m_pPrev = nullptr;
   m_pFirst = nullptr;
   m_pLast = nullptr;
}

/**
 * Destructor
 */
SNMP_MIBObject::~SNMP_MIBObject()
{
   SNMP_MIBObject *pCurr, *pNext;
   for(pCurr = m_pFirst; pCurr != nullptr; pCurr = pNext)
   {
      pNext = pCurr->getNext();
      delete pCurr;
   }
   MemFree(m_name);
   MemFree(m_description);
   MemFree(m_textualConvention);
   MemFree(m_displayHint);
   MemFree(m_enumValues);
   MemFree(m_index);
}

/**
 * Add child object
 */
void SNMP_MIBObject::addChild(SNMP_MIBObject *pObject)
{
   if (m_pLast == nullptr)
   {
      m_pFirst = m_pLast = pObject;
   }
   else
   {
      m_pLast->m_pNext = pObject;
      pObject->m_pPrev = m_pLast;
      pObject->m_pNext = nullptr;
      m_pLast = pObject;
   }
   pObject->setParent(this);
}

/**
 * Find child object by OID
 */
SNMP_MIBObject *SNMP_MIBObject::findChildByID(uint32_t oid)
{
   for(SNMP_MIBObject *curr = m_pFirst; curr != nullptr; curr = curr->getNext())
      if (curr->m_dwOID == oid)
         return curr;
   return nullptr;
}

/**
 * Sort children of this object and all its descendants by name (case-insensitive),
 * then by object ID for children with same or no name
 */
void SNMP_MIBObject::sortChildren()
{
   if (m_pFirst == nullptr)
      return;

   Buffer<SNMP_MIBObject*, 256> children;
   size_t count = 0;
   for(SNMP_MIBObject *curr = m_pFirst; curr != nullptr; curr = curr->m_pNext)
      count++;
   children.reserve(count);
   count = 0;
   for(SNMP_MIBObject *curr = m_pFirst; curr != nullptr; curr = curr->m_pNext)
   {
      children[count++] = curr;
      curr->sortChildren();
   }

   std::sort(children.buffer(), children.buffer() + count,
      [] (const SNMP_MIBObject *a, const SNMP_MIBObject *b) -> bool
      {
         int rc = stricmp(CHECK_NULL_EX_A(a->m_name), CHECK_NULL_EX_A(b->m_name));
         return (rc != 0) ? (rc < 0) : (a->m_dwOID < b->m_dwOID);
      });

   m_pFirst = children[0];
   m_pLast = children[count - 1];
   for(size_t i = 0; i < count; i++)
   {
      children[i]->m_pPrev = (i > 0) ? children[i - 1] : nullptr;
      children[i]->m_pNext = (i < count - 1) ? children[i + 1] : nullptr;
   }
}

/**
 * Set information
 */
void SNMP_MIBObject::setInfo(int type, int status, int access, const char *description,
      const char *textualConvention, const char *displayHint, const char *index,
      const char *enumValues)
{
   MemFree(m_description);
   MemFree(m_textualConvention);
   MemFree(m_displayHint);
   MemFree(m_enumValues);
   MemFree(m_index);
   m_iType = type;
   m_iStatus = status;
   m_iAccess = access;
   m_description = MemCopyStringA(description);
   m_textualConvention = MemCopyStringA(textualConvention);
   m_displayHint = MemCopyStringA(displayHint);
   m_enumValues = MemCopyStringA(enumValues);
   m_index = MemCopyStringA(index);
}

/**
 * Print MIB subtree
 */
void SNMP_MIBObject::print(int nIndent) const
{
   if ((nIndent == 0) && (m_name == nullptr) && (m_dwOID == 0))
      _tprintf(_T("[root]\n"));
   else
      _tprintf(_T("%*s%hs(%u)\n"), nIndent, _T(""), CHECK_NULL_EX_A(m_name), m_dwOID);

   for(SNMP_MIBObject *curr = m_pFirst; curr != nullptr; curr = curr->getNext())
      curr->print(nIndent + 2);
}

/**
 * Write UTF-8 string to file
 */
static void WriteStringToFile(ZFile *file, const char *str)
{
   size_t len = strlen(str);
   uint16_t nlen = htons(static_cast<uint16_t>(len));
   file->write(&nlen, 2);
   file->write(str, len);
}

/**
 * Write object to file
 */
void SNMP_MIBObject::writeToFile(ZFile *file, uint32_t flags)
{
   SNMP_MIBObject *pCurr;

   file->writeByte(MIB_TAG_OBJECT);

   // Object name
   file->writeByte(MIB_TAG_NAME);
   WriteStringToFile(file, CHECK_NULL_EX_A(m_name));
   file->writeByte(MIB_TAG_NAME | MIB_END_OF_TAG);

   // Object ID
   if (m_dwOID < 256)
   {
      file->writeByte(MIB_TAG_BYTE_OID);
      file->writeByte((int)m_dwOID);
      file->writeByte(MIB_TAG_BYTE_OID | MIB_END_OF_TAG);
   }
   else if (m_dwOID < 65536)
   {
      file->writeByte(MIB_TAG_WORD_OID);
      uint16_t temp = htons((WORD)m_dwOID);
      file->write(&temp, 2);
      file->writeByte(MIB_TAG_WORD_OID | MIB_END_OF_TAG);
   }
   else
   {
      file->writeByte(MIB_TAG_UINT32_OID);
      uint32_t temp = htonl(m_dwOID);
      file->write(&temp, 4);
      file->writeByte(MIB_TAG_UINT32_OID | MIB_END_OF_TAG);
   }

   // Object status
   file->writeByte(MIB_TAG_STATUS);
   file->writeByte(m_iStatus);
   file->writeByte(MIB_TAG_STATUS | MIB_END_OF_TAG);

   // Object access
   file->writeByte(MIB_TAG_ACCESS);
   file->writeByte(m_iAccess);
   file->writeByte(MIB_TAG_ACCESS | MIB_END_OF_TAG);

   // Object type
   file->writeByte(MIB_TAG_TYPE);
   file->writeByte(m_iType);
   file->writeByte(MIB_TAG_TYPE | MIB_END_OF_TAG);

   // Object description
   if (!(flags & SMT_SKIP_DESCRIPTIONS))
   {
      file->writeByte(MIB_TAG_DESCRIPTION);
      WriteStringToFile(file, CHECK_NULL_EX_A(m_description));
      file->writeByte(MIB_TAG_DESCRIPTION | MIB_END_OF_TAG);

      if (m_textualConvention != nullptr)
      {
         file->writeByte(MIB_TAG_TEXTUAL_CONVENTION);
         WriteStringToFile(file, m_textualConvention);
         file->writeByte(MIB_TAG_TEXTUAL_CONVENTION | MIB_END_OF_TAG);
      }

      if (m_displayHint != nullptr)
      {
         file->writeByte(MIB_TAG_DISPLAY_HINT);
         WriteStringToFile(file, m_displayHint);
         file->writeByte(MIB_TAG_DISPLAY_HINT | MIB_END_OF_TAG);
      }

      if (m_enumValues != nullptr)
      {
         file->writeByte(MIB_TAG_ENUM_VALUES);
         WriteStringToFile(file, m_enumValues);
         file->writeByte(MIB_TAG_ENUM_VALUES | MIB_END_OF_TAG);
      }
   }

   if (m_index != nullptr)
   {
      file->writeByte(MIB_TAG_INDEX);
      WriteStringToFile(file, m_index);
      file->writeByte(MIB_TAG_INDEX | MIB_END_OF_TAG);
   }

   // Save children
   for(pCurr = m_pFirst; pCurr != nullptr; pCurr = pCurr->getNext())
      pCurr->writeToFile(file, flags);

   file->writeByte(MIB_TAG_OBJECT | MIB_END_OF_TAG);
}

/**
 * Save MIB tree to file
 */
uint32_t LIBNXSNMP_EXPORTABLE SnmpSaveMIBTree(const TCHAR *fileName, SNMP_MIBObject *root, uint32_t flags)
{
   FILE *file = _tfopen(fileName, _T("wb"));
   if (file == nullptr)
      return SNMP_ERR_FILE_IO;

   SNMP_MIB_HEADER header;
   memcpy(header.chMagic, MIB_FILE_MAGIC, 6);
   header.bVersion = MIB_FILE_VERSION;
   header.bHeaderSize = sizeof(SNMP_MIB_HEADER);
   header.flags = htons((WORD)flags);
   header.dwTimeStamp = htonl((UINT32)time(nullptr));
   memset(header.bReserved, 0, sizeof(header.bReserved));
   fwrite(&header, sizeof(SNMP_MIB_HEADER), 1, file);
   ZFile zfile(file, flags & SMT_COMPRESS_DATA, true);
   root->writeToFile(&zfile, flags);
   zfile.close();
   return SNMP_ERR_SUCCESS;
}

/**
 * Read UTF-8 string from file
 */
static char *ReadStringFromFile(ZFile *file)
{
   uint16_t len;
   file->read(&len, 2);
   len = ntohs(len);
   if (len == 0)
      return nullptr;

   char *str = MemAllocStringA(len + 1);
   file->read(str, len);
   str[len] = 0;
   return str;
}

/**
 * Read object from file
 */
#define CHECK_NEXT_TAG(x) { ch = file->readByte(); if (ch != (x)) nState--; }

bool SNMP_MIBObject::readFromFile(ZFile *file)
{
   int ch, nState = 0;
   uint16_t wTmp;
   uint32_t dwTmp;
   SNMP_MIBObject *pObject;

   while(nState == 0)
   {
      ch = file->readByte();
      switch(ch)
      {
         case (MIB_TAG_OBJECT | MIB_END_OF_TAG):
            nState++;
            break;
         case MIB_TAG_BYTE_OID:
            m_dwOID = (UINT32)file->readByte();
            CHECK_NEXT_TAG(MIB_TAG_BYTE_OID | MIB_END_OF_TAG);
            break;
         case MIB_TAG_WORD_OID:
            file->read(&wTmp, 2);
            m_dwOID = (UINT32)ntohs(wTmp);
            CHECK_NEXT_TAG(MIB_TAG_WORD_OID | MIB_END_OF_TAG);
            break;
         case MIB_TAG_UINT32_OID:
            file->read(&dwTmp, 4);
            m_dwOID = ntohl(dwTmp);
            CHECK_NEXT_TAG(MIB_TAG_UINT32_OID | MIB_END_OF_TAG);
            break;
         case MIB_TAG_NAME:
            MemFree(m_name);
            m_name = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_NAME | MIB_END_OF_TAG);
            break;
         case MIB_TAG_DESCRIPTION:
            MemFree(m_description);
            m_description = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_DESCRIPTION | MIB_END_OF_TAG);
            break;
			case MIB_TAG_TEXTUAL_CONVENTION:
				MemFree(m_textualConvention);
            m_textualConvention = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_TEXTUAL_CONVENTION | MIB_END_OF_TAG);
            break;
         case MIB_TAG_INDEX:
            MemFree(m_index);
            m_index = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_INDEX | MIB_END_OF_TAG);
            break;
         case MIB_TAG_DISPLAY_HINT:
            MemFree(m_displayHint);
            m_displayHint = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_DISPLAY_HINT | MIB_END_OF_TAG);
            break;
         case MIB_TAG_ENUM_VALUES:
            MemFree(m_enumValues);
            m_enumValues = ReadStringFromFile(file);
            CHECK_NEXT_TAG(MIB_TAG_ENUM_VALUES | MIB_END_OF_TAG);
            break;
         case MIB_TAG_TYPE:
            m_iType = file->readByte();
            CHECK_NEXT_TAG(MIB_TAG_TYPE | MIB_END_OF_TAG);
            break;
         case MIB_TAG_STATUS:
            m_iStatus = file->readByte();
            CHECK_NEXT_TAG(MIB_TAG_STATUS | MIB_END_OF_TAG);
            break;
         case MIB_TAG_ACCESS:
            m_iAccess = file->readByte();
            CHECK_NEXT_TAG(MIB_TAG_ACCESS | MIB_END_OF_TAG);
            break;
         case MIB_TAG_OBJECT:
            pObject = new SNMP_MIBObject;
            if (pObject->readFromFile(file))
            {
               addChild(pObject);
            }
            else
            {
               delete pObject;
               nState--;   // Stop reading
            }
            break;
         default:
            nState--;   // error
            break;
      }
   }
   return nState == 1;
}

/**
 * Load MIB tree from file
 */
uint32_t LIBNXSNMP_EXPORTABLE SnmpLoadMIBTree(const TCHAR *pszFile, SNMP_MIBObject **ppRoot)
{
   uint32_t rc = SNMP_ERR_SUCCESS;
   FILE *fp = _tfopen(pszFile, _T("rb"));
   if (fp != nullptr)
   {
      SNMP_MIB_HEADER header;
      if (fread(&header, 1, sizeof(SNMP_MIB_HEADER), fp) == sizeof(SNMP_MIB_HEADER))
      {
         if (!memcmp(header.chMagic, MIB_FILE_MAGIC, 6))
         {
            header.flags = ntohs(header.flags);
            fseek(fp, header.bHeaderSize, SEEK_SET);
            ZFile *pZFile = new ZFile(fp, header.flags & SMT_COMPRESS_DATA, FALSE);
            if (pZFile->readByte() == MIB_TAG_OBJECT)
            {
               *ppRoot = new SNMP_MIBObject;
               if ((*ppRoot)->readFromFile(pZFile))
               {
                  (*ppRoot)->sortChildren();
               }
               else
               {
                  delete *ppRoot;
                  rc = SNMP_ERR_BAD_FILE_DATA;
               }
            }
            else
            {
               rc = SNMP_ERR_BAD_FILE_DATA;
            }
            pZFile->close();
            delete pZFile;
         }
         else
         {
            rc = SNMP_ERR_BAD_FILE_HEADER;
            fclose(fp);
         }
      }
      else
      {
         rc = SNMP_ERR_BAD_FILE_HEADER;
         fclose(fp);
      }
   }
   else
   {
      rc = SNMP_ERR_FILE_IO;
   }
   return rc;
}

/**
 * Find MIB object by full OID path
 */
SNMP_MIBObject LIBNXSNMP_EXPORTABLE *SnmpFindMIBObjectByOID(SNMP_MIBObject *root, const SNMP_ObjectId& oid)
{
   if (root == nullptr)
      return nullptr;

   SNMP_MIBObject *curr = root;
   for (size_t i = 0; i < oid.length(); i++)
   {
      SNMP_MIBObject *child = curr->findChildByID(oid.value()[i]);
      if (child == nullptr)
         return (i > 0) ? curr : nullptr;  // Return last matching object, or null if no match
      curr = child;
   }
   return curr;
}

/**
 * Get timestamp from saved MIB tree
 */
uint32_t LIBNXSNMP_EXPORTABLE SnmpGetMIBTreeTimestamp(const TCHAR *pszFile, uint32_t *timestamp)
{
   FILE *fp = _tfopen(pszFile, _T("rb"));
   if (fp == nullptr)
      return SNMP_ERR_FILE_IO;

   uint32_t rc = SNMP_ERR_SUCCESS;
   SNMP_MIB_HEADER header;
   if (fread(&header, 1, sizeof(SNMP_MIB_HEADER), fp) == sizeof(SNMP_MIB_HEADER))
   {
      if (!memcmp(header.chMagic, MIB_FILE_MAGIC, 6))
      {
         *timestamp = ntohl(header.dwTimeStamp);
      }
      else
      {
         rc = SNMP_ERR_BAD_FILE_HEADER;
      }
   }
   else
   {
      rc = SNMP_ERR_BAD_FILE_HEADER;
   }
   fclose(fp);
   return rc;
}
