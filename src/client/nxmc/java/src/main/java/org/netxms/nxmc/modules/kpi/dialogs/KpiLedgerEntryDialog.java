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
import org.netxms.client.kpi.KpiLedgerEntry;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for creating new energy attribute ledger entry or superseding existing one. When superseding, dialog is
 * prefilled with values of superseded entry.
 */
public class KpiLedgerEntryDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(KpiLedgerEntryDialog.class);

   private KpiLedgerEntry current;
   private KpiLedgerEntry entry;
   private LabeledCombo kindSelector;
   private LabeledCombo energyTypeSelector;
   private LabeledText quantity;
   private DateTime periodFromSelector;
   private DateTime periodToSelector;
   private Button assetCommissionedCheck;
   private DateTime assetCommissionedSelector;
   private Button productionPeriodCheck;
   private DateTime productionFromSelector;
   private DateTime productionToSelector;
   private Button sameZoneCheck;
   private LabeledText externalRef;
   private LabeledText justification;
   private List<String> kinds = new ArrayList<>(); // kind of each kind selector entry
   private List<String> energyTypes = new ArrayList<>(); // energy type of each energy type selector entry

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param current entry to supersede or null to create new entry
    */
   public KpiLedgerEntryDialog(Shell parentShell, KpiLedgerEntry current)
   {
      super(parentShell);
      this.current = current;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText((current != null) ? i18n.tr("Supersede Ledger Entry") : i18n.tr("Add Ledger Entry"));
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

      kindSelector = new LabeledCombo(dialogArea, SWT.NONE);
      kindSelector.setLabel(i18n.tr("Kind"));
      for(String k : KpiDisplay.LEDGER_KINDS)
      {
         kinds.add(k);
         kindSelector.add(KpiDisplay.getLedgerKindText(k));
      }
      if ((current != null) && !kinds.contains(current.getKind()))
      {
         kinds.add(current.getKind());
         kindSelector.add(KpiDisplay.getLedgerKindText(current.getKind()));
      }
      kindSelector.select((current != null) ? kinds.indexOf(current.getKind()) : 0);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 220;
      kindSelector.setLayoutData(gd);
      kindSelector.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateKindDependentControls();
         }
      });

      energyTypeSelector = new LabeledCombo(dialogArea, SWT.NONE);
      energyTypeSelector.setLabel(i18n.tr("Energy type"));
      for(String t : KpiDisplay.ENERGY_TYPES)
      {
         energyTypes.add(t);
         energyTypeSelector.add(KpiDisplay.getEnergyTypeText(t));
      }
      if ((current != null) && !energyTypes.contains(current.getEnergyType()))
      {
         energyTypes.add(current.getEnergyType());
         energyTypeSelector.add(KpiDisplay.getEnergyTypeText(current.getEnergyType()));
      }
      energyTypeSelector.select((current != null) ? energyTypes.indexOf(current.getEnergyType()) : 0);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 220;
      energyTypeSelector.setLayoutData(gd);

      quantity = new LabeledText(dialogArea, SWT.NONE);
      quantity.setLabel(i18n.tr("Quantity (kWh, negative on-site adjustment deducts generation)"));
      quantity.setText((current != null) ? Double.toString(current.getQuantity()) : "");
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      quantity.setLayoutData(gd);

      LocalDate today = LocalDate.now();
      LocalDate yearStart = LocalDate.of(today.getYear(), 1, 1);
      LocalDate yearEnd = LocalDate.of(today.getYear(), 12, 31);
      periodFromSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("First day covered"), (current != null) ? current.getPeriodFrom() : yearStart,
            new GridData(SWT.FILL, SWT.BOTTOM, true, false));
      periodToSelector = KpiDisplay.createDaySelector(dialogArea, i18n.tr("Last day covered"), (current != null) ? current.getPeriodTo() : yearEnd,
            new GridData(SWT.FILL, SWT.BOTTOM, true, false));

      assetCommissionedCheck = new Button(dialogArea, SWT.CHECK);
      assetCommissionedCheck.setText(i18n.tr("Commissioning or last substantial refurbishment day of production asset (not for on-site adjustment)"));
      assetCommissionedCheck.setSelection((current != null) && (current.getAssetCommissioned() != null));
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      assetCommissionedCheck.setLayoutData(gd);
      assetCommissionedCheck.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateKindDependentControls();
         }
      });

      assetCommissionedSelector = new DateTime(dialogArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      assetCommissionedSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      KpiDisplay.setDate(assetCommissionedSelector, ((current != null) && (current.getAssetCommissioned() != null)) ? current.getAssetCommissioned() : today);
      new Composite(dialogArea, SWT.NONE).setLayoutData(new GridData(1, 1));

      productionPeriodCheck = new Button(dialogArea, SWT.CHECK);
      productionPeriodCheck.setText(i18n.tr("Production period (guarantee of origin only)"));
      productionPeriodCheck.setSelection((current != null) && (current.getProductionFrom() != null));
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      productionPeriodCheck.setLayoutData(gd);
      productionPeriodCheck.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateKindDependentControls();
         }
      });

      productionFromSelector = new DateTime(dialogArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      productionFromSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      KpiDisplay.setDate(productionFromSelector, ((current != null) && (current.getProductionFrom() != null)) ? current.getProductionFrom() : yearStart);

      productionToSelector = new DateTime(dialogArea, SWT.DATE | SWT.DROP_DOWN | SWT.BORDER);
      productionToSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      KpiDisplay.setDate(productionToSelector, ((current != null) && (current.getProductionTo() != null)) ? current.getProductionTo() : yearEnd);

      sameZoneCheck = new Button(dialogArea, SWT.CHECK);
      sameZoneCheck.setText(i18n.tr("Production located in bidding zone or Member State of the facility (guarantee of origin only)"));
      sameZoneCheck.setSelection((current != null) && current.isSameZone());
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      sameZoneCheck.setLayoutData(gd);

      externalRef = new LabeledText(dialogArea, SWT.NONE);
      externalRef.setLabel(i18n.tr("External reference (certificate or contract number)"));
      externalRef.setTextLimit(127);
      externalRef.setText(((current != null) && (current.getExternalRef() != null)) ? current.getExternalRef() : "");
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      externalRef.setLayoutData(gd);

      justification = new LabeledText(dialogArea, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL);
      justification.setLabel(i18n.tr("Justification"));
      justification.setTextLimit(1023);
      justification.setText(((current != null) && (current.getJustification() != null)) ? current.getJustification() : "");
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 2;
      gd.heightHint = 100;
      gd.widthHint = 450;
      justification.setLayoutData(gd);

      updateKindDependentControls();
      return dialogArea;
   }

   /**
    * Get selected kind.
    *
    * @return selected kind
    */
   private String getSelectedKind()
   {
      int index = kindSelector.getSelectionIndex();
      return (index >= 0) ? kinds.get(index) : null;
   }

   /**
    * Update enabled state of controls that depend on selected kind: commissioning day of production asset does not apply
    * to on-site adjustments, and production period and its location apply to guarantees of origin only.
    */
   private void updateKindDependentControls()
   {
      String kind = getSelectedKind();
      boolean asset = !"OS_ADJ".equals(kind);
      assetCommissionedCheck.setEnabled(asset);
      assetCommissionedSelector.setEnabled(asset && assetCommissionedCheck.getSelection());

      boolean goo = "GOO".equals(kind);
      productionPeriodCheck.setEnabled(goo);
      boolean enabled = goo && productionPeriodCheck.getSelection();
      productionFromSelector.setEnabled(enabled);
      productionToSelector.setEnabled(enabled);
      sameZoneCheck.setEnabled(goo);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String kind = getSelectedKind();
      if (kind == null)
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Please select kind."));
         return;
      }

      double value;
      try
      {
         value = Double.parseDouble(quantity.getText().trim());
      }
      catch(NumberFormatException e)
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Quantity must be a number."));
         return;
      }
      if (!Double.isFinite(value) || ((value < 0) && !"OS_ADJ".equals(kind)))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Quantity must be a non-negative number (only on-site adjustment can be negative)."));
         return;
      }
      if ((value < 0) && "NUCLEAR".equals(energyTypes.get(energyTypeSelector.getSelectionIndex())))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Quantity of nuclear energy cannot be negative."));
         return;
      }

      LocalDate periodFrom = KpiDisplay.getDate(periodFromSelector);
      LocalDate periodTo = KpiDisplay.getDate(periodToSelector);
      if (periodTo.isBefore(periodFrom))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Last day covered must not be before the first day covered."));
         return;
      }

      LocalDate assetCommissioned = (!"OS_ADJ".equals(kind) && assetCommissionedCheck.getSelection()) ? KpiDisplay.getDate(assetCommissionedSelector) : null;

      LocalDate productionFrom = null;
      LocalDate productionTo = null;
      if ("GOO".equals(kind) && productionPeriodCheck.getSelection())
      {
         productionFrom = KpiDisplay.getDate(productionFromSelector);
         productionTo = KpiDisplay.getDate(productionToSelector);
         if (productionTo.isBefore(productionFrom))
         {
            MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Last day of production period must not be before its first day."));
            return;
         }
      }

      String text = justification.getText().trim();
      if (text.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Justification is mandatory."));
         return;
      }

      String ref = externalRef.getText().trim();
      entry = new KpiLedgerEntry(kind, energyTypes.get(energyTypeSelector.getSelectionIndex()), value, periodFrom, periodTo, assetCommissioned, productionFrom, productionTo,
            "GOO".equals(kind) && sameZoneCheck.getSelection(), ref.isEmpty() ? null : ref, text);
      super.okPressed();
   }

   /**
    * Get entry created from dialog input.
    *
    * @return ledger entry
    */
   public KpiLedgerEntry getEntry()
   {
      return entry;
   }
}
