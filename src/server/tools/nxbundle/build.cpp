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
** File: build.cpp
**
**/

#include "ingest.h"
#include <advisory.h>
#include <nxstat.h>
#include <netxms_getopt.h>

/**
 * Number of messages on statements that could not be converted shown without "verbose" option
 */
#define DEFAULT_MESSAGE_COUNT 20

/**
 * Kind of source files
 */
enum class SourceKind
{
   CVE,
   CSAF,
   NVD
};

/**
 * Source given on command line
 */
struct SourcePath
{
   SourceKind kind;
   std::string path;
};

/**
 * Get last component of a path (name given to a source in the manifest)
 */
static std::string GetBaseName(const std::string& path)
{
   std::string name(path);
   while((name.length() > 1) && ((name.back() == '/') || (name.back() == '\\')))
      name.pop_back();
   size_t separator = name.find_last_of("/\\");
   return (separator != std::string::npos) ? name.substr(separator + 1) : name;
}

/**
 * Check if file name ends with given suffix (case insensitive)
 */
static bool HasSuffix(const wchar_t *name, const wchar_t *suffix)
{
   size_t length = wcslen(name), suffixLength = wcslen(suffix);
   return (length > suffixLength) && !wcsicmp(&name[length - suffixLength], suffix);
}

/**
 * Read file; file with name that ends with ".gz" is decompressed
 */
static bool ReadSourceFile(const wchar_t *fileName, ByteStream *content)
{
   content->clear();
   if (HasSuffix(fileName, L".gz"))
      return InflateFile(fileName, content);

   size_t size;
   BYTE *data = LoadFile(fileName, &size);
   if (data == nullptr)
      return false;
   content->write(data, size);
   MemFree(data);
   return true;
}

/**
 * Read JSON document from file
 */
static json_t *ReadJsonFile(const wchar_t *fileName)
{
   ByteStream content(0);
   if (!ReadSourceFile(fileName, &content))
      return nullptr;
   json_error_t error;
   return json_loadb(reinterpret_cast<const char*>(content.buffer()), content.size(), 0, &error);
}

/**
 * Check if file in a directory given as source is a document of given kind, by its name
 */
static bool IsSourceFile(SourceKind kind, const wchar_t *name)
{
   if (!HasSuffix(name, L".json") && !HasSuffix(name, L".json.gz"))
      return false;
   switch(kind)
   {
      case SourceKind::CVE:
         return !wcsncmp(name, L"CVE-", 4);   // Checkout of the CVE list also has files that describe changes
      case SourceKind::CSAF:
         return wcsicmp(name, L"provider-metadata.json") && wcsicmp(name, L"aggregator.json") && wcsncmp(name, L"csaf-feed-", 10);
      default:
         return true;
   }
}

/**
 * Import source file
 */
static void ImportFile(SourceKind kind, const wchar_t *fileName, const ProductMap& map, IngestCollector *collector)
{
   json_t *document = ReadJsonFile(fileName);
   if (document == nullptr)
   {
      IngestCounters *counters = (kind == SourceKind::CVE) ? &collector->cve : ((kind == SourceKind::CSAF) ? &collector->csaf : &collector->nvd);
      counters->documents++;
      counters->invalid++;
      char *name = UTF8StringFromWideString(fileName);
      collector->addMessage(std::string(name) + ": cannot read file, or file is not a JSON document");
      MemFree(name);
      return;
   }

   switch(kind)
   {
      case SourceKind::CVE:
         ImportCveRecord(document, map, collector);
         break;
      case SourceKind::CSAF:
         ImportCsafDocument(document, map, collector);
         break;
      case SourceKind::NVD:
         ImportNvdRecords(document, map, collector);
         break;
   }
   json_decref(document);
}

/**
 * Import source: single file, or all source files in a directory and its subdirectories. Files of a directory
 * are read in order of their names, so that messages come in the same order on every run.
 */
