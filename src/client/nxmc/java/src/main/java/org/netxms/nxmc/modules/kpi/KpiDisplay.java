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
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.DateTime;
import org.netxms.client.NXCException;
import org.netxms.client.constants.PowerDomainType;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.client.kpi.KpiComputationResult;
import org.netxms.client.kpi.KpiDiagnostic;
import org.netxms.client.kpi.KpiEitBasis;
import org.netxms.client.kpi.KpiEmissionFactorPeriod;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.kpi.KpiLevel;
import org.netxms.client.kpi.KpiRatingClass;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.widgets.helpers.PowerDomainTypeLabels;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.WidgetHelper;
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
    * Metering profile slot states
    */
   public static final String[] SLOT_STATES = { "METERED", "PROXIED", "ABSENT", "NOT_APPLICABLE" };

   /**
    * Kinds of proxy declarations
    */
   public static final String[] PROXY_KINDS = { "ADD", "DEDUCT" };

   /**
    * Object classes of summing levels
    */
   public static final String[] LEVEL_CLASSES = { "Facility", "PowerDomain", "CoolingZone", "Rack" };

   /**
    * Kinds of energy attribute ledger entries
    */
   public static final String[] LEDGER_KINDS = { "PPA", "GOO", "OS_ADJ" };

   /**
    * Energy types of energy attribute ledger entries
    */
   public static final String[] ENERGY_TYPES = { "RENEWABLE", "NUCLEAR" };

   /**
    * Qualifying volumes of energy attribute ledger in display order
    */
   public static final String[] LEDGER_VOLUMES = { "ERES_PPA", "ERES_PPA_NC", "ERES_GOO", "ERES_GOO_NC", "ERES_OS_ADJ", "ENUC_PPA", "ENUC_PPA_NC", "ENUC_GOO", "ENUC_GOO_NC", "ENUC_OS_ADJ" };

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
    * Format emission factors applied within a window: the factor alone if it is the same for all days it is declared
    * for, otherwise each factor with the days it is applied to.
    *
    * @param periods emission factors by period (may be null)
    * @return formatted factors or empty string if there are none
    */
   public static String formatEmissionFactors(List<KpiEmissionFactorPeriod> periods)
   {
      if ((periods == null) || periods.isEmpty())
         return "";
      if (periods.size() == 1)
         return formatEmissionFactor(periods.get(0).getFactor());
      StringBuilder sb = new StringBuilder();
      for(KpiEmissionFactorPeriod p : periods)
      {
         if (sb.length() > 0)
            sb.append(", ");
         sb.append(formatEmissionFactor(p.getFactor())).append(" (").append(formatPeriod(p.getDayFrom(), p.getDayTo())).append(")");
      }
      return sb.toString();
   }

   /**
    * Format emission factor without insignificant zeros.
    *
    * @param factor emission factor (may be null)
    * @return formatted factor or empty string for null
    */
   private static String formatEmissionFactor(Double factor)
   {
      if (factor == null)
         return "";
      String text = String.format("%.6f", factor);
      return text.replaceAll("0+$", "").replaceAll("[.,]$", "");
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
         case "FACTOR_NOT_DECLARED":
            return i18n.tr("Emission factor not declared");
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
    * Format code-specific detail of diagnostic: name of missing input or number.
    *
    * @param diagnostic diagnostic
    * @return formatted detail
    */
   public static String formatDiagnosticDetail(KpiDiagnostic diagnostic)
   {
      if (diagnostic.getInputName() != null)
         return diagnostic.getInputName();
      return (diagnostic.getDetail() != null) ? diagnostic.getDetail().toString() : "";
   }

   /**
    * Format object set of model parameters belongs to.
    *
    * @param objectId power domain ID or null for the facility as a whole
    * @param objectName power domain name (null if not accessible)
    * @return formatted object name
    */
   public static String formatModelParameterObject(Long objectId, String objectName)
   {
      if (objectId == null)
         return LocalizationHelper.getI18n(KpiDisplay.class).tr("Facility");
      return (objectName != null) ? objectName : "[" + objectId + "]";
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

   /**
    * Check if current user can manage KPI configuration of given object.
    *
    * @param object object to check (may be null)
    * @return true if user has KPI management right on the object
    */
   public static boolean canManageKpi(AbstractObject object)
   {
      return (object != null) && ((object.getEffectiveRights() & UserAccessRights.OBJECT_ACCESS_MANAGE_KPI) != 0);
   }

   /**
    * Set date of date selector.
    *
    * @param control date selector
    * @param date date to set
    */
   public static void setDate(DateTime control, LocalDate date)
   {
      control.setDate(date.getYear(), date.getMonthValue() - 1, date.getDayOfMonth());
   }

   /**
    * Create labeled selector of a day.
    *
    * @param parent parent composite
    * @param label label text
    * @param initialDay initially selected day
    * @param layoutData layout data for labeled control
    * @return date selector
    */
   public static DateTime createDaySelector(Composite parent, String label, LocalDate initialDay, Object layoutData)
   {
      DateTime control = (DateTime)WidgetHelper.createLabeledControl(parent, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER, (p, s) -> new DateTime(p, s), label, layoutData);
      setDate(control, initialDay);
      return control;
   }

   /**
    * Get date from date selector.
    *
    * @param control date selector
    * @return selected date
    */
   public static LocalDate getDate(DateTime control)
   {
      return LocalDate.of(control.getYear(), control.getMonth() + 1, control.getDay());
   }

   /**
    * Get error text for failed KPI request, including reason reported by server.
    *
    * @param e exception
    * @return error text
    */
   public static String getErrorText(Exception e)
   {
      String text = e.getLocalizedMessage();
      if (e instanceof NXCException)
      {
         String reason = ((NXCException)e).getAdditionalInfo();
         if ((reason != null) && !reason.isEmpty() && ((text == null) || !text.contains(reason)))
            return (text != null) ? text + " (" + reason + ")" : reason;
      }
      return text;
   }

   /**
    * Get human readable text for metering profile slot state.
    *
    * @param state state name (may be null)
    * @return human readable text
    */
   public static String getSlotStateText(String state)
   {
      if (state == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(state)
      {
         case "METERED":
            return i18n.tr("Metered");
         case "PROXIED":
            return i18n.tr("Proxied");
         case "ABSENT":
            return i18n.tr("Absent");
         case "NOT_APPLICABLE":
            return i18n.tr("Not applicable");
         default:
            return state;
      }
   }

   /**
    * Get human readable text for kind of proxy declaration.
    *
    * @param kind kind name (may be null)
    * @return human readable text
    */
   public static String getProxyKindText(String kind)
   {
      if (kind == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(kind)
      {
         case "ADD":
            return i18n.tr("Add");
         case "DEDUCT":
            return i18n.tr("Deduct");
         default:
            return kind;
      }
   }

   /**
    * Get human readable name of object class of summing level.
    *
    * @param objectClass object class name (may be null)
    * @return human readable name
    */
   public static String getLevelClassText(String objectClass)
   {
      if (objectClass == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(objectClass)
      {
         case "Facility":
            return i18n.tr("Facility");
         case "PowerDomain":
            return i18n.tr("Power domain");
         case "CoolingZone":
            return i18n.tr("Cooling zone");
         case "Rack":
            return i18n.tr("Rack");
         default:
            return objectClass;
      }
   }

   /**
    * Get human readable name of power domain type given by its symbolic name.
    *
    * @param domainType symbolic name of power domain type (may be null)
    * @return human readable name
    */
   public static String getDomainTypeText(String domainType)
   {
      if (domainType == null)
         return "";
      try
      {
         return PowerDomainTypeLabels.get(PowerDomainType.valueOf(domainType));
      }
      catch(IllegalArgumentException e)
      {
         return domainType;
      }
   }

   /**
    * Format summing level.
    *
    * @param level level (may be null)
    * @return formatted level or empty string for null
    */
   public static String formatLevel(KpiLevel level)
   {
      if (level == null)
         return "";
      String text = getLevelClassText(level.getObjectClass());
      if (level.getDomainType() != null)
         text = (text.isEmpty() ? "" : text + " / ") + getDomainTypeText(level.getDomainType());
      return text;
   }

   /**
    * Get human readable name of facility declaration key.
    *
    * @param key declaration key
    * @return human readable name
    */
   public static String getDeclarationKeyText(String key)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(key)
      {
         case "reportedName":
            return i18n.tr("Reported name");
         case "operatorName":
            return i18n.tr("Operator name");
         case "dcType":
            return i18n.tr("Data center type");
         case "locationNuts3":
            return i18n.tr("Location (NUTS 3 code)");
         case "entryIntoOperation":
            return i18n.tr("Entry into operation");
         case "certification":
            return i18n.tr("Certification");
         case "gridFlexibility":
            return i18n.tr("Grid flexibility");
         case "wasteHeatReuseReady":
            return i18n.tr("Ready for waste heat reuse");
         case "mixedUseBuilding":
            return i18n.tr("Mixed-use building");
         case "freshwaterBasis":
            return i18n.tr("Freshwater classification basis");
         case "goGranularity":
            return i18n.tr("Granularity of guarantees of origin");
         case "gridEmissionFactor":
            return i18n.tr("Grid emission factor (gCO2eq/kWh)");
         case "generatorEmissionFactor":
            return i18n.tr("Back-up generator emission factor (gCO2eq/kWh)");
         case "emissionFactorBasis":
            return i18n.tr("Source and basis of emission factors");
         default:
            return key;
      }
   }

   /**
    * Get description of expected value of declaration with given format.
    *
    * @param format value format
    * @return description of expected value or null if format has no specific rules
    */
   public static String getDeclarationFormatHint(String format)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(format)
      {
         case "NUTS3":
            return i18n.tr("NUTS level 3 code: two letter country code followed by three letters or digits (for example DE300)");
         case "ENTRY_INTO_OPERATION":
            return i18n.tr("YYYY-MM or YYYY-MM-DD, or DESIGN:YYYY for facility that is not in operation yet");
         case "CERTIFICATION":
            return i18n.tr("NONE, SELF:<scheme>, or THIRD_PARTY:<scheme>");
         case "EMISSION_FACTOR":
            return i18n.tr("Number from 0 to 5000 with decimal point, in grams of CO2 equivalent per kWh (for example 92.5)");
         default:
            return null;
      }
   }

   /**
    * Get human readable text for value of declaration from enumerated vocabulary.
    *
    * @param value declared value (may be null)
    * @return human readable text
    */
   public static String getDeclarationValueText(String value)
   {
      if (value == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(value)
      {
         case "YES":
            return i18n.tr("Yes");
         case "NO":
            return i18n.tr("No");
         default:
            return value;
      }
   }

   /**
    * Format result of KPI computation request.
    *
    * @param result computation result
    * @return formatted result
    */
   public static String formatComputationResult(KpiComputationResult result)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      if (result.getTaskId() != null)
         return i18n.tr("Window is processed by background task {0}", result.getTaskId().toString());
      if (result.getComputedDays() != null)
         return i18n.tr("{0} days computed", result.getComputedDays().toString());
      return i18n.tr("Computation completed");
   }

   /**
    * Format rating class.
    *
    * @param ratingClass rating class
    * @return formatted rating class
    */
   public static String formatRatingClass(KpiRatingClass ratingClass)
   {
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      String low = (ratingClass.getLow() != null) ? ratingClass.getLow() : ratingClass.getValue();
      String high = (ratingClass.getHigh() != null) ? ratingClass.getHigh() : ratingClass.getValue();
      if (!low.equals(ratingClass.getValue()) || !high.equals(ratingClass.getValue()))
         return i18n.tr("Class {0} (low {1}, high {2})", ratingClass.getValue(), low, high);
      return i18n.tr("Class {0}", ratingClass.getValue());
   }

   /**
    * Format period of days.
    *
    * @param from first day (may be null)
    * @param to last day (may be null)
    * @return formatted period or empty string if both days are null
    */
   public static String formatPeriod(LocalDate from, LocalDate to)
   {
      if ((from == null) && (to == null))
         return "";
      return formatDay(from) + " \u2013 " + formatDay(to);
   }

   /**
    * Get name of user with given ID. If user is not yet synchronized with the client, synchronization is started and
    * given callback is called when it completes.
    *
    * @param userId user ID
    * @param callback synchronization completion callback (may be null)
    * @return user name or user ID in brackets if user is not known
    */
   public static String getUserName(int userId, Runnable callback)
   {
      AbstractUserObject user = Registry.getSession().findUserDBObjectById(userId, callback);
      return (user != null) ? user.getName() : ("[" + userId + "]");
   }

   /**
    * Get text for user who froze annual snapshot.
    *
    * @param userId user ID (0 if snapshot was frozen automatically)
    * @param callback user synchronization completion callback (may be null)
    * @return user name or text indicating automatic freeze
    */
   public static String getFrozenByText(int userId, Runnable callback)
   {
      return (userId == 0) ? LocalizationHelper.getI18n(KpiDisplay.class).tr("automatic") : getUserName(userId, callback);
   }

   /**
    * Get human readable text for kind of energy attribute ledger entry.
    *
    * @param kind kind name (may be null)
    * @return human readable text
    */
   public static String getLedgerKindText(String kind)
   {
      if (kind == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(kind)
      {
         case "PPA":
            return i18n.tr("Power purchase agreement");
         case "GOO":
            return i18n.tr("Guarantee of origin");
         case "OS_ADJ":
            return i18n.tr("On-site adjustment");
         default:
            return kind;
      }
   }

   /**
    * Get human readable text for energy type of energy attribute ledger entry.
    *
    * @param energyType energy type name (may be null)
    * @return human readable text
    */
   public static String getEnergyTypeText(String energyType)
   {
      if (energyType == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(energyType)
      {
         case "RENEWABLE":
            return i18n.tr("Renewable");
         case "NUCLEAR":
            return i18n.tr("Nuclear");
         default:
            return energyType;
      }
   }

   /**
    * Get human readable text for state of annual snapshot of reporting year.
    *
    * @param state state name (may be null)
    * @return human readable text
    */
   public static String getSnapshotStateText(String state)
   {
      if (state == null)
         return "";
      I18n i18n = LocalizationHelper.getI18n(KpiDisplay.class);
      switch(state)
      {
         case "NONE":
            return i18n.tr("Not frozen");
         case "FROZEN":
            return i18n.tr("Frozen");
         case "BLOCKED":
            return i18n.tr("Blocked");
         default:
            return state;
      }
   }
}
