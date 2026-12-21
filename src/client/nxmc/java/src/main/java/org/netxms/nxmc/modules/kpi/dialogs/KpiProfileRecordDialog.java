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

import java.util.ArrayList;
import java.util.List;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.constants.PowerDomainType;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiLevel;
import org.netxms.client.kpi.KpiMeteringProfileRecord;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledSpinner;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for editing metering profile record of a slot
 */
public class KpiProfileRecordDialog extends Dialog
{
   private static final String POWER_DOMAIN_CLASS = "PowerDomain";

   private final I18n i18n = LocalizationHelper.getI18n(KpiProfileRecordDialog.class);

   private KpiCatalog.Slot slot;
   private KpiMeteringProfileRecord record;
   private LabeledCombo stateSelector;
   private LabeledSpinner expectedBindings;
   private LabeledCombo levelSelector;
   private LabeledCombo domainTypeSelector;
   private LabeledText comments;
   private List<String> states = new ArrayList<>();
   private List<String> levelClasses = new ArrayList<>(); // object class of each level selector entry; null means not specified
   private List<String> domainTypes = new ArrayList<>(); // power domain type of each type selector entry; null means any type

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param slot catalog slot
    * @param record current record of the slot or null if slot has no stored record
    */
   public KpiProfileRecordDialog(Shell parentShell, KpiCatalog.Slot slot, KpiMeteringProfileRecord record)
   {
      super(parentShell);
      this.slot = slot;
      this.record = record;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Metering Profile - {0}", slot.getTag()));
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

      stateSelector = new LabeledCombo(dialogArea, SWT.NONE);
      stateSelector.setLabel(i18n.tr("State"));
      for(String s : KpiDisplay.SLOT_STATES)
         addState(s);
      String currentState = (record != null) ? record.getState() : "METERED";
      if (!states.contains(currentState))
         addState(currentState);
      stateSelector.select(states.indexOf(currentState));
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 200;
      stateSelector.setLayoutData(gd);

      expectedBindings = new LabeledSpinner(dialogArea, SWT.NONE);
      expectedBindings.setLabel(i18n.tr("Expected bindings"));
      expectedBindings.setRange(0, 10000);
      expectedBindings.setSelection((record != null) ? record.getExpectedBindings() : 1);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 200;
      expectedBindings.setLayoutData(gd);

      levelSelector = new LabeledCombo(dialogArea, SWT.NONE);
      levelSelector.setLabel(i18n.tr("Summing level"));
      levelClasses.add(null);
      levelSelector.add(i18n.tr("Not specified (inferred from bindings)"));
      if (slot.getBindableAt() != null)
      {
         for(String c : slot.getBindableAt())
            addLevelClass(c);
      }
      KpiLevel level = (record != null) ? record.getSummingLevel() : null;
      String currentClass = (level != null) ? level.getObjectClass() : null;
      if (!levelClasses.contains(currentClass))
         addLevelClass(currentClass);
      levelSelector.select(levelClasses.indexOf(currentClass));
      levelSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      levelSelector.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateDomainTypeSelector();
         }
      });

      domainTypeSelector = new LabeledCombo(dialogArea, SWT.NONE);
      domainTypeSelector.setLabel(i18n.tr("Power domain type"));
      domainTypes.add(null);
      domainTypeSelector.add(i18n.tr("Any"));
      for(PowerDomainType t : PowerDomainType.values())
         addDomainType(t.name());
      String currentType = (level != null) ? level.getDomainType() : null;
      if (!domainTypes.contains(currentType))
         addDomainType(currentType);
      domainTypeSelector.select(domainTypes.indexOf(currentType));
      domainTypeSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      updateDomainTypeSelector();

      comments = new LabeledText(dialogArea, SWT.NONE);
      comments.setLabel(i18n.tr("Comments"));
      comments.setTextLimit(255);
      comments.setText(((record != null) && (record.getComments() != null)) ? record.getComments() : "");
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      comments.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * Add entry to state selector.
    *
    * @param state state name
    */
   private void addState(String state)
   {
      states.add(state);
      stateSelector.add(KpiDisplay.getSlotStateText(state));
   }

   /**
    * Add entry to summing level selector.
    *
    * @param objectClass object class name
    */
   private void addLevelClass(String objectClass)
   {
      levelClasses.add(objectClass);
      levelSelector.add(KpiDisplay.getLevelClassText(objectClass));
   }

   /**
    * Add entry to power domain type selector.
    *
    * @param domainType power domain type name
    */
   private void addDomainType(String domainType)
   {
      domainTypes.add(domainType);
      domainTypeSelector.add(KpiDisplay.getDomainTypeText(domainType));
   }

   /**
    * Get object class of selected summing level.
    *
    * @return object class name or null if level is not specified
    */
   private String getSelectedLevelClass()
   {
      int index = levelSelector.getSelectionIndex();
      return (index >= 0) ? levelClasses.get(index) : null;
   }

   /**
    * Enable power domain type selector only for power domain summing level
    */
   private void updateDomainTypeSelector()
   {
      domainTypeSelector.setEnabled(POWER_DOMAIN_CLASS.equals(getSelectedLevelClass()));
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String state = states.get(stateSelector.getSelectionIndex());
      if ("METERED".equals(state) && (expectedBindings.getSelection() < 1))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Metered slot requires expected number of bindings (at least 1)."));
         return;
      }
      if ("NOT_APPLICABLE".equals(state) && ("EIT".equals(slot.getComponent()) || "EDC_GROSS".equals(slot.getComponent())))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("IT energy and total energy slots cannot be declared not applicable."));
         return;
      }

      String levelClass = getSelectedLevelClass();
      KpiLevel level = null;
      if (levelClass != null)
      {
         String domainType = POWER_DOMAIN_CLASS.equals(levelClass) ? domainTypes.get(domainTypeSelector.getSelectionIndex()) : null;
         level = new KpiLevel(levelClass, domainType);
      }

      String text = comments.getText().trim();
      record = new KpiMeteringProfileRecord(slot.getTag(), state, expectedBindings.getSelection(), level, text.isEmpty() ? null : text);
      super.okPressed();
   }

   /**
    * Get record created from dialog input.
    *
    * @return metering profile record
    */
   public KpiMeteringProfileRecord getRecord()
   {
      return record;
   }
}