static bool ImportPath(SourceKind kind, const wchar_t *path, const ProductMap& map, IngestCollector *collector)
{
   NX_STAT_STRUCT st;
   if (CALL_STAT_FOLLOW_SYMLINK(path, &st) != 0)
   {
      WriteToTerminalEx(L"Cannot access %s\n", path);
      return false;
   }

   if (!S_ISDIR(st.st_mode))
   {
      ImportFile(kind, path, map, collector);
      return true;
   }

   DIRHANDLEW *dir = OpenDirW(path);
   if (dir == nullptr)
   {
      WriteToTerminalEx(L"Cannot read directory %s\n", path);
      return false;
   }
   StringList names;
   DIRENTRYW *entry;
   while((entry = ReadDirW(dir)) != nullptr)
   {
      if (entry->d_name[0] != L'.')
         names.add(entry->d_name);
   }
   CloseDirW(dir);
   names.sort();

   bool success = true;
   for(int i = 0; success && (i < names.size()); i++)
   {
      StringBuffer child(path);
      if (!child.endsWith(FS_PATH_SEPARATOR))
         child.append(FS_PATH_SEPARATOR);
      child.append(names.get(i));
      if ((CALL_STAT_FOLLOW_SYMLINK(child.cstr(), &st) == 0) && S_ISDIR(st.st_mode))
         success = ImportPath(kind, child, map, collector);
      else if (IsSourceFile(kind, names.get(i)))
         ImportFile(kind, child, map, collector);
   }
   return success;
}

/**
 * Add description of a source to the manifest
 */
static json_t *AddManifestSource(json_t *sources, const char *type, const std::string& path)
{
   json_t *source = json_object();
   json_object_set_new(source, "type", json_string(type));
   json_object_set_new(source, "ref", json_string(GetBaseName(path).c_str()));
   json_array_append_new(sources, source);
   return source;
}

/**
 * Print counters of one kind of source
 */
static void PrintCounters(const wchar_t *name, const IngestCounters& counters)
{
   if (counters.documents == 0)
      return;
   WriteToTerminalEx(L"   %-15s %d read, with products of known platforms: %d", name, counters.documents, counters.mapped);
   if (counters.invalid > 0)
      WriteToTerminalEx(L", not readable: %d", counters.invalid);
   if (counters.problems > 0)
      WriteToTerminalEx(L", statements that were not converted: %d", counters.problems);
   WriteToTerminal(L"\n");
}

/**
 * Print messages of validation and return number of records that were not accepted
 */
static int PrintValidationReport(const AdvisoryImportReport& report)
{
   for(int i = 0; i < report.messages.size(); i++)
      WriteToTerminalEx(L"   %s\n", report.messages.get(i));
   if (report.droppedMessages > 0)
      WriteToTerminalEx(L"   (%d more messages)\n", report.droppedMessages);
   return report.vendors.skipped + report.platforms.skipped + report.records.skipped + report.rules.skipped + report.enrichment.skipped;
}

/**
 * Write bundle member into a file in given directory
 */
static bool WriteMemberFile(const wchar_t *directory, const char *name, const std::string& content)
{
   StringBuffer path(directory);
   if (!path.endsWith(FS_PATH_SEPARATOR))
      path.append(FS_PATH_SEPARATOR);
   path.appendUtf8String(name);
   if (SaveFile(path, content.c_str(), content.length()) == SaveFileStatus::SUCCESS)
      return true;
   WriteToTerminalEx(L"Cannot write file %s\n", path.cstr());
   return false;
}

/**
 * Long options
 */
enum
{
   OPT_CVE = 256,
   OPT_CSAF,
   OPT_NVD,
   OPT_KEV,
   OPT_EPSS,
   OPT_MAP,
   OPT_RULES,
   OPT_MEMBERS,
   OPT_DRY_RUN
};

