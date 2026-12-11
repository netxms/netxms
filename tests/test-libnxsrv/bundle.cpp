#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <nxbundle.h>
#include <netxms-version.h>
#include <testtools.h>
#include <string>
#include <vector>

/**
 * Bundle member for tests
 */
struct TestMember
{
   const char *name;
   std::string content;
};

static BYTE s_privateKey[ED25519_KEY_SIZE], s_publicKey[ED25519_KEY_SIZE];
static BYTE s_otherPrivateKey[ED25519_KEY_SIZE], s_otherPublicKey[ED25519_KEY_SIZE];
static wchar_t s_fileName[MAX_PATH];

/**
 * Members of valid full bundle
 */
static std::vector<TestMember> FullBundleMembers()
{
   std::vector<TestMember> members;
   members.push_back({ "vulns.jsonl", "{\"id\":\"CVE-2026-0001\",\"rev\":1}\n{\"id\":\"CVE-2026-0002\",\"rev\":3}\n" });
   members.push_back({ "platforms.jsonl", "{\"id\":\"junos\",\"vendor\":\"juniper\",\"name\":\"Junos OS\",\"scheme\":\"junos\"}\n" });
   members.push_back({ "vendors.jsonl", "{\"id\":\"juniper\",\"name\":\"Juniper Networks\"}\n" });
   members.push_back({ "rules.jsonl", "" });
   return members;
}

/**
 * Manifest without format and list of members, as bundle writer expects it
 */
static json_t *ManifestTemplate(const char *type)
{
   json_t *manifest = json_object();
   json_object_set_new(manifest, "type", json_string(type));
   json_object_set_new(manifest, "publisher", json_string("acme"));
   json_object_set_new(manifest, "sequence", json_integer(42));
   json_object_set_new(manifest, "created", json_string("2026-10-18T03:00:00Z"));
   json_object_set_new(manifest, "min_server_version", json_string("7.0.0"));
   if (!strcmp(type, "policy-pack"))
   {
      json_t *pack = json_object();
      json_object_set_new(pack, "id", json_string("acme:network-baseline"));
      json_object_set_new(pack, "name", json_string("Network baseline"));
      json_object_set_new(pack, "version", json_string("1.2"));
      json_object_set_new(manifest, "pack", pack);
   }
   return manifest;
}

/**
 * Complete manifest for given members
 */
