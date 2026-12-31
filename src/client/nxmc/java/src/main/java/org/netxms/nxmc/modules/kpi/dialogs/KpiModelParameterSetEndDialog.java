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

import java.time.LocalDate;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.DateTime;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiModelParameterSet;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for ending set of model parameters without replacing it
 */
public class KpiModelParameterSetEndDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiModelParameterSetEndDialog.class);

   private KpiModelParameterSet set;
   private DateTime daySelector;
   private LabeledText justificationEditor;
   private LocalDate effectiveFrom;
   private String justification;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param set set to end
    */
   public KpiModelParameterSetEndDialog(Shell parentShell, KpiModelParameterSet set)
   {
      super(parentShell);
      this.set = set;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("End Model Parameters"));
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

      Label info = new Label(dialogArea, SWT.WRAP);
      info.setText(i18n.tr("Set {0} for {1} is effective from {2}. Select first day without model parameters.", Long.toString(set.getId()),
            KpiDisplay.formatModelParameterObject(set.getObjectId(), set.getObjectName()), KpiDisplay.formatDay(set.getEffectiveFrom())));
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 450;
      info.setLayoutData(gd);

      LocalDate initialDay = LocalDate.now();
      if (!initialDay.isAfter(set.getEffectiveFrom()))
         initialDay = set.getEffectiveFrom().plusDays(1);
      daySelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("First day without parameters"), initialDay, new GridData(SWT.LEFT, SWT.CENTER, false, false));

      justificationEditor = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
      justificationEditor.setLabel(i18n.tr("Justification"));
      justificationEditor.setTextLimit(1023);
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.heightHint = 100;
      gd.widthHint = 450;
      justificationEditor.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      LocalDate day = KpiDisplay.getDate(daySelector);
      if (!day.isAfter(set.getEffectiveFrom()))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Selected day must be after the effective day of the set."));
         return;
      }
      String text = justificationEditor.getText().trim();
      if (text.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Justification is mandatory."));
         return;
      }
      effectiveFrom = day;
      justification = text;
      super.okPressed();
   }

   /**
    * Get first day without model parameters.
    *
    * @return first day without model parameters
    */
   public LocalDate getEffectiveFrom()
   {
      return effectiveFrom;
   }

   /**
    * Get justification.
    *
    * @return justification
    */
   public String getJustification()
   {
      return justification;
   }
}
