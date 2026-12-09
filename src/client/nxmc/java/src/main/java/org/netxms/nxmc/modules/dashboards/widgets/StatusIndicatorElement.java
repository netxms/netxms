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
import java.util.regex.Pattern;
import org.eclipse.core.runtime.IProgressMonitor;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.dashboards.DashboardElement;
import org.netxms.client.datacollection.DciTemplateConfig;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.Threshold;
import org.netxms.client.maps.configs.MapDataSource;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.dashboards.config.StatusIndicatorConfig;
import org.netxms.nxmc.modules.dashboards.config.StatusIndicatorConfig.StatusIndicatorElementConfig;
import org.netxms.nxmc.modules.dashboards.views.AbstractDashboardView;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.xnap.commons.i18n.I18n;
import com.google.gson.Gson;

/**
 * Status indicator
 */
public class StatusIndicatorElement extends AbstractStatusIndicatorElement<StatusIndicatorConfig>
{
   private static final Logger logger = LoggerFactory.getLogger(StatusIndicatorElement.class);

   private final I18n i18n = LocalizationHelper.getI18n(StatusIndicatorElement.class);

   private boolean requireScriptRun = false;
   private boolean requireDataCollection = false;
   private boolean requireObjectSync = false;
   private List<StatusItem> items = new ArrayList<>();
   private List<StatusIndicatorElementConfig> resolvedElements = new ArrayList<>();

