/*
** NetXMS - Network Management System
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
** File: matching.cpp
**
**/

#include "advisory.h"
#include <set>

/**
 * What model matchers are compared with. Attributes are read from the subject once, when first matcher
 * of the kind is met.
 */
class SubjectIdentity
{
private:
   const AssessmentSubject& m_subject;
   bool m_oidLoaded;
   SNMP_ObjectId m_oid;
   bool m_productCodeLoaded;
   StringBuffer m_productCode;
   bool m_productNameLoaded;
   StringBuffer m_productName;
   bool m_cipLoaded;
   int32_t m_cipVendor;
   int32_t m_cipDeviceType;
   int32_t m_cipProductCode;

   int32_t getIntegerAttribute(const wchar_t *name) const
   {
      StringBuffer value;
      if (m_subject.getAttribute(name, &value) != AttributeState::PRESENT)
         return -1;
      wchar_t *eptr;
      long n = wcstol(value, &eptr, 10);
      return ((*eptr == 0) && !value.isEmpty() && (n >= 0) && (n <= 0xFFFF)) ? static_cast<int32_t>(n) : -1;
   }

public:
   SubjectIdentity(const AssessmentSubject& subject) : m_subject(subject)
   {
      m_oidLoaded = m_productCodeLoaded = m_productNameLoaded = m_cipLoaded = false;
      m_cipVendor = m_cipDeviceType = m_cipProductCode = -1;
   }

   /**
    * SNMP object ID of the object (not valid if object has none)
    */
   const SNMP_ObjectId& getObjectId()
   {
      if (!m_oidLoaded)
      {
         StringBuffer value;
         if (m_subject.getAttribute(L"snmpOID", &value) == AttributeState::PRESENT)
         {
            uint32_t oid[MAX_OID_LEN];
            size_t length = SnmpParseOIDW(value, oid, MAX_OID_LEN);
            if (length > 0)
               m_oid = SNMP_ObjectId(oid, length);
         }
         m_oidLoaded = true;
      }
      return m_oid;
   }

   /**
    * Product code of the object (empty if not known)
    */
   const wchar_t *getProductCode()
   {
      if (!m_productCodeLoaded)
      {
         if (m_subject.getAttribute(L"productCode", &m_productCode) != AttributeState::PRESENT)
            m_productCode.clear();
         m_productCodeLoaded = true;
      }
      return m_productCode;
   }

   /**
    * Product name of the object (empty if not known)
    */
   const wchar_t *getProductName()
   {
      if (!m_productNameLoaded)
      {
         if (m_subject.getAttribute(L"productName", &m_productName) != AttributeState::PRESENT)
            m_productName.clear();
         m_productNameLoaded = true;
      }
      return m_productName;
   }

   /**
    * Check EtherNet/IP identity of the object against CIP matcher
    */
   bool matchCipIdentity(const ModelMatcher& matcher)
   {
      if (!m_cipLoaded)
      {
         m_cipVendor = getIntegerAttribute(L"cipVendor");
         m_cipDeviceType = getIntegerAttribute(L"cipDeviceType");
         m_cipProductCode = getIntegerAttribute(L"cipProductCode");
         m_cipLoaded = true;
      }
      return (m_cipVendor == matcher.cipVendor) &&
         ((matcher.cipDeviceType == -1) || (m_cipDeviceType == matcher.cipDeviceType)) &&
         ((matcher.cipProductCode == -1) || (m_cipProductCode == matcher.cipProductCode));
   }
};

/**
 * Check object against model matchers of affects entry. Matchers are alternatives; an object without
 * the attribute a matcher needs does not match that matcher. Strength is the best among matchers that match.
 */
