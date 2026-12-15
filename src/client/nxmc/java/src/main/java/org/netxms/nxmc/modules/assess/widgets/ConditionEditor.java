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
package org.netxms.nxmc.modules.assess.widgets;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.StackLayout;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.FirmwarePlatform;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.ConditionModel;
import org.netxms.nxmc.modules.assess.ConditionModel.RuleType;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Editor for condition of a compliance policy or an advisory rule: one rule on firmware version, on a line in device
 * configuration or on an object attribute, or any condition as JSON text of the condition tree.
 */
public class ConditionEditor extends Composite
{
   private static final RuleType[] RULE_TYPES = { RuleType.FIRMWARE, RuleType.CONFIG, RuleType.ATTRIBUTE, RuleType.CUSTOM };

   private final I18n i18n = LocalizationHelper.getI18n(ConditionEditor.class);

   private List<FirmwarePlatform> registry;
   private String operationLabel;
   private String firmwareHint;
   private Combo ruleType;
   private Composite ruleArea;
   private StackLayout ruleLayout;
   private Composite[] rulePanels = new Composite[RULE_TYPES.length];
   private Combo firmwarePlatform;
   private List<String> firmwarePlatformIds = new ArrayList<>();
   private Combo firmwareOperation;
   private LabeledText firmwareVersion;
   private Combo configSource;
   private Combo configRequirement;
   private LabeledText configLine;
   private LabeledText configBlock;
   private LabeledText attributeName;
   private Combo attributeOperation;
   private LabeledText attributeValue;
   private JsonViewer customCondition;

