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
package org.netxms.nxmc.modules.assess;

import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.dialogs.InputDialog;
import org.eclipse.jface.window.Window;
import org.netxms.client.NXCSession;
import org.netxms.client.assess.AssessmentFinding;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Operations on assessment findings shared by views that show them. Views are refreshed by notification the server
 * sends when findings of an object change.
 */
public final class FindingActions
{
   /**
    * Suppress findings as false positives. User is asked for the reason.
    *
    * @param view view that shows the findings
    * @param findings findings to suppress
    */
   public static void suppress(View view, final List<AssessmentFinding> findings)
   {
      if (findings.isEmpty())
         return;

      final I18n i18n = LocalizationHelper.getI18n(FindingActions.class);
      InputDialog dlg = new InputDialog(view.getWindow().getShell(), i18n.tr("Suppress Findings"),
            i18n.tr("Selected findings will be treated as false positives until suppression is removed. Reason:"), "",
            (text) -> text.trim().isEmpty() ? i18n.tr("Reason cannot be empty") : null);
      if (dlg.open() != Window.OK)
         return;

      final String comments = dlg.getValue().trim();
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Suppressing assessment findings"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(AssessmentFinding f : findings)
               session.suppressAssessmentFinding(f, comments);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot suppress assessment finding");
         }
      }.start();
   }

   /**
    * Remove suppression of findings.
    *
    * @param view view that shows the findings
    * @param findings findings to remove suppression of
    */
   public static void unsuppress(View view, final List<AssessmentFinding> findings)
   {
      if (findings.isEmpty())
         return;

      final I18n i18n = LocalizationHelper.getI18n(FindingActions.class);
      final NXCSession session = Registry.getSession();
      new Job(i18n.tr("Removing suppression of assessment findings"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            for(AssessmentFinding f : findings)
               session.unsuppressAssessmentFinding(f);
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot remove suppression of assessment finding");
         }
      }.start();
   }

   /**
    * Private constructor to prevent instantiation
    */
   private FindingActions()
   {
   }
}