static struct option s_longOptions[] =
{
   { (char *)"cve", required_argument, nullptr, OPT_CVE },
   { (char *)"csaf", required_argument, nullptr, OPT_CSAF },
   { (char *)"nvd", required_argument, nullptr, OPT_NVD },
   { (char *)"kev", required_argument, nullptr, OPT_KEV },
   { (char *)"epss", required_argument, nullptr, OPT_EPSS },
   { (char *)"map", required_argument, nullptr, OPT_MAP },
   { (char *)"rules", required_argument, nullptr, OPT_RULES },
   { (char *)"members", required_argument, nullptr, OPT_MEMBERS },
   { (char *)"dry-run", no_argument, nullptr, OPT_DRY_RUN },
   { (char *)"created", required_argument, nullptr, 'c' },
   { (char *)"key", required_argument, nullptr, 'k' },
   { (char *)"min-server-version", required_argument, nullptr, 'm' },
   { (char *)"publisher", required_argument, nullptr, 'p' },
   { (char *)"sequence", required_argument, nullptr, 's' },
   { (char *)"type", required_argument, nullptr, 't' },
   { (char *)"verbose", no_argument, nullptr, 'v' },
   { nullptr, 0, nullptr, 0 }
};

/**
 * Print usage of "build" command
 */
static int PrintBuildUsage()
{
   WriteToTerminal(
      L"Usage: nxbundle build [<options>] <bundle file>\n"
      L"       nxbundle build --dry-run [<options>]\n"
      L"\n"
      L"Sources (a file, or a directory that is searched with its subdirectories; files with\n"
      L"names ending with .gz are decompressed; --cve, --csaf and --nvd can be repeated):\n"
      L"   --cve <path>      : CVE records in CVE JSON 5 format (files CVE-*.json)\n"
      L"   --csaf <path>     : CSAF 2.0 documents\n"
      L"   --nvd <path>      : NVD records (JSON 2.0 feed files or saved API responses)\n"
      L"   --kev <file>      : Catalog of known exploited vulnerabilities (JSON)\n"
      L"   --epss <file>     : Exploit prediction scores (CSV)\n"
      L"   --rules <file>    : Condition rules to put into full bundle (JSON Lines)\n"
      L"\n"
      L"Options:\n"
      L"   -c <timestamp>    : Creation time as YYYY-MM-DDThh:mm:ssZ (default is current time)\n"
      L"   -k <key file>     : Signing key\n"
      L"   -m <version>      : Minimal version of the server that can use the bundle\n"
      L"   -p <publisher>    : Publisher name\n"
      L"   -s <number>       : Sequence number of the bundle (default is creation time in seconds)\n"
      L"   -t <type>         : Bundle type: full (default) or enrichment\n"
      L"   -v                : Show all messages on source data that was not converted\n"
      L"   --dry-run         : Convert and check sources without writing a bundle (no key needed)\n"
      L"   --map <file>      : Product map to apply on top of built-in one (see \"nxbundle map\")\n"
      L"   --members <dir>   : Write members of the bundle as files into given directory\n"
      L"\n"
      L"Full bundle has vulnerability records of products that product map assigns to firmware\n"
      L"platforms, and enrichment data if --kev or --epss is given. Enrichment bundle has only\n"
      L"enrichment data. If record sources are given, enrichment data is limited to\n"
      L"vulnerabilities that have records.\n"
      L"\n");
   return 1;
}

/**
 * Build bundle from vulnerability data published by vendors and public databases
 */
