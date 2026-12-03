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
package org.netxms.nxmc.modules.assess.dialogs;

import java.util.ArrayList;
import java.util.Collection;
import java.util.List;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.CheckboxTableViewer;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.TableColumn;
import org.netxms.client.FirmwarePlatform;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for selecting firmware platforms from platform registry of the server
 */
public class FirmwarePlatformSelectionDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(FirmwarePlatformSelectionDialog.class);

   private List<FirmwarePlatform> platforms;
   private List<String> selection;
   private CheckboxTableViewer viewer;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param platforms firmware platforms known to the server
    * @param selection IDs of platforms selected initially
    */
   public FirmwarePlatformSelectionDialog(Shell parentShell, List<FirmwarePlatform> platforms, Collection<String> selection)
   {
      super(parentShell);
      this.platforms = platforms;
      this.selection = new ArrayList<>(selection);
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Select Firmware Platforms"));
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
    * @see org.eclipse.jface.dialogs.Dialog#createDialogArea(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createDialogArea(Composite parent)
   {
      Composite dialogArea = (Composite)super.createDialogArea(parent);

      GridLayout layout = new GridLayout();
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      viewer = CheckboxTableViewer.newCheckList(dialogArea, SWT.BORDER | SWT.FULL_SELECTION);
      viewer.getTable().setHeaderVisible(true);
      final String[] names = { i18n.tr("Platform"), i18n.tr("ID"), i18n.tr("Vendor") };
      final int[] widths = { 220, 160, 120 };
      for(int i = 0; i < names.length; i++)
      {
         TableColumn column = new TableColumn(viewer.getTable(), SWT.LEFT);
         column.setText(names[i]);
         column.setWidth(widths[i]);
      }
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(new PlatformLabelProvider());
      viewer.setInput(platforms.toArray());
      for(FirmwarePlatform p : platforms)
         viewer.setChecked(p, selection.contains(p.getId()));

      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 400;
      viewer.getTable().setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      selection.clear();
      for(Object o : viewer.getCheckedElements())
         selection.add(((FirmwarePlatform)o).getId());
      super.okPressed();
   }

   /**
    * @return IDs of selected platforms
    */
   public List<String> getSelection()
   {
      return selection;
   }

   /**
    * Label provider for platform list
    */
   private static class PlatformLabelProvider extends LabelProvider implements ITableLabelProvider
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
         FirmwarePlatform p = (FirmwarePlatform)element;
         switch(columnIndex)
         {
            case 0:
               return p.getName();
            case 1:
               return p.getId();
            default:
               return p.getVendor();
         }
      }
   }
}
