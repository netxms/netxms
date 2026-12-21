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

import java.util.List;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiDeclaration;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.ElementLabelComparator;
import org.netxms.nxmc.tools.ViewerElementUpdater;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog showing all declared values of facility declaration key
 */
public class KpiDeclarationHistoryDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiDeclarationHistoryDialog.class);

   private String key;
   private List<KpiDeclaration> records;
   private SortableTableViewer viewer;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param key declaration key
    * @param records declaration records of the key
    */
   public KpiDeclarationHistoryDialog(Shell parentShell, String key, List<KpiDeclaration> records)
   {
      super(parentShell);
      this.key = key;
      this.records = records;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Declaration History - {0}", KpiDisplay.getDeclarationKeyText(key)));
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
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      final String[] names = { i18n.tr("Effective from"), i18n.tr("Value"), i18n.tr("Created at"), i18n.tr("Created by"), i18n.tr("Status") };
      final int[] widths = { 110, 220, 160, 120, 180 };
      viewer = new SortableTableViewer(dialogArea, names, widths, 0, SWT.DOWN, SWT.BORDER | SWT.FULL_SELECTION);
      viewer.setContentProvider(new ArrayContentProvider());
      HistoryLabelProvider labelProvider = new HistoryLabelProvider();
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new ElementLabelComparator(labelProvider));
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 300;
      viewer.getControl().setLayoutData(gd);
      viewer.setInput(records);

      return dialogArea;
   }

   /**
    * Label provider for declaration records
    */
   private class HistoryLabelProvider extends LabelProvider implements ITableLabelProvider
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
         KpiDeclaration d = (KpiDeclaration)element;
         switch(columnIndex)
         {
            case 0:
               return KpiDisplay.formatDay(d.getEffectiveFrom());
            case 1:
               return KpiDisplay.getDeclarationValueText(d.getValue());
            case 2:
               return KpiDisplay.formatTimestamp(d.getCreatedAt());
            case 3:
               AbstractUserObject user = Registry.getSession().findUserDBObjectById(d.getCreatedBy(), new ViewerElementUpdater(viewer, element));
               return (user != null) ? user.getName() : ("[" + d.getCreatedBy() + "]");
            case 4:
               return d.isFrozen() ? i18n.tr("Frozen (annual snapshot)") : "";
            default:
               return "";
         }
      }
   }
}
