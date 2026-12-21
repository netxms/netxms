/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Victor Kirhenshtein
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
package org.netxms.nxmc.modules.datacollection.dialogs;

import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.jface.viewers.ViewerFilter;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.MouseAdapter;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.TableColumn;
import org.eclipse.swt.widgets.Text;
import org.netxms.client.BACnetObject;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.DataType;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for selecting object of BACnet device (device of a node, or device of a sensor read through its gateway node)
 */
public class SelectBACnetObjectDlg extends Dialog implements IParameterSelectionDialog
{
   private static final String CONFIG_PREFIX = "SelectBACnetObjectDlg";

   public static final int COLUMN_OBJECT = 0;
   public static final int COLUMN_TYPE = 1;
   public static final int COLUMN_NAME = 2;
   public static final int COLUMN_VALUE = 3;
   public static final int COLUMN_UNITS = 4;
   public static final int COLUMN_DESCRIPTION = 5;

   private final I18n i18n = LocalizationHelper.getI18n(SelectBACnetObjectDlg.class);

   private long objectId;
   private AbstractObject object;
   private Text filterText;
   private SortableTableViewer viewer;
   private ObjectFilter filter;
   private BACnetObject selectedObject;

   /**
    * @param parentShell parent shell
    * @param objectId ID of node or sensor which device objects will be listed
    */
   public SelectBACnetObjectDlg(Shell parentShell, long objectId)
   {
      super(parentShell);
      this.objectId = objectId;
      this.object = Registry.getSession().findObjectById(objectId);
      setShellStyle(getShellStyle() | SWT.RESIZE);
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Select BACnet Object"));
      PreferenceStore settings = PreferenceStore.getInstance();
      try
      {
         newShell.setSize(settings.getAsPoint(CONFIG_PREFIX + ".size", 800, 500));
      }
      catch(NumberFormatException e)
      {
      }
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      dialogArea.setLayout(layout);

      Label label = new Label(dialogArea, SWT.NONE);
      label.setText(i18n.tr("Device objects"));

      filterText = new Text(dialogArea, SWT.BORDER);
      filterText.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      filterText.setMessage(i18n.tr("Filter"));
      filterText.addModifyListener((e) -> {
         filter.setFilter(filterText.getText());
         viewer.refresh(false);
      });

      final String[] names = { i18n.tr("Object"), i18n.tr("Type"), i18n.tr("Name"), i18n.tr("Present value"), i18n.tr("Units"), i18n.tr("Description") };
      final int[] widths = { 100, 140, 200, 120, 120, 200 };
      viewer = new SortableTableViewer(dialogArea, names, widths, COLUMN_OBJECT, SWT.UP, SWT.FULL_SELECTION | SWT.BORDER);
      WidgetHelper.restoreTableViewerSettings(viewer, CONFIG_PREFIX + ".viewer");
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new ObjectLabelProvider());
      viewer.setComparator(new ObjectComparator());

      filter = new ObjectFilter();
      viewer.addFilter(filter);

      viewer.getTable().addMouseListener(new MouseAdapter() {
         @Override
         public void mouseDoubleClick(MouseEvent e)
         {
            okPressed();
         }
      });
      viewer.getTable().addDisposeListener((e) -> WidgetHelper.saveTableViewerSettings(viewer, CONFIG_PREFIX + ".viewer"));

      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 300;
      viewer.getControl().setLayoutData(gd);

      readObjects();

