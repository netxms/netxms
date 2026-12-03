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
package org.netxms.nxmc.modules.assess.dialogs;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.StackLayout;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.Spinner;
import org.eclipse.swt.widgets.TabFolder;
import org.eclipse.swt.widgets.TabItem;
import org.netxms.client.FirmwarePlatform;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.PolicyDefinitionModel;
import org.netxms.nxmc.modules.assess.PolicyDefinitionModel.RuleType;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for editing compliance policy. Policy can be edited with rule builder (policy properties and one rule for
 * the common cases: firmware baseline, configuration line present or absent, object attribute; any other check is
 * edited as JSON text of the condition tree) or as JSON document of the whole definition. Both presentations show
 * the same definition and are synchronized when user switches between them. Full validation is done by the server
 * when policy is saved; definition being edited can be evaluated without saving it (dry run).
 */
public class CompliancePolicyEditDialog extends Dialog
{
   private static final int DRY_RUN_ID = IDialogConstants.CLIENT_ID + 1;

   private static final int TAB_BUILDER = 0;
   private static final int TAB_JSON = 1;

   private static final RuleType[] RULE_TYPES = { RuleType.FIRMWARE, RuleType.CONFIG, RuleType.ATTRIBUTE, RuleType.CUSTOM };

   private final I18n i18n = LocalizationHelper.getI18n(CompliancePolicyEditDialog.class);

   private boolean create;
   private String definition;
   private boolean enabled;
   private List<FirmwarePlatform> registry;
   private PolicyDefinitionModel model;
   private int currentTab;

