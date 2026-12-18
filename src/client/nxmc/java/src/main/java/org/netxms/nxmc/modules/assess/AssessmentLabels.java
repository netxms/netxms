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
package org.netxms.nxmc.modules.assess;

import java.util.Date;
import java.util.Locale;
import org.eclipse.swt.graphics.Image;
import org.netxms.client.assess.AdvisoryRule;
import org.netxms.client.assess.AssessmentBundle;
import org.netxms.client.assess.AssessmentFinding;
import org.netxms.client.assess.AssessmentReason;
import org.netxms.client.assess.FindingConfidence;
import org.netxms.client.assess.FindingState;
import org.netxms.client.assess.Vulnerability;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.constants.Severity;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.xnap.commons.i18n.I18n;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Display names and images for assessment data
 */
public final class AssessmentLabels
{
   /**
    * ID of server component that provides assessment functionality
    */
   public static final String COMPONENT_ID = "ASSESS";

   /**
    * Get display name of finding state.
    *
    * @param state finding state
    * @return display name
    */
   public static String getStateName(FindingState state)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(state)
      {
         case COMPLIANT:
            return i18n.tr("Compliant");
         case VIOLATION:
            return i18n.tr("Violation");
         case SUPPRESSED:
            return i18n.tr("Suppressed");
         default:
            return i18n.tr("Not assessable");
      }
   }

   /**
    * Get display name of finding state for finding of a vulnerability.
    *
    * @param state finding state
    * @return display name
    */
   public static String getExposureStateName(FindingState state)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(state)
      {
         case COMPLIANT:
            return i18n.tr("Not exposed");
         case VIOLATION:
            return i18n.tr("Exposed");
         case SUPPRESSED:
            return i18n.tr("Suppressed");
         default:
            return i18n.tr("Possibly exposed");
      }
   }

   /**
    * Get position of finding state in the order where what needs attention comes first.
    *
    * @param state finding state
    * @return position of the state
    */
   public static int getStateOrder(FindingState state)
   {
      switch(state)
      {
         case VIOLATION:
            return 0;
         case NOT_ASSESSABLE:
            return 1;
         case SUPPRESSED:
            return 2;
         default:
            return 3;
      }
   }

   /**
    * Get display name of finding confidence.
    *
    * @param confidence finding confidence
    * @return display name
    */
   public static String getConfidenceName(FindingConfidence confidence)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(confidence)
      {
         case EXACT:
            return i18n.tr("Exact");
         case PROBABLE:
            return i18n.tr("Probable");
         default:
            return i18n.tr("Possible");
      }
   }

   /**
    * Get severity of vulnerability from its CVSS score, as the server does it for findings: none is normal, low is
    * warning, medium is minor, high is major, critical is critical. Vulnerability without score is treated as medium.
    *
    * @param vulnerability vulnerability
    * @return severity
    */
   public static Severity getSeverity(Vulnerability vulnerability)
   {
      if (!vulnerability.hasCvssScore())
         return Severity.MINOR;
      long score = Math.round(vulnerability.getCvssScore() * 10);
      if (score == 0)
         return Severity.NORMAL;
      if (score < 40)
         return Severity.WARNING;
      if (score < 70)
         return Severity.MINOR;
      return (score < 90) ? Severity.MAJOR : Severity.CRITICAL;
   }

   /**
    * Get CVSS score of vulnerability as text.
    *
    * @param vulnerability vulnerability (can be null)
    * @return score or empty string if vulnerability has no score
    */
   public static String getCvssScoreText(Vulnerability vulnerability)
   {
      return ((vulnerability != null) && vulnerability.hasCvssScore()) ? String.format(Locale.ROOT, "%.1f", vulnerability.getCvssScore()) : "";
   }

   /**
    * Get CVSS score of vulnerability for sorting.
    *
    * @param vulnerability vulnerability (can be null)
    * @return score or -1 if vulnerability has no score
    */
   public static double getCvssScore(Vulnerability vulnerability)
   {
      return ((vulnerability != null) && vulnerability.hasCvssScore()) ? vulnerability.getCvssScore() : -1;
   }

   /**
    * Get exploit prediction score of vulnerability for sorting.
    *
    * @param vulnerability vulnerability (can be null)
    * @return score or -1 if vulnerability has no score
    */
   public static double getEpssScore(Vulnerability vulnerability)
   {
      return ((vulnerability != null) && vulnerability.hasEpssScore()) ? vulnerability.getEpssScore() : -1;
   }

   /**
    * Get exploit prediction score of vulnerability (probability of exploitation) as text.
    *
    * @param vulnerability vulnerability (can be null)
    * @return score as percentage or empty string if vulnerability has no score
    */
   public static String getEpssScoreText(Vulnerability vulnerability)
   {
      return ((vulnerability != null) && vulnerability.hasEpssScore()) ? String.format(Locale.ROOT, "%.2f%%", vulnerability.getEpssScore() * 100) : "";
   }

   /**
    * Get display name of advisory rule origin.
    *
    * @param rule advisory rule
    * @return display name
    */
   public static String getRuleOriginName(AdvisoryRule rule)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(rule.getOrigin())
      {
         case BUNDLE:
            return i18n.tr("Bundle");
         case LOCAL_COPY:
            return i18n.tr("Local copy of bundle rule");
         default:
            return i18n.tr("Local");
      }
   }

   /**
    * Get display name of advisory rule state.
    *
    * @param rule advisory rule
    * @return display name
    */
   public static String getRuleStateName(AdvisoryRule rule)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(rule.getState())
      {
         case ACTIVE:
            return rule.isSupported() ? i18n.tr("Active") : i18n.tr("Active (condition not supported)");
         case DISABLED:
            return i18n.tr("Disabled");
         case REPLACED:
            return i18n.tr("Replaced by local rule");
         default:
            return i18n.tr("No such affects entry");
      }
   }

   /**
    * Get display name of bundle type.
    *
    * @param bundle bundle import record
    * @return display name
    */
   public static String getBundleTypeName(AssessmentBundle bundle)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(bundle.getType())
      {
         case FULL:
            return i18n.tr("Advisories");
         case ENRICHMENT:
            return i18n.tr("Enrichment");
         default:
            return i18n.tr("Policy pack");
      }
   }

   /**
    * Check if title of a vulnerability only repeats the beginning of its description. Records of sources that have no
    * title get the first sentence of the description as one.
    *
    * @param vulnerability vulnerability
    * @return true if title repeats the beginning of the description
    */
   private static boolean isTitlePartOfDescription(Vulnerability vulnerability)
   {
      String title = vulnerability.getTitle();
      if (title.endsWith("..."))
         title = title.substring(0, title.length() - 3);
      return vulnerability.getDescription().replace('\n', ' ').startsWith(title);
   }

   /**
    * Describe vulnerability: title, description, scores and listing as known exploited, one fact per line.
    *
    * @param vulnerability vulnerability
    * @return description
    */
   public static String getVulnerabilityDescription(Vulnerability vulnerability)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      StringBuilder sb = new StringBuilder(vulnerability.getId());
      if (!vulnerability.getTitle().isEmpty() && !isTitlePartOfDescription(vulnerability))
         sb.append(": ").append(vulnerability.getTitle());
      if (!vulnerability.isKnown())
      {
         sb.append("\n\n").append(i18n.tr("Record of this vulnerability is no longer in advisory data."));
         return sb.toString();
      }

      if (!vulnerability.getDescription().isEmpty())
         sb.append("\n\n").append(vulnerability.getDescription());
      sb.append('\n');
      if (vulnerability.isWithdrawn())
         sb.append('\n').append(i18n.tr("Record is withdrawn by its publisher."));
      if (vulnerability.hasCvssScore())
      {
         sb.append('\n').append(String.format(i18n.tr("CVSS score: %s"), getCvssScoreText(vulnerability)));
         if (!vulnerability.getCvssVector().isEmpty())
            sb.append(" (").append(vulnerability.getCvssVector()).append(')');
      }
      else
      {
         sb.append('\n').append(i18n.tr("No CVSS score"));
      }
      if (vulnerability.isKnownExploited())
      {
         sb.append('\n').append(i18n.tr("Known to be exploited"));
         if (vulnerability.getKnownExploitedSince() != null)
            sb.append(' ').append(String.format(i18n.tr("(listed %s)"), formatDate(vulnerability.getKnownExploitedSince())));
         if (vulnerability.getRemediationDueDate() != null)
            sb.append(", ").append(String.format(i18n.tr("remediation due %s"), formatDate(vulnerability.getRemediationDueDate())));
         if (vulnerability.isUsedInRansomware())
            sb.append(", ").append(i18n.tr("used in ransomware campaigns"));
      }
      if (vulnerability.hasEpssScore())
      {
         sb.append('\n').append(String.format(i18n.tr("Probability of exploitation (EPSS): %s"), getEpssScoreText(vulnerability)));
         sb.append(' ').append(String.format(i18n.tr("(percentile %s)"), String.format(Locale.ROOT, "%.1f%%", vulnerability.getEpssPercentile() * 100)));
      }
      if (vulnerability.getPublicationTime() != null)
         sb.append('\n').append(String.format(i18n.tr("Published: %s"), formatDate(vulnerability.getPublicationTime())));
      if (vulnerability.getModificationTime() != null)
         sb.append('\n').append(String.format(i18n.tr("Modified: %s"), formatDate(vulnerability.getModificationTime())));
      return sb.toString();
   }

   /**
    * Describe finding of a vulnerability on an object: what matched, why exposure is not certain, and suppression.
    *
    * @param finding finding of a vulnerability
    * @return description
    */
   public static String getExposureDescription(AssessmentFinding finding)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      StringBuilder sb = new StringBuilder();
      sb.append(String.format(i18n.tr("Firmware platform: %s (affects entry %s)"), finding.getPlatform(), finding.getSourceSubId()));
      String version = getMatchedVersion(finding);
      if (!version.isEmpty())
         sb.append('\n').append(String.format(i18n.tr("Installed version: %s"), version));
      if (!finding.getFixedVersions().isEmpty())
         sb.append('\n').append(String.format(i18n.tr("Fixed in: %s"), String.join(", ", finding.getFixedVersions())));
      sb.append('\n').append(String.format(i18n.tr("Confidence of the match: %s"), getConfidenceName(finding.getConfidence())));
      String reason = getReasonText(finding.getReason());
      if (!reason.isEmpty())
         sb.append("\n\n").append(reason);
      if (finding.isSuppressionDefined())
         sb.append("\n\n").append(getSuppressionDescription(finding));
      return sb.toString();
   }

   /**
    * Get firmware version of the object that matched affects entry, from evidence of a finding of a vulnerability.
    *
    * @param finding finding of a vulnerability
    * @return firmware version or empty string if evidence does not have it
    */
   public static String getMatchedVersion(AssessmentFinding finding)
   {
      try
      {
         for(JsonElement e : JsonParser.parseString(finding.getEvidence()).getAsJsonArray())
         {
            JsonObject item = e.getAsJsonObject();
            if ("firmware".equals(item.get("type").getAsString()) && item.has("version"))
               return item.get("version").getAsString();
         }
      }
      catch(Exception e)
      {
         // Evidence of unexpected structure has no version to show
      }
      return "";
   }

   /**
    * Describe suppression of a finding: who suppressed it, when and why.
    *
    * @param finding finding with suppression
    * @return description
    */
   public static String getSuppressionDescription(AssessmentFinding finding)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      AbstractUserObject user = Registry.getSession().findUserDBObjectById(finding.getSuppressedBy(), null);
      StringBuilder sb = new StringBuilder();
      sb.append(String.format(i18n.tr("Suppressed as false positive by %s on %s"), (user != null) ? user.getName() : ("[" + finding.getSuppressedBy() + "]"),
            formatDateTime(finding.getSuppressionTime())));
      if (!finding.getSuppressionComments().isEmpty())
         sb.append('\n').append(finding.getSuppressionComments());
      return sb.toString();
   }

   /**
    * Format date and time.
    *
    * @param date timestamp (can be null)
    * @return formatted timestamp or empty string if timestamp is not set
    */
   public static String formatDateTime(Date date)
   {
      return ((date != null) && (date.getTime() != 0)) ? DateFormatFactory.getDateTimeFormat().format(date) : "";
   }

   /**
    * Format date.
    *
    * @param date timestamp (can be null)
    * @return formatted date or empty string if timestamp is not set
    */
   public static String formatDate(Date date)
   {
      return ((date != null) && (date.getTime() != 0)) ? DateFormatFactory.getDateFormat().format(date) : "";
   }

   /**
    * Get image for finding: violation is shown with severity of the finding.
    *
    * @param finding assessment finding
    * @return image (owned by status display information, should not be disposed)
    */
   public static Image getStateImage(AssessmentFinding finding)
   {
      switch(finding.getState())
      {
         case COMPLIANT:
            return StatusDisplayInfo.getStatusImage(ObjectStatus.NORMAL);
         case VIOLATION:
            return StatusDisplayInfo.getStatusImage(finding.getSeverity());
         case SUPPRESSED:
            return StatusDisplayInfo.getStatusImage(ObjectStatus.DISABLED);
         default:
            return StatusDisplayInfo.getStatusImage(ObjectStatus.UNKNOWN);
      }
   }

   /**
    * Get explanation why result of assessment is unknown.
    *
    * @param reason reason code
    * @return explanation or empty string if there is no reason
    */
   public static String getReasonText(AssessmentReason reason)
   {
      final I18n i18n = LocalizationHelper.getI18n(AssessmentLabels.class);
      switch(reason)
      {
         case NO_FIRMWARE:
            return i18n.tr("No firmware information for required platform");
         case VERSION_NOT_COMPARABLE:
            return i18n.tr("Firmware version cannot be compared");
         case ATTRIBUTE_NOT_AVAILABLE:
            return i18n.tr("Attribute value is not known");
         case NO_BACKUP:
            return i18n.tr("No stored device configuration");
         case BINARY_BACKUP:
            return i18n.tr("Stored device configuration is binary");
         case NO_CONFIG_DIALECT:
            return i18n.tr("Configuration format of the device is not known");
         case BLOCK_NOT_SUPPORTED:
            return i18n.tr("Configuration format of the device has no blocks");
         case SCRIPT_ERROR:
            return i18n.tr("Script execution failed");
         case SCRIPT_NO_RESULT:
            return i18n.tr("Script returned no result");
         case SCRIPT_TIMEOUT:
            return i18n.tr("Script execution timed out");
         case NO_RULE:
            return i18n.tr("Vulnerability depends on feature or configuration of the device, and there is no rule to check that");
         case RULE_NOT_SUPPORTED:
            return i18n.tr("Advisory rule has condition that this version of the server cannot evaluate");
         default:
            return "";
      }
   }

   /**
    * Check if given text is a JSON object.
    *
    * @param text text to check
    * @return true if text is a JSON object
    */
   public static boolean isJsonObject(String text)
   {
      try
      {
         return JsonParser.parseString(text).isJsonObject();
      }
      catch(Exception e)
      {
         return false;
      }
   }

   /**
    * Private constructor to prevent instantiation
    */
   private AssessmentLabels()
   {
   }
}
