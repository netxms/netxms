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
** File: productmap.cpp
**
**/

#include "ingest.h"

/**
 * Product map built into the tool: vendors of firmware platforms built into the server, and names that
 * products of those platforms have in CVE records, CSAF documents and CPE names. Platforms themselves come from
 * the registry in libnxsrv. A map given on command line has the same format and is applied on top of this one;
 * it can also define platforms ("platforms": array of platform records as they are in the bundle).
 *
 * Product names are patterns (* and ?), compared without regard to case. Element "hardware" maps names of
 * hardware as sources write them to model matchers; an affects entry of a product that has this element is
 * limited to hardware the source names, and is marked as conditional when the source names hardware that is not
 * in the map.
 *
 * Platforms left out on purpose: asa (advisories write 9.16.4.19 where the device reports 9.16(4)19),
 * hirschmann-classic and ibos (no advisories with machine-readable versions), cip-device (needs model matchers
 * for every entry).
 */
static const char *s_builtInMap =
   "{\n"
   "   \"vendors\": [\n"
   "      { \"id\": \"cisco\", \"name\": \"Cisco Systems\", \"aliases\": [\"Cisco\", \"Cisco Systems, Inc.\"], \"snmp_pen\": [9], \"cna\": [\"cisco\"] },\n"
   "      { \"id\": \"hirschmann\", \"name\": \"Hirschmann\", \"aliases\": [\"Hirschmann Automation and Control GmbH\", \"Belden\"], \"snmp_pen\": [248] },\n"
   "      { \"id\": \"hpe\", \"name\": \"Hewlett Packard Enterprise\", \"aliases\": [\"Hewlett Packard Enterprise (HPE)\", \"HPE\", \"HP\", \"Aruba Networks\", \"Aruba\"], \"snmp_pen\": [11, 14823, 47196], \"cna\": [\"hpe\"] },\n"
   "      { \"id\": \"juniper\", \"name\": \"Juniper Networks\", \"aliases\": [\"Juniper Networks, Inc.\", \"Juniper\"], \"snmp_pen\": [2636], \"cna\": [\"juniper\"] },\n"
   "      { \"id\": \"mikrotik\", \"name\": \"MikroTik\", \"aliases\": [\"Mikrotikls SIA\"], \"snmp_pen\": [14988] },\n"
   "      { \"id\": \"waystream\", \"name\": \"Waystream\", \"snmp_pen\": [9303] }\n"
   "   ],\n"
   "   \"products\": [\n"
   "      { \"platform\": \"aos-s\", \"names\": [\"ArubaOS-Switch\", \"ArubaOS-S Switch\", \"AOS-S\", \"HPE Aruba Networking AOS-S\"], \"cpe\": [\"hpe:arubaos-switch\", \"arubanetworks:arubaos-switch\"] },\n"
   "      { \"platform\": \"aoscx\", \"names\": [\"AOS-CX\", \"ArubaOS-CX\", \"Aruba CX Switches\", \"HPE Aruba Networking AOS-CX\", \"Aruba AOS-CX\"], \"cpe\": [\"hpe:arubaos-cx\", \"arubanetworks:aos-cx\", \"arubanetworks:aos-cx_firmware\"] },\n"
   "      { \"platform\": \"ilo4\", \"names\": [\"*Integrated Lights-Out 4*\", \"*Integrated Lights-Out (iLO) 4*\", \"*iLO 4*\"], \"cpe\": [\"hp:integrated_lights-out_4\", \"hp:integrated_lights-out_4_firmware\", \"hpe:integrated_lights-out_4_firmware\"] },\n"
   "      { \"platform\": \"ilo5\", \"names\": [\"*Integrated Lights-Out 5*\", \"*Integrated Lights-Out (iLO) 5*\", \"*iLO 5*\"], \"cpe\": [\"hp:integrated_lights-out_5\", \"hp:integrated_lights-out_5_firmware\", \"hpe:integrated_lights-out_5_firmware\"] },\n"
   "      { \"platform\": \"ilo6\", \"names\": [\"*Integrated Lights-Out 6*\", \"*Integrated Lights-Out (iLO) 6*\", \"*iLO 6*\"], \"cpe\": [\"hp:integrated_lights-out_6\", \"hp:integrated_lights-out_6_firmware\", \"hpe:integrated_lights-out_6_firmware\"] },\n"
   "      { \"platform\": \"ilo7\", \"names\": [\"*Integrated Lights-Out 7*\", \"*Integrated Lights-Out (iLO) 7*\", \"*iLO 7*\"], \"cpe\": [\"hp:integrated_lights-out_7\", \"hp:integrated_lights-out_7_firmware\", \"hpe:integrated_lights-out_7_firmware\"] },\n"
   "      { \"platform\": \"ilo8\", \"names\": [\"*Integrated Lights-Out 8*\", \"*Integrated Lights-Out (iLO) 8*\", \"*iLO 8*\"], \"cpe\": [\"hp:integrated_lights-out_8\", \"hp:integrated_lights-out_8_firmware\", \"hpe:integrated_lights-out_8_firmware\"] },\n"
   "      { \"platform\": \"ios\", \"names\": [\"IOS\", \"Cisco IOS\", \"Cisco IOS Software\"], \"cpe\": [\"cisco:ios\"] },\n"
   "      { \"platform\": \"ios-xe\", \"names\": [\"IOS XE\", \"Cisco IOS XE\", \"Cisco IOS XE Software\"], \"cpe\": [\"cisco:ios_xe\"] },\n"
   "      { \"platform\": \"junos\", \"names\": [\"Junos OS\", \"Junos\"], \"cpe\": [\"juniper:junos\"],\n"
   "        \"hardware\": {\n"
   "           \"ACX Series\": [{ \"type\": \"product_name\", \"pattern\": \"ACX*\" }],\n"
   "           \"EX Series\": [{ \"type\": \"product_name\", \"pattern\": \"EX*\" }],\n"
   "           \"MX Series\": [{ \"type\": \"product_name\", \"pattern\": \"MX*\" }, { \"type\": \"product_name\", \"pattern\": \"vMX*\" }],\n"
   "           \"NFX Series\": [{ \"type\": \"product_name\", \"pattern\": \"NFX*\" }],\n"
   "           \"PTX Series\": [{ \"type\": \"product_name\", \"pattern\": \"PTX*\" }],\n"
   "           \"QFX Series\": [{ \"type\": \"product_name\", \"pattern\": \"QFX*\" }],\n"
   "           \"SRX Series\": [{ \"type\": \"product_name\", \"pattern\": \"SRX*\" }, { \"type\": \"product_name\", \"pattern\": \"vSRX*\" }]\n"
   "        }\n"
   "      },\n"
   "      { \"platform\": \"junos-evo\", \"names\": [\"Junos OS Evolved\"], \"cpe\": [\"juniper:junos_os_evolved\"],\n"
   "        \"hardware\": {\n"
   "           \"ACX Series\": [{ \"type\": \"product_name\", \"pattern\": \"ACX*\" }],\n"
   "           \"PTX Series\": [{ \"type\": \"product_name\", \"pattern\": \"PTX*\" }],\n"
   "           \"QFX Series\": [{ \"type\": \"product_name\", \"pattern\": \"QFX*\" }]\n"
   "        }\n"
   "      },\n"
   "      { \"platform\": \"nx-os\", \"names\": [\"NX-OS\", \"Cisco NX-OS\", \"Cisco NX-OS Software\"], \"cpe\": [\"cisco:nx-os\"] },\n"
   "      { \"platform\": \"routerboot\", \"names\": [\"RouterBOOT\"] },\n"
   "      { \"platform\": \"routeros\", \"names\": [\"RouterOS\"], \"cpe\": [\"mikrotik:routeros\"] }\n"
   "   ]\n"
   "}\n";

