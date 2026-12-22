/*
** nxbundle - command line tool for creation of signed assessment bundles
** Copyright (C) 2003-2026 Raden Solutions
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
** File: nxbundle.cpp
**
**/

#include "ingest.h"
#include <nxstat.h>
#include <netxms_getopt.h>
#include <netxms-version.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

NETXMS_EXECUTABLE_HEADER(nxbundle)

/**
 * Print usage information
 */
static int PrintUsage()
{
   WriteToTerminal(
      L"Usage: nxbundle keygen <key file>\n"
      L"       nxbundle pubkey <key file>\n"
      L"       nxbundle build [<options>] <bundle file>\n"
      L"       nxbundle pack [<options>] <directory> <bundle file>\n"
      L"       nxbundle map\n"
      L"\n"
      L"Commands:\n"
      L"   keygen : Generate signing key and write it to new file (PEM format)\n"
      L"   pubkey : Show public key and key ID of signing key\n"
      L"   build  : Create signed bundle from vulnerability data published by vendors and\n"
      L"            public databases (run \"nxbundle build\" without arguments for options)\n"
      L"   pack   : Create signed bundle from *.jsonl files in given directory\n"
      L"   map    : Show built-in map of product names to firmware platforms\n"
      L"\n"
      L"Options for \"pack\" command:\n"
      L"   -c <timestamp> : Creation time as YYYY-MM-DDThh:mm:ssZ (default is current time)\n"
      L"   -I <id>        : ID of policy pack (publisher name, colon, name of the pack)\n"
      L"   -k <key file>  : Signing key (mandatory)\n"
      L"   -m <version>   : Minimal version of the server that can use the bundle\n"
      L"   -N <name>      : Name of policy pack\n"
      L"   -p <publisher> : Publisher name (mandatory)\n"
      L"   -s <number>    : Sequence number of the bundle (default is creation time in seconds)\n"
      L"   -t <type>      : Bundle type: full (default), enrichment or policy-pack\n"
      L"   -V <version>   : Version of policy pack\n"
      L"\n");
   return 1;
}

/**
 * Print public key and its ID
 */
void PrintPublicKey(const BYTE *publicKey)
{
   char encodedKey[64];
   base64_encode(reinterpret_cast<const char*>(publicKey), ED25519_KEY_SIZE, encodedKey, sizeof(encodedKey));
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   GetBundleKeyId(publicKey, keyId);
   WriteToTerminalEx(L"Public key: %hs\nKey ID:     %s\n", encodedKey, keyId);
}

/**
 * Load signing key from PEM file
 */
bool LoadSigningKey(const wchar_t *fileName, BYTE *privateKey, BYTE *publicKey)
{
#ifdef WITH_ED25519
   size_t size;
   BYTE *data = LoadFile(fileName, &size);
   if (data == nullptr)
   {
      WriteToTerminalEx(L"Cannot read key file %s\n", fileName);
      return false;
   }

   bool success = false;
   BIO *bio = BIO_new_mem_buf(data, static_cast<int>(size));
   EVP_PKEY *key = (bio != nullptr) ? PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr) : nullptr;
   if (key != nullptr)
   {
      size_t privateKeySize = ED25519_KEY_SIZE, publicKeySize = ED25519_KEY_SIZE;
      success = (EVP_PKEY_get_raw_private_key(key, privateKey, &privateKeySize) == 1) && (EVP_PKEY_get_raw_public_key(key, publicKey, &publicKeySize) == 1);
      EVP_PKEY_free(key);
   }
   BIO_free(bio);
   MemFree(data);

   if (!success)
      WriteToTerminalEx(L"File %s does not contain Ed25519 private key in PEM format\n", fileName);
   return success;
#else
   WriteToTerminal(L"Ed25519 is not supported by OpenSSL library this tool is built with\n");
   return false;
#endif
}

/**
 * Generate signing key and save it to new file
 */