static bool MatchModels(const AffectsEntry& entry, SubjectIdentity *identity, ModelMatchStrength *strength)
{
   if (entry.models.isEmpty())
   {
      *strength = ModelMatchStrength::UNCONSTRAINED;
      return true;
   }

   bool weakMatch = false;
   for(int i = 0; i < entry.models.size(); i++)
   {
      const ModelMatcher *matcher = entry.models.get(i);
      bool matched = false;
      switch(matcher->type)
      {
         case ModelMatcherType::SNMP_OID:
         {
            // Prefix on whole elements of object ID
            const SNMP_ObjectId& oid = identity->getObjectId();
            matched = oid.isValid() && (oid.length() >= matcher->oidPrefix.length()) &&
               (memcmp(oid.value(), matcher->oidPrefix.value(), matcher->oidPrefix.length() * sizeof(uint32_t)) == 0);
            break;
         }
         case ModelMatcherType::PRODUCT_CODE:
            matched = (*identity->getProductCode() != 0) && MatchStringW(matcher->pattern, identity->getProductCode(), false);
            break;
         case ModelMatcherType::PRODUCT_NAME:
            if ((*identity->getProductName() != 0) && MatchStringW(matcher->pattern, identity->getProductName(), false))
               weakMatch = true;
            break;
         case ModelMatcherType::CIP:
            matched = identity->matchCipIdentity(*matcher);
            break;
      }
      if (matched)
      {
         *strength = ModelMatchStrength::STRONG;
         return true;
      }
   }

   *strength = ModelMatchStrength::WEAK;
   return weakMatch;
}

/**
 * Check firmware version against versions and version ranges of affects entry. Version matches when it is equal
 * to one of listed versions or is within one of the ranges; range with a bound that cannot be compared with
 * the version does not match.
 */
static bool MatchVersion(const AffectsEntry& entry, FirmwareVersionScheme scheme, const wchar_t *version)
{
   for(int i = 0; i < entry.versions.size(); i++)
   {
      if (CompareFirmwareVersions(scheme, version, entry.versions.get(i)) == FirmwareVersionOrder::EQUAL)
         return true;
   }

   for(int i = 0; i < entry.ranges.size(); i++)
   {
      const VersionRange *range = entry.ranges.get(i);
      if (!range->introduced.isEmpty())
      {
         FirmwareVersionOrder order = CompareFirmwareVersions(scheme, version, range->introduced);
         if ((order != FirmwareVersionOrder::EQUAL) && (order != FirmwareVersionOrder::GREATER))
            continue;
      }
      if (!range->fixed.isEmpty() && (CompareFirmwareVersions(scheme, version, range->fixed) != FirmwareVersionOrder::LESS))
         continue;
      if (!range->lastAffected.isEmpty())
      {
         FirmwareVersionOrder order = CompareFirmwareVersions(scheme, version, range->lastAffected);
         if ((order != FirmwareVersionOrder::EQUAL) && (order != FirmwareVersionOrder::LESS))
            continue;
      }
      return true;
   }
   return false;
}

/**
 * Find affects entries that apply to the object: entries on the platform of object's firmware whose versions
 * and model matchers match. Only firmware of the object itself is considered (not firmware of its components),
 * and firmware with version that is not valid on its platform matches nothing. If an entry that states
 * "not affected" matches, the object is left out of the whole record of that entry. Each entry is reported
 * once, even if object has several firmware entries that match it.
 */