int BuildBundle(int argc, char *argv[])
{
   std::vector<SourcePath> sources;
   const char *kevFile = nullptr, *epssFile = nullptr, *mapFile = nullptr, *rulesFile = nullptr, *membersDirectory = nullptr;
   const char *type = "full";
   const char *created = nullptr, *keyFile = nullptr, *minServerVersion = nullptr, *publisher = nullptr;
   int64_t sequence = 0;
   bool sequenceGiven = false, dryRun = false, verbose = false;

   int ch;
   while((ch = getopt_long(argc, argv, "c:k:m:p:s:t:v", s_longOptions, nullptr)) != -1)
   {
      switch(ch)
      {
         case OPT_CVE:
            sources.push_back({ SourceKind::CVE, optarg });
            break;
         case OPT_CSAF:
            sources.push_back({ SourceKind::CSAF, optarg });
            break;
         case OPT_NVD:
            sources.push_back({ SourceKind::NVD, optarg });
            break;
         case OPT_KEV:
            kevFile = optarg;
            break;
         case OPT_EPSS:
            epssFile = optarg;
            break;
         case OPT_MAP:
            mapFile = optarg;
            break;
         case OPT_RULES:
            rulesFile = optarg;
            break;
         case OPT_MEMBERS:
            membersDirectory = optarg;
            break;
         case OPT_DRY_RUN:
            dryRun = true;
            break;
         case 'c':
            created = optarg;
            break;
         case 'k':
            keyFile = optarg;
            break;
         case 'm':
            minServerVersion = optarg;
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
         case 'v':
            verbose = true;
            break;
         default:
            return PrintBuildUsage();
      }
   }

   bool fullBundle = !strcmp(type, "full");
   if ((!fullBundle && strcmp(type, "enrichment")) || (argc - optind != (dryRun ? 0 : 1)) ||
       (!dryRun && ((keyFile == nullptr) || (publisher == nullptr))))
      return PrintBuildUsage();
   if (fullBundle && sources.empty())
   {
      WriteToTerminal(L"Full bundle needs at least one source of vulnerability records (--cve, --csaf or --nvd)\n");
      return 1;
   }
   if (!fullBundle && (kevFile == nullptr) && (epssFile == nullptr))
   {
      WriteToTerminal(L"Enrichment bundle needs catalog of known exploited vulnerabilities or exploit prediction scores (--kev, --epss)\n");
      return 1;
   }
   if (!fullBundle && (rulesFile != nullptr))
   {
      WriteToTerminal(L"Condition rules can be put only into full bundle\n");
      return 1;
   }

   time_t creationTime = time(nullptr);
   if ((created != nullptr) && !ParseBundleTimestamp(created, &creationTime))
   {
      WriteToTerminal(L"Invalid creation time (expected format is YYYY-MM-DDThh:mm:ssZ)\n");
      return 1;
   }
   if (!sequenceGiven)
      sequence = static_cast<int64_t>(creationTime);
   wchar_t *wpublisher = WideStringFromMBStringSysLocale((publisher != nullptr) ? publisher : "dry-run");
   String publisherName(wpublisher);
   MemFree(wpublisher);
   if (!IsValidBundlePublisher(publisherName))
   {
      WriteToTerminal(L"Invalid publisher name (lowercase letters, digits and hyphens are allowed; \"local\" is reserved)\n");
      return 1;
   }
   if (sequence <= 0)
   {
      WriteToTerminal(L"Sequence number should be a positive integer\n");
      return 1;
   }

   BYTE privateKey[ED25519_KEY_SIZE], publicKey[ED25519_KEY_SIZE];
   if (!dryRun)
   {
      wchar_t *wkeyFile = WideStringFromMBStringSysLocale(keyFile);
      bool keyLoaded = LoadSigningKey(wkeyFile, privateKey, publicKey);
      MemFree(wkeyFile);
      if (!keyLoaded)
         return 2;
   }

   // Product map
   ProductMap map;
   std::string error;
   if (!map.loadBuiltIn(&error))
   {
      WriteToTerminalEx(L"Cannot load built-in product map (%hs)\n", error.c_str());
      return 2;
   }
   if (mapFile != nullptr)
   {
      wchar_t *wmapFile = WideStringFromMBStringSysLocale(mapFile);
      json_t *userMap = ReadJsonFile(wmapFile);
      MemFree(wmapFile);
      bool loaded = (userMap != nullptr) && map.load(userMap, &error);
      if (userMap == nullptr)
         error = "cannot read file, or file is not a JSON document";
      json_decref(userMap);
      if (!loaded)
      {
         WriteToTerminalEx(L"Cannot load product map %hs (%hs)\n", mapFile, error.c_str());
         return 2;
      }
   }

   // Vulnerability records
   json_t *manifestSources = json_array();
   IngestCollector collector;
   for(const SourcePath& source : sources)
   {
      wchar_t *path = WideStringFromMBStringSysLocale(source.path.c_str());
      IngestCounters *counters = (source.kind == SourceKind::CVE) ? &collector.cve : ((source.kind == SourceKind::CSAF) ? &collector.csaf : &collector.nvd);
      int before = counters->documents;
      bool success = ImportPath(source.kind, path, map, &collector);
      MemFree(path);
      if (!success)
      {
         json_decref(manifestSources);
         return 2;
      }
      json_t *element = AddManifestSource(manifestSources, (source.kind == SourceKind::CVE) ? "cve5" : ((source.kind == SourceKind::CSAF) ? "csaf" : "nvd"), source.path);
      json_object_set_new(element, "documents", json_integer(counters->documents - before));
   }

   // Enrichment data
   EnrichmentCollector enrichment;
   const IngestCollector *filter = sources.empty() ? nullptr : &collector;
   int kevCount = 0, epssCount = 0;
   bool success = true;
   if (kevFile != nullptr)
   {
      wchar_t *fileName = WideStringFromMBStringSysLocale(kevFile);
      json_t *catalog = ReadJsonFile(fileName);
      MemFree(fileName);
      success = (catalog != nullptr) && enrichment.addKevCatalog(catalog, filter, &kevCount, &error);
      if (catalog == nullptr)
         error = "cannot read file, or file is not a JSON document";
      json_decref(catalog);
      if (!success)
         WriteToTerminalEx(L"Cannot use catalog of known exploited vulnerabilities %hs (%hs)\n", kevFile, error.c_str());
      else
         json_object_set_new(AddManifestSource(manifestSources, "kev", kevFile), "version", json_string(enrichment.getKevVersion().c_str()));
   }
   if (success && (epssFile != nullptr))
   {
      wchar_t *fileName = WideStringFromMBStringSysLocale(epssFile);
      ByteStream content(0);
      success = ReadSourceFile(fileName, &content);
      MemFree(fileName);
      if (!success)
         error = "cannot read file";
      else
         success = enrichment.addEpssScores(reinterpret_cast<const char*>(content.buffer()), content.size(), filter, &epssCount, &error);
      if (!success)
         WriteToTerminalEx(L"Cannot use exploit prediction scores %hs (%hs)\n", epssFile, error.c_str());
      else
         json_object_set_new(AddManifestSource(manifestSources, "epss", epssFile), "date", json_string(enrichment.getEpssDate().c_str()));
   }

   // Condition rules are taken as they are
   std::string rules;
   if (success && (rulesFile != nullptr))
   {
      wchar_t *fileName = WideStringFromMBStringSysLocale(rulesFile);
      ByteStream content(0);
      success = ReadSourceFile(fileName, &content);
      MemFree(fileName);
      if (success)
         rules.assign(reinterpret_cast<const char*>(content.buffer()), content.size());
      else
         WriteToTerminalEx(L"Cannot read file %hs\n", rulesFile);
   }
   if (!success)
   {
      json_decref(manifestSources);
      return 2;
   }

   std::string vendors = map.getVendorRecords();
   std::string platforms = map.getPlatformRecords();
   std::string records = collector.getRecords();
   std::string enrichmentRecords = enrichment.getRecords();
   bool withEnrichment = (kevFile != nullptr) || (epssFile != nullptr);

   WriteToTerminal(L"Sources:\n");
   PrintCounters(L"CVE records:", collector.cve);
   PrintCounters(L"CSAF documents:", collector.csaf);
   PrintCounters(L"NVD records:", collector.nvd);
   if (kevFile != nullptr)
      WriteToTerminalEx(L"   %-15s %d entries read\n", L"KEV catalog:", kevCount);
   if (epssFile != nullptr)
      WriteToTerminalEx(L"   %-15s %d read\n", L"EPSS scores:", epssCount);

   const std::vector<std::string>& messages = collector.getMessages();
   if (!messages.empty())
   {
      size_t shown = verbose ? messages.size() : std::min(messages.size(), static_cast<size_t>(DEFAULT_MESSAGE_COUNT));
      WriteToTerminal(L"Source data that was not converted:\n");
      for(size_t i = 0; i < shown; i++)
         WriteToTerminalEx(L"   %hs\n", messages[i].c_str());
      size_t hidden = messages.size() - shown + collector.getDroppedMessageCount();
      if (hidden > 0)
         WriteToTerminalEx(L"   (%d more%s)\n", static_cast<int>(hidden), verbose ? L"" : L"; use -v to see all");
   }

   // Members are checked by the code the server reads them with: this tool should not write what the server would skip
   AdvisoryImportReport report;
   int skipped = 0;
   if (fullBundle)
   {
      ByteStream vendorContent(vendors.c_str(), vendors.length());
      ByteStream platformContent(platforms.c_str(), platforms.length());
      ByteStream recordContent(records.c_str(), records.length());
      AdvisoryDataset *dataset = BuildAdvisoryDataset(vendorContent, platformContent, recordContent, &report);
      if (!rules.empty())
      {
         ByteStream ruleContent(rules.c_str(), rules.length());
         SharedObjectArray<AdvisoryRule> ruleList;
         BuildAdvisoryRules(ruleContent, publisherName, *dataset, &report, &ruleList);
      }
      WriteToTerminalEx(L"Vulnerability records: %d (affects entries: %d, platforms with entries: %d)\n", report.records.total - report.records.skipped,
         dataset->getEntryCount(), dataset->getIndexedPlatforms().size());
      if (!rules.empty())
         WriteToTerminalEx(L"Condition rules: %d\n", report.rules.total - report.rules.skipped);
      delete dataset;
   }
   if (withEnrichment)
   {
      ByteStream enrichmentContent(enrichmentRecords.c_str(), enrichmentRecords.length());
      EnrichmentData *data = BuildEnrichmentData(enrichmentContent, &report);
      WriteToTerminalEx(L"Enrichment records: %d (known exploited: %d)\n", data->size(), data->getKevCount());
      delete data;
   }
   skipped = PrintValidationReport(report);
   if (skipped > 0)
   {
      WriteToTerminalEx(L"Bundle is not written: the server would not accept all of its records (not accepted: %d)\n", skipped);
      json_decref(manifestSources);
      return 3;
   }

   std::vector<BundleMemberContent> members;
   if (fullBundle)
   {
      members.push_back({ "vendors.jsonl", vendors.c_str(), vendors.length() });
      members.push_back({ "platforms.jsonl", platforms.c_str(), platforms.length() });
      members.push_back({ "vulns.jsonl", records.c_str(), records.length() });
      if (!rules.empty())
         members.push_back({ "rules.jsonl", rules.c_str(), rules.length() });
   }
   if (withEnrichment)
      members.push_back({ "enrichment.jsonl", enrichmentRecords.c_str(), enrichmentRecords.length() });

   if (membersDirectory != nullptr)
   {
      wchar_t *directory = WideStringFromMBStringSysLocale(membersDirectory);
      for(size_t i = 0; success && (i < members.size()); i++)
         success = WriteMemberFile(directory, members[i].name, std::string(static_cast<const char*>(members[i].data), members[i].size));
      MemFree(directory);
   }

   if (success && !dryRun)
   {
      json_t *manifest = json_object();
      json_object_set_new(manifest, "type", json_string(type));
      json_object_set_new(manifest, "publisher", json_string(publisher));
      json_object_set_new(manifest, "sequence", json_integer(sequence));
      json_object_set_new(manifest, "created", json_string(FormatISO8601Timestamp(creationTime).c_str()));
      if (minServerVersion != nullptr)
         json_object_set_new(manifest, "min_server_version", json_string(minServerVersion));
      json_object_set(manifest, "sources", manifestSources);

      wchar_t *bundleFile = WideStringFromMBStringSysLocale(argv[optind]);
      success = WriteBundle(bundleFile, manifest, members.data(), members.size(), privateKey, publicKey, publisherName);
      MemFree(bundleFile);
      json_decref(manifest);
   }
   json_decref(manifestSources);
   return success ? 0 : 2;
}