/**
 * Get text of built-in product map
 */
const char *GetBuiltInProductMap()
{
   return s_builtInMap;
}

/**
 * Product map constructor
 */
ProductMap::ProductMap()
{
}

/**
 * Product map destructor
 */
ProductMap::~ProductMap()
{
   for(auto& v : m_vendors)
      json_decref(v.second.json);
   for(auto& p : m_platforms)
      json_decref(p.second.json);
   for(ProductMapping& p : m_products)
      json_decref(p.hardware);
}

/**
 * Get string elements of an array in lowercase. Returns false if element is present and is not an array of strings.
 */
static bool GetLowerCaseStrings(json_t *object, const char *name, std::vector<std::string> *strings)
{
   json_t *array = json_object_get(object, name);
   if (array == nullptr)
      return true;
   if (!json_is_array(array))
      return false;
   size_t i;
   json_t *element;
   json_array_foreach(array, i, element)
   {
      if (!json_is_string(element))
         return false;
      strings->push_back(ToLowerCase(json_string_value(element)));
   }
   return true;
}

/**
 * Remove product names of a platform
 */
void ProductMap::clearProducts(const std::string& platform)
{
   for(size_t i = 0; i < m_products.size(); )
   {
      if (m_products[i].platform == platform)
      {
         json_decref(m_products[i].hardware);
         m_products.erase(m_products.begin() + i);
      }
      else
      {
         i++;
      }
   }
}

