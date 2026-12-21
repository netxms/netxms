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
package org.netxms.nxmc.modules.kpi.views;

import java.time.LocalDate;
import java.util.AbstractMap;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Map.Entry;
import org.eclipse.core.runtime.IProgressMonitor;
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
import org.netxms.client.kpi.KpiComponentTotal;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.kpi.KpiLedgerContribution;
import org.netxms.client.kpi.KpiRatingClass;
import org.netxms.client.kpi.KpiValue;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.xnap.commons.i18n.I18n;

/**
 * Energy KPIs of facility for selected reporting window
 */
public class EnergyKpiView extends AbstractKpiView
{
   private final I18n i18n = LocalizationHelper.getI18n(EnergyKpiView.class);

   private Label statusLine;
   private Label windowInfo;
   private Tile[] tiles = new Tile[KpiDisplay.KPIS.length];
   private Label eitBasisLine;
   private Label eitBasisWarning;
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
    * Create view
    */
   public EnergyKpiView()
   {
      super(LocalizationHelper.getI18n(EnergyKpiView.class).tr("Energy KPIs"), ResourceManager.getImageDescriptor("icons/object-views/chart-bar.png"), "objects.kpi.energy");
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 45;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      Composite content = new Composite(parent, SWT.NONE);
      GridLayout layout = new GridLayout();
      content.setLayout(layout);

      createWindowSelector(content);

      statusLine = new Label(content, SWT.NONE);
      statusLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      windowInfo = new Label(content, SWT.NONE);
      windowInfo.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Composite tileArea = new Composite(content, SWT.NONE);
      layout = new GridLayout();
      layout.numColumns = KpiDisplay.KPIS.length;
      layout.makeColumnsEqualWidth = true;
      layout.marginWidth = 0;
      tileArea.setLayout(layout);
      tileArea.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));
      for(int i = 0; i < KpiDisplay.KPIS.length; i++)
         tiles[i] = createTile(tileArea, KpiDisplay.KPIS[i]);

      eitBasisLine = new Label(content, SWT.NONE);
      eitBasisLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      eitBasisWarning = new Label(content, SWT.NONE);
      eitBasisWarning.setForeground(ThemeEngine.getForegroundColor("List.Error"));
      eitBasisWarning.setText(i18n.tr("IT energy is not measured at conformant basis for whole window"));
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.exclude = true;
      eitBasisWarning.setLayoutData(gd);
      eitBasisWarning.setVisible(false);

      SashForm sashForm = new SashForm(content, SWT.VERTICAL);
      sashForm.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      Composite componentArea = createTableArea(sashForm, i18n.tr("Component totals"));
      final String[] componentColumns = { i18n.tr("Component"), i18n.tr("Value"), i18n.tr("Unit"), i18n.tr("Quality"), i18n.tr("Bounds"), i18n.tr("Completeness"), i18n.tr("Days missing / total") };
      final int[] componentWidths = { 120, 140, 60, 110, 200, 110, 150 };
      componentViewer = new SortableTableViewer(componentArea, componentColumns, componentWidths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      componentViewer.getControl().setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      componentViewer.setContentProvider(new ArrayContentProvider());
      ComponentLabelProvider componentLabelProvider = new ComponentLabelProvider();
      componentViewer.setLabelProvider(componentLabelProvider);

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
   private Tile createTile(Composite parent, String name)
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
    * @see org.netxms.nxmc.modules.kpi.views.AbstractKpiView#clearContent()
    */
   @Override
   protected void clearContent()
   {
      statusLine.setText("");
      showWindow(null);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      final long objectId = getObjectId();
      if (objectId == 0)
         return;

      final LocalDate from = windowSelector.getFrom();
      final LocalDate to = windowSelector.getTo();
      new Job(i18n.tr("Reading energy KPIs"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiEngineStatus status = session.getKpiStatus(objectId);
            runInUIThread(() -> {
               if (statusLine.isDisposed())
                  return;
               statusLine.setText(KpiDisplay.formatEngineStatus(status));
               updateEngineWarning(status);
            });
            final KpiWindow window = session.deriveKpiWindow(objectId, from, to, null);
            runInUIThread(() -> {
               if (!statusLine.isDisposed())
                  showWindow(window);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read energy KPIs of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Show derived window.
    *
    * @param window derived window or null to clear
    */
   private void showWindow(KpiWindow window)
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
         eitBasisLine.setText("");
         setEitBasisWarningVisible(false);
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
      setEitBasisWarningVisible(window.isNonConformantBasis());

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
      statusLine.getParent().layout(true, true);
   }

   /**
    * Show or hide warning about non-conformant IT energy measurement basis.
    *
    * @param visible true to show warning
    */
   private void setEitBasisWarningVisible(boolean visible)
   {
      if (eitBasisWarning.getVisible() == visible)
         return;
      eitBasisWarning.setVisible(visible);
      ((GridData)eitBasisWarning.getLayoutData()).exclude = !visible;
      eitBasisWarning.getParent().layout(true, true);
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
      {
         String low = (ratingClass.getLow() != null) ? ratingClass.getLow() : ratingClass.getValue();
         String high = (ratingClass.getHigh() != null) ? ratingClass.getHigh() : ratingClass.getValue();
         if (!low.equals(ratingClass.getValue()) || !high.equals(ratingClass.getValue()))
            tile.details.setText(i18n.tr("Class {0} (low {1}, high {2})", ratingClass.getValue(), low, high));
         else
            tile.details.setText(i18n.tr("Class {0}", ratingClass.getValue()));
      }
      else
      {
         tile.details.setText("");
      }
   }

   /**
    * Label provider for component totals
    */
   private class ComponentLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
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
