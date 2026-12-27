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
package org.netxms.nxmc.modules.kpi.widgets;

import java.util.AbstractMap;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Map.Entry;
import org.eclipse.jface.resource.JFaceResources;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.ITableColorProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.kpi.KpiCarbon;
import org.netxms.client.kpi.KpiComponentTotal;
import org.netxms.client.kpi.KpiLedgerContribution;
import org.netxms.client.kpi.KpiRatingClass;
import org.netxms.client.kpi.KpiValue;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.xnap.commons.i18n.I18n;

/**
 * Summary of derived KPI window: window information, KPI tiles, IT energy measurement basis, carbon emissions,
 * component totals and energy attribute ledger contributions.
 */
public class KpiWindowSummary extends Composite
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiWindowSummary.class);

   private Label windowInfo;
   private Tile[] tiles = new Tile[KpiDisplay.KPIS.length];
   private Tile cueTile;
   private Label eitBasisLine;
   private Label carbonLine;
   private Label eitBasisWarning;
   private Label onSiteRenewableWarning;
   private Label gridEnergyWarning;
   private SortableTableViewer componentViewer;
   private SortableTableViewer ledgerViewer;

   /**
    * KPI tile
    */
   private static class Tile
   {
      Label value;
      Label bounds;
      Label details;
   }

   /**
    * Create widget.
    *
    * @param parent parent composite
    * @param style widget style
    */
   public KpiWindowSummary(Composite parent, int style)
   {
      super(parent, style);

      GridLayout layout = new GridLayout();
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      setLayout(layout);

      windowInfo = new Label(this, SWT.NONE);
      windowInfo.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Composite tileArea = new Composite(this, SWT.NONE);
      layout = new GridLayout();
      layout.numColumns = KpiDisplay.KPIS.length + 1;
      layout.makeColumnsEqualWidth = true;
      layout.marginWidth = 0;
      tileArea.setLayout(layout);
      tileArea.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));
      for(int i = 0; i < KpiDisplay.KPIS.length; i++)
         tiles[i] = createTile(tileArea, KpiDisplay.KPIS[i]);
      cueTile = createTile(tileArea, i18n.tr("CUE (kgCO2eq/kWh)"));

      eitBasisLine = new Label(this, SWT.NONE);
      eitBasisLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      carbonLine = new Label(this, SWT.NONE);
      carbonLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      eitBasisWarning = createWarning(i18n.tr("IT energy is not measured at conformant basis for whole window"));
      onSiteRenewableWarning = createWarning(i18n.tr("On-site adjustments in the ledger deduct more than on-site renewable generation of the window"));
      gridEnergyWarning = createWarning(i18n.tr("Generation on site and heat upgrade exceed gross energy supply on at least one day of the window; grid energy of such day is taken as zero"));

      SashForm sashForm = new SashForm(this, SWT.VERTICAL);
      sashForm.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      Composite componentArea = createTableArea(sashForm, i18n.tr("Component totals"));
      final String[] componentColumns = { i18n.tr("Component"), i18n.tr("Value"), i18n.tr("Unit"), i18n.tr("Quality"), i18n.tr("Bounds"), i18n.tr("Completeness"), i18n.tr("Days missing / total") };
      final int[] componentWidths = { 120, 140, 60, 110, 200, 110, 150 };
      componentViewer = new SortableTableViewer(componentArea, componentColumns, componentWidths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      componentViewer.getControl().setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      componentViewer.setContentProvider(new ArrayContentProvider());
      componentViewer.setLabelProvider(new ComponentLabelProvider());

      Composite ledgerArea = createTableArea(sashForm, i18n.tr("Energy attribute ledger contributions"));
      final String[] ledgerColumns = { i18n.tr("Entry ID"), i18n.tr("Kind"), i18n.tr("Energy type"), i18n.tr("Quantity"), i18n.tr("Report year"), i18n.tr("Qualifies"),
            i18n.tr("Regulatory quantity"), i18n.tr("Window volume"), i18n.tr("Reason") };
      final int[] ledgerWidths = { 80, 120, 120, 120, 90, 80, 150, 120, 250 };
      ledgerViewer = new SortableTableViewer(ledgerArea, ledgerColumns, ledgerWidths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      ledgerViewer.getControl().setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      ledgerViewer.setContentProvider(new ArrayContentProvider());
      LedgerLabelProvider ledgerLabelProvider = new LedgerLabelProvider();
      ledgerViewer.setLabelProvider(ledgerLabelProvider);
      ledgerViewer.setComparator(new ElementLabelComparator(ledgerLabelProvider));

      sashForm.setWeights(new int[] { 55, 45 });
   }

   /**
    * Create area with heading for table.
    *
    * @param parent parent composite
    * @param title heading
    * @return created area
    */
   private static Composite createTableArea(Composite parent, String title)
   {
      Composite area = new Composite(parent, SWT.NONE);
      GridLayout layout = new GridLayout();
      layout.marginWidth = 0;
      area.setLayout(layout);
      Label label = new Label(area, SWT.NONE);
      label.setText(title);
      label.setFont(JFaceResources.getBannerFont());
      return area;
   }

   /**
    * Create KPI tile.
    *
    * @param parent parent composite
    * @param name KPI name
    * @return tile
    */
   private static Tile createTile(Composite parent, String name)
   {
      Composite area = new Composite(parent, SWT.BORDER);
      area.setLayout(new GridLayout());
      area.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      Label title = new Label(area, SWT.NONE);
      title.setText(name);
      title.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Tile tile = new Tile();
      tile.value = new Label(area, SWT.NONE);
      tile.value.setFont(JFaceResources.getHeaderFont());
      tile.value.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      tile.bounds = new Label(area, SWT.NONE);
      tile.bounds.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      tile.details = new Label(area, SWT.NONE);
      tile.details.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      return tile;
   }

   /**
    * Show derived window.
    *
    * @param window derived window or null to clear
    */
   public void setWindow(KpiWindow window)
   {
      if (window == null)
      {
         windowInfo.setText("");
         for(Tile t : tiles)
         {
            t.value.setText("");
            t.bounds.setText("");
            t.details.setText("");
         }
         cueTile.value.setText("");
         cueTile.bounds.setText("");
         cueTile.details.setText("");
         eitBasisLine.setText("");
         carbonLine.setText("");
         setWarningVisible(eitBasisWarning, false);
         setWarningVisible(onSiteRenewableWarning, false);
         setWarningVisible(gridEnergyWarning, false);
         componentViewer.setInput(new Object[0]);
         ledgerViewer.setInput(new Object[0]);
         return;
      }

      StringBuilder sb = new StringBuilder();
      sb.append(i18n.tr("Days {0} to {1}", KpiDisplay.formatDay(window.getDayFrom()), KpiDisplay.formatDay(window.getDayTo())));
      if (window.getClipDay() != null)
         sb.append(i18n.tr(" (clipped at {0})", window.getClipDay().toString()));
      if (window.getSetId() != null)
      {
         sb.append("   ");
         sb.append(i18n.tr("Definition set: {0} {1}", window.getSetId(), (window.getSetVersion() != null) ? window.getSetVersion() : ""));
      }
      windowInfo.setText(sb.toString());

      Map<String, KpiValue> kpis = window.getKpis();
      for(int i = 0; i < KpiDisplay.KPIS.length; i++)
      {
         String name = KpiDisplay.KPIS[i];
         KpiValue v = (kpis != null) ? kpis.get(name) : null;
         KpiRatingClass ratingClass = null;
         if (window.isClassApplicable())
         {
            if (name.equals("PUE"))
               ratingClass = window.getPueClass();
            else if (name.equals("WUE"))
               ratingClass = window.getWueClass();
         }
         showTile(tiles[i], v, ratingClass);
      }

      eitBasisLine.setText(i18n.tr("IT energy measurement basis: {0}", KpiDisplay.formatEitBasis(window.getEitBasis())));
      setWarningVisible(eitBasisWarning, window.isNonConformantBasis());
      setWarningVisible(onSiteRenewableWarning, window.isNegativeOnSiteRenewable());

      KpiCarbon carbon = window.getCarbon();
      showTile(cueTile, (carbon != null) ? carbon.getCue() : null, null);
      carbonLine.setText(formatCarbon(carbon));
      setWarningVisible(gridEnergyWarning, (carbon != null) && carbon.isNegativeGridEnergy());

      List<Entry<String, KpiComponentTotal>> components = new ArrayList<>();
      if (window.getComponents() != null)
      {
         for(String c : KpiDisplay.COMPONENTS)
         {
            KpiComponentTotal total = window.getComponents().get(c);
            if (total != null)
               components.add(new AbstractMap.SimpleImmutableEntry<>(c, total));
         }
      }
      componentViewer.setInput(components);
      ledgerViewer.setInput((window.getLedger() != null) ? window.getLedger() : new ArrayList<KpiLedgerContribution>());
      layout(true, true);
   }

   /**
    * Format carbon emissions and emission factors they were derived with.
    *
    * @param carbon carbon emissions of the window (may be null)
    * @return formatted text
    */
   private String formatCarbon(KpiCarbon carbon)
   {
      if (carbon == null)
         return "";

      StringBuilder sb = new StringBuilder();
      KpiValue emissions = carbon.getEmissions();
      if ((emissions != null) && emissions.isDefined())
      {
         sb.append(i18n.tr("Carbon emissions: {0} kgCO2eq (grid {1}, back-up generators {2})", KpiDisplay.formatNumber(emissions.getValue(), 3),
               formatCarbonValue(carbon.getGridEmissions()), formatCarbonValue(carbon.getGeneratorEmissions())));
      }
      else
      {
         sb.append(i18n.tr("Carbon emissions: undefined ({0})", (emissions != null) ? KpiDisplay.getUndefinedReasonText(emissions.getUndefined()) : ""));
      }

      String factors = KpiDisplay.formatEmissionFactors(carbon.getGridFactors());
      if (!factors.isEmpty())
         sb.append("   ").append(i18n.tr("Grid emission factor: {0} gCO2eq/kWh", factors));
      factors = KpiDisplay.formatEmissionFactors(carbon.getGeneratorFactors());
      if (!factors.isEmpty())
         sb.append("   ").append(i18n.tr("Back-up generator emission factor: {0} gCO2eq/kWh", factors));
      if ((carbon.getFactorBasis() != null) && !carbon.getFactorBasis().isEmpty())
         sb.append("   ").append(i18n.tr("Basis: {0}", carbon.getFactorBasis()));
      return sb.toString();
   }

   /**
    * Format emissions of one source.
    *
    * @param v emissions (may be null)
    * @return formatted value, or reason for value being undefined
    */
   private static String formatCarbonValue(KpiValue v)
   {
      if (v == null)
         return "";
      return v.isDefined() ? KpiDisplay.formatNumber(v.getValue(), 3) : KpiDisplay.getUndefinedReasonText(v.getUndefined());
   }

   /**
    * Create initially hidden warning.
    *
    * @param text warning text
    * @return label with warning
    */
   private Label createWarning(String text)
   {
      Label warning = new Label(this, SWT.NONE);
      warning.setForeground(ThemeEngine.getForegroundColor("List.Error"));
      warning.setText(text);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.exclude = true;
      warning.setLayoutData(gd);
      warning.setVisible(false);
      return warning;
   }

   /**
    * Show or hide warning.
    *
    * @param warning label with warning
    * @param visible true to show warning
    */
   private void setWarningVisible(Label warning, boolean visible)
   {
      if (warning.getVisible() == visible)
         return;
      warning.setVisible(visible);
      ((GridData)warning.getLayoutData()).exclude = !visible;
      layout(true, true);
   }

   /**
    * Show KPI value in tile.
    *
    * @param tile tile
    * @param v KPI value (may be null)
    * @param ratingClass rating class (null if not applicable)
    */
   private void showTile(Tile tile, KpiValue v, KpiRatingClass ratingClass)
   {
      if (v == null)
      {
         tile.value.setText("\u2014");
         tile.bounds.setText("");
         tile.details.setText("");
         return;
      }

      if (!v.isDefined())
      {
         tile.value.setText(i18n.tr("undefined"));
         tile.bounds.setText("");
         tile.details.setText(KpiDisplay.getUndefinedReasonText(v.getUndefined()));
         return;
      }

      tile.value.setText((v.getValue() != null) ? KpiDisplay.formatNumber(v.getValue(), 3) : "\u2014");
      if ((v.getLower() != null) || (v.getUpper() != null))
         tile.bounds.setText("[" + KpiDisplay.formatNumber(v.getLower(), 3) + " \u2013 " + KpiDisplay.formatNumber(v.getUpper(), 3) + "]");
      else
         tile.bounds.setText("");

      if ((ratingClass != null) && (ratingClass.getValue() != null))
         tile.details.setText(KpiDisplay.formatRatingClass(ratingClass));
      else
         tile.details.setText("");
   }

   /**
    * Label provider for component totals
    */
   private static class ComponentLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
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
      @SuppressWarnings("unchecked")
      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         Entry<String, KpiComponentTotal> e = (Entry<String, KpiComponentTotal>)element;
         KpiComponentTotal t = e.getValue();
         int decimals = KpiDisplay.getComponentDecimals(e.getKey());
         switch(columnIndex)
         {
            case 0:
               return e.getKey();
            case 1:
               return KpiDisplay.formatNumber(t.getValue(), decimals);
            case 2:
               return KpiDisplay.getComponentUnit(e.getKey());
            case 3:
               return (t.getQuality() != null) ? t.getQuality() : "";
            case 4:
               return ((t.getLower() != null) || (t.getUpper() != null)) ? "[" + KpiDisplay.formatNumber(t.getLower(), decimals) + " \u2013 " + KpiDisplay.formatNumber(t.getUpper(), decimals) + "]" : "";
            case 5:
               return KpiDisplay.formatPercentage(t.getCompleteness());
            case 6:
               return Integer.toString(t.getDaysMissing()) + " / " + Integer.toString(t.getDaysTotal());
            default:
               return "";
         }
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @SuppressWarnings("unchecked")
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         return KpiDisplay.getQualityForeground(((Entry<String, KpiComponentTotal>)element).getValue().getQuality());
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @SuppressWarnings("unchecked")
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         return KpiDisplay.getQualityBackground(((Entry<String, KpiComponentTotal>)element).getValue().getQuality());
      }
   }

   /**
    * Label provider for ledger contributions
    */
   private class LedgerLabelProvider extends LabelProvider implements ITableLabelProvider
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
         KpiLedgerContribution c = (KpiLedgerContribution)element;
         switch(columnIndex)
         {
            case 0:
               return (c.getEntry() != null) ? Long.toString(c.getEntry().getId()) : "";
            case 1:
               return ((c.getEntry() != null) && (c.getEntry().getKind() != null)) ? c.getEntry().getKind() : "";
            case 2:
               return ((c.getEntry() != null) && (c.getEntry().getEnergyType() != null)) ? c.getEntry().getEnergyType() : "";
            case 3:
               return (c.getEntry() != null) ? KpiDisplay.formatNumber(c.getEntry().getQuantity(), 1) : "";
            case 4:
               return Integer.toString(c.getReportYear());
            case 5:
               return c.isQualifies() ? i18n.tr("Yes") : i18n.tr("No");
            case 6:
               return (c.getQuantity() != null) ? c.getQuantity() : "";
            case 7:
               return KpiDisplay.formatNumber(c.getWindowVolume(), 1);
            case 8:
               return (c.getReason() != null) ? c.getReason() : "";
            default:
               return "";
         }
      }
   }
}
