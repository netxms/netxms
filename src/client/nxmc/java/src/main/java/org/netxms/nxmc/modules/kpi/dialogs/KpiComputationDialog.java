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
import org.eclipse.swt.widgets.Shell;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for selecting range of days for KPI computation and, for recomputation, the reason
 */
public class KpiComputationDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiComputationDialog.class);

   private String title;
   private boolean recompute;
   private DateTime fromSelector;
   private DateTime toSelector;
   private LabeledText reasonText;
   private LocalDate from;
   private LocalDate to;
   private String reason;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param title dialog title
    * @param recompute true to recompute existing days (reason is mandatory)
    */
   public KpiComputationDialog(Shell parentShell, String title, boolean recompute)
   {
      super(parentShell);
      this.title = title;
      this.recompute = recompute;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(title);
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
      layout.numColumns = 2;
      layout.makeColumnsEqualWidth = true;
      dialogArea.setLayout(layout);

      LocalDate yesterday = LocalDate.now().minusDays(1);
      fromSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("First day"), LocalDate.of(yesterday.getYear(), 1, 1), new GridData(SWT.FILL, SWT.CENTER, true, false));
      toSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("Last day"), yesterday, new GridData(SWT.FILL, SWT.CENTER, true, false));

      if (recompute)
      {
         reasonText = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
         reasonText.setLabel(i18n.tr("Reason"));
         GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
         gd.horizontalSpan = 2;
         gd.heightHint = 80;
         gd.widthHint = 400;
         reasonText.setLayoutData(gd);
      }

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      LocalDate first = KpiDisplay.getDate(fromSelector);
      LocalDate last = KpiDisplay.getDate(toSelector);
      if (first.isAfter(last))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("First day must not be after the last day."));
         return;
      }
      if (recompute)
      {
         String text = reasonText.getText().trim();
         if (text.isEmpty())
         {
            MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Reason is mandatory."));
            return;
         }
         reason = text;
      }
      from = first;
      to = last;
      super.okPressed();
   }

   /**
    * @return first day of selected range
    */
   public LocalDate getFrom()
   {
      return from;
   }

   /**
    * @return last day of selected range
    */
   public LocalDate getTo()
   {
      return to;
   }

   /**
    * @return reason for recomputation (null if dialog was created for computation of missing days)
    */
   public String getReason()
   {
      return reason;
   }
}
