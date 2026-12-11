/*
** NetXMS - Network Management System
** Server Library
** Copyright (C) 2003-2026 Raden Solutions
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
** File: nxbundle.h
**
**/

#ifndef _nxbundle_h_
#define _nxbundle_h_

#include <nxsrvapi.h>
#include <nxcrypto.h>
#include <nxzip.h>

/**
 * Signed bundle: ZIP archive with manifest (manifest.json), Ed25519 signature of the manifest (manifest.sig)
 * and members listed in the manifest with their sizes and SHA-256 digests. Used to deliver vulnerability
 * advisories, their enrichment data and compliance policy packs to the server.
 */

/**
 * Format version of signed bundle supported by this code
 */
#define BUNDLE_FORMAT_VERSION       1

/**
 * Length of key ID (first 16 bytes of SHA-256 digest of public key as hexadecimal string)
 */
#define BUNDLE_KEY_ID_LENGTH        32

/**
 * Maximum length of publisher name and of policy pack ID
 */
#define MAX_BUNDLE_PUBLISHER_LENGTH 64
#define MAX_BUNDLE_PACK_ID_LENGTH   128

/**
 * Bundle type
 */
enum class BundleType
{
   FULL = 0,         // Complete snapshot of vulnerability advisories
   ENRICHMENT = 1,   // Enrichment data for vulnerability records
   POLICY_PACK = 2   // Compliance policies
};

/**
 * Bundle member as declared in the manifest
 */
struct BundleMember
{
   char name[32];
   BYTE digest[SHA256_DIGEST_SIZE];
   uint64_t size;
   int64_t records;
};

/**
 * Reader of signed bundle. Nothing from the bundle except key ID can be used until verify() succeeds.
 */
class LIBNXSRV_EXPORTABLE SignedBundle
{
private:
   ZipArchiveReader m_archive;
   ByteStream m_manifestText;
   BYTE m_signature[ED25519_SIGNATURE_SIZE];
   wchar_t m_keyId[BUNDLE_KEY_ID_LENGTH + 1];
   json_t *m_manifest;
   BundleType m_type;
   wchar_t m_publisher[MAX_BUNDLE_PUBLISHER_LENGTH];
   int64_t m_sequence;
   time_t m_creationTime;
   wchar_t m_packId[MAX_BUNDLE_PACK_ID_LENGTH];
   StructArray<BundleMember> m_members;
   StringBuffer m_errorText;

   bool parseSignature(const ByteStream& text);
   bool parseManifest(const wchar_t *publisher);
   bool parseMembers();

public:
   SignedBundle();
   SignedBundle(const SignedBundle& src) = delete;
   ~SignedBundle();

   bool open(const wchar_t *fileName);
   bool verify(const BYTE *publicKey, const wchar_t *publisher);

   const wchar_t *getKeyId() const { return m_keyId; }
   const wchar_t *getErrorText() const { return m_errorText.cstr(); }

   bool isVerified() const { return m_manifest != nullptr; }
   json_t *getManifest() const { return m_manifest; }
   BundleType getType() const { return m_type; }
   const wchar_t *getPublisher() const { return m_publisher; }
   int64_t getSequence() const { return m_sequence; }
   time_t getCreationTime() const { return m_creationTime; }
   const wchar_t *getPackId() const { return m_packId; }   // Empty string unless bundle is a policy pack
   const StructArray<BundleMember>& getMembers() const { return m_members; }

   bool readMember(const char *name, ByteStream *content);
};

/**
 * Content of bundle member for bundle writer
 */
struct BundleMemberContent
{
   const char *name;
   const void *data;
   size_t size;
};

const wchar_t LIBNXSRV_EXPORTABLE *BundleTypeName(BundleType type);
bool LIBNXSRV_EXPORTABLE IsValidBundlePublisher(const wchar_t *publisher);
void LIBNXSRV_EXPORTABLE GetBundleKeyId(const BYTE *publicKey, wchar_t *keyId);
int64_t LIBNXSRV_EXPORTABLE CountBundleRecords(const void *data, size_t size);
bool LIBNXSRV_EXPORTABLE ParseBundleTimestamp(const char *text, time_t *timestamp);
bool LIBNXSRV_EXPORTABLE CreateSignedBundle(const wchar_t *fileName, json_t *manifest, const BundleMemberContent *members, size_t memberCount,
      const BYTE *privateKey, const BYTE *publicKey, StringBuffer *errorText);

#endif   /* _nxbundle_h_ */
