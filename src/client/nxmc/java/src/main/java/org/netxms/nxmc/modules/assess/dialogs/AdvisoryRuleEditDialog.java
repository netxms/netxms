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

import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.window.Window;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.eclipse.swt.widgets.Spinner;
import org.eclipse.swt.widgets.TabFolder;
import org.eclipse.swt.widgets.TabItem;
import org.netxms.client.FirmwarePlatform;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.assess.AdvisoryRule;
import org.netxms.client.constants.RCC;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AdvisoryRuleModel;
import org.netxms.nxmc.modules.assess.widgets.ConditionEditor;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for editing local advisory rule: condition that tells if a vulnerability applies to an object whose firmware
 * matches an affects entry of the vulnerability record. Rule can be edited with rule builder (rule properties and
 * condition for the common cases; any other condition is edited as JSON text of the condition tree) or as JSON
 * document of the whole definition. Both presentations show the same definition and are synchronized when user
 * switches between them. Full validation is done by the server when rule is saved.
 */
public class AdvisoryRuleEditDialog extends Dialog
{
   private static final int TAB_BUILDER = 0;
   private static final int TAB_JSON = 1;

   private final I18n i18n = LocalizationHelper.getI18n(AdvisoryRuleEditDialog.class);

   private boolean create;
   private boolean bundleRule;
   private String definition;
   private List<FirmwarePlatform> registry;
   private AdvisoryRuleModel model;
   private int currentTab;

   private TabFolder tabFolder;
   private LabeledText ruleId;
   private Spinner revision;
   private LabeledText vulnerabilityId;
   private LabeledText affectsEntryId;
   private LabeledText description;
   private ConditionEditor conditionEditor;
   private Button checkEnabled;
   private JsonViewer jsonEditor;

   /**
    * Create local rule for an affects entry of a vulnerability record: open rule editor with the target filled in and
    * save the rule on the server.
    *
    * @param view view the operation is started from
    * @param vulnerabilityId ID of vulnerability record
    * @param affectsEntryId ID of affects entry within the record
    */
   public static void createRule(View view, String vulnerabilityId, String affectsEntryId)
   {
      AdvisoryRuleModel model = new AdvisoryRuleModel();
      model.id = "local:" + vulnerabilityId + ":" + affectsEntryId;
      model.vulnerabilityId = vulnerabilityId;
      model.affectsEntryId = affectsEntryId;
      editRule(view, model.toJson(), true);
   }

   /**
    * Open rule editor and save the rule on the server. Rule is identified by ID within its definition, so changing ID
    * creates another rule. If server rejects the definition, editor is opened again with the same text. Views are
    * refreshed by notification the server sends when advisory data changes.
    *
    * @param view view the operation is started from
    * @param definition rule definition to edit or to start new rule with
    * @param create true if rule is entered as new one
    */
   public static void editRule(final View view, final String definition, final boolean create)
   {
      final I18n i18n = LocalizationHelper.getI18n(AdvisoryRuleEditDialog.class);
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Loading advisory rules"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<FirmwarePlatform> registry = session.getFirmwarePlatforms();
            final List<AdvisoryRule> rules = session.getAdvisoryRules();
            runInUIThread(() -> {
               String id = AdvisoryRuleModel.isValid(definition) ? AdvisoryRuleModel.parse(definition).id : "";
               AdvisoryRuleEditDialog dlg = new AdvisoryRuleEditDialog(view.getWindow().getShell(), definition, create, !create && hasRule(rules, id, false) && !hasRule(rules, id, true), registry);
               if (dlg.open() != Window.OK)
                  return;

               String newId = AdvisoryRuleModel.parse(dlg.getDefinition()).id;
               if ((create || !newId.equals(id)) && hasRule(rules, newId, true) &&
                   !MessageDialogHelper.openQuestion(view.getWindow().getShell(), i18n.tr("Replace Rule"),
                        String.format(i18n.tr("Local advisory rule \"%s\" already exists. Do you want to replace it?"), newId)))
               {
                  editRule(view, dlg.getDefinition(), create);
                  return;
               }
               saveRule(view, dlg.getDefinition(), create);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load advisory rules");
         }
      }.start();
   }

   /**
    * Check if there is a rule with given ID.
    *
    * @param rules all advisory rules
    * @param id rule ID
    * @param local true to look for local rule, false to look for rule of advisory bundle
    * @return true if there is such rule
    */
   private static boolean hasRule(List<AdvisoryRule> rules, String id, boolean local)
   {
      for(AdvisoryRule r : rules)
         if ((r.isLocal() == local) && r.getId().equals(id))
            return true;
      return false;
   }