void MatchAdvisories(const AdvisoryDataset& dataset, const AssessmentSubject& subject, StructArray<AdvisoryMatch> *matches)
{
   SubjectIdentity identity(subject);
   std::set<const VulnRecord*> excludedRecords;
   StructArray<AdvisoryMatch> candidates(0, 64);

   StructArray<FirmwareInfo> firmware = subject.getFirmware();
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      if ((fw->componentIndex != -1) || (fw->platform[0] == 0))
         continue;

      const StructArray<AffectsReference> *entries = dataset.getEntriesForPlatform(fw->platform);
      FirmwareVersionScheme scheme;
      bool platformEnabled;
      if ((entries == nullptr) || !dataset.resolvePlatform(fw->platform, &scheme, &platformEnabled) || !platformEnabled ||
          !IsValidFirmwareVersion(scheme, fw->version))
         continue;

      for(int j = 0; j < entries->size(); j++)
      {
         const AffectsReference *reference = entries->get(j);
         ModelMatchStrength strength;
         if (!MatchVersion(*reference->entry, scheme, fw->version) || !MatchModels(*reference->entry, &identity, &strength))
            continue;

         if (reference->entry->notAffected)
         {
            excludedRecords.insert(reference->record);
            continue;
         }

         bool duplicate = false;
         for(int k = 0; (k < candidates.size()) && !duplicate; k++)
            duplicate = (candidates.get(k)->entry == reference->entry);
         if (duplicate)
            continue;

         AdvisoryMatch match;
         match.record = reference->record;
         match.entry = reference->entry;
         match.modelMatch = strength;
         wcslcpy(match.version, fw->version, 64);
         candidates.add(match);
      }
   }

   for(int i = 0; i < candidates.size(); i++)
   {
      if (excludedRecords.find(candidates.get(i)->record) == excludedRecords.end())
         matches->add(*candidates.get(i));
   }
}

/**
 * Get name of confidence level
 */
const char *AdvisoryConfidenceName(AdvisoryConfidence confidence)
{
   static const char *names[] = { "exact", "probable", "possible" };
   return names[static_cast<int>(confidence)];
}

/**
 * Get confidence of a match from quality of advisory data and from the way the model was matched: the lower
 * of the two. Data of the vendor or of the publisher of the bundle with model matched by a firm attribute
 * (or any model) is exact; data of a third party or model matched by name only is probable; data derived
 * from product configurations of NVD is possible.
 */
AdvisoryConfidence GetMatchConfidence(const AdvisoryMatch& match)
{
   AdvisoryConfidence confidence;
   switch(match.entry->quality)
   {
      case AdvisoryQuality::THIRD_PARTY_CNA:
         confidence = AdvisoryConfidence::PROBABLE;
         break;
      case AdvisoryQuality::NVD:
         confidence = AdvisoryConfidence::POSSIBLE;
         break;
      default:
         confidence = AdvisoryConfidence::EXACT;
         break;
   }
   if ((match.modelMatch == ModelMatchStrength::WEAK) && (confidence == AdvisoryConfidence::EXACT))
      confidence = AdvisoryConfidence::PROBABLE;
   return confidence;
}

/**
 * Get severity of vulnerability (same scale as severity of events and policies) from its highest CVSS score
 * multiplied by 10: none (0.0) is normal, low (up to 3.9) is warning, medium (up to 6.9) is minor, high
 * (up to 8.9) is major, critical is critical. Vulnerability without score is treated as medium.
 */
int GetAdvisorySeverity(int32_t cvssScore)
{
   if (cvssScore < 0)
      return 2;
   if (cvssScore == 0)
      return 0;
   if (cvssScore < 40)
      return 1;
   if (cvssScore < 70)
      return 2;
   return (cvssScore < 90) ? 3 : 4;
}

/**
 * Get priority of exposure, the key findings are sorted by (higher is more urgent), on the scale from 0 to
 * 1000: CVSS score on the scale from 0 to 500 (250 if vulnerability has no score), plus what enrichment adds
 * (up to 500, see GetEnrichmentPriority); the sum is reduced to 80% for probable and to 50% for possible
 * exposure. Enrichment is nullptr if there is none for the vulnerability.
 */
int32_t GetAdvisoryPriority(int32_t cvssScore, AdvisoryConfidence confidence, const VulnEnrichment *enrichment)
{
   static const int32_t share[] = { 100, 80, 50 };
   int32_t base = ((cvssScore >= 0) ? std::min(cvssScore, 100) * 5 : 250) + GetEnrichmentPriority(enrichment);
   return base * share[static_cast<int>(confidence)] / 100;
}
