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
package org.netxms.nxmc.modules.kpi.dialogs;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.TreeSet;
import java.util.function.Function;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.ITableColorProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiCarbon;
import org.netxms.client.kpi.KpiComponentTotal;
import org.netxms.client.kpi.KpiEmissionFactorPeriod;
import org.netxms.client.kpi.KpiRatingClass;
import org.netxms.client.kpi.KpiSnapshotInfo;
import org.netxms.client.kpi.KpiValue;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Field by field comparison of KPI window frozen in annual snapshot with window derived from current data
 */
public class KpiSnapshotComparisonDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiSnapshotComparisonDialog.class);

   private KpiSnapshotInfo info;
   private KpiWindow snapshotWindow;
   private KpiWindow liveWindow;
   private List<Row> rows = new ArrayList<>();
   private SortableTableViewer viewer;
   private Button differencesOnly;

   /**
    * Comparison row
    */
   private static class Row
   {
      String group;
      String item;
      String snapshotText;
      String liveText;
      String difference;
      boolean differs;

      /**
       * Create row with textual values. Values differ when their texts differ.
       *
       * @param group group name
       * @param item field name
       * @param snapshotText value from snapshot
       * @param liveText value from live data
       */
      Row(String group, String item, String snapshotText, String liveText)
      {
         this.group = group;
         this.item = item;
         this.snapshotText = snapshotText;
         this.liveText = liveText;
         this.difference = "";
         this.differs = !Objects.equals(snapshotText, liveText);
      }

      /**
       * Create row with numeric values. Values differ when their texts (rounded to given number of decimal places)
       * differ; difference is calculated when both values are present.
       *
       * @param group group name
       * @param item field name
       * @param snapshotValue numeric value from snapshot (may be null)
       * @param snapshotText formatted value from snapshot
       * @param liveValue numeric value from live data (may be null)
       * @param liveText formatted value from live data
       * @param decimals number of decimal places
       */
      Row(String group, String item, Double snapshotValue, String snapshotText, Double liveValue, String liveText, int decimals)
      {
         this(group, item, snapshotText, liveText);
         if (differs && (snapshotValue != null) && (liveValue != null))
         {
            String delta = KpiDisplay.formatNumber(liveValue - snapshotValue, decimals);
            difference = (liveValue > snapshotValue) ? "+" + delta : delta;
         }
      }
   }

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param info header of compared snapshot
    * @param snapshotWindow KPI window from snapshot content
    * @param liveWindow KPI window derived from current data for the same reporting year and definition set
    */
   public KpiSnapshotComparisonDialog(Shell parentShell, KpiSnapshotInfo info, KpiWindow snapshotWindow, KpiWindow liveWindow)
   {
      super(parentShell);
      this.info = info;
      this.snapshotWindow = snapshotWindow;
      this.liveWindow = liveWindow;
      buildRows();
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Annual Snapshot {0} Version {1} Compared with Live Data", Integer.toString(info.getReportingYear()), Integer.toString(info.getVersion())));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#isResizable()
    */
   @Override
   protected boolean isResizable()
   {
      return true;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.OK_ID, i18n.tr("Close"), true);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      int count = 0;
      for(Row r : rows)
         if (r.differs)
            count++;

      Label summary = new Label(dialogArea, SWT.WRAP);
      summary.setText((count == 0) ? i18n.tr("Live data matches the snapshot frozen at {0}.", KpiDisplay.formatTimestamp(info.getFrozenAt()))
            : i18n.tr("{0} fields of live data differ from the snapshot frozen at {1}.", Integer.toString(count), KpiDisplay.formatTimestamp(info.getFrozenAt())));
      summary.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));

      differencesOnly = new Button(dialogArea, SWT.CHECK);
      differencesOnly.setText(i18n.tr("Show &differences only"));
      differencesOnly.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            viewer.refresh();
         }
      });

      final String[] names = { i18n.tr("Group"), i18n.tr("Field"), i18n.tr("Snapshot"), i18n.tr("Live"), i18n.tr("Difference") };
      final int[] widths = { 160, 180, 220, 220, 120 };
      viewer = new SortableTableViewer(dialogArea, names, widths, -1, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new RowLabelProvider());
      viewer.addFilter(new ViewerFilter() {
         @Override
         public boolean select(Viewer v, Object parentElement, Object element)
         {
            return !differencesOnly.getSelection() || ((Row)element).differs;
         }
      });
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 900;
      gd.heightHint = 500;
      viewer.getControl().setLayoutData(gd);
      viewer.setInput(rows);

      return dialogArea;
   }

   /**
    * Build comparison rows
    */
   private void buildRows()
   {
      String groupWindow = i18n.tr("Window");
      rows.add(new Row(groupWindow, i18n.tr("Days"), formatDays(snapshotWindow), formatDays(liveWindow)));
      rows.add(new Row(groupWindow, i18n.tr("Definition set"), formatSet(snapshotWindow), formatSet(liveWindow)));
      rows.add(new Row(groupWindow, i18n.tr("IT energy measurement basis"), KpiDisplay.formatEitBasis(snapshotWindow.getEitBasis()), KpiDisplay.formatEitBasis(liveWindow.getEitBasis())));
      rows.add(new Row(groupWindow, i18n.tr("Non-conformant basis"), formatBoolean(snapshotWindow.isNonConformantBasis()), formatBoolean(liveWindow.isNonConformantBasis())));
      rows.add(new Row(groupWindow, i18n.tr("Ledger entries"), formatIds(snapshotWindow.getLedgerEntryIds()), formatIds(liveWindow.getLedgerEntryIds())));

      String groupKpi = i18n.tr("KPI");
      for(String name : mergeKeys(KpiDisplay.KPIS, snapshotWindow.getKpis(), liveWindow.getKpis()))
         rows.add(createValueRow(groupKpi, name, get(snapshotWindow.getKpis(), name), get(liveWindow.getKpis(), name), 3));
      rows.add(new Row(groupKpi, i18n.tr("PUE class"), formatClass(snapshotWindow, (w) -> w.getPueClass()), formatClass(liveWindow, (w) -> w.getPueClass())));
      rows.add(new Row(groupKpi, i18n.tr("WUE class"), formatClass(snapshotWindow, (w) -> w.getWueClass()), formatClass(liveWindow, (w) -> w.getWueClass())));

      KpiCarbon snapshotCarbon = snapshotWindow.getCarbon();
      KpiCarbon liveCarbon = liveWindow.getCarbon();
      String groupCarbon = i18n.tr("Carbon emissions");
      rows.add(createValueRow(groupCarbon, "CUE", getCarbonValue(snapshotCarbon, (c) -> c.getCue()), getCarbonValue(liveCarbon, (c) -> c.getCue()), 3));
      rows.add(createValueRow(groupCarbon, i18n.tr("Emissions (kgCO2eq)"), getCarbonValue(snapshotCarbon, (c) -> c.getEmissions()), getCarbonValue(liveCarbon, (c) -> c.getEmissions()), 3));
      rows.add(createValueRow(groupCarbon, i18n.tr("Grid emissions (kgCO2eq)"), getCarbonValue(snapshotCarbon, (c) -> c.getGridEmissions()),
            getCarbonValue(liveCarbon, (c) -> c.getGridEmissions()), 3));
      rows.add(createValueRow(groupCarbon, i18n.tr("Back-up generator emissions (kgCO2eq)"), getCarbonValue(snapshotCarbon, (c) -> c.getGeneratorEmissions()),
            getCarbonValue(liveCarbon, (c) -> c.getGeneratorEmissions()), 3));
      rows.add(createValueRow(groupCarbon, i18n.tr("Grid energy (kWh)"), getCarbonValue(snapshotCarbon, (c) -> c.getGridEnergy()), getCarbonValue(liveCarbon, (c) -> c.getGridEnergy()), 3));
      rows.add(createValueRow(groupCarbon, i18n.tr("Back-up generator energy (kWh)"), getCarbonValue(snapshotCarbon, (c) -> c.getGeneratorEnergy()),
            getCarbonValue(liveCarbon, (c) -> c.getGeneratorEnergy()), 3));
      rows.add(new Row(groupCarbon, i18n.tr("Grid emission factor (gCO2eq/kWh)"), formatFactors(snapshotCarbon, (c) -> c.getGridFactors()), formatFactors(liveCarbon, (c) -> c.getGridFactors())));
      rows.add(new Row(groupCarbon, i18n.tr("Back-up generator emission factor (gCO2eq/kWh)"), formatFactors(snapshotCarbon, (c) -> c.getGeneratorFactors()),
            formatFactors(liveCarbon, (c) -> c.getGeneratorFactors())));

      String groupQuantity = i18n.tr("Regulatory quantity");
      for(String name : mergeKeys(new String[0], snapshotWindow.getQuantities(), liveWindow.getQuantities()))
         rows.add(createValueRow(groupQuantity, name, get(snapshotWindow.getQuantities(), name), get(liveWindow.getQuantities(), name), 3));

      String groupComponent = i18n.tr("Component total");
      for(String name : mergeKeys(KpiDisplay.COMPONENTS, snapshotWindow.getComponents(), liveWindow.getComponents()))
      {
         KpiComponentTotal s = get(snapshotWindow.getComponents(), name);
         KpiComponentTotal l = get(liveWindow.getComponents(), name);
         int decimals = KpiDisplay.getComponentDecimals(name);
         String unit = KpiDisplay.getComponentUnit(name);
         Double sv = (s != null) ? s.getValue() : null;
         Double lv = (l != null) ? l.getValue() : null;
         rows.add(new Row(groupComponent, name + " (" + unit + ")", sv, formatComponentValue(s, decimals), lv, formatComponentValue(l, decimals), decimals));
         rows.add(new Row(groupComponent, i18n.tr("{0} quality", name), (s != null) ? s.getQuality() : "", (l != null) ? l.getQuality() : ""));
         rows.add(new Row(groupComponent, i18n.tr("{0} completeness", name), (s != null) ? KpiDisplay.formatPercentage(s.getCompleteness()) : "",
               (l != null) ? KpiDisplay.formatPercentage(l.getCompleteness()) : ""));
      }
   }

   /**
    * Get value from map that may be null.
    *
    * @param map map (may be null)
    * @param key key
    * @return value or null
    */
   private static <T> T get(Map<String, T> map, String key)
   {
      return (map != null) ? map.get(key) : null;
   }

   /**
    * Merge keys of two maps, keys from given list first (in list order), then remaining keys in alphabetical order.
    *
    * @param ordered keys in display order
    * @param a first map (may be null)
    * @param b second map (may be null)
    * @return merged keys
    */
   private static Set<String> mergeKeys(String[] ordered, Map<String, ?> a, Map<String, ?> b)
   {
      Set<String> others = new TreeSet<>();
      if (a != null)
         others.addAll(a.keySet());
      if (b != null)
         others.addAll(b.keySet());
      Set<String> keys = new LinkedHashSet<>();
      for(String k : ordered)
      {
         if (others.remove(k))
            keys.add(k);
      }
      keys.addAll(others);
      return keys;
   }

   /**
    * Get value from carbon emissions that may be absent (snapshot frozen by server that did not derive them).
    */
   private static KpiValue getCarbonValue(KpiCarbon carbon, Function<KpiCarbon, KpiValue> getter)
   {
      return (carbon != null) ? getter.apply(carbon) : null;
   }

   /**
    * Format emission factors of carbon emissions that may be absent.
    */
   private static String formatFactors(KpiCarbon carbon, Function<KpiCarbon, List<KpiEmissionFactorPeriod>> getter)
   {
      return (carbon != null) ? KpiDisplay.formatEmissionFactors(getter.apply(carbon)) : "";
   }

   /**
    * Create row comparing KPI or regulatory quantity values.
    */
   private Row createValueRow(String group, String name, KpiValue s, KpiValue l, int decimals)
   {
      Double sv = ((s != null) && s.isDefined()) ? s.getValue() : null;
      Double lv = ((l != null) && l.isDefined()) ? l.getValue() : null;
      return new Row(group, name, sv, formatValue(s, decimals), lv, formatValue(l, decimals), decimals);
   }

   /**
    * Format KPI or regulatory quantity value with bounds.
    */
   private String formatValue(KpiValue v, int decimals)
   {
      if (v == null)
         return "";
      if (!v.isDefined())
         return i18n.tr("undefined ({0})", KpiDisplay.getUndefinedReasonText(v.getUndefined()));
      StringBuilder sb = new StringBuilder(KpiDisplay.formatNumber(v.getValue(), decimals));
      if ((v.getLower() != null) || (v.getUpper() != null))
         sb.append(" [").append(KpiDisplay.formatNumber(v.getLower(), decimals)).append(" \u2013 ").append(KpiDisplay.formatNumber(v.getUpper(), decimals)).append("]");
      return sb.toString();
   }

   /**
    * Format component total value.
    */
   private static String formatComponentValue(KpiComponentTotal t, int decimals)
   {
      return (t != null) ? KpiDisplay.formatNumber(t.getValue(), decimals) : "";
   }

   /**
    * Format rating class of window.
    */
   private String formatClass(KpiWindow w, Function<KpiWindow, KpiRatingClass> getter)
   {
      if (!w.isClassApplicable())
         return i18n.tr("not applicable");
      KpiRatingClass c = getter.apply(w);
      return ((c != null) && (c.getValue() != null)) ? KpiDisplay.formatRatingClass(c) : "";
   }

   /**
    * Format days covered by window.
    */
   private String formatDays(KpiWindow w)
   {
      String text = KpiDisplay.formatPeriod(w.getDayFrom(), w.getDayTo());
      return (w.getClipDay() != null) ? text + i18n.tr(" (clipped at {0})", w.getClipDay().toString()) : text;
   }

   /**
    * Format definition set of window.
    */
   private static String formatSet(KpiWindow w)
   {
      return ((w.getSetId() != null) ? w.getSetId() : "") + ((w.getSetVersion() != null) ? " " + w.getSetVersion() : "");
   }

   /**
    * Format boolean value.
    */
   private String formatBoolean(boolean value)
   {
      return value ? i18n.tr("Yes") : i18n.tr("No");
   }

   /**
    * Format list of ledger entry IDs (sorted).
    */
   private static String formatIds(List<Long> ids)
   {
      if ((ids == null) || ids.isEmpty())
         return "";
      Long[] sorted = ids.toArray(new Long[ids.size()]);
      Arrays.sort(sorted);
      StringBuilder sb = new StringBuilder();
      for(Long id : sorted)
      {
         if (sb.length() > 0)
            sb.append(", ");
         sb.append(id);
      }
      return sb.toString();
   }

   /**
    * Label provider for comparison rows
    */
   private static class RowLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
   {
      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
       */
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         return null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
       */
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         Row r = (Row)element;
         switch(columnIndex)
         {
            case 0:
               return r.group;
            case 1:
               return r.item;
            case 2:
               return (r.snapshotText != null) ? r.snapshotText : "";
            case 3:
               return (r.liveText != null) ? r.liveText : "";
            case 4:
               return r.difference;
            default:
               return "";
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         return ((Row)element).differs ? ThemeEngine.getForegroundColor("Status.Warning") : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         return ((Row)element).differs ? ThemeEngine.getBackgroundColor("Status.Warning") : null;
      }
   }
}
