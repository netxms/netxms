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

import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.jface.dialogs.IDialogConstants;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Button;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.assess.PolicyAssignment;
import org.netxms.client.constants.Severity;
import org.netxms.nxmc.base.widgets.JsonViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.assess.AssessmentLabels;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Dialog for editing assignment of compliance policy. Selection of objects is edited as JSON document and is
 * validated by the server when assignment is saved. Policy can be evaluated against selection being edited
 * without saving it (dry run).
 */
public class PolicyAssignmentEditDialog extends Dialog
{
   private static final String TEMPLATE = "{\n  \"container\": 2\n}";

   private static final int DRY_RUN_ID = IDialogConstants.CLIENT_ID + 1;

   private final I18n i18n = LocalizationHelper.getI18n(PolicyAssignmentEditDialog.class);

   private PolicyAssignment assignment;
   private boolean create;
   private String selection;
   private String policyDefinition;
   private JsonViewer editor;
   private Combo severity;
   private Button checkEnabled;

   /**
    * Create dialog.
    *
    * @param parentShell parent shell
    * @param assignment assignment to edit (changed when dialog is closed with OK)
    * @param selection text of selection to show (can be null to show selection from assignment)
    * @param policyDefinition definition of the policy being assigned (used for dry run)
    */
   public PolicyAssignmentEditDialog(Shell parentShell, PolicyAssignment assignment, String selection, String policyDefinition)
   {
      super(parentShell);
      this.assignment = assignment;
      this.policyDefinition = policyDefinition;
      this.create = (assignment.getId() == 0);
      this.selection = (selection != null) ? selection : ((assignment.getSelection() != null) ? assignment.getSelection() : TEMPLATE);
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(create ? i18n.tr("Create Policy Assignment") : i18n.tr("Edit Policy Assignment"));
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

      Label label = new Label(dialogArea, SWT.NONE);
      label.setText(String.format(i18n.tr("Objects where policy \"%s\" is enforced (JSON)"), assignment.getPolicyId()));

      editor = new JsonViewer(dialogArea, SWT.BORDER);
      editor.setEditable(true);
      editor.setContent(selection, true);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 600;
      gd.heightHint = 300;
      editor.setLayoutData(gd);

      severity = WidgetHelper.createLabeledCombo(dialogArea, SWT.READ_ONLY, i18n.tr("Severity"), new GridData(SWT.FILL, SWT.CENTER, true, false));
      severity.add(i18n.tr("As defined by policy"));
      for(int i = Severity.NORMAL.getValue(); i <= Severity.CRITICAL.getValue(); i++)
         severity.add(StatusDisplayInfo.getStatusText(i));
      severity.select((assignment.getSeverityOverride() != null) ? assignment.getSeverityOverride().getValue() + 1 : 0);

      checkEnabled = new Button(dialogArea, SWT.CHECK);
      checkEnabled.setText(i18n.tr("Assignment is &enabled"));
      checkEnabled.setSelection(assignment.isEnabled());

      return dialogArea;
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
         PolicyDryRunDialog.run(getShell(), policyDefinition, editor.getContent());
      else
         super.buttonPressed(buttonId);
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      String text = editor.getContent();
      if (!AssessmentLabels.isJsonObject(text))
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Selection is not a valid JSON object"));
         return;
      }
      assignment.setSelection(text);
      assignment.setSeverityOverride((severity.getSelectionIndex() > 0) ? Severity.getByValue(severity.getSelectionIndex() - 1) : null);
      assignment.setEnabled(checkEnabled.getSelection());
      super.okPressed();
   }
}
