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
** File: csaf.cpp
**
**/

#include "ingest.h"

/**
 * Maximum number of links to fixes taken from one vulnerability
 */
#define MAX_REMEDIATION_LINKS 8

/**
 * Product of CSAF document: what the path to it in the product tree says
 */
struct CsafProduct
{
   const ProductMapping *mapping;
   std::string version;    // Name of the innermost branch that is a version or a version range; empty if there is none
   bool range;

   CsafProduct()
   {
      mapping = nullptr;
      range = false;
   }
};

/**
 * Position in product tree
 */
struct TreeContext
{
   std::string vendor;
   std::vector<std::string> names;   // Names of product families and products on the path, outermost first
   std::string version;
   bool range;

   TreeContext()
   {
      range = false;
   }
};

/**
 * Walk branches of product tree and collect products with their platforms and versions
 */
static void WalkBranches(json_t *branches, const TreeContext& context, const ProductMap& map, std::map<std::string, CsafProduct> *products, int depth)
{
   if (depth > 32)
      return;

   size_t i;
   json_t *branch;
   json_array_foreach(branches, i, branch)
   {
      const char *category = json_object_get_string_utf8(branch, "category", "");
      const char *name = json_object_get_string_utf8(branch, "name", "");
      TreeContext current(context);
      if (!strcmp(category, "vendor"))
      {
         current.vendor = name;
      }
      else if (!strcmp(category, "product_family") || !strcmp(category, "product_name"))
      {
         current.names.push_back(name);
      }
      else if (!strcmp(category, "product_version") || !strcmp(category, "service_pack") || !strcmp(category, "patch_level"))
      {
         current.version = name;
         current.range = false;
      }
      else if (!strcmp(category, "product_version_range"))
      {
         current.version = name;
         current.range = true;
      }

      json_t *product = json_object_get(branch, "product");
      const char *productId = json_object_get_string_utf8(product, "product_id", nullptr);
      if (productId != nullptr)
      {
         // Innermost name first; name of the product itself and its CPE name are tried when names on the path are not known
         CsafProduct p;
         bool ambiguous;
         for(size_t n = current.names.size(); (n > 0) && (p.mapping == nullptr); n--)
            p.mapping = map.findByName(current.vendor.c_str(), current.names[n - 1].c_str(), &ambiguous);
         if (p.mapping == nullptr)
            p.mapping = map.findByName(current.vendor.c_str(), json_object_get_string_utf8(product, "name", ""), &ambiguous);
         if (p.mapping == nullptr)
         {
            const char *cpe = json_object_get_string_utf8(json_object_get(product, "product_identification_helper"), "cpe", nullptr);
            if (cpe != nullptr)
               p.mapping = map.findByCpe(cpe);
         }
         if (p.mapping != nullptr)
         {
            p.version = current.version;
            p.range = current.range;
            (*products)[productId] = p;
         }
      }

      WalkBranches(json_object_get(branch, "branches"), current, map, products, depth + 1);
   }
}

/**
 * Add versions of products with given status to entries of a contribution
 */
static void AddProducts(json_t *productIds, bool affected, IngestQuality quality, const std::map<std::string, CsafProduct>& products,
      IngestContribution *contribution, std::set<std::string> *problems)
{
   size_t i;
   json_t *element;
   json_array_foreach(productIds, i, element)
   {
      if (!json_is_string(element))
         continue;
      auto it = products.find(json_string_value(element));
      if (it == products.end())
         continue;

      const CsafProduct& p = it->second;
      IngestEntry *entry = contribution->getEntry(p.mapping, std::string(), std::string(), false, quality);
      IngestVersionSet *target = affected ? &entry->affected : &entry->notAffected;
      std::string problem;
      bool success;
      if (p.version.empty())
         success = AddVersionExpression(p.mapping->scheme, "*", target, &problem);   // Product without version: all versions
      else if (p.range)
         success = AddVersConstraints(p.mapping->scheme, p.version, target, affected ? &entry->fixedIn : nullptr, &problem);
      else
         success = AddVersionExpression(p.mapping->scheme, p.version, target, &problem);
      if (!success)
         problems->insert(p.mapping->platform + ": " + problem);
   }
}

/**
 * Add versions of fixed products to lists of fixed versions of entries a contribution already has
 */
static void AddFixedProducts(json_t *productIds, const std::map<std::string, CsafProduct>& products, IngestContribution *contribution)
{
   size_t i;
   json_t *element;
   json_array_foreach(productIds, i, element)
   {
      if (!json_is_string(element))
         continue;
      auto it = products.find(json_string_value(element));
      if ((it == products.end()) || it->second.range || it->second.version.empty())
         continue;

      std::string version;
      if (!NormalizeSourceVersion(it->second.mapping->scheme, it->second.version, &version))
         continue;
      for(IngestEntry& e : contribution->entries)
      {
         if (e.platform == it->second.mapping->platform)
            AddUnique(&e.fixedIn, version);
      }
   }
}

