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
** File: bundle.cpp
**
**/

#include "libnxsrv.h"
#include <nxbundle.h>
#include <netxms-version.h>

#define BUNDLE_FORMAT_NAME       "netxms-assessment-bundle"
#define MANIFEST_NAME            "manifest.json"
#define SIGNATURE_NAME           "manifest.sig"
#define MAX_MANIFEST_SIZE        1048576
#define MAX_SIGNATURE_FILE_SIZE  4096

/**
 * How a member can be used in bundle of given type
 */
enum class MemberUsage
{
   NOT_ALLOWED,
   ALLOWED,
   REQUIRED
};

/**
 * Members a bundle can have, by bundle type (full, enrichment, policy pack). Members are written to
 * archive and processed in this order.
 */
static const struct
{
   const char *name;
   MemberUsage usage[3];
} s_memberRules[] =
{
   { "platforms.jsonl", { MemberUsage::REQUIRED, MemberUsage::NOT_ALLOWED, MemberUsage::NOT_ALLOWED } },
   { "vendors.jsonl", { MemberUsage::REQUIRED, MemberUsage::NOT_ALLOWED, MemberUsage::NOT_ALLOWED } },
   { "vulns.jsonl", { MemberUsage::REQUIRED, MemberUsage::NOT_ALLOWED, MemberUsage::NOT_ALLOWED } },
   { "rules.jsonl", { MemberUsage::ALLOWED, MemberUsage::NOT_ALLOWED, MemberUsage::NOT_ALLOWED } },
   { "enrichment.jsonl", { MemberUsage::ALLOWED, MemberUsage::REQUIRED, MemberUsage::NOT_ALLOWED } },
   { "policies.jsonl", { MemberUsage::NOT_ALLOWED, MemberUsage::NOT_ALLOWED, MemberUsage::REQUIRED } }
};

/**
 * Bundle type names as used in manifest
 */
static const char *s_typeNames[] = { "full", "enrichment", "policy-pack" };

/**
 * Get name of bundle type
 */
const wchar_t LIBNXSRV_EXPORTABLE *BundleTypeName(BundleType type)
{
   static const wchar_t *names[] = { L"full", L"enrichment", L"policy-pack" };
   return names[static_cast<int>(type)];
}

/**
 * Get how member with given name can be used in bundle of given type
 */
static MemberUsage GetMemberUsage(const char *name, BundleType type)
{
   for(size_t i = 0; i < sizeof(s_memberRules) / sizeof(s_memberRules[0]); i++)
      if (!strcmp(s_memberRules[i].name, name))
         return s_memberRules[i].usage[static_cast<int>(type)];
   return MemberUsage::NOT_ALLOWED;
}

/**
 * Parse bundle type name
 */
static bool ParseBundleType(const char *name, BundleType *type)
{
   for(int i = 0; i < 3; i++)
   {
      if (!strcmp(s_typeNames[i], name))
      {
         *type = static_cast<BundleType>(i);
         return true;
      }
   }
   return false;
}

/**
 * Parse timestamp as it is written in bundles: RFC 3339 in UTC with seconds precision (2026-10-18T03:00:00Z)
 */
bool LIBNXSRV_EXPORTABLE ParseBundleTimestamp(const char *text, time_t *timestamp)
{
   static const char *format = "dddd-dd-ddTdd:dd:ddZ";
   if (strlen(text) != strlen(format))
      return false;
   for(int i = 0; format[i] != 0; i++)
   {
      if ((format[i] == 'd') ? ((text[i] < '0') || (text[i] > '9')) : (text[i] != format[i]))
         return false;
   }

   struct tm t;
   memset(&t, 0, sizeof(t));
   t.tm_year = static_cast<int>(strtol(text, nullptr, 10)) - 1900;
   t.tm_mon = static_cast<int>(strtol(text + 5, nullptr, 10)) - 1;
   t.tm_mday = static_cast<int>(strtol(text + 8, nullptr, 10));
   t.tm_hour = static_cast<int>(strtol(text + 11, nullptr, 10));
   t.tm_min = static_cast<int>(strtol(text + 14, nullptr, 10));
   t.tm_sec = static_cast<int>(strtol(text + 17, nullptr, 10));
   if ((t.tm_year < 70) || (t.tm_mon < 0) || (t.tm_mon > 11) || (t.tm_mday < 1) || (t.tm_mday > 31) || (t.tm_hour > 23) || (t.tm_min > 59) || (t.tm_sec > 60))
      return false;

   *timestamp = timegm(&t);
   return true;
}