      return dialogArea;
   }

   /**
    * Read device objects from server
    */
   private void readObjects()
   {
      final NXCSession session = Registry.getSession();
      new Job(String.format(i18n.tr("Reading BACnet objects of %s"), (object != null) ? object.getObjectName() : Long.toString(objectId)), null) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<BACnetObject> objects = session.getBACnetDeviceObjects(objectId);
            runInUIThread(() -> {
               if (!viewer.getControl().isDisposed())
                  viewer.setInput(objects);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read objects of BACnet device");
         }
      }.start();
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      IStructuredSelection selection = viewer.getStructuredSelection();
      if (selection.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Please select an object from the list"));
         return;
      }
      selectedObject = (BACnetObject)selection.getFirstElement();
      saveSettings();
      super.okPressed();
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#cancelPressed()
    */
   @Override
   protected void cancelPressed()
   {
      saveSettings();
      super.cancelPressed();
   }

   /**
    * Save dialog settings
    */
   private void saveSettings()
   {
      Point size = getShell().getSize();
      PreferenceStore.getInstance().set(CONFIG_PREFIX + ".size", size);
   }

   /**
    * @see org.netxms.nxmc.modules.datacollection.dialogs.IParameterSelectionDialog#getParameterName()
    */
   @Override
   public String getParameterName()
   {
      return (selectedObject != null) ? selectedObject.getReference() : "";
   }

   /**
    * @see org.netxms.nxmc.modules.datacollection.dialogs.IParameterSelectionDialog#getParameterDescription()
    */
   @Override
   public String getParameterDescription()
   {
      if (selectedObject == null)
         return "";
      return selectedObject.getName().isEmpty() ? selectedObject.getReference() : selectedObject.getName();
   }

   /**
    * Get data type of present value by object type. Analog and large analog objects have real values, binary and
    * multi-state objects have enumerated or unsigned values, integer objects have integer values.
    *
    * @see org.netxms.nxmc.modules.datacollection.dialogs.IParameterSelectionDialog#getParameterDataType()
    */
   @Override
   public DataType getParameterDataType()
   {
      if (selectedObject == null)
         return DataType.STRING;
      switch(selectedObject.getType())
      {
         case 0:  // analog-input
         case 1:  // analog-output
         case 2:  // analog-value
         case 46: // large-analog-value
            return DataType.FLOAT;
         case 3:  // binary-input
         case 4:  // binary-output
         case 5:  // binary-value
         case 13: // multi-state-input
         case 14: // multi-state-output
         case 19: // multi-state-value
         case 23: // accumulator
         case 48: // positive-integer-value
            return DataType.UINT32;
         case 45: // integer-value
            return DataType.INT32;
         default:
            return DataType.STRING;
      }
   }

   /**
    * @see org.netxms.nxmc.modules.datacollection.dialogs.IParameterSelectionDialog#getInstanceColumn()
    */
   @Override
   public String getInstanceColumn()
   {
      return "";
   }

   /**
    * Label provider for object list
    */
   private static class ObjectLabelProvider extends LabelProvider implements ITableLabelProvider
   {
      @Override
      public Image getColumnImage(Object element, int columnIndex)
      {
         return null;
      }

      @Override
      public String getColumnText(Object element, int columnIndex)
      {
         BACnetObject o = (BACnetObject)element;
         switch(columnIndex)
         {
            case COLUMN_OBJECT:
               return o.getReference();
            case COLUMN_TYPE:
               return o.getTypeName().isEmpty() ? Integer.toString(o.getType()) : o.getTypeName();
            case COLUMN_NAME:
               return o.getName();
            case COLUMN_VALUE:
               return o.getPresentValue();
            case COLUMN_UNITS:
               if (o.getUnits() < 0)
                  return "";
               return o.getUnitsName().isEmpty() ? Integer.toString(o.getUnits()) : o.getUnitsName();
            case COLUMN_DESCRIPTION:
               return o.getDescription();
            default:
               return "";
         }
      }
   }

   /**
    * Comparator for object list (object column is sorted by type and instance)
    */
   private static class ObjectComparator extends ViewerComparator
   {
      private static final ObjectLabelProvider labelProvider = new ObjectLabelProvider();

      @Override
      public int compare(Viewer viewer, Object e1, Object e2)
      {
         TableColumn sortColumn = ((SortableTableViewer)viewer).getTable().getSortColumn();
         if (sortColumn == null)
            return 0;

         BACnetObject o1 = (BACnetObject)e1;
         BACnetObject o2 = (BACnetObject)e2;
         int column = (Integer)sortColumn.getData("ID");
         int result;
         if (column == COLUMN_OBJECT)
         {
            result = Integer.compare(o1.getType(), o2.getType());
            if (result == 0)
               result = Long.compare(o1.getInstance(), o2.getInstance());
         }
         else
         {
            result = labelProvider.getColumnText(o1, column).compareToIgnoreCase(labelProvider.getColumnText(o2, column));
         }
         return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
      }
   }

   /**
    * Filter matching object reference, type, name, and description against the filter text
    */
   private static class ObjectFilter extends ViewerFilter
   {
      private TokenizedFilter tokenizedFilter = new TokenizedFilter(null);

      @Override
      public boolean select(Viewer viewer, Object parentElement, Object element)
      {
         if (tokenizedFilter.isEmpty())
            return true;
         BACnetObject o = (BACnetObject)element;
         return tokenizedFilter.matches(new String[] { o.getReference(), o.getTypeName(), o.getName(), o.getDescription() });
      }

      public void setFilter(String filterString)
      {
         tokenizedFilter = new TokenizedFilter(filterString);
      }
   }
}
