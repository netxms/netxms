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

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Confirmation dialog for freezing annual KPI snapshot of reporting year. Reason is mandatory when the year already has
 * a snapshot (re-freeze).
 */
public class KpiSnapshotFreezeDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiSnapshotFreezeDialog.class);

   private int year;
   private Integer currentVersion;
   private LabeledText reasonText;
   private String reason;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param year reporting year
    * @param currentVersion latest snapshot version of the year or null if the year is not frozen yet
    */
   public KpiSnapshotFreezeDialog(Shell parentShell, int year, Integer currentVersion)
   {
      super(parentShell);
      this.year = year;
      this.currentVersion = currentVersion;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText((currentVersion != null) ? i18n.tr("Re-freeze Annual Snapshot") : i18n.tr("Freeze Annual Snapshot"));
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
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      Label message = new Label(dialogArea, SWT.WRAP);
      if (currentVersion != null)
         message.setText(i18n.tr(
               "New version {0} of the annual snapshot of reporting year {1} will be frozen from current data and will supersede version {2}. Freezing is permanent: frozen versions cannot be changed or deleted.",
               Integer.toString(currentVersion + 1), Integer.toString(year), Integer.toString(currentVersion)));
      else
         message.setText(i18n.tr(
               "Annual snapshot of reporting year {0} will be frozen from current data. Freezing is permanent: frozen snapshot cannot be changed or deleted, later corrections require a new version with a reason.",
               Integer.toString(year)));
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.widthHint = 450;
      message.setLayoutData(gd);

      reasonText = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
      reasonText.setLabel((currentVersion != null) ? i18n.tr("Reason") : i18n.tr("Reason (optional)"));
      reasonText.setTextLimit(1023);
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 100;
      gd.widthHint = 450;
      reasonText.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, IDialogConstants.OK_ID, i18n.tr("&Freeze"), false);
      createButton(parent, IDialogConstants.CANCEL_ID, i18n.tr("Cancel"), true);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String text = reasonText.getText().trim();
      if ((currentVersion != null) && text.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Reason is mandatory for new version of annual snapshot."));
         return;
      }
      reason = text.isEmpty() ? null : text;
      super.okPressed();
   }

   /**
    * Get reason entered by user.
    *
    * @return reason or null if not given
    */
   public String getReason()
   {
      return reason;
   }
}
