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
package org.netxms.nxmc.modules.kpi.actions;

import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.viewers.ISelectionProvider;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.window.Window;
import org.netxms.client.NXCSession;
import org.netxms.client.kpi.KpiComputationResult;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.views.ViewPlacement;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.KpiUpdateJob;
import org.netxms.nxmc.modules.kpi.dialogs.KpiComputationDialog;
import org.netxms.nxmc.modules.objects.actions.ObjectAction;
import org.netxms.nxmc.tools.MessageDialogHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Action for computing KPI days of facility that have no daily records
 */
public class ComputeMissingKpiDaysAction extends ObjectAction<Facility>
{
   private final I18n i18n = LocalizationHelper.getI18n(ComputeMissingKpiDaysAction.class);

   /**
    * Create action.
    *
    * @param viewPlacement view placement information
    * @param selectionProvider associated selection provider
    */
   public ComputeMissingKpiDaysAction(ViewPlacement viewPlacement, ISelectionProvider selectionProvider)
   {
      super(Facility.class, LocalizationHelper.getI18n(ComputeMissingKpiDaysAction.class).tr("&Compute missing KPI days..."), viewPlacement, selectionProvider);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.actions.ObjectAction#isValidForSelection(org.eclipse.jface.viewers.IStructuredSelection)
    */
   @Override
   public boolean isValidForSelection(IStructuredSelection selection)
   {
      return (selection.size() == 1) && (selection.getFirstElement() instanceof Facility);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.actions.ObjectAction#run(java.util.List)
    */
   @Override
   protected void run(List<Facility> objects)
   {
      if (objects.size() != 1)
         return;

      final Facility facility = objects.get(0);
      KpiComputationDialog dlg = new KpiComputationDialog(getShell(), i18n.tr("Compute Missing KPI Days - {0}", facility.getObjectName()), false);
      if (dlg.open() != Window.OK)
         return;

      final NXCSession session = Registry.getSession();
      new KpiUpdateJob(i18n.tr("Computing missing KPI days of facility {0}", facility.getObjectName()), getShell()) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiComputationResult result = session.computeKpiDays(facility.getObjectId(), dlg.getFrom(), dlg.getTo());
            runInUIThread(() -> MessageDialogHelper.openInformation(getShell(), i18n.tr("Compute Missing KPI Days"), KpiDisplay.formatComputationResult(result)));
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot compute missing KPI days of facility {0}", facility.getObjectName());
         }
      }.start();
   }
}
