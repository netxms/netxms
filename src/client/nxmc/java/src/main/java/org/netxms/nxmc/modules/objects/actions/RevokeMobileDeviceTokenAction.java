/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2027 Raden Solutions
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
package org.netxms.nxmc.modules.objects.actions;

import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.viewers.ISelectionProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.MobileDevice;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.ViewPlacement;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Revoke agent token of mobile device
 */
public class RevokeMobileDeviceTokenAction extends ObjectAction<MobileDevice>
{
   private final I18n i18n = LocalizationHelper.getI18n(RevokeMobileDeviceTokenAction.class);

   /**
    * Create action
    *
    * @param viewPlacement view placement information
    * @param selectionProvider associated selection provider
    */
   public RevokeMobileDeviceTokenAction(ViewPlacement viewPlacement, ISelectionProvider selectionProvider)
   {
      super(MobileDevice.class, LocalizationHelper.getI18n(RevokeMobileDeviceTokenAction.class).tr("Revoke agent token"), viewPlacement, selectionProvider);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.actions.ObjectAction#run(java.util.List)
    */
   @Override
   protected void run(List<MobileDevice> objects)
   {
      final MobileDevice device = objects.get(0);
      if (!MessageDialogHelper.openQuestion(getShell(), i18n.tr("Revoke Agent Token"),
            String.format(i18n.tr("Agent on mobile device \"%s\" will not be able to report until a new token is issued and configured on the device. Continue?"), device.getObjectName())))
         return;

      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Revoking agent token"), null, getMessageArea()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            session.revokeMobileDeviceToken(device.getObjectId());
         }

         @Override
         protected String getErrorMessage()
         {
            return String.format(i18n.tr("Cannot revoke agent token of mobile device \"%s\""), device.getObjectName());
         }
      }.start();
   }

   /**
    * Action is valid only for single mobile device that has agent token.
    *
    * @see org.netxms.nxmc.modules.objects.actions.ObjectAction#isValidForSelection(org.eclipse.jface.viewers.IStructuredSelection)
    */
   @Override
   public boolean isValidForSelection(IStructuredSelection selection)
   {
      return (selection.size() == 1) && (selection.getFirstElement() instanceof MobileDevice) &&
            (((MobileDevice)selection.getFirstElement()).getTokenIssueTime() != null);
   }
}
