/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Victor Kirhenshtein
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

import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.NXCObjectModificationData;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.WirelessDomain;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.widgets.ZoneSelector;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * "Zone" property page for wireless domain objects
 */
public class WirelessDomainZone extends ObjectPropertyPage
{
   private I18n i18n = LocalizationHelper.getI18n(WirelessDomainZone.class);

   private WirelessDomain domain;
   private ZoneSelector zoneSelector;

   /**
    * Create new page.
    *
    * @param object object to edit
    */
   public WirelessDomainZone(AbstractObject object)
   {
      super(LocalizationHelper.getI18n(WirelessDomainZone.class).tr("Zone"), object);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getId()
    */
   @Override
   public String getId()
   {
      return "wirelessDomainZone";
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#isVisible()
    */
   @Override
   public boolean isVisible()
   {
      return (object instanceof WirelessDomain) && Registry.getSession().isZoningEnabled();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 10;
   }

   /**
    * @see org.eclipse.jface.preference.PreferencePage#createContents(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected Control createContents(Composite parent)
   {
      Composite dialogArea = new Composite(parent, SWT.NONE);
      domain = (WirelessDomain)object;

      GridLayout layout = new GridLayout();
      layout.verticalSpacing = WidgetHelper.DIALOG_SPACING;
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      dialogArea.setLayout(layout);

      zoneSelector = new ZoneSelector(dialogArea, SWT.NONE, true);
      zoneSelector.setLabel(i18n.tr("Zone of access points"));
      zoneSelector.setEmptySelectionText(i18n.tr("Inherit from wireless controller"));
      zoneSelector.setZoneUIN(domain.getZoneUIN());
      zoneSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      Label hint = new Label(dialogArea, SWT.WRAP);
      hint.setText(i18n.tr("IP addresses of access points in this domain belong to selected zone. Nodes with same addresses in that zone are considered duplicates of access points. Select zone explicitly if access points are reported by wireless controller bridge or are located in a zone different from zone of the controller."));
      GridData gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.widthHint = 400;
      hint.setLayoutData(gd);

      return dialogArea;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.propertypages.ObjectPropertyPage#applyChanges(boolean)
    */
   @Override
   protected boolean applyChanges(final boolean isApply)
   {
      if (zoneSelector.getZoneUIN() == domain.getZoneUIN())
         return true;

      final NXCObjectModificationData md = new NXCObjectModificationData(domain.getObjectId());
      md.setZoneUIN(zoneSelector.getZoneUIN());

      if (isApply)
         setValid(false);

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Updating wireless domain zone"), null, messageArea) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.modifyObject(md);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot update wireless domain zone");
         }

         @Override
         protected void jobFinalize()
         {
            if (isApply)
               runInUIThread(() -> WirelessDomainZone.this.setValid(true));
         }
      }.start();
      return true;
   }
}
