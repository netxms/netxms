/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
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
package org.netxms.nxmc.modules.kpi;

import java.time.LocalDate;
import java.util.Date;
import java.util.List;
import org.eclipse.swt.graphics.Color;
import org.netxms.client.kpi.KpiEitBasis;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.ThemeEngine;
import org.xnap.commons.i18n.I18n;

/**
 * Formatting helpers shared by KPI views
 */
public final class KpiDisplay
{
   /**
    * Energy and water components in display order
    */
   public static final String[] COMPONENTS = { "EIT", "EDC_GROSS", "EDC_BG", "RES_OS", "HU", "WIN", "WIN_FRE", "REUSE" };

   /**
    * KPIs in display order
    */
   public static final String[] KPIS = { "PUE", "WUE", "ERF", "REF", "LEEF" };

   /**
    * Private constructor
    */
   private KpiDisplay()
   {
   }

   /**
    * Format number with given number of decimal places.
    *
    * @param value value (may be null)
    * @param decimals number of decimal places
    * @return formatted value or empty string for null
    */
   public static String formatNumber(Double value, int decimals)
   {
      return (value != null) ? String.format("%." + decimals + "f", value) : "";
   }

   /**
    * Format fraction (0..1) as percentage.
    *
    * @param value fraction (may be null)
    * @return formatted percentage or empty string for null
    */
   public static String formatPercentage(Double value)
   {
      return (value != null) ? String.format("%.1f%%", value * 100.0) : "";
   }

   /**
    * Format day.
    *
    * @param day day (may be null)
    * @return formatted day or empty string for null
    */
   public static String formatDay(LocalDate day)
   {
      return (day != null) ? day.toString() : "";
   }

   /**
    * Format timestamp.
    *
    * @param timestamp timestamp (may be null)
    * @return formatted timestamp or empty string for null
    */
   public static String formatTimestamp(Date timestamp)
   {
      return (timestamp != null) ? DateFormatFactory.getDateTimeFormat().format(timestamp) : "";
   }

   /**
    * Join list of strings.
    *
    * @param list list (may be null)
    * @return comma separated elements or empty string
    */
   public static String join(List<String> list)
   {
      return ((list != null) && !list.isEmpty()) ? String.join(", ", list) : "";
   }

   /**
    * Get unit of energy or water component.
    *
    * @param component component name
    * @return unit
    */
   public static String getComponentUnit(String component)
   {
      return ("WIN".equals(component) || "WIN_FRE".equals(component)) ? "m\u00B3" : "kWh";
   }

   /**
    * Get number of decimal places for value of energy or water component.
    *
    * @param component component name
    * @return number of decimal places
    */
   public static int getComponentDecimals(String component)
   {
      return ("WIN".equals(component) || "WIN_FRE".equals(component)) ? 3 : 1;
   }

   /**
    * Get theme element path for given sample quality. Measured values use default colors.
    *
    * @param quality quality name
    * @return theme element path or null for default colors
    */
   private static String getQualityThemeElement(String quality)
   {
      if (quality == null)
         return null;
      switch(quality)
      {
         case "PROXY":
            return "Status.Minor";
         case "ESTIMATED":
            return "Status.Warning";
         case "INTERPOLATED":
            return "Status.Unknown";
         case "MISSING":
            return "Status.Critical";
         default:
            return null;
      }
   }

   /**
    * Get background color for given sample quality.
    *
    * @param quality quality name
    * @return background color or null for default
    */
   public static Color getQualityBackground(String quality)
   {
      String element = getQualityThemeElement(quality);
      return (element != null) ? ThemeEngine.getBackgroundColor(element) : null;
   }

   /**
    * Get foreground color for given sample quality.
    *
    * @param quality quality name
    * @return foreground color or null for default
    */
   public static Color getQualityForeground(String quality)
   {
      String element = getQualityThemeElement(quality);
      return (element != null) ? ThemeEngine.getForegroundColor(element) : null;
   }

