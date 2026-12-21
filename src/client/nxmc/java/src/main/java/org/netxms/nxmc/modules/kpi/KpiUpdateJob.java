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
package org.netxms.nxmc.modules.kpi;

import org.eclipse.swt.widgets.Shell;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.tools.MessageDialogHelper;

/**
 * Job changing KPI configuration or state of facility. Failure is reported in error dialog together with the reason
 * returned by server, because KPI requests are rejected with specific reasons that generic error codes do not carry.
 */
public abstract class KpiUpdateJob extends Job
{
   private final Shell shell;

   /**
    * Create job.
    *
    * @param name job name
    * @param shell parent shell for error dialog
    */
   public KpiUpdateJob(String name, Shell shell)
   {
      super(name, null, null);
      this.shell = shell;
   }

   /**
    * @see org.netxms.nxmc.base.jobs.Job#jobFailureHandler(java.lang.Exception)
    */
   @Override
   protected void jobFailureHandler(Exception e)
   {
      final String message = getErrorMessage() + ": " + KpiDisplay.getErrorText(e);
      runInUIThread(() -> {
         if (!shell.isDisposed())
            MessageDialogHelper.openError(shell, LocalizationHelper.getI18n(KpiUpdateJob.class).tr("Error"), message);
      });
   }
}
