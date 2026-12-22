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

import org.eclipse.jface.resource.ImageDescriptor;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Facility;
import org.netxms.nxmc.base.widgets.MessageArea;
import org.netxms.nxmc.modules.kpi.KpiDisplay;
import org.netxms.nxmc.modules.kpi.widgets.KpiWindowSelector;
import org.netxms.nxmc.modules.objects.views.ObjectView;

/**
 * Common base for read-only KPI views of facility
 */
public abstract class AbstractKpiView extends ObjectView
{
   protected KpiWindowSelector windowSelector;

   private boolean refreshPending = true;
   private int engineWarningId = -1;
   private int lastRequestId = 0;

   /**
    * Create view.
    *
    * @param name view name
    * @param image view image
    * @param id view ID
    */
   public AbstractKpiView(String name, ImageDescriptor image, String id)
   {
      super(name, image, id, false);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return context instanceof Facility;
   }

   /**
    * Create window selector. Selector change triggers view refresh.
    *
    * @param parent parent composite with grid layout
    */
   protected void createWindowSelector(Composite parent)
   {
      windowSelector = new KpiWindowSelector(parent, SWT.NONE);
      windowSelector.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      windowSelector.setChangeListener(() -> refresh());
   }

   /**
    * Clear displayed data (called when view switches to another object).
    */
   protected abstract void clearContent();

   /**
    * Register new data request. Replies to all previous requests become outdated. Should be called on UI thread.
    *
    * @return request ID
    */
   protected int startRequest()
   {
      return ++lastRequestId;
   }

   /**
    * Check if reply to given request is outdated because the view was switched to another object or data was requested
    * again (for example, for another window) after that request. Should be called on UI thread.
    *
    * @param requestId request ID
    * @return true if reply should be ignored
    */
   protected boolean isOutdatedRequest(int requestId)
   {
      return requestId != lastRequestId;
   }

   /**
    * Show or hide warning about state of KPI engine.
    *
    * @param status engine status
    */
   protected void updateEngineWarning(KpiEngineStatus status)
   {
      if (engineWarningId != -1)
      {
         deleteMessage(engineWarningId);
         engineWarningId = -1;
      }
      String warning = (status != null) ? KpiDisplay.getEngineWarning(status) : null;
      if (warning != null)
         engineWarningId = addMessage(MessageArea.WARNING, warning, true);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#activate()
    */
   @Override
   public void activate()
   {
      super.activate();
      if (refreshPending)
      {
         refreshPending = false;
         refresh();
      }
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#onObjectChange(org.netxms.client.objects.AbstractObject)
    */
   @Override
   protected void onObjectChange(AbstractObject object)
   {
      startRequest();   // Replies to requests for previous object should be ignored even if refresh is postponed
      if ((windowSelector != null) && !windowSelector.isDisposed())
      {
         clearContent();
         updateEngineWarning(null);
      }
      if (isActive())
         refresh();
      else
         refreshPending = true;
   }
}