static json_t *CompleteManifest(const char *type, const std::vector<TestMember>& members)
{
   json_t *manifest = ManifestTemplate(type);
   json_object_set_new(manifest, "format", json_string("netxms-assessment-bundle"));
   json_object_set_new(manifest, "format_version", json_integer(1));
   json_t *list = json_object();
   for(const TestMember& m : members)
   {
      BYTE digest[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(m.content.data(), m.content.size(), digest);
      char digestText[SHA256_DIGEST_SIZE * 2 + 1];
      json_t *member = json_object();
      json_object_set_new(member, "sha256", json_string(BinToStrAL(digest, SHA256_DIGEST_SIZE, digestText)));
      json_object_set_new(member, "size", json_integer(m.content.size()));
      json_object_set_new(member, "records", json_integer(CountBundleRecords(m.content.data(), m.content.size())));
      json_object_set_new(list, m.name, member);
   }
   json_object_set_new(manifest, "members", list);
   return manifest;
}

/**
 * Signature file for given manifest text
 */
static std::string SignatureFile(const std::string& manifestText, const char *algorithm = "ed25519")
{
   BYTE signature[ED25519_SIGNATURE_SIZE];
   AssertTrue(Ed25519Sign(s_privateKey, manifestText.data(), manifestText.size(), signature));
   char signatureText[128];
   base64_encode(reinterpret_cast<const char*>(signature), ED25519_SIGNATURE_SIZE, signatureText, sizeof(signatureText));
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   GetBundleKeyId(s_publicKey, keyId);

   char text[512];
   snprintf(text, sizeof(text), "{\"key_id\":\"%ls\",\"alg\":\"%s\",\"sig\":\"%s\"}", keyId, algorithm, signatureText);
   return text;
}

/**
 * Write archive with given manifest, signature file and members as they are, without any checks
 */
static void WriteRawBundle(const std::string& manifestText, const std::string& signatureText, const std::vector<TestMember>& members)
{
   ZipArchiveWriter archive;
   AssertTrue(archive.open(s_fileName));
   AssertTrue(archive.beginEntry("manifest.json"));
   AssertTrue(archive.write(manifestText));
   AssertTrue(archive.endEntry());
   if (!signatureText.empty())
   {
      AssertTrue(archive.beginEntry("manifest.sig"));
      AssertTrue(archive.write(signatureText));
      AssertTrue(archive.endEntry());
   }
   for(const TestMember& m : members)
   {
      AssertTrue(archive.beginEntry(m.name));
      AssertTrue(archive.write(m.content));
      AssertTrue(archive.endEntry());
   }
   AssertTrue(archive.close());
}

/**
 * Write bundle with given manifest (correctly signed) and members
 */
static void WriteSignedBundle(json_t *manifest, const std::vector<TestMember>& members)
{
   char *text = json_dumps(manifest, JSON_COMPACT);
   std::string manifestText(text);
   MemFree(text);
   WriteRawBundle(manifestText, SignatureFile(manifestText), members);
}

/**
 * Check that bundle with given manifest (correctly signed) and members is not accepted, with given reason
 */
static void AssertVerificationFails(json_t *manifest, const std::vector<TestMember>& members, const wchar_t *reason)
{
   WriteSignedBundle(manifest, members);
   json_decref(manifest);

   SignedBundle bundle;
   AssertTrue(bundle.open(s_fileName));
   AssertFalse(bundle.verify(s_publicKey, L"acme"));
   AssertEquals(bundle.getErrorText(), reason);
   AssertFalse(bundle.isVerified());
   AssertNull(bundle.getManifest());
   AssertEquals(bundle.getMembers().size(), 0);
}

/**
 * Check that file with given signature file is not accepted as bundle, with given reason
 */
static void AssertOpenFails(const std::string& signatureText, const wchar_t *reason)
{
   std::vector<TestMember> members = FullBundleMembers();
   json_t *manifest = CompleteManifest("full", members);
   char *text = json_dumps(manifest, JSON_COMPACT);
   json_decref(manifest);
   WriteRawBundle(text, signatureText, members);
   MemFree(text);

   SignedBundle bundle;
   AssertFalse(bundle.open(s_fileName));
   AssertEquals(bundle.getErrorText(), reason);
}

/**
 * Create bundle with bundle writer
 */
static void CreateBundle(const char *type, const std::vector<TestMember>& members)
{
   std::vector<BundleMemberContent> content;
   for(const TestMember& m : members)
      content.push_back({ m.name, m.content.data(), m.content.size() });
   json_t *manifest = ManifestTemplate(type);
   StringBuffer error;
   AssertTrueEx(CreateSignedBundle(s_fileName, manifest, content.data(), content.size(), s_privateKey, s_publicKey, &error), error.cstr());
   json_decref(manifest);
}

/**
 * Test signed bundles
 */
void TestSignedBundles()
{
#ifdef _WIN32
   wchar_t tempDir[MAX_PATH];
   GetTempPath(MAX_PATH, tempDir);
   nx_swprintf(s_fileName, MAX_PATH, L"%snxtest-%u.nxab", tempDir, static_cast<unsigned int>(GetCurrentProcessId()));
#else
   nx_swprintf(s_fileName, MAX_PATH, L"/tmp/nxtest-%u.nxab", static_cast<unsigned int>(getpid()));
#endif
   AssertTrue(Ed25519GenerateKey(s_privateKey, s_publicKey));
   AssertTrue(Ed25519GenerateKey(s_otherPrivateKey, s_otherPublicKey));

   StartTest(_T("Signed bundle - helpers"));
   AssertTrue(IsValidBundlePublisher(L"acme"));
   AssertTrue(IsValidBundlePublisher(L"acme-networks-2"));
   AssertTrue(IsValidBundlePublisher(L"7layers"));
   AssertFalse(IsValidBundlePublisher(L""));
   AssertFalse(IsValidBundlePublisher(L"local"));
   AssertFalse(IsValidBundlePublisher(L"Acme"));
   AssertFalse(IsValidBundlePublisher(L"-acme"));
   AssertFalse(IsValidBundlePublisher(L"acme:networks"));
   AssertFalse(IsValidBundlePublisher(L"acme networks"));
   AssertFalse(IsValidBundlePublisher(L"0123456789012345678901234567890123456789012345678901234567890123"));
   AssertTrue(IsValidBundlePublisher(L"012345678901234567890123456789012345678901234567890123456789012"));

   AssertEquals(CountBundleRecords("", 0), static_cast<int64_t>(0));
   AssertEquals(CountBundleRecords("{}\n", 3), static_cast<int64_t>(1));
   AssertEquals(CountBundleRecords("{}", 2), static_cast<int64_t>(1));
   AssertEquals(CountBundleRecords("{}\n{}\r\n\n  \n{}", 14), static_cast<int64_t>(3));

   // Key ID is first 16 bytes of SHA-256 digest of public key
   BYTE key[ED25519_KEY_SIZE];
   memset(key, 0, sizeof(key));
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   GetBundleKeyId(key, keyId);
   AssertEquals(keyId, L"66687aadf862bd776c8fc18b8e9f8e20");
   EndTest();

   StartTest(_T("Signed bundle - create and read"));
   std::vector<TestMember> members = FullBundleMembers();
   CreateBundle("full", members);

   SignedBundle bundle;
   AssertEquals(bundle.getKeyId(), L"");
   AssertFalse(bundle.verify(s_publicKey, L"acme"));
   AssertEquals(bundle.getErrorText(), L"bundle is not open");
   AssertTrue(bundle.open(s_fileName));
   GetBundleKeyId(s_publicKey, keyId);
   AssertEquals(bundle.getKeyId(), keyId);
   AssertFalse(bundle.isVerified());

   ByteStream content;
   AssertFalse(bundle.readMember("vulns.jsonl", &content));   // not verified yet
   AssertEquals(bundle.getErrorText(), L"bundle has no member \"vulns.jsonl\"");

   AssertFalse(bundle.verify(s_otherPublicKey, L"acme"));
   AssertEquals(bundle.getErrorText(), L"signature of the manifest is not valid");
   AssertFalse(bundle.verify(s_publicKey, L"other"));
   AssertEquals(bundle.getErrorText(), L"bundle of publisher \"acme\" is signed with key of publisher \"other\"");
   AssertFalse(bundle.isVerified());

   AssertTrue(bundle.verify(s_publicKey, L"acme"));
   AssertTrue(bundle.isVerified());
   AssertTrue(bundle.getType() == BundleType::FULL);
   AssertEquals(bundle.getPublisher(), L"acme");
   AssertEquals(bundle.getSequence(), static_cast<int64_t>(42));
   AssertEquals(static_cast<int64_t>(bundle.getCreationTime()), static_cast<int64_t>(1792292400));
   AssertEquals(bundle.getPackId(), L"");
   AssertEquals(json_object_get_string_utf8(bundle.getManifest(), "min_server_version", ""), "7.0.0");

   // Members are listed in the order defined for the format
   AssertEquals(bundle.getMembers().size(), 4);
   AssertEquals(bundle.getMembers().get(0)->name, "platforms.jsonl");
   AssertEquals(bundle.getMembers().get(1)->name, "vendors.jsonl");
   AssertEquals(bundle.getMembers().get(2)->name, "vulns.jsonl");
   AssertEquals(bundle.getMembers().get(3)->name, "rules.jsonl");
   AssertEquals(bundle.getMembers().get(2)->records, static_cast<int64_t>(2));
   AssertEquals(bundle.getMembers().get(2)->size, static_cast<uint64_t>(members[0].content.size()));
   AssertEquals(bundle.getMembers().get(3)->records, static_cast<int64_t>(0));

   AssertTrue(bundle.readMember("vulns.jsonl", &content));
   AssertEquals(static_cast<uint64_t>(content.size()), static_cast<uint64_t>(members[0].content.size()));
   AssertTrue(memcmp(content.buffer(), members[0].content.data(), content.size()) == 0);
   AssertTrue(bundle.readMember("rules.jsonl", &content));
   AssertEquals(content.size(), 0);
   AssertFalse(bundle.readMember("enrichment.jsonl", &content));
   AssertEquals(bundle.getErrorText(), L"bundle has no member \"enrichment.jsonl\"");

   // Same input gives the same file
   size_t size1, size2;
   BYTE *file1 = LoadFile(s_fileName, &size1);
   CreateBundle("full", members);
   BYTE *file2 = LoadFile(s_fileName, &size2);
   AssertNotNull(file1);
   AssertNotNull(file2);
   AssertEquals(static_cast<uint64_t>(size1), static_cast<uint64_t>(size2));
   AssertTrue(memcmp(file1, file2, size1) == 0);
   MemFree(file1);
   MemFree(file2);

   // Other bundle types
   std::vector<TestMember> enrichment;
   enrichment.push_back({ "enrichment.jsonl", "{\"id\":\"CVE-2026-0001\",\"epss\":{\"score\":0.9412}}\n" });
   CreateBundle("enrichment", enrichment);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));
   AssertTrue(bundle.getType() == BundleType::ENRICHMENT);
   AssertEquals(bundle.getMembers().size(), 1);

   std::vector<TestMember> policies;
   policies.push_back({ "policies.jsonl", "{\"policy_id\":\"acme:network-baseline:no-plain-http\",\"rev\":1}\n" });
   CreateBundle("policy-pack", policies);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));
   AssertTrue(bundle.getType() == BundleType::POLICY_PACK);
   AssertEquals(bundle.getPackId(), L"acme:network-baseline");

   // Writer does not create bundles with wrong set of members
   StringBuffer error;
   std::vector<BundleMemberContent> wrongContent;
   wrongContent.push_back({ "policies.jsonl", "", 0 });
   json_t *manifest = ManifestTemplate("enrichment");
   AssertFalse(CreateSignedBundle(s_fileName, manifest, wrongContent.data(), wrongContent.size(), s_privateKey, s_publicKey, &error));
   AssertEquals(error.cstr(), L"member \"policies.jsonl\" is not allowed in bundle of type \"enrichment\"");
   error.clear();
   AssertFalse(CreateSignedBundle(s_fileName, manifest, wrongContent.data(), 0, s_privateKey, s_publicKey, &error));
   AssertEquals(error.cstr(), L"required member \"enrichment.jsonl\" is missing");
   json_decref(manifest);
   EndTest();

   StartTest(_T("Signed bundle - files that are not accepted"));
   AssertTrue(SaveFile(s_fileName, "not an archive at all, just some text", 37) == SaveFileStatus::SUCCESS);
   AssertFalse(bundle.open(s_fileName));
   AssertEquals(bundle.getErrorText(), L"file is not an archive in accepted form (end of central directory record not found)");

   AssertOpenFails("", L"archive does not have manifest or its signature");
   AssertOpenFails("signature", L"signature file is not a valid JSON document");
   AssertOpenFails("[]", L"signature file is not a valid JSON document");
   AssertOpenFails("{\"key_id\":\"00112233445566778899aabbccddeeff\",\"alg\":\"ed25519\"}", L"signature file is incomplete");
   AssertOpenFails(SignatureFile("x", "rsa-sha256"), L"signature algorithm \"rsa-sha256\" is not supported");
   AssertOpenFails("{\"key_id\":\"0011\",\"alg\":\"ed25519\",\"sig\":\"AAAA\"}", L"invalid key ID in signature file");
   AssertOpenFails("{\"key_id\":\"00112233445566778899aabbccddeeXX\",\"alg\":\"ed25519\",\"sig\":\"AAAA\"}", L"invalid key ID in signature file");
   AssertOpenFails("{\"key_id\":\"00112233445566778899aabbccddeeff\",\"alg\":\"ed25519\",\"sig\":\"AAAA\"}", L"invalid signature in signature file");
   AssertOpenFails("{\"key_id\":\"00112233445566778899aabbccddeeff\",\"alg\":\"ed25519\",\"sig\":\"***\"}", L"invalid signature in signature file");
   std::string largeSignatureFile(5000, ' ');
   AssertOpenFails(largeSignatureFile, L"cannot read manifest or its signature (entry is larger than allowed)");
   EndTest();

   StartTest(_T("Signed bundle - manifests that are not accepted"));
   members = FullBundleMembers();

   // Manifest changed after it was signed
   manifest = CompleteManifest("full", members);
   char *text = json_dumps(manifest, JSON_COMPACT);
   json_decref(manifest);
   std::string manifestText(text);
   MemFree(text);
   std::string signatureText = SignatureFile(manifestText);
   manifestText.replace(manifestText.find("\"sequence\":42"), 13, "\"sequence\":43");
   WriteRawBundle(manifestText, signatureText, members);
   AssertTrue(bundle.open(s_fileName));
   AssertFalse(bundle.verify(s_publicKey, L"acme"));
   AssertEquals(bundle.getErrorText(), L"signature of the manifest is not valid");

   manifestText = "[1, 2, 3]";
   WriteRawBundle(manifestText, SignatureFile(manifestText), members);
   AssertTrue(bundle.open(s_fileName));
   AssertFalse(bundle.verify(s_publicKey, L"acme"));
   AssertEquals(bundle.getErrorText(), L"manifest is not a valid JSON document");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "format", json_string("something-else"));
   AssertVerificationFails(manifest, members, L"manifest is not a manifest of assessment bundle");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "format_version", json_integer(2));
   AssertVerificationFails(manifest, members, L"bundle format version 2 is not supported");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "format_version", json_string("1"));
   AssertVerificationFails(manifest, members, L"invalid bundle format version");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "type", json_string("partial"));
   AssertVerificationFails(manifest, members, L"invalid bundle type");

   manifest = CompleteManifest("full", members);
   json_object_del(manifest, "publisher");
   AssertVerificationFails(manifest, members, L"publisher is not set");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "publisher", json_string("local"));
   AssertVerificationFails(manifest, members, L"invalid publisher name");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "publisher", json_string("other"));
   AssertVerificationFails(manifest, members, L"bundle of publisher \"other\" is signed with key of publisher \"acme\"");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "sequence", json_integer(0));
   AssertVerificationFails(manifest, members, L"invalid sequence number");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "created", json_string("2026-10-18 03:00:00"));
   AssertVerificationFails(manifest, members, L"invalid creation time");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "created", json_string("2026-13-18T03:00:00Z"));
   AssertVerificationFails(manifest, members, L"invalid creation time");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "min_server_version", json_string("latest"));
   AssertVerificationFails(manifest, members, L"invalid minimal server version");

   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "min_server_version", json_string("99.2.1"));
   AssertVerificationFails(manifest, members, L"bundle requires server version 99.2.1 or later");

   // Version of this server is acceptable as minimal version
   char version[64];
   snprintf(version, sizeof(version), "%d.%d.%d", NETXMS_VERSION_MAJOR, NETXMS_VERSION_MINOR, NETXMS_VERSION_RELEASE);
   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "min_server_version", json_string(version));
   WriteSignedBundle(manifest, members);
   json_decref(manifest);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));

   // Unknown properties are ignored
   manifest = CompleteManifest("full", members);
   json_object_set_new(manifest, "comment", json_string("added in some later version"));
   WriteSignedBundle(manifest, members);
   json_decref(manifest);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));

   manifest = CompleteManifest("policy-pack", policies);
   json_object_del(manifest, "pack");
   AssertVerificationFails(manifest, policies, L"policy pack description is missing or incomplete");

   manifest = CompleteManifest("policy-pack", policies);
   json_object_set_new(json_object_get(manifest, "pack"), "id", json_string("other:network-baseline"));
   AssertVerificationFails(manifest, policies, L"invalid policy pack ID");

   manifest = CompleteManifest("policy-pack", policies);
   json_object_set_new(json_object_get(manifest, "pack"), "id", json_string("acme:"));
   AssertVerificationFails(manifest, policies, L"invalid policy pack ID");
   EndTest();

   StartTest(_T("Signed bundle - members that do not match the manifest"));
   manifest = CompleteManifest("full", members);
   json_object_del(manifest, "members");
   AssertVerificationFails(manifest, members, L"list of members is missing");

   std::vector<TestMember> wrongMembers = members;
   wrongMembers.push_back({ "policies.jsonl", "{}\n" });
   AssertVerificationFails(CompleteManifest("full", wrongMembers), wrongMembers, L"member \"policies.jsonl\" is not allowed in bundle of type \"full\"");

   wrongMembers = members;
   wrongMembers.push_back({ "readme.txt", "text" });
   AssertVerificationFails(CompleteManifest("full", wrongMembers), wrongMembers, L"member \"readme.txt\" is not allowed in bundle of type \"full\"");

   // Entry of archive that is not in the manifest
   AssertVerificationFails(CompleteManifest("full", members), wrongMembers, L"archive has entries that are not listed in the manifest");

   wrongMembers = members;
   wrongMembers.erase(wrongMembers.begin());   // vulns.jsonl
   AssertVerificationFails(CompleteManifest("full", wrongMembers), wrongMembers, L"required member \"vulns.jsonl\" is missing");
   AssertVerificationFails(CompleteManifest("full", members), wrongMembers, L"member \"vulns.jsonl\" is not in the archive");

   manifest = CompleteManifest("full", members);
   json_object_set_new(json_object_get(json_object_get(manifest, "members"), "vendors.jsonl"), "sha256", json_string("abcd"));
   AssertVerificationFails(manifest, members, L"invalid description of member \"vendors.jsonl\"");

   manifest = CompleteManifest("full", members);
   json_object_del(json_object_get(json_object_get(manifest, "members"), "vendors.jsonl"), "records");
   AssertVerificationFails(manifest, members, L"invalid description of member \"vendors.jsonl\"");

   manifest = CompleteManifest("full", members);
   json_object_set_new(json_object_get(json_object_get(manifest, "members"), "vendors.jsonl"), "size", json_integer(5));
   AssertVerificationFails(manifest, members, L"size of member \"vendors.jsonl\" does not match the manifest");

   // Member replaced with content of the same size: found when the member is read
   wrongMembers = members;
   wrongMembers[0].content[10] = 'X';
   manifest = CompleteManifest("full", members);
   WriteSignedBundle(manifest, wrongMembers);
   json_decref(manifest);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));
   content.write("leftover", 8);
   AssertFalse(bundle.readMember("vulns.jsonl", &content));
   AssertEquals(bundle.getErrorText(), L"content of member \"vulns.jsonl\" does not match SHA-256 digest from the manifest");
   AssertEquals(content.size(), 0);
   AssertTrue(bundle.readMember("vendors.jsonl", &content));

   manifest = CompleteManifest("full", members);
   json_object_set_new(json_object_get(json_object_get(manifest, "members"), "vulns.jsonl"), "records", json_integer(3));
   WriteSignedBundle(manifest, members);
   json_decref(manifest);
   AssertTrue(bundle.open(s_fileName));
   AssertTrue(bundle.verify(s_publicKey, L"acme"));
   AssertFalse(bundle.readMember("vulns.jsonl", &content));
   AssertEquals(bundle.getErrorText(), L"number of records in member \"vulns.jsonl\" does not match the manifest");
   AssertEquals(content.size(), 0);
   EndTest();

   _wremove(s_fileName);
}
