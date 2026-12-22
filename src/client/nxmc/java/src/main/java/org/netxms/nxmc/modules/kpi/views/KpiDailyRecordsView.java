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
import java.util.ArrayList;
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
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
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.kpi.KpiComponentValue;
import org.netxms.client.kpi.KpiDailyRecord;
import org.netxms.client.kpi.KpiDiagnostic;
import org.netxms.nxmc.base.actions.ExportToCsvAction;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.xnap.commons.i18n.I18n;

/**
 * Daily KPI records of facility
 */
public class KpiDailyRecordsView extends AbstractKpiView
{
   private static final int FIRST_COMPONENT_COLUMN = 2;

   private final I18n i18n = LocalizationHelper.getI18n(KpiDailyRecordsView.class);

   private SortableTableViewer viewer;
   private SortableTableViewer diagnosticsViewer;
   private Action actionExportAllToCsv;

   /**
    * Create view
    */
   public KpiDailyRecordsView()
   {
      super(LocalizationHelper.getI18n(KpiDailyRecordsView.class).tr("KPI Daily Records"), ResourceManager.getImageDescriptor("icons/object-views/table-value.png"), "objects.kpi.daily-records");
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 46;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      Composite content = new Composite(parent, SWT.NONE);
      content.setLayout(new GridLayout());

      createWindowSelector(content);

      SashForm sashForm = new SashForm(content, SWT.VERTICAL);
      sashForm.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      String[] names = new String[KpiDisplay.COMPONENTS.length + FIRST_COMPONENT_COLUMN];
      int[] widths = new int[names.length];
      names[0] = i18n.tr("Day");
      widths[0] = 100;
      names[1] = i18n.tr("State");
      widths[1] = 100;
      for(int i = 0; i < KpiDisplay.COMPONENTS.length; i++)
      {
         names[i + FIRST_COMPONENT_COLUMN] = KpiDisplay.COMPONENTS[i] + " (" + KpiDisplay.getComponentUnit(KpiDisplay.COMPONENTS[i]) + ")";
         widths[i + FIRST_COMPONENT_COLUMN] = 120;
      }
      viewer = new SortableTableViewer(sashForm, names, widths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      viewer.setContentProvider(new ArrayContentProvider());
      RecordLabelProvider labelProvider = new RecordLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider));
      viewer.addSelectionChangedListener((e) -> showDiagnostics());

      final String[] diagnosticsNames = { i18n.tr("Code"), i18n.tr("Component"), i18n.tr("DCI ID"), i18n.tr("From"), i18n.tr("To"), i18n.tr("Detail") };
      final int[] diagnosticsWidths = { 200, 110, 80, 160, 160, 120 };
      diagnosticsViewer = new SortableTableViewer(sashForm, diagnosticsNames, diagnosticsWidths, 0, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI);
      diagnosticsViewer.setContentProvider(new ArrayContentProvider());
      DiagnosticLabelProvider diagnosticLabelProvider = new DiagnosticLabelProvider();
      diagnosticsViewer.setLabelProvider(diagnosticLabelProvider);
      diagnosticsViewer.setComparator(new ElementLabelComparator(diagnosticLabelProvider));

      sashForm.setWeights(new int[] { 70, 30 });

      actionExportAllToCsv = new ExportToCsvAction(this, viewer, false);
      MenuManager menuMgr = new MenuManager();
      menuMgr.add(new ExportToCsvAction(this, viewer, true));
      menuMgr.add(actionExportAllToCsv);
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionExportAllToCsv);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionExportAllToCsv);
   }

   /**
    * Show diagnostics of selected day
    */
   private void showDiagnostics()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      KpiDailyRecord record = (selection.size() == 1) ? (KpiDailyRecord)selection.getFirstElement() : null;
      diagnosticsViewer.setInput(((record != null) && (record.getDiagnostics() != null)) ? record.getDiagnostics() : new ArrayList<KpiDiagnostic>());
   }

   /**
    * @see org.netxms.nxmc.modules.kpi.views.AbstractKpiView#clearContent()
    */
   @Override
   protected void clearContent()
   {
      viewer.setInput(new Object[0]);
      diagnosticsViewer.setInput(new Object[0]);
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
      final int requestId = startRequest();
      new Job(i18n.tr("Reading daily KPI records"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<KpiDailyRecord> records = session.getKpiDailyRecords(objectId, from, to, true);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed() || isOutdatedRequest(requestId))
                  return;
               viewer.setInput(records);
               showDiagnostics();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read daily KPI records of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }

   /**
    * Get component value for given column.
    *
    * @param record daily record
    * @param columnIndex column index
    * @return component value or null
    */
   private static KpiComponentValue getComponentValue(KpiDailyRecord record, int columnIndex)
   {
      if ((columnIndex < FIRST_COMPONENT_COLUMN) || (record.getComponents() == null))
         return null;
      return record.getComponents().get(KpiDisplay.COMPONENTS[columnIndex - FIRST_COMPONENT_COLUMN]);
   }

   /**
    * Label provider for daily records
    */
   private static class RecordLabelProvider extends LabelProvider implements ITableLabelProvider, ITableColorProvider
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
         KpiDailyRecord r = (KpiDailyRecord)element;
         if (columnIndex == 0)
            return KpiDisplay.formatDay(r.getDay());
         if (columnIndex == 1)
            return (r.getState() != null) ? r.getState() : "";
         KpiComponentValue v = getComponentValue(r, columnIndex);
         if (v == null)
            return "";
         if (v.getValue() == null)
            return (v.getQuality() != null) ? v.getQuality() : "";
         return KpiDisplay.formatNumber(v.getValue(), KpiDisplay.getComponentDecimals(KpiDisplay.COMPONENTS[columnIndex - FIRST_COMPONENT_COLUMN]));
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getForeground(java.lang.Object, int)
       */
      @Override
      public Color getForeground(Object element, int columnIndex)
      {
         KpiComponentValue v = getComponentValue((KpiDailyRecord)element, columnIndex);
         return (v != null) ? KpiDisplay.getQualityForeground(v.getQuality()) : null;
      }

      /**
       * @see org.eclipse.jface.viewers.ITableColorProvider#getBackground(java.lang.Object, int)
       */
      @Override
      public Color getBackground(Object element, int columnIndex)
      {
         KpiComponentValue v = getComponentValue((KpiDailyRecord)element, columnIndex);
         return (v != null) ? KpiDisplay.getQualityBackground(v.getQuality()) : null;
      }
   }

   /**
    * Label provider for diagnostics
    */
   private static class DiagnosticLabelProvider extends LabelProvider implements ITableLabelProvider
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
         KpiDiagnostic d = (KpiDiagnostic)element;
         switch(columnIndex)
         {
            case 0:
               return (d.getCode() != null) ? d.getCode() : "";
            case 1:
               return (d.getComponent() != null) ? d.getComponent() : "";
            case 2:
               return (d.getDciId() != null) ? d.getDciId().toString() : "";
            case 3:
               return KpiDisplay.formatTimestamp(d.getFrom());
            case 4:
               return KpiDisplay.formatTimestamp(d.getTo());
            case 5:
               return (d.getDetail() != null) ? d.getDetail().toString() : "";
            default:
               return "";
         }
      }
   }
}
