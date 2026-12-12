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

import org.eclipse.swt.graphics.Image;
import org.netxms.client.assess.AssessmentFinding;
import org.netxms.client.assess.AssessmentReason;
import org.netxms.client.assess.FindingState;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.xnap.commons.i18n.I18n;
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
