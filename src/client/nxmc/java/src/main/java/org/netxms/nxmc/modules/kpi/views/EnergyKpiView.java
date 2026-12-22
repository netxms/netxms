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
package org.netxms.nxmc.modules.kpi.views;

import java.time.LocalDate;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.widgets.KpiWindowSummary;
import org.netxms.nxmc.resources.ResourceManager;
import org.xnap.commons.i18n.I18n;

/**
 * Energy KPIs of facility for selected reporting window
 */
public class EnergyKpiView extends AbstractKpiView
{
   private final I18n i18n = LocalizationHelper.getI18n(EnergyKpiView.class);

   private Label statusLine;
   private KpiWindowSummary summary;

   /**
    * Create view
    */
   public EnergyKpiView()
   {
      super(LocalizationHelper.getI18n(EnergyKpiView.class).tr("Energy KPIs"), ResourceManager.getImageDescriptor("icons/object-views/chart-bar.png"), "objects.kpi.energy");
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 45;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      Composite content = new Composite(parent, SWT.NONE);
      content.setLayout(new GridLayout());

      createWindowSelector(content);

      statusLine = new Label(content, SWT.NONE);
      statusLine.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));

      summary = new KpiWindowSummary(content, SWT.NONE);
      summary.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));
   }

   /**
    * @see org.netxms.nxmc.modules.kpi.views.AbstractKpiView#clearContent()
    */
   @Override
   protected void clearContent()
   {
      statusLine.setText("");
      summary.setWindow(null);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      final long objectId = getObjectId();
      if (objectId == 0)
         return;

      final LocalDate from = windowSelector.getFrom();
      final LocalDate to = windowSelector.getTo();
      final int requestId = startRequest();
      new Job(i18n.tr("Reading energy KPIs"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final KpiEngineStatus status = session.getKpiStatus(objectId);
            runInUIThread(() -> {
               if (statusLine.isDisposed() || isOutdatedRequest(requestId))
                  return;
               statusLine.setText(KpiDisplay.formatEngineStatus(status));
               updateEngineWarning(status);
            });
            final KpiWindow window = session.deriveKpiWindow(objectId, from, to, null);
            runInUIThread(() -> {
               if (!summary.isDisposed() && !isOutdatedRequest(requestId))
                  summary.setWindow(window);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read energy KPIs of facility {0}", session.getObjectName(objectId));
         }
      }.start();
   }
}
