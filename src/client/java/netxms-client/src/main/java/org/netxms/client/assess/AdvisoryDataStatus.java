/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.client.assess;

import java.util.ArrayList;
import java.util.List;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;

/**
 * Status of advisory data in use on the server: bundles the data came from, size of the data, and firmware platforms
 * it covers.
 */
public class AdvisoryDataStatus
{
   /**
    * Firmware platform covered by advisory data
    */
   public static class Platform
   {
      private String id;
      private String name;
      private String vendorId;
      private String vendorName;
      private boolean definedByBundle;
      private boolean enabled;
      private String versionSchemeName;
      private int affectsEntryCount;

      /**
       * Create platform from NXCP message.
       *
       * @param msg NXCP message
       * @param baseId base field ID
       */
      protected Platform(NXCPMessage msg, long baseId)
      {
         id = msg.getFieldAsString(baseId);
         name = msg.getFieldAsString(baseId + 1);
         vendorId = msg.getFieldAsString(baseId + 2);
         vendorName = msg.getFieldAsString(baseId + 3);
         definedByBundle = msg.getFieldAsBoolean(baseId + 4);
         enabled = msg.getFieldAsBoolean(baseId + 5);
         versionSchemeName = msg.getFieldAsString(baseId + 6);
         affectsEntryCount = msg.getFieldAsInt32(baseId + 7);
      }

      /**
       * @return platform ID
       */
      public String getId()
      {
         return id;
      }

      /**
       * @return display name of the platform (empty if not known)
       */
      public String getName()
      {
         return name;
      }

      /**
       * @return ID of platform vendor (empty if platform is not bound to single vendor)
       */
      public String getVendorId()
      {
         return vendorId;
      }

      /**
       * @return name of platform vendor as given by advisory bundle (empty if bundle does not define the vendor)
       */
      public String getVendorName()
      {
         return vendorName;
      }

      /**
       * @return true if platform is defined by advisory bundle, false if it is from the registry built into the server
       */
      public boolean isDefinedByBundle()
      {
         return definedByBundle;
      }

      /**
       * Check if platform is enabled. Platform defined by the bundle with version scheme that the server does not
       * implement is disabled: nothing is matched against it.
       *
       * @return true if platform is enabled
       */
      public boolean isEnabled()
      {
         return enabled;
      }

      /**
       * @return name of version scheme as given by advisory bundle (empty for built-in platform)
       */
      public String getVersionSchemeName()
      {
         return versionSchemeName;
      }

      /**
       * @return number of affects entries in use for the platform
       */
      public int getAffectsEntryCount()
      {
         return affectsEntryCount;
      }
   }

   private AssessmentBundle datasetBundle;
   private AssessmentBundle enrichmentBundle;
   private int vulnerabilityCount;
   private int affectsEntryCount;
   private int vendorCount;
   private int ruleCount;
   private int activeRuleCount;
   private int enrichmentRecordCount;
   private int knownExploitedCount;
   private List<Platform> platforms;

   /**
    * Create status from NXCP message.
    *
    * @param msg NXCP message
    */
   public AdvisoryDataStatus(NXCPMessage msg)
   {
      datasetBundle = (msg.getFieldAsInt32(NXCPCodes.VID_ELEMENT_LIST_BASE) != 0) ? new AssessmentBundle(msg, NXCPCodes.VID_ELEMENT_LIST_BASE) : null;
      enrichmentBundle = (msg.getFieldAsInt32(NXCPCodes.VID_ELEMENT_LIST_BASE + 0x20) != 0) ? new AssessmentBundle(msg, NXCPCodes.VID_ELEMENT_LIST_BASE + 0x20) : null;
      vulnerabilityCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_VULNERABILITIES);
      affectsEntryCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_AFFECTS_ENTRIES);
      vendorCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_VENDORS);
      ruleCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_RULES);
      activeRuleCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_ACTIVE_RULES);
      enrichmentRecordCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_ENRICHMENT_RECORDS);
      knownExploitedCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_KNOWN_EXPLOITED);

      int count = msg.getFieldAsInt32(NXCPCodes.VID_NUM_PLATFORMS);
      platforms = new ArrayList<>(count);
      long fieldId = NXCPCodes.VID_ADVISORY_PLATFORM_LIST_BASE;
      for(int i = 0; i < count; i++, fieldId += 0x10)
         platforms.add(new Platform(msg, fieldId));
   }

   /**
    * @return full bundle that vulnerability records and bundle rules in use came from, or null if none was imported
    */
   public AssessmentBundle getDatasetBundle()
   {
      return datasetBundle;
   }

   /**
    * @return bundle (full or enrichment) that enrichment data in use came from, or null if none was imported
    */
   public AssessmentBundle getEnrichmentBundle()
   {
      return enrichmentBundle;
   }

   /**
    * @return number of vulnerability records
    */
   public int getVulnerabilityCount()
   {
      return vulnerabilityCount;
   }

   /**
    * @return number of affects entries in all vulnerability records
    */
   public int getAffectsEntryCount()
   {
      return affectsEntryCount;
   }

   /**
    * @return number of vendors defined by advisory bundle
    */
   public int getVendorCount()
   {
      return vendorCount;
   }

   /**
    * @return number of advisory rules (rules of the bundle and local rules)
    */
   public int getRuleCount()
   {
      return ruleCount;
   }

   /**
    * @return number of advisory rules that are used for evaluation
    */
   public int getActiveRuleCount()
   {
      return activeRuleCount;
   }

   /**
    * @return number of vulnerabilities with enrichment data
    */
   public int getEnrichmentRecordCount()
   {
      return enrichmentRecordCount;
   }

   /**
    * @return number of vulnerabilities listed as known exploited
    */
   public int getKnownExploitedCount()
   {
      return knownExploitedCount;
   }

   /**
    * @return firmware platforms defined by advisory bundle, and built-in platforms that affects entries refer to
    */
   public List<Platform> getPlatforms()
   {
      return platforms;
   }
}