/**
 * Get non-negative integer property of JSON object (-1 if property is missing or is not a non-negative integer)
 */
static inline int64_t GetInteger(json_t *object, const char *tag)
{
   json_t *value = json_object_get(object, tag);
   return (json_is_integer(value) && (json_integer_value(value) >= 0)) ? static_cast<int64_t>(json_integer_value(value)) : -1;
}

/**
 * Check publisher name: lowercase letters, digits and hyphens, starting with letter or digit. Publisher name
 * is a prefix of IDs of everything the publisher provides, and "local" is the prefix of what is defined
 * on the server itself.
 */
bool LIBNXSRV_EXPORTABLE IsValidBundlePublisher(const wchar_t *publisher)
{
   size_t length = wcslen(publisher);
   if ((length == 0) || (length >= MAX_BUNDLE_PUBLISHER_LENGTH) || (*publisher == L'-') || !wcscmp(publisher, L"local"))
      return false;
   for(const wchar_t *p = publisher; *p != 0; p++)
   {
      if (!(((*p >= L'a') && (*p <= L'z')) || ((*p >= L'0') && (*p <= L'9')) || (*p == L'-')))
         return false;
   }
   return true;
}

/**
 * Get ID of public key (buffer of BUNDLE_KEY_ID_LENGTH + 1 characters)
 */
void LIBNXSRV_EXPORTABLE GetBundleKeyId(const BYTE *publicKey, wchar_t *keyId)
{
   BYTE hash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(publicKey, ED25519_KEY_SIZE, hash);
   BinToStrWL(hash, BUNDLE_KEY_ID_LENGTH / 2, keyId);
}

/**
 * Count records in content of bundle member (JSON Lines: one record per non-empty line)
 */
int64_t LIBNXSRV_EXPORTABLE CountBundleRecords(const void *data, size_t size)
{
   int64_t count = 0;
   bool emptyLine = true;
   const char *p = static_cast<const char*>(data);
   for(size_t i = 0; i < size; i++)
   {
      if (p[i] == '\n')
      {
         if (!emptyLine)
            count++;
         emptyLine = true;
      }
      else if ((p[i] != '\r') && (p[i] != ' ') && (p[i] != '\t'))
      {
         emptyLine = false;
      }
   }
   return emptyLine ? count : count + 1;
}

/**
 * Constructor
 */
SignedBundle::SignedBundle() : m_manifestText(0), m_members(0, 8)
{
   memset(m_signature, 0, sizeof(m_signature));
   m_keyId[0] = 0;
   m_manifest = nullptr;
   m_type = BundleType::FULL;
   m_publisher[0] = 0;
   m_sequence = 0;
   m_creationTime = 0;
   m_packId[0] = 0;
}

/**
 * Destructor
 */
SignedBundle::~SignedBundle()
{
   json_decref(m_manifest);
}

/**
 * Open bundle file: check that it is an archive in accepted form, read manifest and its signature. Manifest
 * is not parsed until its signature is verified.
 */
bool SignedBundle::open(const wchar_t *fileName)
{
   json_decref(m_manifest);
   m_manifest = nullptr;
   m_manifestText.clear();
   m_members.clear();
   m_keyId[0] = 0;
   m_errorText.clear();

   if (!m_archive.open(fileName))
   {
      m_errorText.appendFormattedString(L"file is not an archive in accepted form (%s)", m_archive.getErrorText());
      return false;
   }

   int manifestIndex = m_archive.findEntry(MANIFEST_NAME);
   int signatureIndex = m_archive.findEntry(SIGNATURE_NAME);
   if ((manifestIndex == -1) || (signatureIndex == -1))
   {
      m_errorText.append(L"archive does not have manifest or its signature");
      m_archive.close();
      return false;
   }

   ByteStream signatureText(0);
   if (!m_archive.readEntry(signatureIndex, MAX_SIGNATURE_FILE_SIZE, &signatureText) || !m_archive.readEntry(manifestIndex, MAX_MANIFEST_SIZE, &m_manifestText))
   {
      m_errorText.appendFormattedString(L"cannot read manifest or its signature (%s)", m_archive.getErrorText());
      m_manifestText.clear();
      m_archive.close();
      return false;
   }

   if (!parseSignature(signatureText))
   {
      m_manifestText.clear();
      m_archive.close();
      return false;
   }
   return true;
}

