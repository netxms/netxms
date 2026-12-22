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

import java.util.ArrayList;
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.Dialog;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Shell;
import org.netxms.client.NXCSession;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledSpinner;
import org.netxms.nxmc.base.widgets.LabeledText;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Facility object creation dialog
 */
public class CreateFacilityDialog extends Dialog
{
   private final I18n i18n = LocalizationHelper.getI18n(CreateFacilityDialog.class);

   private LabeledText nameField;
   private LabeledText aliasField;
   private LabeledSpinner settlementLagField;
   private LabeledCombo providerSelector;
   private List<String> providerIds = new ArrayList<>(); // provider ID of each selector entry; empty string disables the engine

   private String name;
   private String alias;
   private int settlementLag;
   private String providerId;

   /**
    * @param parentShell parent shell
    */
   public CreateFacilityDialog(Shell parentShell)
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
      newShell.setText(i18n.tr("Create Facility"));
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

      settlementLagField = new LabeledSpinner(dialogArea, SWT.NONE);
      settlementLagField.setLabel(i18n.tr("Settlement lag (days)"));
      settlementLagField.setRange(0, 365);
      settlementLagField.setSelection(5);
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      settlementLagField.setLayoutData(gd);

      providerSelector = new LabeledCombo(dialogArea, SWT.NONE);
      providerSelector.setLabel(i18n.tr("Computation provider"));
      gd = new GridData();
      gd.horizontalAlignment = SWT.FILL;
      gd.grabExcessHorizontalSpace = true;
      providerSelector.setLayoutData(gd);
      providerIds.add("");
      providerSelector.add(i18n.tr("None (KPI engine disabled)"));
      providerSelector.select(0);
      loadProviders();

      return dialogArea;
   }

   /**
    * Load registered computation providers from server and add them to provider selector.
    */
   private void loadProviders()
   {
      final NXCSession session = Registry.getSession();
      Job job = new Job(i18n.tr("Loading KPI catalog"), null) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiCatalog catalog = session.getKpiCatalog();
            runInUIThread(() -> {
               if (providerSelector.isDisposed())
                  return;
               for(KpiCatalog.Provider p : catalog.getProviders())
               {
                  providerIds.add(p.getId());
                  providerSelector.add(p.getDisplayName() + " (" + p.getId() + " " + p.getVersion() + ")");
               }
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot load KPI catalog");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * @see org.eclipse.jface.dialogs.Dialog#okPressed()
    */
   @Override
   protected void okPressed()
   {
      name = nameField.getText().trim();
      alias = aliasField.getText().trim();
      settlementLag = settlementLagField.getSelection();
      providerId = providerIds.get(Math.max(providerSelector.getSelectionIndex(), 0));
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
    * @return the settlement lag in days
    */
   public int getSettlementLag()
   {
      return settlementLag;
   }

   /**
    * @return the computation provider ID (empty string if KPI engine is disabled)
    */
   public String getProviderId()
   {
      return providerId;
   }
}