static int GenerateKey(const wchar_t *fileName)
{
#ifdef WITH_ED25519
   BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE];
   if (!Ed25519GenerateKey(privateKey, publicKey))
   {
      WriteToTerminal(L"Cannot generate key\n");
      return 2;
   }

   EVP_PKEY *key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, privateKey, ED25519_KEY_SIZE);
   BIO *bio = BIO_new(BIO_s_mem());
   char *text = nullptr;
   long textSize = 0;
   if ((key != nullptr) && (bio != nullptr) && (PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr) == 1))
      textSize = BIO_get_mem_data(bio, &text);

   // Key file is never overwritten and is readable only by its owner
   bool success = false;
   if (textSize > 0)
   {
      int fd = _wopen(fileName, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, S_IRUSR | S_IWUSR);
      if (fd != -1)
      {
         success = (_write(fd, text, static_cast<unsigned int>(textSize)) == textSize);
         _close(fd);
         if (!success)
            _wremove(fileName);
      }
   }
   BIO_free(bio);
   EVP_PKEY_free(key);

   if (!success)
   {
      WriteToTerminalEx(L"Cannot write key to file %s (existing file is not overwritten)\n", fileName);
      return 2;
   }

   WriteToTerminalEx(L"Signing key written to %s\n", fileName);
   PrintPublicKey(publicKey);
   WriteToTerminal(L"Public key should be added to trust store of every server that will accept bundles signed with this key.\n");
   return 0;
#else
   WriteToTerminal(L"Ed25519 is not supported by OpenSSL library this tool is built with\n");
   return 2;
#endif
}

/**
 * Create signed bundle and read it back the way the server does it, so that a bundle the server would not
 * accept is not left behind
 */
bool WriteBundle(const wchar_t *bundleFile, json_t *manifest, const BundleMemberContent *members, size_t memberCount,
      const BYTE *privateKey, const BYTE *publicKey, const wchar_t *publisher)
{
   StringBuffer errorText;
   bool created = CreateSignedBundle(bundleFile, manifest, members, memberCount, privateKey, publicKey, &errorText);
   bool success = created;
   if (created)
   {
      SignedBundle bundle;
      success = bundle.open(bundleFile) && bundle.verify(publicKey, publisher);
      ByteStream content(0);
      for(int i = 0; success && (i < bundle.getMembers().size()); i++)
         success = bundle.readMember(bundle.getMembers().get(i)->name, &content);
      if (success)
      {
         WriteToTerminalEx(L"Bundle written to %s (sequence number " INT64_FMT L")\n", bundleFile, bundle.getSequence());
         for(int i = 0; i < bundle.getMembers().size(); i++)
         {
            const BundleMember *m = bundle.getMembers().get(i);
            WriteToTerminalEx(L"   %-18hs " INT64_FMT L" records, " UINT64_FMT L" bytes\n", m->name, m->records, m->size);
         }
         PrintPublicKey(publicKey);
      }
      else
      {
         errorText.append(bundle.getErrorText());
      }
   }
   if (!success)
   {
      // If bundle was not created, file with that name (if there is one) is not made by this run
      if (created)
         _wremove(bundleFile);
      WriteToTerminalEx(L"Cannot create bundle (%s)\n", errorText.cstr());
   }
   return success;
}

/**
 * Create signed bundle from files in given directory
 */