/**
 * Parse signature file
 */
bool SignedBundle::parseSignature(const ByteStream& text)
{
   json_error_t error;
   json_t *json = json_loadb(reinterpret_cast<const char*>(text.buffer()), text.size(), JSON_REJECT_DUPLICATES, &error);
   if (!json_is_object(json))
   {
      json_decref(json);
      m_errorText.append(L"signature file is not a valid JSON document");
      return false;
   }

   bool success = false;
   const char *algorithm = json_object_get_string_utf8(json, "alg", nullptr);
   const char *keyId = json_object_get_string_utf8(json, "key_id", nullptr);
   const char *signature = json_object_get_string_utf8(json, "sig", nullptr);
   if ((algorithm == nullptr) || (keyId == nullptr) || (signature == nullptr))
   {
      m_errorText.append(L"signature file is incomplete");
   }
   else if (strcmp(algorithm, "ed25519"))
   {
      m_errorText.appendFormattedString(L"signature algorithm \"%hs\" is not supported", algorithm);
   }
   else if ((strlen(keyId) != BUNDLE_KEY_ID_LENGTH) || (strspn(keyId, "0123456789abcdefABCDEF") != BUNDLE_KEY_ID_LENGTH))
   {
      m_errorText.append(L"invalid key ID in signature file");
   }
   else
   {
      char decoded[ED25519_SIGNATURE_SIZE + 32];   // Larger than signature to tell signature of wrong size from valid one
      size_t decodedSize = sizeof(decoded);
      if (base64_decode(signature, strlen(signature), decoded, &decodedSize) && (decodedSize == ED25519_SIGNATURE_SIZE))
      {
         memcpy(m_signature, decoded, ED25519_SIGNATURE_SIZE);
         for(int i = 0; i < BUNDLE_KEY_ID_LENGTH; i++)
            m_keyId[i] = static_cast<wchar_t>(tolower(keyId[i]));
         m_keyId[BUNDLE_KEY_ID_LENGTH] = 0;
         success = true;
      }
      else
      {
         m_errorText.append(L"invalid signature in signature file");
      }
   }
   json_decref(json);
   return success;
}

/**
 * Verify signature of the manifest with given public key, then check the manifest: it should be a manifest of
 * format version this code supports, issued by given publisher (the one the key belongs to), and archive should
 * have exactly the members it declares, of declared sizes. Content of members is checked when they are read.
 */
bool SignedBundle::verify(const BYTE *publicKey, const wchar_t *publisher)
{
   json_decref(m_manifest);
   m_manifest = nullptr;
   m_members.clear();
   m_errorText.clear();

   if (!m_archive.isOpen())
   {
      m_errorText.append(L"bundle is not open");
      return false;
   }

   if (!Ed25519Verify(publicKey, m_manifestText.buffer(), m_manifestText.size(), m_signature))
   {
#ifdef WITH_ED25519
      m_errorText.append(L"signature of the manifest is not valid");
#else
      m_errorText.append(L"signature of the manifest cannot be checked (Ed25519 is not supported by OpenSSL library)");
#endif
      return false;
   }

   json_error_t error;
   m_manifest = json_loadb(reinterpret_cast<const char*>(m_manifestText.buffer()), m_manifestText.size(), JSON_REJECT_DUPLICATES, &error);
   if (!json_is_object(m_manifest))
      m_errorText.append(L"manifest is not a valid JSON document");
   else if (parseManifest(publisher) && parseMembers())
      return true;

   json_decref(m_manifest);
   m_manifest = nullptr;
   m_members.clear();
   return false;
}

/**
 * Check manifest and read its properties
 */