/**
 * Load built-in map: platforms of the registry in libnxsrv, then vendors and product names
 */
bool ProductMap::loadBuiltIn(std::string *error)
{
   StructArray<FirmwarePlatform> platforms = GetFirmwarePlatforms();
   for(int i = 0; i < platforms.size(); i++)
   {
      const FirmwarePlatform *p = platforms.get(i);
      MappedPlatform platform;
      char *id = UTF8StringFromWideString(p->id);
      char *vendor = UTF8StringFromWideString(p->vendor);
      platform.vendor = vendor;
      platform.scheme = p->scheme;
      platform.json = json_object();
      json_object_set_new(platform.json, "id", json_string(id));
      json_object_set_new(platform.json, "vendor", json_string(vendor));
      json_object_set_new(platform.json, "name", json_string_w(p->name));
      json_object_set_new(platform.json, "scheme", json_string_w(FirmwareVersionSchemeName(p->scheme)));
      if (p->configDialect != ConfigDialect::NONE)
         json_object_set_new(platform.json, "config_dialect", json_string_w(ConfigDialectName(p->configDialect)));
      m_platforms[id] = platform;
      MemFree(id);
      MemFree(vendor);
   }

   json_error_t jsonError;
   json_t *map = json_loads(s_builtInMap, 0, &jsonError);
   if (map == nullptr)
   {
      *error = "built-in product map is not a valid JSON document";
      return false;
   }
   bool success = load(map, error);
   json_decref(map);
   return success;
}

/**
 * Load product map. Vendors and platforms replace those with the same ID; product names of a platform replace
 * names the platform had before.
 */
bool ProductMap::load(json_t *map, std::string *error)
{
   if (!json_is_object(map))
   {
      *error = "product map is not a JSON object";
      return false;
   }

   size_t i;
   json_t *element;
   json_array_foreach(json_object_get(map, "vendors"), i, element)
   {
      const char *id = json_object_get_string_utf8(element, "id", "");
      const char *name = json_object_get_string_utf8(element, "name", "");
      MappedVendor vendor;
      vendor.name = name;
      vendor.names.push_back(ToLowerCase(name));
      if ((*id == 0) || (*name == 0) || !GetLowerCaseStrings(element, "aliases", &vendor.names) || !GetLowerCaseStrings(element, "cna", &vendor.cna))
      {
         *error = "vendor without ID or name, or with invalid list of aliases or numbering authority names";
         return false;
      }

      // Record for the bundle does not have elements that are only for this tool
      vendor.json = json_copy(element);
      json_object_del(vendor.json, "cna");
      auto existing = m_vendors.find(id);
      if (existing != m_vendors.end())
         json_decref(existing->second.json);
      m_vendors[id] = vendor;
   }

   json_array_foreach(json_object_get(map, "platforms"), i, element)
   {
      const char *id = json_object_get_string_utf8(element, "id", "");
      const char *vendor = json_object_get_string_utf8(element, "vendor", "");
      String schemeName(json_object_get_string_utf8(element, "scheme", ""), "utf8");
      MappedPlatform platform;
      platform.vendor = vendor;
      if ((*id == 0) || ((*vendor != 0) && (m_vendors.find(vendor) == m_vendors.end())) || !ParseFirmwareVersionSchemeName(schemeName, &platform.scheme))
      {
         *error = "platform without ID, with unknown vendor or with unknown version scheme";
         if (*id != 0)
            error->append(" (").append(id).append(")");
         return false;
      }
      platform.json = json_incref(element);
      auto existing = m_platforms.find(id);
      if (existing != m_platforms.end())
         json_decref(existing->second.json);
      m_platforms[id] = platform;
   }

   std::set<std::string> replaced;
   json_array_foreach(json_object_get(map, "products"), i, element)
   {
      ProductMapping product;
      product.platform = json_object_get_string_utf8(element, "platform", "");
      auto platform = m_platforms.find(product.platform);
      json_t *hardware = json_object_get(element, "hardware");
      if ((platform == m_platforms.end()) || !GetLowerCaseStrings(element, "names", &product.names) || !GetLowerCaseStrings(element, "cpe", &product.cpe) ||
          ((hardware != nullptr) && !json_is_object(hardware)))
      {
         *error = "product with unknown platform or with invalid list of names, CPE names or hardware";
         if (!product.platform.empty())
            error->append(" (").append(product.platform).append(")");
         return false;
      }
      product.vendor = platform->second.vendor;
      product.scheme = platform->second.scheme;

      // Hardware names are compared in lowercase
      product.hardware = nullptr;
      if (hardware != nullptr)
      {
         product.hardware = json_object();
         const char *key;
         json_t *matchers;
         json_object_foreach(hardware, key, matchers)
         {
            if (!json_is_array(matchers) || (json_array_size(matchers) == 0))
            {
               json_decref(product.hardware);
               *error = "hardware without model matchers (" + product.platform + ")";
               return false;
            }
            json_object_set(product.hardware, ToLowerCase(key).c_str(), matchers);
         }
      }

      if (replaced.insert(product.platform).second)
         clearProducts(product.platform);
      m_products.push_back(product);
   }
   return true;
}