   /**
    * @param parent
    * @param element
    */
   protected StatusIndicatorElement(final DashboardControl parent, DashboardElement element, AbstractDashboardView view)
   {
      super(parent, element, view, parseConfig(element));

      // Check what types of data sources we have
      for(StatusIndicatorElementConfig e : config.getElements())
      {
         if (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_OBJECT)
            requireObjectSync = true;
         else if (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_SCRIPT)
            requireScriptRun = true;
         else if ((e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_DCI) || (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_DCI_TEMPLATE))
            requireDataCollection = true;
      }

      Job job = new Job(i18n.tr("Synchronizing objects"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            // Build resolved elements list, expanding DCI templates with multi-match
            final List<StatusIndicatorElementConfig> resolved = new ArrayList<>();
            List<Long> relatedObjects = new ArrayList<Long>();
            DciValue[] nodeDciList = null;
            AbstractObject contextObject = getContext();

            for(StatusIndicatorElementConfig e : config.getElements())
            {
               if (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_OBJECT)
               {
                  resolved.add(e);
                  relatedObjects.add(getEffectiveObjectId(e.getObjectId()));
               }
               else if (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_DCI_TEMPLATE)
               {
                  if (contextObject == null)
                  {
                     resolved.add(e); // Add unresolved template
                     continue;
                  }

                  if (nodeDciList == null)
                     nodeDciList = session.getLastValues(contextObject.getObjectId());

                  DciTemplateConfig tc = e.getTemplateConfig();
                  Pattern namePattern = compilePattern(tc.getDciName(), tc.isRegexMatch());
                  Pattern descriptionPattern = compilePattern(tc.getDciDescription(), tc.isRegexMatch());
                  Pattern tagPattern = compilePattern(tc.getDciTag(), tc.isRegexMatch());

                  boolean foundMatch = false;
                  for(DciValue dciInfo : nodeDciList)
                  {
                     boolean match = matchesPattern(namePattern, dciInfo.getName()) ||
                                     matchesPattern(descriptionPattern, dciInfo.getDescription()) ||
                                     matchesPattern(tagPattern, dciInfo.getUserTag());
                     if (match)
                     {
                        StatusIndicatorElementConfig resolvedElement;
                        if (!foundMatch)
                        {
                           // First match - use original element
                           resolvedElement = e;
                           foundMatch = true;
                        }
                        else
                        {
                           // Additional matches - create copy
                           resolvedElement = new StatusIndicatorElementConfig(e);
                        }
                        resolvedElement.setObjectId(contextObject.getObjectId());
                        resolvedElement.setDciId(dciInfo.getId());
                        resolvedElement.setLabel(dciInfo.getDescription());
                        resolved.add(resolvedElement);

                        if (!tc.isMultiMatch())
                           break;
                     }
                  }

                  if (!foundMatch)
                  {
                     resolved.add(e); // Add unresolved template
                  }
               }
               else
               {
                  resolved.add(e);
               }
            }

            if (!relatedObjects.isEmpty())
            {
               session.syncMissingObjects(relatedObjects, getDashboardObjectId(), NXCSession.OBJECT_SYNC_WAIT | NXCSession.OBJECT_SYNC_ALLOW_PARTIAL);
            }

            runInUIThread(() -> {
               if (!isDisposed())
               {
                  createItems(resolved);
                  refreshData();
               }
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot synchronize objects");
         }
      };
      job.setUser(false);
      job.start();

      startRefreshTimer(15);
   }

   /**
    * Parse element configuration.
    *
    * @param element dashboard element
    * @return parsed configuration (default configuration on error)
    */
   private static StatusIndicatorConfig parseConfig(DashboardElement element)
   {
      try
      {
         StatusIndicatorConfig config = new Gson().fromJson(element.getData(), StatusIndicatorConfig.class);
         return (config != null) ? config : new StatusIndicatorConfig();
      }
      catch(final Exception e)
      {
         logger.error("Cannot parse dashboard element configuration", e);
         logger.debug("Original JSON:\n" + element.getData());
         return new StatusIndicatorConfig();
      }
   }

   /**
    * Create items for resolved elements.
    *
    * @param resolved list of resolved element configurations
    */
   private void createItems(List<StatusIndicatorElementConfig> resolved)
   {
      for(StatusItem item : items)
         item.dispose();
      items.clear();
      resolvedElements.clear();
      resolvedElements.addAll(resolved);

      for(StatusIndicatorElementConfig e : resolvedElements)
      {
         String label = e.getLabel();
         if (label.isEmpty() && (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_OBJECT))
            label = session.getObjectName(getEffectiveObjectId(e.getObjectId()));
         items.add(createItem(label, e.getDrillDownObjectId()));
      }

      getContentArea().layout(true, true);
   }

   /**
    * @see org.netxms.nxmc.modules.dashboards.widgets.AbstractStatusIndicatorElement#refreshData()
    */
   @Override
   protected void refreshData()
   {
      if (items.isEmpty())
         return; // Items not yet created

      if (requireDataCollection || requireScriptRun || requireObjectSync)
      {
         Job job = new Job(i18n.tr("Update status indicator"), view) {
            @Override
            protected void run(IProgressMonitor monitor) throws Exception
            {
               if (requireObjectSync)
               {
                  // Objects readable only via the dashboard (delegated read) are kept as partial objects
                  // and do not receive change notifications, so they have to be re-read on each refresh.
                  // Fully readable objects are skipped by syncMissingObjects.
                  List<Long> relatedObjects = new ArrayList<>();
                  for(StatusIndicatorElementConfig e : resolvedElements)
                  {
                     if (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_OBJECT)
                        relatedObjects.add(getEffectiveObjectId(e.getObjectId()));
                  }
                  if (!relatedObjects.isEmpty())
                     session.syncMissingObjects(relatedObjects, getDashboardObjectId(), NXCSession.OBJECT_SYNC_WAIT | NXCSession.OBJECT_SYNC_ALLOW_PARTIAL);
               }

               final Map<String, String> scriptData;
               if (requireScriptRun && (config.getScript() != null) && !config.getScript().isBlank())
               {
                  long contextObjectId = config.getScriptContextObjectId();
                  if (contextObjectId == 0)
                     contextObjectId = getDashboardObjectId();
                  else if (contextObjectId == AbstractObject.CONTEXT)
                     contextObjectId = getContextObjectId();
                  scriptData = session.executeDashboardScript(getDashboardObjectId(), element.getIndex(), contextObjectId);
               }
               else
               {
                  scriptData = null;
               }

               final DciValue[] dciValues;
               if (requireDataCollection)
               {
                  List<MapDataSource> dciList = new ArrayList<>();
                  for(StatusIndicatorElementConfig e : resolvedElements)
                  {
                     if (((e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_DCI) || (e.getType() == StatusIndicatorConfig.ELEMENT_TYPE_DCI_TEMPLATE)) && (e.getDciId() != 0))
                     {
                        dciList.add(new MapDataSource(e.getObjectId(), e.getDciId()));
                     }
                  }
                  dciValues = !dciList.isEmpty() ? session.getLastValues(dciList, getDashboardObjectId()) : null;
               }
               else
               {
                  dciValues = null;
               }

               runInUIThread(() -> {
                  if (!isDisposed())
                     updateItems(scriptData, dciValues);
               });
            }

            @Override
            protected String getErrorMessage()
            {
               return i18n.tr("Cannot update status indicator");
            }
         };
         job.setUser(false);
         job.start();
      }
      else
      {
         updateItems(null, null);
      }
   }

   /**
    * Update items
    *
    * @param scriptData data from script
    * @param dciValues collected DCI values
    */
   private void updateItems(Map<String, String> scriptData, DciValue[] dciValues)
   {
      for(int i = 0; i < items.size(); i++)
      {
         StatusItem item = items.get(i);
         StatusIndicatorElementConfig e = resolvedElements.get(i);
         switch(e.getType())
         {
            case StatusIndicatorConfig.ELEMENT_TYPE_OBJECT:
               final AbstractObject object = session.findObjectById(getEffectiveObjectId(e.getObjectId()), true);
               item.setStatus((object != null) ? object.getStatus() : ObjectStatus.UNKNOWN);
               break;
            case StatusIndicatorConfig.ELEMENT_TYPE_SCRIPT:
               String value = (scriptData != null) ? scriptData.get(e.getTag()) : null;
               if (value != null)
               {
                  try
                  {
                     item.setStatus(ObjectStatus.getByValue(Integer.parseInt(value.trim())));
                  }
                  catch(NumberFormatException ex)
                  {
                     item.setStatus(ObjectStatus.UNKNOWN);
                  }
                  item.setItemVisible(true);
               }
               else
               {
                  item.setItemVisible(false);
               }
               break;
            case StatusIndicatorConfig.ELEMENT_TYPE_DCI:
            case StatusIndicatorConfig.ELEMENT_TYPE_DCI_TEMPLATE:
               boolean found = false;
               if (dciValues != null)
               {
                  for(DciValue v : dciValues)
                  {
                     if (v.getId() == e.getDciId())
                     {
                        if (item.getLabel().isEmpty())
                           item.setLabel(v.getDescription().isEmpty() ? v.getName() : v.getDescription());
                        Threshold t = v.getActiveThreshold();
                        item.setStatus((t != null) ? ObjectStatus.getByValue(t.getCurrentSeverity().getValue()) : ObjectStatus.NORMAL);
                        found = true;
                        break;
                     }
                  }
               }
               if (!found)
               {
                  item.setStatus(ObjectStatus.UNKNOWN);
               }
               break;
         }
      }
      getContentArea().layout(true, true);
   }

   /**
    * Compile pattern for DCI matching.
    *
    * @param pattern pattern string
    * @param isRegex true if pattern should be treated as regular expression
    * @return compiled pattern or null if pattern is empty
    */
   private static Pattern compilePattern(String pattern, boolean isRegex)
   {
      if ((pattern == null) || pattern.isEmpty())
         return null;
      return isRegex ? Pattern.compile(pattern) : Pattern.compile(Pattern.quote(pattern));
   }

   /**
    * Check if value matches pattern.
    *
    * @param pattern compiled pattern (can be null)
    * @param value value to match
    * @return true if pattern is not null and value matches
    */
   private static boolean matchesPattern(Pattern pattern, String value)
   {
      return (pattern != null) && (value != null) && pattern.matcher(value).find();
   }
}