bool SignedBundle::parseManifest(const wchar_t *publisher)
{
   const char *format = json_object_get_string_utf8(m_manifest, "format", nullptr);
   if ((format == nullptr) || strcmp(format, BUNDLE_FORMAT_NAME))
   {
      m_errorText.append(L"manifest is not a manifest of assessment bundle");
      return false;
   }

   int64_t formatVersion = GetInteger(m_manifest, "format_version");
   if (formatVersion != BUNDLE_FORMAT_VERSION)
   {
      if (formatVersion > BUNDLE_FORMAT_VERSION)
         m_errorText.appendFormattedString(L"bundle format version " INT64_FMT L" is not supported", formatVersion);
      else
         m_errorText.append(L"invalid bundle format version");
      return false;
   }

   const char *type = json_object_get_string_utf8(m_manifest, "type", nullptr);
   if ((type == nullptr) || !ParseBundleType(type, &m_type))
   {
      m_errorText.append(L"invalid bundle type");
      return false;
   }

   const char *manifestPublisher = json_object_get_string_utf8(m_manifest, "publisher", nullptr);
   if (manifestPublisher == nullptr)
   {
      m_errorText.append(L"publisher is not set");
      return false;
   }
   size_t chars = utf8_to_wchar(manifestPublisher, -1, m_publisher, MAX_BUNDLE_PUBLISHER_LENGTH);
   m_publisher[MAX_BUNDLE_PUBLISHER_LENGTH - 1] = 0;
   if ((chars == 0) || (strlen(manifestPublisher) >= MAX_BUNDLE_PUBLISHER_LENGTH) || !IsValidBundlePublisher(m_publisher))
   {
      m_errorText.append(L"invalid publisher name");
      return false;
   }
   if (wcscmp(m_publisher, publisher))
   {
      m_errorText.appendFormattedString(L"bundle of publisher \"%s\" is signed with key of publisher \"%s\"", m_publisher, publisher);
      return false;
   }

   m_sequence = GetInteger(m_manifest, "sequence");
   if (m_sequence <= 0)
   {
      m_errorText.append(L"invalid sequence number");
      return false;
   }

   const char *created = json_object_get_string_utf8(m_manifest, "created", nullptr);
   if ((created == nullptr) || !ParseBundleTimestamp(created, &m_creationTime))
   {
      m_errorText.append(L"invalid creation time");
      return false;
   }

   json_t *minServerVersion = json_object_get(m_manifest, "min_server_version");
   if (minServerVersion != nullptr)
   {
      int major = 0, minor = 0, release = 0;
      if (!json_is_string(minServerVersion) || (sscanf(json_string_value(minServerVersion), "%d.%d.%d", &major, &minor, &release) < 2))
      {
         m_errorText.append(L"invalid minimal server version");
         return false;
      }
      if ((major > NETXMS_VERSION_MAJOR) || ((major == NETXMS_VERSION_MAJOR) && ((minor > NETXMS_VERSION_MINOR) || ((minor == NETXMS_VERSION_MINOR) && (release > NETXMS_VERSION_RELEASE)))))
      {
         m_errorText.appendFormattedString(L"bundle requires server version %d.%d.%d or later", major, minor, release);
         return false;
      }
   }

   m_packId[0] = 0;
   if (m_type == BundleType::POLICY_PACK)
   {
      json_t *pack = json_object_get(m_manifest, "pack");
      const char *packId = json_is_object(pack) ? json_object_get_string_utf8(pack, "id", nullptr) : nullptr;
      if ((packId == nullptr) || (json_object_get_string_utf8(pack, "name", nullptr) == nullptr) || (json_object_get_string_utf8(pack, "version", nullptr) == nullptr))
      {
         m_errorText.append(L"policy pack description is missing or incomplete");
         return false;
      }

      // Pack ID is publisher name followed by colon and name of the pack within the publisher
      size_t prefixLength = strlen(manifestPublisher);
      if ((strlen(packId) >= MAX_BUNDLE_PACK_ID_LENGTH) || strncmp(packId, manifestPublisher, prefixLength) || (packId[prefixLength] != ':') || (packId[prefixLength + 1] == 0))
      {
         m_errorText.append(L"invalid policy pack ID");
         return false;
      }
      utf8_to_wchar(packId, -1, m_packId, MAX_BUNDLE_PACK_ID_LENGTH);
      m_packId[MAX_BUNDLE_PACK_ID_LENGTH - 1] = 0;
   }
   return true;
}

/**
 * Read list of members from the manifest and check it against content of the archive
 */