   /**
    * Create condition editor.
    *
    * @param parent parent composite
    * @param style widget style
    * @param registry firmware platforms known to the server
    * @param typeLabel label for selector of rule type
    * @param operationLabel label for selectors of what the rule expects (requirement of a policy, condition of an
    *           advisory rule)
    * @param firmwareHint explanation shown with rule on firmware version or null if there is none
    */
   public ConditionEditor(Composite parent, int style, List<FirmwarePlatform> registry, String typeLabel, String operationLabel, String firmwareHint)
   {
      super(parent, style);
      this.registry = registry;
      this.operationLabel = operationLabel;
      this.firmwareHint = firmwareHint;

      GridLayout layout = new GridLayout();
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      setLayout(layout);

      ruleType = WidgetHelper.createLabeledCombo(this, SWT.READ_ONLY, typeLabel, new GridData(SWT.FILL, SWT.CENTER, true, false));
      ruleType.add(i18n.tr("Firmware version"));
      ruleType.add(i18n.tr("Line in device configuration"));
      ruleType.add(i18n.tr("Object attribute"));
      ruleType.add(i18n.tr("Custom condition (JSON)"));
      ruleType.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            showRulePanel();
         }
      });

      ruleArea = new Composite(this, SWT.NONE);
      ruleArea.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
      ruleLayout = new StackLayout();
      ruleArea.setLayout(ruleLayout);

      rulePanels[0] = createFirmwarePanel(ruleArea);
      rulePanels[1] = createConfigPanel(ruleArea);
      rulePanels[2] = createAttributePanel(ruleArea);
      customCondition = new JsonViewer(ruleArea, SWT.BORDER);
      customCondition.setEditable(true);
      rulePanels[3] = customCondition;
   }

   /**
    * Create labeled text field within grid layout.
    *
    * @param parent parent composite
    * @param label label
    * @param span number of columns to take
    * @param height height hint for multiline field or 0 for single line field
    * @return text field
    */
   private static LabeledText createText(Composite parent, String label, int span, int height)
   {
      LabeledText text = (height > 0) ? new LabeledText(parent, SWT.NONE, SWT.BORDER | SWT.MULTI | SWT.WRAP | SWT.V_SCROLL) : new LabeledText(parent, SWT.NONE);
      text.setLabel(label);
      GridData gd = new GridData(SWT.FILL, (height > 0) ? SWT.FILL : SWT.CENTER, true, false);
      gd.horizontalSpan = span;
      if (height > 0)
         gd.heightHint = height;
      text.setLayoutData(gd);
      return text;
   }

   /**
    * Create panel with given number of equal columns
    */
   private static Composite createPanel(Composite parent, int columns)
   {
      Composite panel = new Composite(parent, SWT.NONE);
      GridLayout layout = new GridLayout();
      layout.numColumns = columns;
      layout.makeColumnsEqualWidth = true;
      layout.marginHeight = 0;
      layout.marginWidth = 0;
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.horizontalSpacing = WidgetHelper.DIALOG_SPACING;
      panel.setLayout(layout);
      return panel;
   }

   /**
    * Create explanation text that takes all columns of a panel
    */
   private static void createHint(Composite panel, int columns, String text)
   {
      Label hint = new Label(panel, SWT.WRAP);
      hint.setText(text);
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalSpan = columns;
      gd.widthHint = 700;
      hint.setLayoutData(gd);
   }

   /**
    * Create panel for rule on firmware version
    */
   private Composite createFirmwarePanel(Composite parent)
   {
      Composite panel = createPanel(parent, 3);

      firmwarePlatform = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Firmware platform"), new GridData(SWT.FILL, SWT.CENTER, true, false));

      firmwareOperation = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, operationLabel, new GridData(SWT.FILL, SWT.CENTER, true, false));
      firmwareOperation.add(i18n.tr("Version is equal to"));
      firmwareOperation.add(i18n.tr("Version is not equal to"));
      firmwareOperation.add(i18n.tr("Version is lower than"));
      firmwareOperation.add(i18n.tr("Version is lower than or equal to"));
      firmwareOperation.add(i18n.tr("Version is higher than"));
      firmwareOperation.add(i18n.tr("Version is higher than or equal to"));
      firmwareOperation.add(i18n.tr("Firmware is installed"));
      firmwareOperation.add(i18n.tr("Firmware is not installed"));
      firmwareOperation.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateOperandState();
         }
      });

      firmwareVersion = createText(panel, i18n.tr("Version"), 1, 0);

      if (firmwareHint != null)
         createHint(panel, 3, firmwareHint);

      return panel;
   }

   /**
    * Create panel for rule on line in device configuration
    */
   private Composite createConfigPanel(Composite parent)
   {
      Composite panel = createPanel(parent, 2);

      configSource = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Configuration"), new GridData(SWT.FILL, SWT.CENTER, true, false));
      configSource.add(i18n.tr("Running configuration"));
      configSource.add(i18n.tr("Startup configuration"));

      configRequirement = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, operationLabel, new GridData(SWT.FILL, SWT.CENTER, true, false));
      configRequirement.add(i18n.tr("Matching line is present"));
      configRequirement.add(i18n.tr("Matching line is absent"));

      configLine = createText(panel, i18n.tr("Line (regular expression; lines are matched without leading and trailing spaces)"), 2, 0);
      configBlock = createText(panel, i18n.tr("Only within block (optional; regular expression for block opening line, one per line from outermost block to innermost)"), 2, 70);

      return panel;
   }

   /**
    * Create panel for rule on object attribute
    */
   private Composite createAttributePanel(Composite parent)
   {
      Composite panel = createPanel(parent, 3);

      attributeName = createText(panel, i18n.tr("Attribute"), 1, 0);

      attributeOperation = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, operationLabel, new GridData(SWT.FILL, SWT.CENTER, true, false));
      attributeOperation.add(i18n.tr("Value is equal to"));
      attributeOperation.add(i18n.tr("Value is not equal to"));
      attributeOperation.add(i18n.tr("Value matches regular expression"));
      attributeOperation.add(i18n.tr("Attribute is set"));
      attributeOperation.add(i18n.tr("Attribute is not set"));
      attributeOperation.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            updateOperandState();
         }
      });

      attributeValue = createText(panel, i18n.tr("Value"), 1, 0);

      createHint(panel, 3, i18n.tr("Attributes: productCode, productName, snmpOID, capability:<name> (for example capability:isRouter), customAttribute:<name>."));

      return panel;
   }

   /**
    * Fill platform selector of firmware rule and select given platform. Platform that is not known to the server is
    * shown as additional element, so that it is not lost when condition is saved.
    *
    * @param selected ID of selected platform (empty if platform is not selected yet)
    */
   private void fillFirmwarePlatformSelector(String selected)
   {
      firmwarePlatform.removeAll();
      firmwarePlatformIds.clear();
      for(FirmwarePlatform p : registry)
      {
         firmwarePlatform.add(p.getName() + " (" + p.getId() + ")");
         firmwarePlatformIds.add(p.getId());
      }
      if (!selected.isEmpty() && !firmwarePlatformIds.contains(selected))
      {
         firmwarePlatform.add(selected);
         firmwarePlatformIds.add(selected);
      }
      firmwarePlatform.select(firmwarePlatformIds.indexOf(selected));
   }

   /**
    * Show panel of selected rule type
    */
   private void showRulePanel()
   {
      ruleLayout.topControl = rulePanels[Math.max(ruleType.getSelectionIndex(), 0)];
      ruleArea.layout();
   }

   /**
    * Enable operand fields only for operations that take an operand
    */
   private void updateOperandState()
   {
      firmwareVersion.setEnabled(!ConditionModel.isUnaryOperation(ConditionModel.FIRMWARE_OPERATIONS[Math.max(firmwareOperation.getSelectionIndex(), 0)]));
      attributeValue.setEnabled(!ConditionModel.isUnaryOperation(ConditionModel.ATTRIBUTE_OPERATIONS[Math.max(attributeOperation.getSelectionIndex(), 0)]));
   }

   /**
    * Show condition model in the editor.
    *
    * @param model condition model
    */
   public void load(ConditionModel model)
   {
      ruleType.select(Arrays.asList(RULE_TYPES).indexOf(model.ruleType));
      fillFirmwarePlatformSelector(model.firmwarePlatform.trim());
      firmwareOperation.select(Math.max(Arrays.asList(ConditionModel.FIRMWARE_OPERATIONS).indexOf(model.firmwareOperation), 0));
      firmwareVersion.setText(model.firmwareVersion);
      configSource.select(model.configSource.equals("startup") ? 1 : 0);
      configRequirement.select(model.configPresent ? 0 : 1);
      configLine.setText(model.configLine);
      configBlock.setText(model.configBlock);
      attributeName.setText(model.attributeName);
      attributeOperation.select(Math.max(Arrays.asList(ConditionModel.ATTRIBUTE_OPERATIONS).indexOf(model.attributeOperation), 0));
      attributeValue.setText(model.attributeValue);
      customCondition.setContent(model.customCondition, false);

      showRulePanel();
      updateOperandState();
   }

   /**
    * Update condition model from the editor.
    *
    * @param model condition model
    */
   public void save(ConditionModel model)
   {
      model.ruleType = RULE_TYPES[Math.max(ruleType.getSelectionIndex(), 0)];
      model.firmwarePlatform = (firmwarePlatform.getSelectionIndex() != -1) ? firmwarePlatformIds.get(firmwarePlatform.getSelectionIndex()) : "";
      model.firmwareOperation = ConditionModel.FIRMWARE_OPERATIONS[Math.max(firmwareOperation.getSelectionIndex(), 0)];
      model.firmwareVersion = firmwareVersion.getText();
      model.configSource = (configSource.getSelectionIndex() == 1) ? "startup" : "running";
      model.configPresent = (configRequirement.getSelectionIndex() != 1);
      model.configLine = configLine.getText();
      model.configBlock = configBlock.getText();
      model.attributeName = attributeName.getText();
      model.attributeOperation = ConditionModel.ATTRIBUTE_OPERATIONS[Math.max(attributeOperation.getSelectionIndex(), 0)];
      model.attributeValue = attributeValue.getText();
      model.customCondition = customCondition.getContent();
   }
}
