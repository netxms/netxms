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
import java.util.ArrayList;
import java.util.List;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.DateTime;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for declaring new value of facility declaration key
 */
public class KpiDeclarationDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiDeclarationDialog.class);

   private KpiCatalog.DeclarationKey key;
   private String value;
   private LocalDate effectiveFrom;
   private LabeledCombo valueSelector;
   private LabeledText valueText;
   private DateTime effectiveFromSelector;
   private List<String> values = new ArrayList<>(); // value of each value selector entry

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param key declaration key
    * @param currentValue value currently in force or null
    */
   public KpiDeclarationDialog(Shell parentShell, KpiCatalog.DeclarationKey key, String currentValue)
   {
      super(parentShell);
      this.key = key;
      this.value = currentValue;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Declare Value - {0}", KpiDisplay.getDeclarationKeyText(key.getKey())));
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

      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 400;
      if (key.getValues() != null)
      {
         valueSelector = new LabeledCombo(dialogArea, SWT.NONE);
         valueSelector.setLabel(i18n.tr("Value"));
         for(String v : key.getValues())
            addValue(v);
         if ((value != null) && !values.contains(value))
            addValue(value);
         valueSelector.select((value != null) ? values.indexOf(value) : 0);
         valueSelector.setLayoutData(gd);
      }
      else
      {
         valueText = new LabeledText(dialogArea, SWT.NONE);
         valueText.setLabel(i18n.tr("Value"));
         valueText.setTextLimit(255);
         valueText.setText((value != null) ? value : "");
         valueText.setLayoutData(gd);

         String hint = KpiDisplay.getDeclarationFormatHint(key.getFormat());
         if (hint != null)
         {
            Label hintLabel = new Label(dialogArea, SWT.WRAP);
            hintLabel.setText(hint);
            gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
            gd.widthHint = 400;
            hintLabel.setLayoutData(gd);
         }
      }

      effectiveFromSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("Effective from"), LocalDate.now(), new GridData(SWT.LEFT, SWT.CENTER, false, false));

      return dialogArea;
   }

   /**
    * Add entry to value selector.
    *
    * @param v value
    */
   private void addValue(String v)
   {
      values.add(v);
      valueSelector.add(KpiDisplay.getDeclarationValueText(v));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String v;
      if (valueSelector != null)
      {
         int index = valueSelector.getSelectionIndex();
         v = (index >= 0) ? values.get(index) : "";
      }
      else
      {
         v = valueText.getText().trim();
      }
      if (v.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Value must not be empty."));
         return;
      }
      value = v;
      effectiveFrom = KpiDisplay.getDate(effectiveFromSelector);
      super.okPressed();
   }

   /**
    * Get declared value.
    *
    * @return declared value
    */
   public String getValue()
   {
      return value;
   }

   /**
    * Get first day the value is in effect.
    *
    * @return first day the value is in effect
    */
   public LocalDate getEffectiveFrom()
   {
      return effectiveFrom;
   }
}