bool SignedBundle::parseMembers()
{
   json_t *members = json_object_get(m_manifest, "members");
   if (!json_is_object(members))
   {
      m_errorText.append(L"list of members is missing");
      return false;
   }

   const char *name;
   json_t *member;
   json_object_foreach(members, name, member)
   {
      if (GetMemberUsage(name, m_type) == MemberUsage::NOT_ALLOWED)
      {
         m_errorText.appendFormattedString(L"member \"%hs\" is not allowed in bundle of type \"%s\"", name, BundleTypeName(m_type));
         return false;
      }
   }

   for(size_t i = 0; i < sizeof(s_memberRules) / sizeof(s_memberRules[0]); i++)
   {
      name = s_memberRules[i].name;
      member = json_object_get(members, name);
      if (member == nullptr)
      {
         if (s_memberRules[i].usage[static_cast<int>(m_type)] == MemberUsage::REQUIRED)
         {
            m_errorText.appendFormattedString(L"required member \"%hs\" is missing", name);
            return false;
         }
         continue;
      }

      BundleMember m;
      memset(&m, 0, sizeof(m));
      strlcpy(m.name, name, sizeof(m.name));
      const char *digest = json_is_object(member) ? json_object_get_string_utf8(member, "sha256", nullptr) : nullptr;
      int64_t size = json_is_object(member) ? GetInteger(member, "size") : -1;
      m.records = json_is_object(member) ? GetInteger(member, "records") : -1;
      if ((digest == nullptr) || (strlen(digest) != SHA256_DIGEST_SIZE * 2) || (strspn(digest, "0123456789abcdefABCDEF") != SHA256_DIGEST_SIZE * 2) || (size < 0) || (m.records < 0))
      {
         m_errorText.appendFormattedString(L"invalid description of member \"%hs\"", name);
         return false;
      }
      StrToBinA(digest, m.digest, SHA256_DIGEST_SIZE);
      m.size = static_cast<uint64_t>(size);

      int index = m_archive.findEntry(name);
      if (index == -1)
      {
         m_errorText.appendFormattedString(L"member \"%hs\" is not in the archive", name);
         return false;
      }
      if (m_archive.getEntrySize(index) != m.size)
      {
         m_errorText.appendFormattedString(L"size of member \"%hs\" does not match the manifest", name);
         return false;
      }
      m_members.add(m);
   }

   // Entry names are unique within archive, so equal number of entries means that there is nothing else
   if (m_archive.getEntryCount() != m_members.size() + 2)
   {
      m_errorText.append(L"archive has entries that are not listed in the manifest");
      return false;
   }
   return true;
}

/**
 * Read content of bundle member and check it against SHA-256 digest and number of records from the manifest.
 * Bundle should be verified first.
 */
bool SignedBundle::readMember(const char *name, ByteStream *content)
{
   m_errorText.clear();
   content->clear();
   for(int i = 0; i < m_members.size(); i++)
   {
      const BundleMember *m = m_members.get(i);
      if (strcmp(m->name, name))
         continue;

      BYTE digest[SHA256_DIGEST_SIZE];
      if (!m_archive.readEntry(m_archive.findEntry(name), m->size, content, digest))
      {
         m_errorText.appendFormattedString(L"cannot read member \"%hs\" (%s)", name, m_archive.getErrorText());
         return false;
      }
      if (memcmp(digest, m->digest, SHA256_DIGEST_SIZE))
      {
         content->clear();
         m_errorText.appendFormattedString(L"content of member \"%hs\" does not match SHA-256 digest from the manifest", name);
         return false;
      }
      if (CountBundleRecords(content->buffer(), content->size()) != m->records)
      {
         content->clear();
         m_errorText.appendFormattedString(L"number of records in member \"%hs\" does not match the manifest", name);
         return false;
      }
      return true;
   }
   m_errorText.appendFormattedString(L"bundle has no member \"%hs\"", name);
   return false;
}

/**
 * Create signed bundle. Manifest should have everything that describes the bundle (type, publisher, sequence,
 * creation time and so on); format, format version and list of members are set by this function. Same manifest,
 * members and key always give the same manifest and signature in the bundle.
 */
