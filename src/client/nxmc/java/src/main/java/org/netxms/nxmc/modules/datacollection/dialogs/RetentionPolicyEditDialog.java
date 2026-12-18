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
package org.netxms.nxmc.modules.datacollection.dialogs;

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.nxmc.base.widgets.LabeledSpinner;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for creating or editing DCI retention policy
 */
public class RetentionPolicyEditDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(RetentionPolicyEditDialog.class);

   private RetentionPolicy policy;
   private LabeledText name;
   private LabeledText description;
   private LabeledSpinner retentionTime;
   private LabeledSpinner hourlyRetention;
   private LabeledSpinner dailyRetention;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param policy policy to edit (modified in place on OK)
    */
   public RetentionPolicyEditDialog(Shell parentShell, RetentionPolicy policy)
   {
      super(parentShell);
      this.policy = policy;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText((policy.getId() == 0) ? i18n.tr("Create Retention Policy") : i18n.tr("Edit Retention Policy"));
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
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.numColumns = 3;
      layout.makeColumnsEqualWidth = true;
      dialogArea.setLayout(layout);

      name = new LabeledText(dialogArea, SWT.NONE);
      name.setLabel(i18n.tr("Name"));
      name.setText(policy.getName());
      name.getTextControl().setTextLimit(63);
      name.setEditable(!policy.isDefault());
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 3;
      gd.widthHint = 450;
      name.setLayoutData(gd);

      description = new LabeledText(dialogArea, SWT.NONE);
      description.setLabel(i18n.tr("Description"));
      description.setText(policy.getDescription());
      description.getTextControl().setTextLimit(255);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 3;
      description.setLayoutData(gd);

      retentionTime = createDaysSpinner(dialogArea, i18n.tr("Raw data (days)"), policy.getRetentionTime());
      hourlyRetention = createDaysSpinner(dialogArea, i18n.tr("Hourly aggregates (days)"), policy.getHourlyRetention());
      dailyRetention = createDaysSpinner(dialogArea, i18n.tr("Daily aggregates (days)"), policy.getDailyRetention());

      return dialogArea;
   }

   /**
    * Create spinner for retention time in days.
    */
   private static LabeledSpinner createDaysSpinner(Composite parent, String label, int value)
   {
      LabeledSpinner spinner = new LabeledSpinner(parent, SWT.NONE);
      spinner.setLabel(label);
      spinner.setRange(1, 100000);
      spinner.setSelection(value);
      spinner.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      return spinner;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String n = name.getText().trim();
      if (n.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Policy name cannot be empty"));
         return;
      }
      policy.setName(n);
      policy.setDescription(description.getText().trim());
      policy.setRetentionTime(retentionTime.getSelection());
      policy.setHourlyRetention(hourlyRetention.getSelection());
      policy.setDailyRetention(dailyRetention.getSelection());
      super.okPressed();
   }
}