   /**
    * Save rule on the server. If server rejects the definition, editor is opened again with the same text.
    */
   private static void saveRule(final View view, final String definition, final boolean create)
   {
      final I18n i18n = LocalizationHelper.getI18n(AdvisoryRuleEditDialog.class);
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Updating advisory rule"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            try
            {
               session.updateAdvisoryRule(definition);
            }
            catch(NXCException e)
            {
               if (e.getErrorCode() != RCC.INVALID_ADVISORY_RULE)
                  throw e;
               runInUIThread(() -> {
                  MessageDialogHelper.openError(view.getWindow().getShell(), i18n.tr("Invalid Rule Definition"),
                        String.format(i18n.tr("Rule definition was rejected by the server: %s"), e.getAdditionalInfo()));
                  editRule(view, definition, create);
               });
            }
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update advisory rule");
         }
      }.start();
   }

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param definition rule definition to edit or to start new rule with
    * @param create true if dialog is for creating new rule
    * @param bundleRule true if definition is a rule of advisory bundle that has no local replacement yet
    * @param registry firmware platforms known to the server
    */
   public AdvisoryRuleEditDialog(Shell parentShell, String definition, boolean create, boolean bundleRule, List<FirmwarePlatform> registry)
   {
      super(parentShell);
      this.definition = definition;
      this.create = create;
      this.bundleRule = bundleRule;
      this.registry = registry;
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(create ? i18n.tr("Create Advisory Rule") : i18n.tr("Edit Advisory Rule"));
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

      if (bundleRule)
      {
         Label note = new Label(dialogArea, SWT.WRAP);
         note.setText(i18n.tr("This rule comes from the advisory bundle. Saving it creates a local rule with the same ID that is used in place of the rule of the bundle until the local rule is deleted."));
         GridData gd = new GridData(SWT.FILL, SWT.TOP, true, false);
         gd.widthHint = 800;
         note.setLayoutData(gd);
      }

      tabFolder = new TabFolder(dialogArea, SWT.NONE);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 800;
      gd.heightHint = 600;
      tabFolder.setLayoutData(gd);

      TabItem builderTab = new TabItem(tabFolder, SWT.NONE);
      builderTab.setText(i18n.tr("Rule builder"));
      builderTab.setControl(createBuilder(tabFolder));

      TabItem jsonTab = new TabItem(tabFolder, SWT.NONE);
      jsonTab.setText(i18n.tr("JSON"));
      jsonEditor = new JsonViewer(tabFolder, SWT.NONE);
      jsonEditor.setEditable(true);
      jsonTab.setControl(jsonEditor);

      // Definition that cannot be shown by rule builder is shown as JSON text
      currentTab = TAB_BUILDER;
      try
      {
         model = AdvisoryRuleModel.parse(definition);
      }
      catch(IllegalArgumentException e)
      {
         model = new AdvisoryRuleModel();
         jsonEditor.setContent(definition, false);
         currentTab = TAB_JSON;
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

      ruleId = createText(builder, i18n.tr("Rule ID"), 1);
      ruleId.getTextControl().setTextLimit(127);

      revision = WidgetHelper.createLabeledSpinner(builder, SWT.BORDER, i18n.tr("Revision"), 1, 1000000, new GridData(SWT.FILL, SWT.CENTER, true, false));

      vulnerabilityId = createText(builder, i18n.tr("Vulnerability"), 1);
      affectsEntryId = createText(builder, i18n.tr("Affects entry"), 1);
      description = createText(builder, i18n.tr("Description"), 2);

      conditionEditor = new ConditionEditor(builder, SWT.NONE, registry, i18n.tr("Vulnerability applies only if"), i18n.tr("Condition"), null);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 2;
      conditionEditor.setLayoutData(gd);

      Label hint = new Label(builder, SWT.WRAP);
      hint.setText(i18n.tr("Object whose firmware matches the affects entry is exposed when the condition is true, not exposed when it is false, and possibly exposed when the condition cannot be evaluated."));
      gd = new GridData(SWT.FILL, SWT.TOP, true, false);
      gd.horizontalSpan = 2;
      gd.widthHint = 700;
      hint.setLayoutData(gd);

      checkEnabled = new Button(builder, SWT.CHECK);
      checkEnabled.setText(i18n.tr("Rule is &enabled"));
      gd = new GridData(SWT.LEFT, SWT.CENTER, false, false);
      gd.horizontalSpan = 2;
      checkEnabled.setLayoutData(gd);

      return builder;
   }

   /**
    * Create labeled text field within grid layout.
    *
    * @param parent parent composite
    * @param label label
    * @param span number of columns to take
    * @return text field
    */
   private static LabeledText createText(Composite parent, String label, int span)
   {
      LabeledText text = new LabeledText(parent, SWT.NONE);
      text.setLabel(label);
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = span;
      text.setLayoutData(gd);
      return text;
   }

   /**
    * Show model in rule builder
    */
   private void loadBuilder()
   {
      ruleId.setText(model.id);
      revision.setSelection(Math.min(Math.max(model.revision, 1), 1000000));
      vulnerabilityId.setText(model.vulnerabilityId);
      affectsEntryId.setText(model.affectsEntryId);
      description.setText(model.description);
      checkEnabled.setSelection(model.enabled);
      conditionEditor.load(model.condition);
   }

   /**
    * Update model from rule builder
    */
   private void saveBuilder()
   {
      model.id = ruleId.getText();
      model.revision = revision.getSelection();
      model.vulnerabilityId = vulnerabilityId.getText();
      model.affectsEntryId = affectsEntryId.getText();
      model.description = description.getText();
      model.enabled = checkEnabled.getSelection();
      conditionEditor.save(model.condition);
   }

   /**
    * Tell user why current presentation cannot be converted
    */
   private void showConversionProblem()
   {
      MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"),
            (currentTab == TAB_JSON) ? i18n.tr("Rule definition is not a valid JSON object") : i18n.tr("Custom condition is not a valid JSON document"));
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
            model = AdvisoryRuleModel.parse(jsonEditor.getContent());
            loadBuilder();
         }
         currentTab = newTab;
      }
      catch(IllegalArgumentException e)
      {
         tabFolder.setSelection(currentTab);
         showConversionProblem();
      }
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      try
      {
         if (currentTab == TAB_JSON)
            model = AdvisoryRuleModel.parse(jsonEditor.getContent());
         else
            saveBuilder();
         definition = model.toJson();
      }
      catch(IllegalArgumentException e)
      {
         showConversionProblem();
         return;
      }
      super.okPressed();
   }

   /**
    * @return rule definition as entered by user
    */
   public String getDefinition()
   {
      return definition;
   }
}
