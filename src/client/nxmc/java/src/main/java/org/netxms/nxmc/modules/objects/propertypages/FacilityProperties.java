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
package org.netxms.nxmc.modules.objects.propertypages;

import java.util.ArrayList;
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.netxms.client.NXCObjectModificationData;
import org.netxms.client.NXCSession;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.LabeledCombo;
import org.netxms.nxmc.base.widgets.LabeledSpinner;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * "Facility" property page for facility object
 */
public class FacilityProperties extends ObjectPropertyPage
{
   private I18n i18n = LocalizationHelper.getI18n(FacilityProperties.class);

   private Facility facility;
   private LabeledSpinner settlementLag;
   private LabeledCombo provider;
   private List<String> providerIds = new ArrayList<>(); // provider ID of each selector entry; empty string disables the engine

   /**
    * Create new page.
    *
    * @param object object to edit
    */
   public FacilityProperties(AbstractObject object)
   {
      super(LocalizationHelper.getI18n(FacilityProperties.class).tr("Facility"), object);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getId()
    */
   @Override
   public String getId()
   {
      return "facilityProperties";
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 1;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#isVisible()
    */
   @Override
   public boolean isVisible()
   {
      return (object instanceof Facility);
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#createContents(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createContents(Composite parent)
   {
      Composite dialogArea = new Composite(parent, SWT.NONE);

      facility = (Facility)object;

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.OUTER_SPACING;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      dialogArea.setLayout(layout);

      settlementLag = new LabeledSpinner(dialogArea, SWT.NONE);
      settlementLag.setLabel(i18n.tr("Settlement lag (days)"));
      settlementLag.setRange(0, 365);
      settlementLag.setSelection(facility.getSettlementLag());
      GridData gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      settlementLag.setLayoutData(gd);

      provider = new LabeledCombo(dialogArea, SWT.NONE);
      provider.setLabel(i18n.tr("Computation provider"));
      gd = new GridData();
      gd.grabExcessHorizontalSpace = true;
      gd.horizontalAlignment = SWT.FILL;
      provider.setLayoutData(gd);
      fillProviderSelector(null, facility.getProviderId());

      final NXCSession session = Registry.getSession();
      Job job = new Job(i18n.tr("Loading KPI catalog"), null) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiCatalog catalog = session.getKpiCatalog();
            runInUIThread(() -> {
               if (!provider.isDisposed())
                  fillProviderSelector(catalog, getSelectedProviderId());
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

      return dialogArea;
   }

   /**
    * Fill provider selector: "None" (engine disabled), registered providers, then given provider if it is not registered.
    * Given provider is selected.
    *
    * @param catalog KPI catalog or null if not available
    * @param selectedId ID of provider to select (empty string selects "None")
    */
   private void fillProviderSelector(KpiCatalog catalog, String selectedId)
   {
      providerIds.clear();
      provider.removeAll();
      providerIds.add("");
      provider.add(i18n.tr("None (KPI engine disabled)"));
      if (catalog != null)
      {
         for(KpiCatalog.Provider p : catalog.getProviders())
         {
            providerIds.add(p.getId());
            provider.add(p.getDisplayName() + " (" + p.getId() + " " + p.getVersion() + ")");
         }
      }
      int index = providerIds.indexOf((selectedId != null) ? selectedId : "");
      if (index < 0)
      {
         providerIds.add(selectedId);
         provider.add(i18n.tr("{0} (not registered)", selectedId));
         index = providerIds.size() - 1;
      }
      provider.select(index);
   }

   /**
    * Get ID of selected provider.
    *
    * @return ID of selected provider or empty string if engine is disabled
    */
   private String getSelectedProviderId()
   {
      int index = provider.getSelectionIndex();
      return (index >= 0) ? providerIds.get(index) : "";
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#applyChanges(boolean)
    */
   @Override
   protected boolean applyChanges(final boolean isApply)
   {
      if (isApply)
         setValid(false);

      final NXCObjectModificationData md = new NXCObjectModificationData(facility.getObjectId());
      md.setSettlementLag(settlementLag.getSelection());
      md.setProviderId(getSelectedProviderId());

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Updating properties of facility {0}", facility.getObjectName()), null, messageArea) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.modifyObject(md);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update facility properties");
         }

         @Override
         protected void jobFinalize()
         {
            if (isApply)
               runInUIThread(() -> FacilityProperties.this.setValid(true));
         }
      }.start();
      return true;
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#performDefaults()
    */
   @Override
   protected void performDefaults()
   {
      super.performDefaults();
      settlementLag.setSelection(5);
      provider.select(0);
   }
}
