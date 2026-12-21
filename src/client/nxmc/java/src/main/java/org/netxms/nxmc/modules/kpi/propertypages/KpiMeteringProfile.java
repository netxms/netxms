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

import java.util.ArrayList;
import java.util.List;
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
import org.netxms.client.kpi.KpiMeteringProfileRecord;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiProfileRecordDialog;
import org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * "Metering Profile" property page for facility. Changes are sent to server immediately.
 */
public class KpiMeteringProfile extends ObjectPropertyPage
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiMeteringProfile.class);

   private NXCSession session = Registry.getSession();
   private boolean canManage;
   private SortableTableViewer viewer;
   private Button editButton;
   private Button clearButton;

   /**
    * Create new page.
    *
    * @param object object to edit
    */
   public KpiMeteringProfile(AbstractObject object)
   {
      super(LocalizationHelper.getI18n(KpiMeteringProfile.class).tr("Metering Profile"), object);
      noDefaultAndApplyButton();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getId()
    */
   @Override
   public String getId()
   {
      return "kpiMeteringProfile";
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

      final String[] names = { i18n.tr("Slot"), i18n.tr("Component"), i18n.tr("Unit"), i18n.tr("State"), i18n.tr("Expected bindings"), i18n.tr("Summing level"), i18n.tr("Comments") };
      final int[] widths = { 140, 90, 60, 110, 110, 160, 200 };
      viewer = new SortableTableViewer(dialogArea, names, widths, -1, SWT.UP, SWT.BORDER | SWT.FULL_SELECTION);
      viewer.setContentProvider(new ArrayContentProvider());
      ProfileLabelProvider labelProvider = new ProfileLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider));
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 0;
      viewer.getControl().setLayoutData(gd);
      viewer.addSelectionChangedListener((e) -> updateButtons());
      viewer.addDoubleClickListener((e) -> {
         if (editButton.isEnabled())
            editRecord();
      });

      Composite buttons = new Composite(dialogArea, SWT.NONE);
      RowLayout buttonLayout = new RowLayout();
      buttonLayout.type = SWT.HORIZONTAL;
      buttonLayout.pack = false;
      buttonLayout.marginWidth = 0;
      buttonLayout.marginRight = 0;
      buttons.setLayout(buttonLayout);
      buttons.setLayoutData(new GridData(SWT.RIGHT, SWT.CENTER, false, false));

      editButton = new Button(buttons, SWT.PUSH);
      editButton.setText(i18n.tr("&Edit..."));
      RowData rd = new RowData();
      rd.width = WidgetHelper.BUTTON_WIDTH_HINT;
      editButton.setLayoutData(rd);
      editButton.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            editRecord();
         }
      });

      clearButton = new Button(buttons, SWT.PUSH);
      clearButton.setText(i18n.tr("&Clear"));
      rd = new RowData();
      rd.width = WidgetHelper.BUTTON_WIDTH_HINT;
      clearButton.setLayoutData(rd);
      clearButton.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            clearRecord();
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
   private ProfileRow getSelectedRow()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      return (selection.size() == 1) ? (ProfileRow)selection.getFirstElement() : null;
   }

   /**
    * Update state of buttons
    */
   private void updateButtons()
   {
      ProfileRow row = getSelectedRow();
      editButton.setEnabled(canManage && (row != null) && (row.slot != null));
      clearButton.setEnabled(canManage && (row != null) && (row.record != null));
   }

   /**
    * Load catalog and metering profile from server
    */
   private void refresh()
   {
      final long facilityId = object.getObjectId();
      Job job = new Job(i18n.tr("Loading metering profile"), null, messageArea) {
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
            return i18n.tr("Cannot load metering profile");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Create table rows: first-class catalog slots in catalog order, followed by stored records of slots that are not
    * first-class catalog slots.
    *
    * @param catalog KPI catalog
    * @param configuration KPI configuration of facility
    * @return table rows
    */
   private static List<ProfileRow> createRows(KpiCatalog catalog, KpiConfiguration configuration)
   {
      List<KpiMeteringProfileRecord> records = (configuration.getProfile() != null) ? new ArrayList<>(configuration.getProfile()) : new ArrayList<>();
      List<ProfileRow> rows = new ArrayList<>();
      for(KpiCatalog.Slot s : catalog.getSlots())
      {
         if (!s.isFirstClass())
            continue;
         KpiMeteringProfileRecord record = null;
         for(KpiMeteringProfileRecord r : records)
         {
            if (s.getTag().equals(r.getSlot()))
            {
               record = r;
               break;
            }
         }
         if (record != null)
            records.remove(record);
         rows.add(new ProfileRow(s.getTag(), s, record));
      }
      for(KpiMeteringProfileRecord r : records)
         rows.add(new ProfileRow(r.getSlot(), null, r));
      return rows;
   }

   /**
    * Edit record of selected slot
    */
   private void editRecord()
   {
      ProfileRow row = getSelectedRow();
      if ((row == null) || (row.slot == null))
         return;

      KpiProfileRecordDialog dlg = new KpiProfileRecordDialog(getShell(), row.slot, row.record);
      if (dlg.open() != Window.OK)
         return;

      final long facilityId = object.getObjectId();
      final KpiMeteringProfileRecord record = dlg.getRecord();
      new KpiUpdateJob(i18n.tr("Updating metering profile"), getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.setKpiMeteringProfileRecord(facilityId, record);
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
            return i18n.tr("Cannot update metering profile record for slot {0}", record.getSlot());
         }
      }.start();
   }

   /**
    * Clear record of selected slot
    */
   private void clearRecord()
   {
      ProfileRow row = getSelectedRow();
      if ((row == null) || (row.record == null))
         return;

      if (!MessageDialogHelper.openQuestion(getShell(), i18n.tr("Clear Metering Profile Record"),
            i18n.tr("Metering profile record for slot {0} will be removed and the slot state will be inferred from bindings. Continue?", row.tag)))
         return;

      final long facilityId = object.getObjectId();
      final String slot = row.tag;
      new KpiUpdateJob(i18n.tr("Clearing metering profile record"), getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.deleteKpiMeteringProfileRecord(facilityId, slot);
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
            return i18n.tr("Cannot clear metering profile record for slot {0}", slot);
         }
      }.start();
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
    * Table row: slot and its stored record
    */
   private static class ProfileRow
   {
      String tag;
      KpiCatalog.Slot slot;
      KpiMeteringProfileRecord record;

      /**
       * Create row.
       *
       * @param tag slot tag
       * @param slot catalog slot or null if record is for slot that is not a first-class catalog slot
       * @param record stored record or null
       */
      ProfileRow(String tag, KpiCatalog.Slot slot, KpiMeteringProfileRecord record)
      {
         this.tag = tag;
         this.slot = slot;
         this.record = record;
      }
   }

   /**
    * Label provider for metering profile rows
    */
   private class ProfileLabelProvider extends LabelProvider implements ITableLabelProvider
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
         ProfileRow row = (ProfileRow)element;
         switch(columnIndex)
         {
            case 0:
               return row.tag;
            case 1:
               return ((row.slot != null) && (row.slot.getComponent() != null)) ? row.slot.getComponent() : "";
            case 2:
               return (row.slot != null) ? row.slot.getUnit() : "";
            case 3:
               return (row.record != null) ? KpiDisplay.getSlotStateText(row.record.getState()) : i18n.tr("Not set");
            case 4:
               if (row.record == null)
                  return "";
               return (row.record.getExpectedBindings() > 0) ? Integer.toString(row.record.getExpectedBindings()) : i18n.tr("Unspecified");
            case 5:
               return (row.record != null) ? KpiDisplay.formatLevel(row.record.getSummingLevel()) : "";
            case 6:
               return ((row.record != null) && (row.record.getComments() != null)) ? row.record.getComments() : "";
            default:
               return "";
         }
      }
   }
}
