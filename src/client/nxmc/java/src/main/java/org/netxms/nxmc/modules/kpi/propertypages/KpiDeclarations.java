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
package org.netxms.nxmc.modules.kpi.propertypages;

import java.time.LocalDate;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.layout.RowData;
import org.eclipse.swt.layout.RowLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.netxms.client.NXCSession;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiConfiguration;
import org.netxms.client.kpi.KpiDeclaration;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiDeclarationDialog;
import org.netxms.nxmc.modules.kpi.dialogs.KpiDeclarationHistoryDialog;
import org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * "Declarations" property page for facility. Changes are sent to server immediately.
 */
public class KpiDeclarations extends ObjectPropertyPage
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiDeclarations.class);

   private NXCSession session = Registry.getSession();
   private boolean canManage;
   private SortableTableViewer viewer;
   private Button setButton;
   private Button historyButton;

   /**
    * Create new page.
    *
    * @param object object to edit
    */
   public KpiDeclarations(AbstractObject object)
   {
      super(LocalizationHelper.getI18n(KpiDeclarations.class).tr("Declarations"), object);
      noDefaultAndApplyButton();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getId()
    */
   @Override
   public String getId()
   {
      return "kpiDeclarations";
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getParentId()
    */
   @Override
   public String getParentId()
   {
      return "facilityProperties";
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#isVisible()
    */
   @Override
   public boolean isVisible()
   {
      return object instanceof Facility;
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#createContents(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createContents(Composite parent)
   {
      Composite dialogArea = new Composite(parent, SWT.NONE);

      canManage = KpiDisplay.canManageKpi(object);

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      dialogArea.setLayout(layout);

      final String[] names = { i18n.tr("Declaration"), i18n.tr("Value"), i18n.tr("Effective from") };
      final int[] widths = { 250, 250, 110 };
      viewer = new SortableTableViewer(dialogArea, names, widths, -1, SWT.UP, SWT.BORDER | SWT.FULL_SELECTION);
      viewer.setContentProvider(new ArrayContentProvider());
      DeclarationLabelProvider labelProvider = new DeclarationLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider));
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 0;
      viewer.getControl().setLayoutData(gd);
      viewer.addSelectionChangedListener((e) -> updateButtons());
      viewer.addDoubleClickListener((e) -> {
         if (setButton.isEnabled())
            setValue();
      });

      Composite buttons = new Composite(dialogArea, SWT.NONE);
      RowLayout buttonLayout = new RowLayout();
      buttonLayout.type = SWT.HORIZONTAL;
      buttonLayout.pack = false;
      buttonLayout.marginWidth = 0;
      buttonLayout.marginRight = 0;
      buttons.setLayout(buttonLayout);
      buttons.setLayoutData(new GridData(SWT.RIGHT, SWT.CENTER, false, false));

      historyButton = new Button(buttons, SWT.PUSH);
      historyButton.setText(i18n.tr("&History..."));
      RowData rd = new RowData();
      rd.width = WidgetHelper.BUTTON_WIDTH_HINT;
      historyButton.setLayoutData(rd);
      historyButton.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            showHistory();
         }
      });

      setButton = new Button(buttons, SWT.PUSH);
      setButton.setText(i18n.tr("&Set value..."));
      rd = new RowData();
      rd.width = WidgetHelper.BUTTON_WIDTH_HINT;
      setButton.setLayoutData(rd);
      setButton.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            setValue();
         }
      });

      updateButtons();
      refresh();
      return dialogArea;
   }

   /**
    * Get selected row.
    *
    * @return selected row or null
    */
   private DeclarationRow getSelectedRow()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      return (selection.size() == 1) ? (DeclarationRow)selection.getFirstElement() : null;
   }

   /**
    * Update state of buttons
    */
   private void updateButtons()
   {
      DeclarationRow row = getSelectedRow();
      setButton.setEnabled(canManage && (row != null) && (row.key != null));
      historyButton.setEnabled((row != null) && !row.history.isEmpty());
   }

   /**
    * Load catalog and declarations from server
    */
   private void refresh()
   {
      final long facilityId = object.getObjectId();
      Job job = new Job(i18n.tr("Loading facility declarations"), null, messageArea) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiCatalog catalog = session.getKpiCatalog();
            final KpiConfiguration configuration = session.getKpiConfiguration(facilityId);
            runInUIThread(() -> {
               if (viewer.getControl().isDisposed())
                  return;
               viewer.setInput(createRows(catalog, configuration));
               updateButtons();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load facility declarations");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Create table rows: catalog declaration keys in order of presentation, followed by keys of stored records that are
    * not in catalog.
    *
    * @param catalog KPI catalog
    * @param configuration KPI configuration of facility
    * @return table rows
    */
   private static List<DeclarationRow> createRows(KpiCatalog catalog, KpiConfiguration configuration)
   {
      Map<String, DeclarationRow> rows = new LinkedHashMap<>();
      for(KpiCatalog.DeclarationKey k : catalog.getDeclarationKeys())
         rows.put(k.getKey(), new DeclarationRow(k.getKey(), k));
      if (configuration.getDeclarations() != null)
      {
         LocalDate today = LocalDate.now();
         for(KpiDeclaration d : configuration.getDeclarations())
         {
            DeclarationRow row = rows.get(d.getKey());
            if (row == null)
            {
               row = new DeclarationRow(d.getKey(), null);
               rows.put(d.getKey(), row);
            }
            row.history.add(d);
            if ((d.getEffectiveFrom() != null) && !d.getEffectiveFrom().isAfter(today) &&
                ((row.current == null) || d.getEffectiveFrom().isAfter(row.current.getEffectiveFrom())))
               row.current = d;
         }
      }
      return new ArrayList<>(rows.values());
   }

   /**
    * Declare new value for selected key
    */
   private void setValue()
   {
      DeclarationRow row = getSelectedRow();
      if ((row == null) || (row.key == null))
         return;

      KpiDeclarationDialog dlg = new KpiDeclarationDialog(getShell(), row.key, (row.current != null) ? row.current.getValue() : null);
      if (dlg.open() != Window.OK)
         return;

      final long facilityId = object.getObjectId();
      final String key = row.name;
      final String value = dlg.getValue();
      final LocalDate effectiveFrom = dlg.getEffectiveFrom();
      new KpiUpdateJob(i18n.tr("Updating facility declaration"), getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.setKpiDeclaration(facilityId, key, effectiveFrom, value);
         }

         @Override
         protected void jobFinalize()
         {
            runInUIThread(() -> {
               if (!viewer.getControl().isDisposed())
                  refresh();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot declare value of {0}", KpiDisplay.getDeclarationKeyText(key));
         }
      }.start();
   }

   /**
    * Show all records of selected key
    */
   private void showHistory()
   {
      DeclarationRow row = getSelectedRow();
      if (row != null)
         new KpiDeclarationHistoryDialog(getShell(), row.name, row.history).open();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#applyChanges(boolean)
    */
   @Override
   protected boolean applyChanges(boolean isApply)
   {
      return true; // Changes are applied immediately
   }

   /**
    * Table row: declaration key, value in force today, and all records of the key
    */
   private static class DeclarationRow
   {
      String name;
      KpiCatalog.DeclarationKey key;
      KpiDeclaration current = null;
      List<KpiDeclaration> history = new ArrayList<>();

      /**
       * Create row.
       *
       * @param name key name
       * @param key catalog declaration key or null if key is not in catalog
       */
      DeclarationRow(String name, KpiCatalog.DeclarationKey key)
      {
         this.name = name;
         this.key = key;
      }
   }

   /**
    * Label provider for declaration rows
    */
   private class DeclarationLabelProvider extends LabelProvider implements ITableLabelProvider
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
         DeclarationRow row = (DeclarationRow)element;
         switch(columnIndex)
         {
            case 0:
               return KpiDisplay.getDeclarationKeyText(row.name);
            case 1:
               if (row.current != null)
                  return KpiDisplay.getDeclarationValueText(row.current.getValue());
               return row.history.isEmpty() ? i18n.tr("Not declared") : i18n.tr("Not yet in effect");
            case 2:
               return (row.current != null) ? KpiDisplay.formatDay(row.current.getEffectiveFrom()) : "";
            default:
               return "";
         }
      }
   }
}