static int Pack(int argc, char *argv[])
{
   const char *type = "full";
   const char *created = nullptr, *keyFile = nullptr, *minServerVersion = nullptr, *publisher = nullptr;
   const char *packId = nullptr, *packName = nullptr, *packVersion = nullptr;
   int64_t sequence = 0;
   bool sequenceGiven = false;

   int ch;
   while((ch = getopt(argc, argv, "c:I:k:m:N:p:s:t:V:")) != -1)
   {
      switch(ch)
      {
         case 'c':
            created = optarg;
            break;
         case 'I':
            packId = optarg;
            break;
         case 'k':
            keyFile = optarg;
            break;
         case 'm':
            minServerVersion = optarg;
            break;
         case 'N':
            packName = optarg;
            break;
         case 'p':
            publisher = optarg;
            break;
         case 's':
            sequence = strtoll(optarg, nullptr, 10);
            sequenceGiven = true;
            break;
         case 't':
            type = optarg;
            break;
         case 'V':
            packVersion = optarg;
            break;
         default:
            return PrintUsage();
      }
   }
   if ((argc - optind != 2) || (keyFile == nullptr) || (publisher == nullptr))
      return PrintUsage();

   // Sequence number that is not given is taken from creation time, so that every next bundle has a higher one
   time_t creationTime = time(nullptr);
   if ((created != nullptr) && !ParseBundleTimestamp(created, &creationTime))
   {
      WriteToTerminal(L"Invalid creation time (expected format is YYYY-MM-DDThh:mm:ssZ)\n");
      return 1;
   }
   if (!sequenceGiven)
      sequence = static_cast<int64_t>(creationTime);

   wchar_t *wpublisher = WideStringFromMBStringSysLocale(publisher);
   bool validPublisher = IsValidBundlePublisher(wpublisher);
   if (!validPublisher)
      WriteToTerminal(L"Invalid publisher name (lowercase letters, digits and hyphens are allowed; \"local\" is reserved)\n");
   else if (sequence <= 0)
      WriteToTerminal(L"Sequence number should be a positive integer\n");
   if (!validPublisher || (sequence <= 0))
   {
      MemFree(wpublisher);
      return 1;
   }

   wchar_t *wkeyFile = WideStringFromMBStringSysLocale(keyFile);
   BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE];
   bool keyLoaded = LoadSigningKey(wkeyFile, privateKey, publicKey);
   MemFree(wkeyFile);
   if (!keyLoaded)
   {
      MemFree(wpublisher);
      return 2;
   }

   // Every *.jsonl file in the directory is a member; bundle writer decides if it can be in bundle of this type
   wchar_t *directory = WideStringFromMBStringSysLocale(argv[optind]);
   wchar_t *bundleFile = WideStringFromMBStringSysLocale(argv[optind + 1]);
   std::vector<std::string> names;
   std::vector<BYTE*> data;
   std::vector<BundleMemberContent> members;
   bool success = true;
   DIRHANDLEW *dir = OpenDirW(directory);
   if (dir != nullptr)
   {
      DIRENTRYW *entry;
      while(success && ((entry = ReadDirW(dir)) != nullptr))
      {
         size_t length = wcslen(entry->d_name);
         if ((length < 7) || wcscmp(&entry->d_name[length - 6], L".jsonl"))
            continue;

         StringBuffer path(directory);
         path.append(FS_PATH_SEPARATOR);
         path.append(entry->d_name);
         size_t size;
         BYTE *content = LoadFile(path, &size);
         if (content == nullptr)
         {
            WriteToTerminalEx(L"Cannot read file %s\n", path.cstr());
            success = false;
            break;
         }

         char *name = UTF8StringFromWideString(entry->d_name);
         names.push_back(name);
         MemFree(name);
         data.push_back(content);
         members.push_back({ nullptr, content, size });
      }
      CloseDirW(dir);
   }
   else
   {
      WriteToTerminalEx(L"Cannot read directory %s\n", directory);
      success = false;
   }
   for(size_t i = 0; i < members.size(); i++)
      members[i].name = names[i].c_str();   // Set when list of names is complete and its elements do not move anymore

   if (success)
   {
      json_t *manifest = json_object();
      json_object_set_new(manifest, "type", json_string(type));
      json_object_set_new(manifest, "publisher", json_string(publisher));
      json_object_set_new(manifest, "sequence", json_integer(sequence));
      json_object_set_new(manifest, "created", json_string(FormatISO8601Timestamp(creationTime).c_str()));
      if (minServerVersion != nullptr)
         json_object_set_new(manifest, "min_server_version", json_string(minServerVersion));
      if ((packId != nullptr) || (packName != nullptr) || (packVersion != nullptr))
      {
         json_t *pack = json_object();
         if (packId != nullptr)
            json_object_set_new(pack, "id", json_string(packId));
         if (packName != nullptr)
            json_object_set_new(pack, "name", json_string(packName));
         if (packVersion != nullptr)
            json_object_set_new(pack, "version", json_string(packVersion));
         json_object_set_new(manifest, "pack", pack);
      }

      success = WriteBundle(bundleFile, manifest, members.data(), members.size(), privateKey, publicKey, wpublisher);
      json_decref(manifest);
   }

   for(BYTE *content : data)
      MemFree(content);
   MemFree(directory);
   MemFree(bundleFile);
   MemFree(wpublisher);
   return success ? 0 : 2;
}

/**
 * Entry point
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   if (argc < 2)
      return PrintUsage();

   if (!strcmp(argv[1], "pack"))
      return Pack(argc - 1, &argv[1]);

   if (!strcmp(argv[1], "build"))
      return BuildBundle(argc - 1, &argv[1]);

   if ((argc == 2) && !strcmp(argv[1], "map"))
   {
      fputs(GetBuiltInProductMap(), stdout);
      return 0;
   }

   if ((argc == 3) && !strcmp(argv[1], "keygen"))
   {
      wchar_t *fileName = WideStringFromMBStringSysLocale(argv[2]);
      int rc = GenerateKey(fileName);
      MemFree(fileName);
      return rc;
   }

   if ((argc == 3) && !strcmp(argv[1], "pubkey"))
   {
      wchar_t *fileName = WideStringFromMBStringSysLocale(argv[2]);
      BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE];
      bool success = LoadSigningKey(fileName, privateKey, publicKey);
      MemFree(fileName);
      if (success)
         PrintPublicKey(publicKey);
      return success ? 0 : 2;
   }

   return PrintUsage();
}