/**
 * Add scores of a vulnerability
 */
static void AddScores(json_t *scores, IngestContribution *contribution)
{
   static const char *formats[] = { "cvss_v4", "cvss_v3", "cvss_v2", nullptr };
   std::set<std::string> known;
   size_t i;
   json_t *element;
   json_array_foreach(scores, i, element)
   {
      for(int j = 0; formats[j] != nullptr; j++)
      {
         json_t *cvss = json_object_get(element, formats[j]);
         json_t *baseScore = json_object_get(cvss, "baseScore");
         const char *vector = json_object_get_string_utf8(cvss, "vectorString", nullptr);
         if (!json_is_number(baseScore) || (vector == nullptr) || (json_number_value(baseScore) < 0) || (json_number_value(baseScore) > 10))
            continue;
         if (!known.insert(vector).second)
            continue;   // Same score is repeated for every group of products

         IngestScore score;
         score.version = json_object_get_string_utf8(cvss, "version", "");
         score.vector = vector;
         score.score = json_number_value(baseScore);
         score.source = "vendor";
         contribution->scores.push_back(score);
      }
   }
}

/**
 * Add references of a document or of a vulnerability
 */
static void AddReferences(json_t *references, IngestContribution *contribution)
{
   size_t i;
   json_t *element;
   json_array_foreach(references, i, element)
   {
      const char *url = json_object_get_string_utf8(element, "url", "");
      if (*url == 0)
         continue;
      bool self = !strcmp(json_object_get_string_utf8(element, "category", ""), "self");
      if (self && contribution->url.empty())
         contribution->url = url;
      IngestReference r;
      r.url = url;
      r.type = self ? "advisory" : "other";
      contribution->references.push_back(r);
   }
}

/**
 * Get text of the first note of given category from list of notes (empty string if there is none)
 */
static const char *GetNoteText(json_t *notes, const char *category)
{
   size_t i;
   json_t *element;
   json_array_foreach(notes, i, element)
   {
      const char *text = json_object_get_string_utf8(element, "text", "");
      if ((*text != 0) && !strcmp(json_object_get_string_utf8(element, "category", ""), category))
         return text;
   }
   return "";
}

/**
 * Get description of a vulnerability from notes of the vulnerability (description, then summary), or else from
 * notes of the document (summary, then description)
 */
static std::string GetDescription(json_t *vulnerability, json_t *header)
{
   json_t *notes = json_object_get(vulnerability, "notes");
   const char *text = GetNoteText(notes, "description");
   if (*text == 0)
      text = GetNoteText(notes, "summary");
   if (*text == 0)
   {
      notes = json_object_get(header, "notes");
      text = GetNoteText(notes, "summary");
      if (*text == 0)
         text = GetNoteText(notes, "description");
   }
   return NormalizeText(text);
}

/**
 * Import CSAF document (security advisory or VEX document, CSAF 2.0 and later). Every vulnerability of
 * the document that affects products of known platforms becomes a source of the record with its CVE ID; a
 * vulnerability without CVE ID gets the ID of the document, followed by its number when the document has several.
 * A product is known by names of the branches that lead to it in the product tree (vendor, then product family
 * or product name), and its version is the name of the innermost branch that is a version, a service pack,
 * a patch level or a version range. A product made by a relationship ("installed on") is taken as the
 * component that is of known platform.
 */
