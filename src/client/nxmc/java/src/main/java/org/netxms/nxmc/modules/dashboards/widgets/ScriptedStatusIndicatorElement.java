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
package org.netxms.nxmc.modules.dashboards.widgets;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Map.Entry;
import org.eclipse.core.runtime.IProgressMonitor;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.dashboards.DashboardElement;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.dashboards.config.ScriptedStatusIndicatorConfig;
import org.netxms.nxmc.modules.dashboards.views.AbstractDashboardView;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.xnap.commons.i18n.I18n;
import com.google.gson.Gson;

/**
 * Status indicator with list of items obtained from server-side script. Script can return either hash map, where key is item
 * label and value is item status, or array, where each element is either item status or hash map with keys "name", "status", and
 * "drillDownObjectId".
 */
public class ScriptedStatusIndicatorElement extends AbstractStatusIndicatorElement<ScriptedStatusIndicatorConfig>
{
   private static final Logger logger = LoggerFactory.getLogger(ScriptedStatusIndicatorElement.class);

   private final I18n i18n = LocalizationHelper.getI18n(ScriptedStatusIndicatorElement.class);

   private List<StatusItem> items = new ArrayList<>();
   private boolean updateInProgress = false;

   /**
    * Create element.
    *
    * @param parent parent dashboard control
    * @param element dashboard element
    * @param view owning view
    */
   public ScriptedStatusIndicatorElement(DashboardControl parent, DashboardElement element, AbstractDashboardView view)
   {
      super(parent, element, view, parseConfig(element));
      startRefreshTimer(30);
   }

   /**
    * Parse element configuration.
    *
    * @param element dashboard element
    * @return parsed configuration (default configuration on error)
    */
   private static ScriptedStatusIndicatorConfig parseConfig(DashboardElement element)
   {
      try
      {
         ScriptedStatusIndicatorConfig config = new Gson().fromJson(element.getData(), ScriptedStatusIndicatorConfig.class);
         return (config != null) ? config : new ScriptedStatusIndicatorConfig();
      }
      catch(Exception e)
      {
         logger.error("Cannot parse dashboard element configuration", e);
         logger.debug("Original JSON:\n" + element.getData());
         return new ScriptedStatusIndicatorConfig();
      }
   }

   /**
    * @see org.netxms.nxmc.modules.dashboards.widgets.AbstractStatusIndicatorElement#refreshData()
    */
   @Override
   protected void refreshData()
   {
      if (updateInProgress)
         return;

      updateInProgress = true;

      Job job = new Job(i18n.tr("Update scripted status indicator"), view, this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            long contextObjectId = config.getObjectId();
            if (contextObjectId == 0)
               contextObjectId = getDashboardObjectId();
            else if (contextObjectId == AbstractObject.CONTEXT)
               contextObjectId = getContextObjectId();
            final Map<String, String> values = session.executeDashboardScript(getDashboardObjectId(), element.getIndex(), contextObjectId);
            final List<ItemData> data = new ArrayList<>(values.size());
            for(Entry<String, String> e : values.entrySet())
               data.add(parseItem(e.getKey(), e.getValue()));
            runInUIThread(() -> {
               updateInProgress = false;
               if (!isDisposed())
               {
                  updateItems(data);
                  clearMessages();
               }
            });
         }

         @Override
         protected void jobFailureHandler(Exception e)
         {
            super.jobFailureHandler(e);
            updateInProgress = false;
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read data for scripted status indicator");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Parse single item returned by script.
    *
    * @param key map key (used as label if value does not provide one)
    * @param value map value (status code or JSON object)
    * @return parsed item data
    */
   private static ItemData parseItem(String key, String value)
   {
      ItemData item = null;
      String v = value.trim();
      if (v.startsWith("{")) // Assume JSON format if value starts with {
      {
         try
         {
            item = new Gson().fromJson(v, ItemData.class);
         }
         catch(Exception e)
         {
            logger.debug("Cannot parse scripted status indicator item \"" + v + "\"", e);
         }
         if (item == null)
            item = new ItemData();
         if ((item.name == null) || item.name.isBlank())
            item.name = key;
      }
      else
      {
         item = new ItemData();
         item.name = key;
         try
         {
            item.status = Integer.parseInt(v);
         }
         catch(NumberFormatException e)
         {
            item.status = ObjectStatus.UNKNOWN.getValue();
         }
      }
      return item;
   }

   /**
    * Update items from data returned by script. Existing items are reused in order, extra items are created or disposed.
    *
    * @param data item data
    */
   private void updateItems(List<ItemData> data)
   {
      boolean countChanged = (data.size() != items.size());

      while(items.size() > data.size())
         items.remove(items.size() - 1).dispose();

      for(int i = 0; i < data.size(); i++)
      {
         ItemData d = data.get(i);
         StatusItem item;
         if (i < items.size())
         {
            item = items.get(i);
            item.setLabel(d.name);
            item.setDrillDownObjectId(d.drillDownObjectId);
         }
         else
         {
            item = createItem(d.name, d.drillDownObjectId);
            items.add(item);
         }
         item.setStatus(ObjectStatus.getByValue(d.status));
      }

      getContentArea().layout(true, true);
      if (countChanged)
         requestDashboardLayout();
   }

   /**
    * Item data returned by script
    */
   private static class ItemData
   {
      String name = null;
      int status = ObjectStatus.UNKNOWN.getValue();
      long drillDownObjectId = 0;
   }
}
