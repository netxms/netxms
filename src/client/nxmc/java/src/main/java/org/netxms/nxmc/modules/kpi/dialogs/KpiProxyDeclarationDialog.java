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
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.DateTime;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiProxyDeclaration;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for creating new static proxy declaration or superseding existing one. Slot and kind of superseded declaration
 * cannot be changed.
 */
public class KpiProxyDeclarationDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiProxyDeclarationDialog.class);

   private KpiCatalog catalog;
   private KpiProxyDeclaration current;
   private KpiProxyDeclaration declaration;
   private LabeledCombo slotSelector;
   private LabeledCombo kindSelector;
   private LabeledText quantity;
   private DateTime validFromSelector;
   private Button validToCheck;
   private DateTime validToSelector;
   private LabeledText justification;
   private List<String> slots = new ArrayList<>(); // slot tag of each slot selector entry
   private List<String> kinds = new ArrayList<>(); // kind of each kind selector entry

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param catalog KPI catalog
    * @param current declaration to supersede or null to create new declaration
    */
   public KpiProxyDeclarationDialog(Shell parentShell, KpiCatalog catalog, KpiProxyDeclaration current)
   {
      super(parentShell);
      this.catalog = catalog;
      this.current = current;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText((current != null) ? i18n.tr("Supersede Proxy Declaration") : i18n.tr("Add Proxy Declaration"));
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
      layout.numColumns = 2;
      layout.makeColumnsEqualWidth = true;
      dialogArea.setLayout(layout);

      slotSelector = new LabeledCombo(dialogArea, SWT.NONE);
      slotSelector.setLabel(i18n.tr("Slot"));
      for(KpiCatalog.Slot s : catalog.getSlots())
      {
         if (s.isFirstClass() && (s.getComponent() != null))
         {
            slots.add(s.getTag());
            slotSelector.add(s.getTag() + " (" + s.getComponent() + ")");
         }
      }
      if ((current != null) && !slots.contains(current.getSlot()))
      {
         slots.add(current.getSlot());
         slotSelector.add(current.getSlot());
      }
      slotSelector.select((current != null) ? slots.indexOf(current.getSlot()) : 0);
      slotSelector.setEnabled(current == null);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 220;
      slotSelector.setLayoutData(gd);
      slotSelector.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateQuantityLabel();
         }
      });

      kindSelector = new LabeledCombo(dialogArea, SWT.NONE);
      kindSelector.setLabel(i18n.tr("Kind"));
      for(String k : KpiDisplay.PROXY_KINDS)
         addKind(k);
      if ((current != null) && !kinds.contains(current.getKind()))
         addKind(current.getKind());
      kindSelector.select((current != null) ? kinds.indexOf(current.getKind()) : 0);
      kindSelector.setEnabled(current == null);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 220;
      kindSelector.setLayoutData(gd);

      quantity = new LabeledText(dialogArea, SWT.NONE);
      quantity.setText((current != null) ? Double.toString(current.getDailyQuantity()) : "");
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      quantity.setLayoutData(gd);
      updateQuantityLabel();

      LocalDate today = LocalDate.now();
      validFromSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("First day"), (current != null) ? current.getValidFrom() : today,
            new GridData(SWT.FILL, SWT.BOTTOM, true, false));

      Composite validToArea = new Composite(dialogArea, SWT.NONE);
      layout = new GridLayout();
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.verticalSpacing = WidgetHelper.INNER_SPACING;
      validToArea.setLayout(layout);
      validToArea.setLayoutData(new GridData(SWT.FILL, SWT.BOTTOM, true, false));

      validToCheck = new Button(validToArea, SWT.CHECK);
      validToCheck.setText(i18n.tr("Last day"));
      validToCheck.setSelection((current != null) && (current.getValidTo() != null));
      validToCheck.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            validToSelector.setEnabled(validToCheck.getSelection());
         }
      });

      validToSelector = new DateTime(validToArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      validToSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      KpiDisplay.setDate(validToSelector, ((current != null) && (current.getValidTo() != null)) ? current.getValidTo() : today);
      validToSelector.setEnabled(validToCheck.getSelection());

      justification = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
      justification.setLabel(i18n.tr("Justification"));
      justification.setTextLimit(1023);
      justification.setText(((current != null) && (current.getJustification() != null)) ? current.getJustification() : "");
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 2;
      gd.heightHint = 100;
      gd.widthHint = 450;
      justification.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * Add entry to kind selector.
    *
    * @param kind kind name
    */
   private void addKind(String kind)
   {
      kinds.add(kind);
      kindSelector.add(KpiDisplay.getProxyKindText(kind));
   }

   /**
    * Get tag of selected slot.
    *
    * @return tag of selected slot or null if nothing is selected
    */
   private String getSelectedSlot()
   {
      int index = slotSelector.getSelectionIndex();
      return (index >= 0) ? slots.get(index) : null;
   }

   /**
    * Update label of quantity field with unit of selected slot
    */
   private void updateQuantityLabel()
   {
      String tag = getSelectedSlot();
      KpiCatalog.Slot slot = (tag != null) ? catalog.findSlot(tag) : null;
      quantity.setLabel((slot != null) ? i18n.tr("Daily quantity ({0})", slot.getUnit()) : i18n.tr("Daily quantity"));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String slot = getSelectedSlot();
      if (slot == null)
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Please select slot."));
         return;
      }

      double dailyQuantity;
      try
      {
         dailyQuantity = Double.parseDouble(quantity.getText().trim());
      }
      catch(NumberFormatException e)
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Daily quantity must be a number."));
         return;
      }
      if (!Double.isFinite(dailyQuantity) || (dailyQuantity < 0))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Daily quantity must be a non-negative number."));
         return;
      }

      LocalDate validFrom = KpiDisplay.getDate(validFromSelector);
      LocalDate validTo = validToCheck.getSelection() ? KpiDisplay.getDate(validToSelector) : null;
      if ((validTo != null) && validTo.isBefore(validFrom))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Last day must not be before the first day."));
         return;
      }

      String text = justification.getText().trim();
      if (text.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Justification is mandatory."));
         return;
      }

      declaration = new KpiProxyDeclaration(slot, kinds.get(kindSelector.getSelectionIndex()), dailyQuantity, validFrom, validTo, text);
      super.okPressed();
   }

   /**
    * Get declaration created from dialog input.
    *
    * @return proxy declaration
    */
   public KpiProxyDeclaration getDeclaration()
   {
      return declaration;
   }
}