void ImportCsafDocument(json_t *document, const ProductMap& map, IngestCollector *collector)
{
   collector->csaf.documents++;

   json_t *header = json_object_get(document, "document");
   json_t *tracking = json_object_get(header, "tracking");
   const char *documentId = json_object_get_string_utf8(tracking, "id", "");
   if ((json_object_get_string_utf8(header, "csaf_version", nullptr) == nullptr) || (*documentId == 0))
   {
      collector->csaf.invalid++;
      return;
   }

   json_t *tree = json_object_get(document, "product_tree");
   std::map<std::string, CsafProduct> products;
   WalkBranches(json_object_get(tree, "branches"), TreeContext(), map, &products, 0);

   size_t i;
   json_t *element;
   json_array_foreach(json_object_get(tree, "full_product_names"), i, element)
   {
      // Product outside of branches has only its own name and CPE name to go by
      const char *productId = json_object_get_string_utf8(element, "product_id", nullptr);
      const char *cpe = json_object_get_string_utf8(json_object_get(element, "product_identification_helper"), "cpe", nullptr);
      if ((productId == nullptr) || (cpe == nullptr))
         continue;
      CsafProduct p;
      p.mapping = map.findByCpe(cpe);
      if (p.mapping != nullptr)
         products[productId] = p;
   }
   json_array_foreach(json_object_get(tree, "relationships"), i, element)
   {
      const char *productId = json_object_get_string_utf8(json_object_get(element, "full_product_name"), "product_id", nullptr);
      if (productId == nullptr)
         continue;
      auto component = products.find(json_object_get_string_utf8(element, "product_reference", ""));
      if (component == products.end())
         component = products.find(json_object_get_string_utf8(element, "relates_to_product_reference", ""));
      if (component != products.end())
      {
         CsafProduct p = component->second;
         products[productId] = p;
      }
   }
   if (products.empty())
      return;

   // Vendor's own document has the best quality grade; a document published by anybody else is graded as
   // a CVE record assigned by a third party
   IngestQuality quality = !strcmp(json_object_get_string_utf8(json_object_get(header, "publisher"), "category", ""), "vendor") ?
         IngestQuality::VENDOR_CSAF : IngestQuality::THIRD_PARTY_CNA;

   json_t *vulnerabilities = json_object_get(document, "vulnerabilities");
   std::set<std::string> problems;
   bool mapped = false;
   json_t *vulnerability;
   json_array_foreach(vulnerabilities, i, vulnerability)
   {
      std::string id(json_object_get_string_utf8(vulnerability, "cve", ""));
      if (id.empty())
      {
         id = documentId;
         if (json_array_size(vulnerabilities) > 1)
         {
            char number[16];
            snprintf(number, 16, "-%d", static_cast<int>(i + 1));
            id.append(number);
         }
      }

      IngestContribution c;
      c.type = "csaf";
      c.ref = documentId;
      c.assigner = json_object_get_string_utf8(json_object_get(header, "publisher"), "name", "");

      json_t *status = json_object_get(vulnerability, "product_status");
      AddProducts(json_object_get(status, "known_affected"), true, quality, products, &c, &problems);
      AddProducts(json_object_get(status, "first_affected"), true, quality, products, &c, &problems);
      AddProducts(json_object_get(status, "last_affected"), true, quality, products, &c, &problems);
      AddProducts(json_object_get(status, "known_not_affected"), false, quality, products, &c, &problems);

      bool usable = false;
      for(const IngestEntry& e : c.entries)
      {
         if (!e.affected.isEmpty() || !e.notAffected.isEmpty())
            usable = true;
      }
      if (!usable)
         continue;

      AddFixedProducts(json_object_get(status, "first_fixed"), products, &c);
      AddFixedProducts(json_object_get(status, "fixed"), products, &c);

      c.title = json_object_get_string_utf8(vulnerability, "title", "");
      if (c.title.empty())
         c.title = json_object_get_string_utf8(header, "title", "");
      c.description = GetDescription(vulnerability, header);
      ParseSourceTimestamp(json_object_get_string_utf8(tracking, "initial_release_date", ""), &c.published);
      if (!ParseSourceTimestamp(json_object_get_string_utf8(tracking, "current_release_date", ""), &c.modified))
         c.modified = c.published;

      AddUnique(&c.aliases, documentId);
      size_t j;
      json_t *item;
      json_array_foreach(json_object_get(vulnerability, "ids"), j, item)
      {
         const char *text = json_object_get_string_utf8(item, "text", "");
         if (*text != 0)
            AddUnique(&c.aliases, text);
      }

      AddScores(json_object_get(vulnerability, "scores"), &c);
      const char *cwe = json_object_get_string_utf8(json_object_get(vulnerability, "cwe"), "id", "");
      if (*cwe != 0)
         AddUnique(&c.cwe, cwe);
      json_array_foreach(json_object_get(vulnerability, "cwes"), j, item)
      {
         cwe = json_object_get_string_utf8(item, "id", "");
         if (*cwe != 0)
            AddUnique(&c.cwe, cwe);
      }

      AddReferences(json_object_get(header, "references"), &c);
      AddReferences(json_object_get(vulnerability, "references"), &c);

      json_array_foreach(json_object_get(vulnerability, "remediations"), j, item)
      {
         const char *category = json_object_get_string_utf8(item, "category", "");
         if (!strcmp(category, "workaround") || !strcmp(category, "mitigation"))
         {
            c.hasWorkaround = true;
         }
         else if (!strcmp(category, "vendor_fix"))
         {
            if (c.remediation.empty())
               c.remediation = json_object_get_string_utf8(item, "details", "");
            const char *url = json_object_get_string_utf8(item, "url", "");
            if ((*url != 0) && (c.remediationLinks.size() < MAX_REMEDIATION_LINKS))
               AddUnique(&c.remediationLinks, url);
         }
      }

      mapped = true;
      collector->add(id, std::move(c));
   }

   if (mapped)
      collector->csaf.mapped++;
   for(const std::string& problem : problems)
   {
      collector->csaf.problems++;
      collector->addMessage(std::string(documentId) + ": " + problem);
   }
}