   /**
    * Get human readable text for reason of skipped KPI computation.
    *
    * @param reason reason code
    * @return human readable text
    */
   public static String getSkipReasonText(String reason)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(reason)
      {
         case "ENGINE_DISABLED":
            return i18n.tr("KPI engine is disabled");
         case "PROVIDER_NOT_REGISTERED":
            return i18n.tr("KPI provider configured for this facility is not registered on the server");
         case "TIME_ZONE_UNAVAILABLE":
            return i18n.tr("Time zone of this facility is not available");
         case "FACILITY_IN_DESIGN":
            return i18n.tr("Facility is in design state");
         case "DATABASE_FAILURE":
            return i18n.tr("Database failure during last KPI computation");
         default:
            return reason;
      }
   }

   /**
    * Get human readable text for reason of undefined KPI value.
    *
    * @param reason reason code
    * @return human readable text
    */
   public static String getUndefinedReasonText(String reason)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(reason)
      {
         case "MISSING_INPUT":
            return i18n.tr("Missing input");
         case "ZERO_DENOMINATOR":
            return i18n.tr("Zero denominator");
         case "NOT_IN_SET":
            return i18n.tr("Not in definition set");
         default:
            return reason;
      }
   }

   /**
    * Format engine status as single line.
    *
    * @param status engine status
    * @return formatted status
    */
   public static String formatEngineStatus(KpiEngineStatus status)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      StringBuilder sb = new StringBuilder();
      sb.append(i18n.tr("Provider: "));
      sb.append((status.getProviderId() != null) ? status.getProviderId() : i18n.tr("none"));
      if (status.getMethodVersion() != null)
      {
         sb.append(" ");
         sb.append(status.getMethodVersion());
      }
      sb.append("   ");
      sb.append(i18n.tr("Last computed day: "));
      sb.append((status.getLastComputedDay() != null) ? status.getLastComputedDay().toString() : i18n.tr("none"));
      sb.append("   ");
      sb.append(i18n.tr("Last settled day: "));
      sb.append((status.getLastSettledDay() != null) ? status.getLastSettledDay().toString() : i18n.tr("none"));
      sb.append("   ");
      sb.append(i18n.tr("Provisional days: "));
      sb.append(status.getProvisionalDays());
      return sb.toString();
   }

   /**
    * Get warning text for engine status, if any.
    *
    * @param status engine status
    * @return warning text or null if there is nothing to warn about
    */
   public static String getEngineWarning(KpiEngineStatus status)
   {
      if (status.getSkipReason() != null)
         return getSkipReasonText(status.getSkipReason());
      if (!status.isEnabled())
         return getSkipReasonText("ENGINE_DISABLED");
      return null;
   }

   /**
    * Format shares of IT energy by measurement basis.
    *
    * @param shares shares of IT energy by measurement basis (fractions, indexed by basis)
    * @return formatted shares
    */
   public static String formatBasisShares(Double[] shares)
   {
      if (shares == null)
         return "";
      StringBuilder sb = new StringBuilder();
      for(int i = 0; i < shares.length; i++)
      {
         if (i > 0)
            sb.append(", ");
         sb.append(i);
         sb.append(": ");
         sb.append((shares[i] != null) ? String.format("%.1f%%", shares[i] * 100.0) : "-");
      }
      return sb.toString();
   }

   /**
    * Format shares of IT energy by measurement basis.
    *
    * @param shares shares of IT energy by measurement basis (fractions, indexed by basis)
    * @return formatted shares
    */
   public static String formatBasisShares(double[] shares)
   {
      if (shares == null)
         return "";
      StringBuilder sb = new StringBuilder();
      for(int i = 0; i < shares.length; i++)
      {
         if (i > 0)
            sb.append(", ");
         sb.append(i);
         sb.append(": ");
         sb.append(String.format("%.1f%%", shares[i] * 100.0));
      }
      return sb.toString();
   }

   /**
    * Format IT energy measurement basis.
    *
    * @param basis basis (may be null)
    * @return formatted basis
    */
   public static String formatEitBasis(KpiEitBasis basis)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      if (basis == null)
         return i18n.tr("not available");
      return i18n.tr("lowest basis {0}; shares by basis: {1}", (basis.getLowest() != null) ? basis.getLowest().toString() : i18n.tr("none"), formatBasisShares(basis.getShares()));
   }
}