   private TabFolder tabFolder;
   private LabeledText policyId;
   private Spinner revision;
   private LabeledText title;
   private Combo severity;
   private LabeledText platforms;
   private Button selectPlatforms;
   private LabeledText description;
   private LabeledText remediation;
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
   private JsonViewer customCheck;
   private JsonViewer jsonEditor;
   private Button checkEnabled;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param definition policy definition to edit or null if new policy to be created from scratch
    * @param enabled true if policy is enabled
    * @param create true if dialog is for creating new policy
    * @param registry firmware platforms known to the server
    */
   public CompliancePolicyEditDialog(Shell parentShell, String definition, boolean enabled, boolean create, List<FirmwarePlatform> registry)
   {
      super(parentShell);
      this.registry = registry;
      this.definition = definition;
      this.enabled = enabled;
      this.create = create;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(create ? i18n.tr("Create Compliance Policy") : i18n.tr("Edit Compliance Policy"));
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
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      dialogArea.setLayout(layout);

      tabFolder = new TabFolder(dialogArea, SWT.NONE);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 800;
      gd.heightHint = 620;
      tabFolder.setLayoutData(gd);

      TabItem builderTab = new TabItem(tabFolder, SWT.NONE);
      builderTab.setText(i18n.tr("Rule builder"));
      builderTab.setControl(createBuilder(tabFolder));

      TabItem jsonTab = new TabItem(tabFolder, SWT.NONE);
      jsonTab.setText(i18n.tr("JSON"));
      jsonEditor = new JsonViewer(tabFolder, SWT.NONE);
      jsonEditor.setEditable(true);
      jsonTab.setControl(jsonEditor);

      checkEnabled = new Button(dialogArea, SWT.CHECK);
      checkEnabled.setText(i18n.tr("Policy is &enabled"));
      checkEnabled.setSelection(enabled);

      // Definition that cannot be shown by rule builder is shown as JSON text
      currentTab = TAB_BUILDER;
      if (definition != null)
      {
         try
         {
            model = PolicyDefinitionModel.parse(definition);
         }
         catch(IllegalArgumentException e)
         {
            model = new PolicyDefinitionModel();
            jsonEditor.setContent(definition, false);
            currentTab = TAB_JSON;
         }
      }
      else
      {
         model = new PolicyDefinitionModel();
      }
      loadBuilder();
      tabFolder.setSelection(currentTab);

      tabFolder.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            onTabChange();
         }
      });

      return dialogArea;
   }

   /**
    * Create rule builder.
    *
    * @param parent parent composite
    * @return rule builder control
    */
   private Control createBuilder(Composite parent)
   {
      Composite builder = new Composite(parent, SWT.NONE);
      GridLayout layout = new GridLayout();
      layout.numColumns = 2;
      layout.makeColumnsEqualWidth = true;
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.horizontalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginHeight = WidgetHelper.DIALOG_HEIGHT_MARGIN;
      layout.marginWidth = WidgetHelper.DIALOG_WIDTH_MARGIN;
      builder.setLayout(layout);

      policyId = createText(builder, i18n.tr("Policy ID"), 1, 0);
      policyId.getTextControl().setTextLimit(127);

      revision = WidgetHelper.createLabeledSpinner(builder, SWT.BORDER, i18n.tr("Revision"), 1, 1000000, new GridData(SWT.FILL, SWT.CENTER, true, false));

      title = createText(builder, i18n.tr("Title"), 2, 0);

      severity = WidgetHelper.createLabeledCombo(builder, SWT.READ_ONLY, i18n.tr("Severity"), new GridData(SWT.FILL, SWT.CENTER, true, false));
      for(int i = 0; i < PolicyDefinitionModel.SEVERITY_NAMES.length; i++)
         severity.add(StatusDisplayInfo.getStatusText(i));

      Composite platformArea = new Composite(builder, SWT.NONE);
      GridLayout platformLayout = new GridLayout();
      platformLayout.numColumns = 2;
      platformLayout.marginHeight = 0;
      platformLayout.marginWidth = 0;
      platformLayout.horizontalSpacing = WidgetHelper.INNER_SPACING;
      platformArea.setLayout(platformLayout);
      platformArea.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      platforms = createText(platformArea, i18n.tr("Applicable to firmware platforms (empty for any)"), 1, 0);

      selectPlatforms = new Button(platformArea, SWT.PUSH);
      selectPlatforms.setText(i18n.tr("&Select..."));
      selectPlatforms.setLayoutData(new GridData(SWT.FILL, SWT.BOTTOM, false, false));
      selectPlatforms.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            selectApplicablePlatforms();
         }
      });

      description = createText(builder, i18n.tr("Description"), 2, 60);
      remediation = createText(builder, i18n.tr("Remediation"), 2, 60);

      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 2;
      ruleType = WidgetHelper.createLabeledCombo(builder, SWT.READ_ONLY, i18n.tr("Rule"), gd);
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

      ruleArea = new Composite(builder, SWT.NONE);
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 2;
      ruleArea.setLayoutData(gd);
      ruleLayout = new StackLayout();
      ruleArea.setLayout(ruleLayout);

      rulePanels[0] = createFirmwarePanel(ruleArea);
      rulePanels[1] = createConfigPanel(ruleArea);
      rulePanels[2] = createAttributePanel(ruleArea);
      customCheck = new JsonViewer(ruleArea, SWT.BORDER);
      customCheck.setEditable(true);
      rulePanels[3] = customCheck;

      return builder;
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
    * Create panel for rule on firmware version
    */
   private Composite createFirmwarePanel(Composite parent)
   {
      Composite panel = createPanel(parent, 3);

      firmwarePlatform = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Firmware platform"), new GridData(SWT.FILL, SWT.CENTER, true, false));

      firmwareOperation = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Requirement"), new GridData(SWT.FILL, SWT.CENTER, true, false));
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

      Label hint = new Label(panel, SWT.WRAP);
      hint.setText(i18n.tr("Object without firmware on this platform cannot be assessed by version comparison. Restrict applicability of the policy to the platform to leave such objects out."));
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalSpan = 3;
      gd.widthHint = 700;
      hint.setLayoutData(gd);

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

      configRequirement = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Requirement"), new GridData(SWT.FILL, SWT.CENTER, true, false));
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

      attributeOperation = WidgetHelper.createLabeledCombo(panel, SWT.READ_ONLY, i18n.tr("Requirement"), new GridData(SWT.FILL, SWT.CENTER, true, false));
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

      Label hint = new Label(panel, SWT.WRAP);
      hint.setText(i18n.tr("Attributes: productCode, productName, snmpOID, capability:<name> (for example capability:isRouter), customAttribute:<name>."));
      GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalSpan = 3;
      gd.widthHint = 700;
      hint.setLayoutData(gd);

      return panel;
   }

   /**
    * Split list of platform IDs separated by commas or spaces
    */
   private static List<String> splitPlatformList(String text)
   {
      List<String> list = new ArrayList<>();
      for(String id : text.split("[,\\s]+"))
         if (!id.isEmpty())
            list.add(id);
      return list;
   }

   /**
    * Select platforms the policy is applicable to. Platforms that are not known to the server stay in the list.
    */
   private void selectApplicablePlatforms()
   {
      List<String> current = splitPlatformList(platforms.getText());
      FirmwarePlatformSelectionDialog dlg = new FirmwarePlatformSelectionDialog(getShell(), registry, current);
      if (dlg.open() != Window.OK)
         return;

      List<String> selection = new ArrayList<>(dlg.getSelection());
      for(String id : current)
         if (!isKnownPlatform(id))
            selection.add(id);
      platforms.setText(String.join(", ", selection));
   }

   /**
    * Check if platform is in registry of the server
    */
   private boolean isKnownPlatform(String id)
   {
      for(FirmwarePlatform p : registry)
         if (p.getId().equals(id))
            return true;
      return false;
   }

   /**
    * Fill platform selector of firmware rule and select given platform. Platform that is not known to the server is
    * shown as additional element, so that it is not lost when policy is saved.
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
      firmwareVersion.setEnabled(!PolicyDefinitionModel.isUnaryOperation(PolicyDefinitionModel.FIRMWARE_OPERATIONS[Math.max(firmwareOperation.getSelectionIndex(), 0)]));
      attributeValue.setEnabled(!PolicyDefinitionModel.isUnaryOperation(PolicyDefinitionModel.ATTRIBUTE_OPERATIONS[Math.max(attributeOperation.getSelectionIndex(), 0)]));
   }

   /**
    * Show model in rule builder
    */
   private void loadBuilder()
   {
      policyId.setText(model.id);
      revision.setSelection(Math.min(Math.max(model.revision, 1), 1000000));
      title.setText(model.title);
      severity.select(Math.max(Arrays.asList(PolicyDefinitionModel.SEVERITY_NAMES).indexOf(model.severity), 0));
      if (model.platformListEditable)
      {
         platforms.setText(model.platforms);
         platforms.setEnabled(true);
         selectPlatforms.setEnabled(true);
      }
      else
      {
         platforms.setText(i18n.tr("(custom selection, see JSON)"));
         platforms.setEnabled(false);
         selectPlatforms.setEnabled(false);
      }
      description.setText(model.description);
      remediation.setText(model.remediation);

      ruleType.select(Arrays.asList(RULE_TYPES).indexOf(model.ruleType));
      fillFirmwarePlatformSelector(model.firmwarePlatform.trim());
      firmwareOperation.select(Math.max(Arrays.asList(PolicyDefinitionModel.FIRMWARE_OPERATIONS).indexOf(model.firmwareOperation), 0));
      firmwareVersion.setText(model.firmwareVersion);
      configSource.select(model.configSource.equals("startup") ? 1 : 0);
      configRequirement.select(model.configPresent ? 0 : 1);
      configLine.setText(model.configLine);
      configBlock.setText(model.configBlock);
      attributeName.setText(model.attributeName);
      attributeOperation.select(Math.max(Arrays.asList(PolicyDefinitionModel.ATTRIBUTE_OPERATIONS).indexOf(model.attributeOperation), 0));
      attributeValue.setText(model.attributeValue);
      customCheck.setContent(model.customCheck, false);

      showRulePanel();
      updateOperandState();
   }

   /**
    * Update model from rule builder
    */
   private void saveBuilder()
   {
      model.id = policyId.getText();
      model.revision = revision.getSelection();
      model.title = title.getText();
      model.severity = PolicyDefinitionModel.SEVERITY_NAMES[Math.max(severity.getSelectionIndex(), 0)];
      if (model.platformListEditable)
         model.platforms = platforms.getText();
      model.description = description.getText();
      model.remediation = remediation.getText();

      model.ruleType = RULE_TYPES[Math.max(ruleType.getSelectionIndex(), 0)];
      model.firmwarePlatform = (firmwarePlatform.getSelectionIndex() != -1) ? firmwarePlatformIds.get(firmwarePlatform.getSelectionIndex()) : "";
      model.firmwareOperation = PolicyDefinitionModel.FIRMWARE_OPERATIONS[Math.max(firmwareOperation.getSelectionIndex(), 0)];
      model.firmwareVersion = firmwareVersion.getText();
      model.configSource = (configSource.getSelectionIndex() == 1) ? "startup" : "running";
      model.configPresent = (configRequirement.getSelectionIndex() != 1);
      model.configLine = configLine.getText();
      model.configBlock = configBlock.getText();
      model.attributeName = attributeName.getText();
      model.attributeOperation = PolicyDefinitionModel.ATTRIBUTE_OPERATIONS[Math.max(attributeOperation.getSelectionIndex(), 0)];
      model.attributeValue = attributeValue.getText();
      model.customCheck = customCheck.getContent();
   }

   /**
    * Handle switch between rule builder and JSON text: bring the other presentation in line with the one that was
    * edited. If that is not possible, user stays where the problem is.
    */
   private void onTabChange()
   {
      int newTab = tabFolder.getSelectionIndex();
      if (newTab == currentTab)
         return;

      try
      {
         if (newTab == TAB_JSON)
         {
            saveBuilder();
            jsonEditor.setContent(model.toJson(), false);
         }
         else
         {
            model = PolicyDefinitionModel.parse(jsonEditor.getContent());
            loadBuilder();
         }
         currentTab = newTab;
      }
      catch(IllegalArgumentException e)
      {
         tabFolder.setSelection(currentTab);
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"),
               (currentTab == TAB_JSON) ? i18n.tr("Policy definition is not a valid JSON object") : i18n.tr("Custom condition is not a valid JSON document"));
      }
   }

   /**
    * Get definition as it is currently edited.
    *
    * @return policy definition (JSON document) or null if it cannot be built (user is notified)
    */
   private String getCurrentDefinition()
   {
      try
      {
         if (currentTab == TAB_JSON)
            model = PolicyDefinitionModel.parse(jsonEditor.getContent());
         else
            saveBuilder();
         return model.toJson();
      }
      catch(IllegalArgumentException e)
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"),
               (currentTab == TAB_JSON) ? i18n.tr("Policy definition is not a valid JSON object") : i18n.tr("Custom condition is not a valid JSON document"));
         return null;
      }
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#createButtonsForButtonBar(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createButtonsForButtonBar(Composite parent)
   {
      createButton(parent, DRY_RUN_ID, i18n.tr("&Dry run..."), false);
      super.createButtonsForButtonBar(parent);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#buttonPressed(int)
    */
   @Override
   protected void buttonPressed(int buttonId)
   {
      if (buttonId == DRY_RUN_ID)
      {
         String text = getCurrentDefinition();
         if (text != null)
            PolicyDryRunDialog.run(getShell(), text, null);
      }
      else
      {
         super.buttonPressed(buttonId);
      }
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String text = getCurrentDefinition();
      if (text == null)
         return;
      definition = text;
      enabled = checkEnabled.getSelection();
      super.okPressed();
   }

   /**
    * @return policy definition as entered by user
    */
   public String getDefinition()
   {
      return definition;
   }

   /**
    * @return true if policy should be enabled
    */
   public boolean isEnabled()
   {
      return enabled;
   }
}