/**
 * Check if given name is a name of the vendor
 */
bool ProductMap::isVendorName(const std::string& vendorId, const char *name) const
{
   auto vendor = m_vendors.find(vendorId);
   if (vendor == m_vendors.end())
      return false;
   std::string value = ToLowerCase(Trim(name));
   for(const std::string& n : vendor->second.names)
   {
      if (n == value)
         return true;
   }
   return false;
}

/**
 * Check if given short name is a name of the vendor as CVE numbering authority
 */
bool ProductMap::isVendorCna(const std::string& vendorId, const char *shortName) const
{
   auto vendor = m_vendors.find(vendorId);
   if (vendor == m_vendors.end())
      return false;
   std::string value = ToLowerCase(Trim(shortName));
   for(const std::string& n : vendor->second.cna)
   {
      if (n == value)
         return true;
   }
   return false;
}

/**
 * Find vendor by its short name as CVE numbering authority. Returns name of the vendor, or nullptr if there
 * is no such vendor.
 */
const char *ProductMap::findVendorByCna(const char *shortName) const
{
   std::string value = ToLowerCase(Trim(shortName));
   for(auto& v : m_vendors)
   {
      for(const std::string& n : v.second.cna)
      {
         if (n == value)
            return v.second.name.c_str();
      }
   }
   return nullptr;
}

/**
 * Find platform of a product by names of vendor and product. Product that matches names of more than one
 * platform is not mapped (ambiguous is set): versions in such a statement cannot be told apart by platform.
 */
const ProductMapping *ProductMap::findByName(const char *vendor, const char *product, bool *ambiguous) const
{
   *ambiguous = false;
   std::string name = ToLowerCase(Trim(product));
   const ProductMapping *match = nullptr;
   for(const ProductMapping& p : m_products)
   {
      if (!p.vendor.empty() && !isVendorName(p.vendor, vendor))
         continue;
      for(const std::string& pattern : p.names)
      {
         if (!MatchStringA(pattern.c_str(), name.c_str(), true))
            continue;
         if ((match != nullptr) && (match->platform != p.platform))
         {
            *ambiguous = true;
            return nullptr;
         }
         match = &p;
         break;
      }
   }
   return match;
}

/**
 * Find platform of a product by CPE name (version 2.3, formatted string)
 */
const ProductMapping *ProductMap::findByCpe(const char *cpe) const
{
   // cpe:2.3:<part>:<vendor>:<product>:<version>:...
   if (strncmp(cpe, "cpe:2.3:", 8))
      return nullptr;
   const char *vendor = strchr(cpe + 8, ':');
   if (vendor == nullptr)
      return nullptr;
   vendor++;
   const char *product = strchr(vendor, ':');
   if (product == nullptr)
      return nullptr;
   const char *end = strchr(product + 1, ':');
   std::string name = ToLowerCase((end != nullptr) ? std::string(vendor, end - vendor) : std::string(vendor));

   for(const ProductMapping& p : m_products)
   {
      for(const std::string& n : p.cpe)
      {
         if (n == name)
            return &p;
      }
   }
   return nullptr;
}

/**
 * Write records as JSON Lines
 */
static void AppendRecord(std::string *output, json_t *record)
{
   char *text = json_dumps(record, JSON_COMPACT | JSON_SORT_KEYS);
   output->append(text);
   output->push_back('\n');
   MemFree(text);
}

/**
 * Get content of bundle member with vendors: vendors of known platforms, ordered by ID
 */
std::string ProductMap::getVendorRecords() const
{
   std::set<std::string> used;
   for(auto& p : m_platforms)
      used.insert(p.second.vendor);

   std::string output;
   for(auto& v : m_vendors)
   {
      if (used.find(v.first) != used.end())
         AppendRecord(&output, v.second.json);
   }
   return output;
}

/**
 * Get content of bundle member with platforms, ordered by ID
 */
std::string ProductMap::getPlatformRecords() const
{
   std::string output;
   for(auto& p : m_platforms)
      AppendRecord(&output, p.second.json);
   return output;
}
