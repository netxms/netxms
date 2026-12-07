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
package org.netxms.nxmc.modules.objects.dialogs;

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
import org.netxms.client.constants.PowerSourceKind;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledSpinner;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.widgets.helpers.PowerDomainTypeLabels;
import org.netxms.nxmc.modules.objects.widgets.helpers.PowerSourceKindLabels;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Power domain object creation dialog
 */
public class CreatePowerDomainDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(CreatePowerDomainDialog.class);

   private LabeledText nameField;
   private LabeledText aliasField;
   private LabeledCombo domainTypeField;
   private LabeledCombo sourceKindField;
   private LabeledText feedTagField;
   private LabeledSpinner ratedPowerField;

   private String name;
   private String alias;
   private PowerDomainType domainType;
   private String feedTag;
   private int ratedPower;
   private PowerSourceKind sourceKind;

   /**
    * @param parentShell parent shell
    */
   public CreatePowerDomainDialog(Shell parentShell)
   {
      super(parentShell);
   }

   /**
    * @see org.eclipse.jface.window.Window#configureShell(org.eclipse.swt.widgets.Shell)
    */
   @Override
   protected void configureShell(Shell newShell)
   {
      super.configureShell(newShell);
      newShell.setText(i18n.tr("Create Power Domain"));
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

      nameField = new LabeledText(dialogArea, SWT.NONE);
      nameField.setLabel(i18n.tr("Name"));
      nameField.getTextControl().setTextLimit(255);
      GridData gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      gd.widthHint = 300;
      nameField.setLayoutData(gd);

      aliasField = new LabeledText(dialogArea, SWT.NONE);
      aliasField.setLabel(i18n.tr("Alias"));
      aliasField.getTextControl().setTextLimit(255);
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      aliasField.setLayoutData(gd);

      domainTypeField = new LabeledCombo(dialogArea, SWT.NONE);
      domainTypeField.setLabel(i18n.tr("Domain type"));
      domainTypeField.setContent(PowerDomainTypeLabels.getAll());
      domainTypeField.select(PowerDomainType.OTHER.getValue());
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      domainTypeField.setLayoutData(gd);

      sourceKindField = new LabeledCombo(dialogArea, SWT.NONE);
      sourceKindField.setLabel(i18n.tr("Energy source (generator domains)"));
      sourceKindField.setContent(PowerSourceKindLabels.getAll());
      sourceKindField.select(PowerSourceKind.UNDECLARED.getValue());
      sourceKindField.setEnabled(false);
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      sourceKindField.setLayoutData(gd);
      domainTypeField.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            sourceKindField.setEnabled(domainTypeField.getSelectionIndex() == PowerDomainType.GENERATOR.getValue());
         }
      });

      feedTagField = new LabeledText(dialogArea, SWT.NONE);
      feedTagField.setLabel(i18n.tr("Feed tag"));
      feedTagField.getTextControl().setTextLimit(15);
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      feedTagField.setLayoutData(gd);

      ratedPowerField = new LabeledSpinner(dialogArea, SWT.NONE);
      ratedPowerField.setLabel(i18n.tr("Rated power (W, 0 = undeclared)"));
      ratedPowerField.setRange(0, Integer.MAX_VALUE);
      ratedPowerField.setSelection(0);
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      ratedPowerField.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      name = nameField.getText().trim();
      alias = aliasField.getText().trim();
      domainType = PowerDomainType.getByValue(domainTypeField.getSelectionIndex());
      feedTag = feedTagField.getText().trim();
      ratedPower = ratedPowerField.getSelection();
      sourceKind = PowerSourceKind.getByValue(sourceKindField.getSelectionIndex());
      if (name.isEmpty())
      {
         MessageDialogHelper.openWarning(getShell(), i18n.tr("Warning"), i18n.tr("Please provide non-empty object name"));
         return;
      }
      super.okPressed();
   }

   /**
    * @return the name
    */
   public String getName()
   {
      return name;
   }

   /**
    * @return the alias
    */
   public String getAlias()
   {
      return alias;
   }

   /**
    * @return the domain type
    */
   public PowerDomainType getDomainType()
   {
      return domainType;
   }

   /**
    * @return the source kind
    */
   public PowerSourceKind getSourceKind()
   {
      return sourceKind;
   }

   /**
    * @return the feed tag
    */
   public String getFeedTag()
   {
      return feedTag;
   }

   /**
    * @return the rated power in watts
    */
   public int getRatedPower()
   {
      return ratedPower;
   }
}