bool LIBNXSRV_EXPORTABLE CreateSignedBundle(const wchar_t *fileName, json_t *manifest, const BundleMemberContent *members, size_t memberCount,
      const BYTE *privateKey, const BYTE *publicKey, StringBuffer *errorText)
{
   const char *typeName = json_is_object(manifest) ? json_object_get_string_utf8(manifest, "type", nullptr) : nullptr;
   BundleType type;
   if ((typeName == nullptr) || !ParseBundleType(typeName, &type))
   {
      errorText->append(L"invalid bundle type");
      return false;
   }

   const char *created = json_object_get_string_utf8(manifest, "created", nullptr);
   time_t creationTime;
   if ((created == nullptr) || !ParseBundleTimestamp(created, &creationTime))
   {
      errorText->append(L"invalid creation time");
      return false;
   }

   for(size_t i = 0; i < memberCount; i++)
   {
      if (GetMemberUsage(members[i].name, type) == MemberUsage::NOT_ALLOWED)
      {
         errorText->appendFormattedString(L"member \"%hs\" is not allowed in bundle of type \"%s\"", members[i].name, BundleTypeName(type));
         return false;
      }
   }

   // Members in the order defined for the format, whatever order they were given in
   const BundleMemberContent *ordered[sizeof(s_memberRules) / sizeof(s_memberRules[0])];
   size_t orderedCount = 0;
   json_t *memberList = json_object();
   for(size_t i = 0; i < sizeof(s_memberRules) / sizeof(s_memberRules[0]); i++)
   {
      const BundleMemberContent *content = nullptr;
      for(size_t j = 0; j < memberCount; j++)
      {
         if (!strcmp(members[j].name, s_memberRules[i].name))
         {
            content = &members[j];
            break;
         }
      }
      if (content == nullptr)
      {
         if (s_memberRules[i].usage[static_cast<int>(type)] == MemberUsage::REQUIRED)
         {
            errorText->appendFormattedString(L"required member \"%hs\" is missing", s_memberRules[i].name);
            json_decref(memberList);
            return false;
         }
         continue;
      }

      BYTE digest[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(content->data, content->size, digest);
      char digestText[SHA256_DIGEST_SIZE * 2 + 1];
      json_t *member = json_object();
      json_object_set_new(member, "sha256", json_string(BinToStrAL(digest, SHA256_DIGEST_SIZE, digestText)));
      json_object_set_new(member, "size", json_integer(content->size));
      json_object_set_new(member, "records", json_integer(CountBundleRecords(content->data, content->size)));
      json_object_set_new(memberList, content->name, member);
      ordered[orderedCount++] = content;
   }

   json_t *fullManifest = json_deep_copy(manifest);
   json_object_set_new(fullManifest, "format", json_string(BUNDLE_FORMAT_NAME));
   json_object_set_new(fullManifest, "format_version", json_integer(BUNDLE_FORMAT_VERSION));
   json_object_set_new(fullManifest, "members", memberList);
   char *manifestText = json_dumps(fullManifest, JSON_INDENT(2) | JSON_SORT_KEYS);
   json_decref(fullManifest);

   BYTE signature[ED25519_SIGNATURE_SIZE];
   if (!Ed25519Sign(privateKey, manifestText, strlen(manifestText), signature))
   {
      errorText->append(L"cannot sign the manifest");
      MemFree(manifestText);
      return false;
   }

   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   GetBundleKeyId(publicKey, keyId);
   char keyIdText[BUNDLE_KEY_ID_LENGTH + 1];
   wchar_to_ASCII(keyId, -1, keyIdText, sizeof(keyIdText));
   char signatureText[128];
   base64_encode(reinterpret_cast<const char*>(signature), ED25519_SIGNATURE_SIZE, signatureText, sizeof(signatureText));
   json_t *signatureJson = json_object();
   json_object_set_new(signatureJson, "key_id", json_string(keyIdText));
   json_object_set_new(signatureJson, "alg", json_string("ed25519"));
   json_object_set_new(signatureJson, "sig", json_string(signatureText));
   char *signatureFileText = json_dumps(signatureJson, JSON_COMPACT | JSON_SORT_KEYS);
   json_decref(signatureJson);

   ZipArchiveWriter archive;
   bool success = archive.open(fileName);
   if (success)
   {
      archive.setEntryTimestamp(creationTime);
      success = archive.beginEntry(MANIFEST_NAME) && archive.write(manifestText) && archive.endEntry() &&
         archive.beginEntry(SIGNATURE_NAME) && archive.write(signatureFileText) && archive.endEntry();
      for(size_t i = 0; (i < orderedCount) && success; i++)
         success = archive.beginEntry(ordered[i]->name) && archive.write(ordered[i]->data, ordered[i]->size) && archive.endEntry();
      if (!archive.close())
         success = false;
      if (!success)
         _wremove(fileName);
   }
   if (!success)
      errorText->append(L"cannot write bundle file");

   MemFree(manifestText);
   MemFree(signatureFileText);
   return success;
}
