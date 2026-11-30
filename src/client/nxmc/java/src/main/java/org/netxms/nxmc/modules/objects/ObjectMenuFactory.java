/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2025 Victor Kirhenshtein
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
package org.netxms.nxmc.modules.objects;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.ContributionItem;
import org.eclipse.jface.action.IContributionItem;
import org.eclipse.jface.resource.ImageDescriptor;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.DisposeListener;
import org.eclipse.swt.events.SelectionAdapter;
import org.eclipse.swt.events.SelectionEvent;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swt.widgets.Event;
import org.eclipse.swt.widgets.Listener;
import org.eclipse.swt.widgets.Menu;
import org.eclipse.swt.widgets.MenuItem;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.ObjectPollType;
import org.netxms.client.datacollection.DciSummaryTableDescriptor;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.GraphDefinition;
import org.netxms.client.events.Alarm;
import org.netxms.client.objects.AbstractNode;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.AccessPoint;
import org.netxms.client.objects.BusinessService;
import org.netxms.client.objects.BusinessServicePrototype;
import org.netxms.client.objects.Circuit;
import org.netxms.client.objects.CloudDomain;
import org.netxms.client.objects.Cluster;
import org.netxms.client.objects.Condition;
import org.netxms.client.objects.Container;
import org.netxms.client.objects.Dashboard;
import org.netxms.client.objects.DashboardTemplate;
import org.netxms.client.objects.DataCollectionContainer;
import org.netxms.client.objects.DataCollectionTarget;
import org.netxms.client.objects.EntireNetwork;
import org.netxms.client.objects.Interface;
import org.netxms.client.objects.NetworkMap;
import org.netxms.client.objects.ObservationPoint;
import org.netxms.client.objects.Rack;
import org.netxms.client.objects.Resource;
import org.netxms.client.objects.Sensor;
import org.netxms.client.objects.ServiceRoot;
import org.netxms.client.objects.Subnet;
import org.netxms.client.objects.Template;
import org.netxms.client.objects.TrafficObserver;
import org.netxms.client.objects.WirelessDomain;
import org.netxms.client.objects.Zone;
import org.netxms.client.objects.interfaces.PollingTarget;
import org.netxms.client.objects.queries.ObjectQueryResult;
import org.netxms.client.objecttools.ObjectTool;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.ViewPlacement;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.dashboards.views.AdHocDashboardView;
import org.netxms.nxmc.modules.datacollection.SummaryTablesCache;
import org.netxms.nxmc.modules.datacollection.api.GraphTemplateCache;
import org.netxms.nxmc.modules.networkmaps.views.AdHocPredefinedMapView;
import org.netxms.nxmc.modules.objects.views.ObjectPollerView;
import org.netxms.nxmc.modules.objecttools.ObjectToolExecutor;
import org.netxms.nxmc.modules.objecttools.ObjectToolsCache;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.ImageCache;
import org.xnap.commons.i18n.I18n;

/**
 * Dynamic object tools menu creator
 */
public final class ObjectMenuFactory
{
   private static final String[] POLL_NAME = {
         "",
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Status"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Configuration (with reset)"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Interface"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Topology"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Configuration"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Instance discovery"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Routing table"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Network discovery"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Automatic binding"),
         LocalizationHelper.getI18n(ObjectMenuFactory.class).tr("Map update")
      };

   /**
    * Create poll menu for selected object
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param parentControl parent control
    * @param viewPlacement view placement information (can be used for displaying messages and creating new views)
    * @return newly constructed menu
    */
   public static Menu createPollMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
	{
      if (selection.size() > 1)
         return null;

      final AbstractObject object = (AbstractObject)selection.getFirstElement();
      if (!(object instanceof PollingTarget))
         return null;

      final Menu menu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);
		if (object instanceof AbstractNode)
		{
         addPollMenuItem(menu, object, contextId, ObjectPollType.STATUS, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.CONFIGURATION, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.CONFIGURATION_WITH_RESET, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.INTERFACES, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.NETWORK_DISCOVERY, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.TOPOLOGY, viewPlacement);
		}
      else if (object instanceof BusinessServicePrototype)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
      }
      else if ((object instanceof BusinessService) || (object instanceof Cluster) || (object instanceof CloudDomain) || (object instanceof WirelessDomain) || (object instanceof TrafficObserver))
		{
         addPollMenuItem(menu, object, contextId, ObjectPollType.STATUS, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.CONFIGURATION, viewPlacement);
		}
      else if ((object instanceof Container) || (object instanceof Dashboard) || (object instanceof DashboardTemplate) || (object instanceof Template))
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.AUTOBIND, viewPlacement);
      }
      else if (object instanceof NetworkMap)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.AUTOBIND, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.MAP_UPDATE, viewPlacement);
      }
      else if (object instanceof Sensor)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.STATUS, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.CONFIGURATION, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
      }
      else if (object instanceof DataCollectionContainer || object instanceof Circuit)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.AUTOBIND, viewPlacement);
      }
      else if (object instanceof Rack)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
      }
      else if (object instanceof ObservationPoint)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.STATUS, viewPlacement);
      }
      else if (object instanceof AccessPoint)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.CONFIGURATION, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
      }
      else if (object instanceof Resource)
      {
         addPollMenuItem(menu, object, contextId, ObjectPollType.STATUS, viewPlacement);
         addPollMenuItem(menu, object, contextId, ObjectPollType.INSTANCE_DISCOVERY, viewPlacement);
      }

      if (menu.getItemCount() == 0)
		{
         menu.dispose();
         return null;
		}

      return menu;
	}

   /**
    * Add single menu item
    *
    * @param menu menu to add item to
    * @param object object to execute action on
    * @param type poll type
    * @param viewPlacement view placement information (can be used for displaying messages and creating new views)
    */
   public static void addPollMenuItem(final Menu menu, AbstractObject object, long contextId, ObjectPollType type, ViewPlacement viewPlacement)
   {
      final MenuItem item = new MenuItem(menu, SWT.PUSH);
      item.setText(POLL_NAME[type.getValue()]);
      item.addSelectionListener(new SelectionAdapter() {
         @Override
         public void widgetSelected(SelectionEvent e)
         {
            ObjectPollerView view = new ObjectPollerView(object, type, contextId, true);
            viewPlacement.openView(view);
         }
      });
   }

   /**
    * Create tools menu for given selection of objects
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param viewPlacement view placement (can be used for displaying messages and selecting perspective for new views)
    * @return newly constructed menu
    */
   public static Menu createToolsMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
   {
      final Set<ObjectContext> objects = buildObjectSet(selection, contextId);
      final List<ObjectTool> tools = getApplicableTools(objects);
      if (tools.isEmpty())
         return null;

      final Menu toolsMenu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);
      addObjectToolItems(toolsMenu, tools, objects, viewPlacement);
      return toolsMenu;
   }

   /**
    * Create contribution item that adds object tools applicable to given selection to the menu it is placed in. Item is not
    * visible if there are no applicable tools.
    *
    * @param selection selection of objects
    * @param contextId context object ID
    * @param viewPlacement view placement information (can be used for displaying messages and creating new views)
    * @return new contribution item
    */
   public static IContributionItem createToolsContributionItem(IStructuredSelection selection, long contextId, final ViewPlacement viewPlacement)
   {
      final Set<ObjectContext> objects = buildObjectSet(selection, contextId);
      final List<ObjectTool> tools = getApplicableTools(objects);
      return new ContributionItem() {
         @Override
         public boolean isVisible()
         {
            return !tools.isEmpty();
         }

         @Override
         public boolean isDynamic()
         {
            return true;
         }

         @Override
         public void fill(Menu menu, int index)
         {
            addObjectToolItems(menu, tools, objects, viewPlacement);
         }
      };
   }

   /**
    * Get enabled object tools applicable to given set of objects, sorted by name.
    *
    * @param objects set of objects
    * @return list of applicable tools
    */
   private static List<ObjectTool> getApplicableTools(Set<ObjectContext> objects)
   {
      List<ObjectTool> tools = new ArrayList<ObjectTool>();
      for(ObjectTool tool : ObjectToolsCache.getInstance().getTools())
      {
         if (((tool.getFlags() & ObjectTool.DISABLED) == 0) && ObjectToolExecutor.isToolApplicable(tool, objects))
            tools.add(tool);
      }
      tools.sort((tool1, tool2) -> tool1.getName().replace("&", "").compareToIgnoreCase(tool2.getName().replace("&", "")));
      return tools;
   }

   /**
    * Add menu items for given object tools to the end of the menu. Tool names containing "->" are placed into cascade submenus.
    * Icons of added items are disposed together with the items, so menu that is filled again on each opening does not accumulate
    * them.
    *
    * @param menu menu to add items to
    * @param tools object tools to add
    * @param objects set of objects tools will be executed on
    * @param viewPlacement view placement information (can be used for displaying messages and creating new views)
    */
   private static void addObjectToolItems(Menu menu, List<ObjectTool> tools, final Set<ObjectContext> objects, final ViewPlacement viewPlacement)
   {
      final ImageCache imageCache = new ImageCache();
      final int[] topLevelItemCount = new int[1];
      final DisposeListener imageCacheDisposer = (e) -> {
         if (--topLevelItemCount[0] == 0)
            imageCache.dispose();
      };

      Map<String, Menu> menus = new HashMap<String, Menu>();
      Map<MenuItem, Long> pendingIcons = new HashMap<MenuItem, Long>();
      for(final ObjectTool tool : tools)
      {
         String[] path = tool.getName().split("\\-\\>");

         Menu rootMenu = menu;
         for(int j = 0; j < path.length - 1; j++)
         {
            final String key = rootMenu.hashCode() + "@" + path[j].replace("&", "");
            Menu currMenu = menus.get(key);
            if (currMenu == null)
            {
               currMenu = new Menu(rootMenu);
               MenuItem item = new MenuItem(rootMenu, SWT.CASCADE);
               item.setText(path[j]);
               item.setMenu(currMenu);
               menus.put(key, currMenu);
               if (rootMenu == menu)
               {
                  topLevelItemCount[0]++;
                  item.addDisposeListener(imageCacheDisposer);
               }
            }
            rootMenu = currMenu;
         }

         final MenuItem item = new MenuItem(rootMenu, SWT.PUSH);
         item.setText(path[path.length - 1]);
         if (rootMenu == menu)
         {
            topLevelItemCount[0]++;
            item.addDisposeListener(imageCacheDisposer);
         }
         ImageDescriptor icon = ObjectToolsCache.getInstance().findIcon(tool.getId());
         if (icon != null)
         {
            item.setImage(imageCache.create(icon));
            if (SharedIcons.EMPTY.equals(icon))
               pendingIcons.put(item, tool.getId());
         }
         item.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               ObjectToolExecutor.execute(objects, objects, tool, viewPlacement);
            }
         });
      }

      if (!pendingIcons.isEmpty())
         refreshPendingIconsOnShow(pendingIcons, imageCache);
   }

   /**
    * Replace placeholders of object tool icons not yet loaded when menu was built. Pending icons are checked each time any menu
    * containing them is shown; listener is removed once all of them are resolved.
    *
    * @param pendingIcons menu items with placeholder icon, mapped to object tool ID
    * @param imageCache image cache owned by menu
    */
   private static void refreshPendingIconsOnShow(final Map<MenuItem, Long> pendingIcons, final ImageCache imageCache)
   {
      final Set<Menu> menus = new HashSet<Menu>();
      for(MenuItem item : pendingIcons.keySet())
         menus.add(item.getParent());

      Listener listener = new Listener() {
         @Override
         public void handleEvent(Event event)
         {
            Iterator<Map.Entry<MenuItem, Long>> it = pendingIcons.entrySet().iterator();
            while(it.hasNext())
            {
               Map.Entry<MenuItem, Long> entry = it.next();
               MenuItem item = entry.getKey();
               if (item.isDisposed())
               {
                  it.remove();
                  continue;
               }
               ImageDescriptor icon = ObjectToolsCache.getInstance().findIcon(entry.getValue());
               if (SharedIcons.EMPTY.equals(icon))
                  continue;
               item.setImage((icon != null) ? imageCache.create(icon) : null);
               it.remove();
            }

            if (pendingIcons.isEmpty())
            {
               for(Menu m : menus)
               {
                  if (!m.isDisposed())
                     m.removeListener(SWT.Show, this);
               }
            }
         }
      };
      for(Menu m : menus)
         m.addListener(SWT.Show, listener);
   }

   /**
    * Create dashboard menu for given selection of objects
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param viewPlacement view placement (can be used for displaying messages and selecting perspective for new views)
    * @return newly constructed menu
    */
   public static Menu createDashboardsMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
   {
      if (selection.size() > 1)
         return null;

      final AbstractObject object = (AbstractObject)selection.getFirstElement();
      if (!(object instanceof Condition) && !(object instanceof Container) && !(object instanceof DataCollectionTarget) && !(object instanceof EntireNetwork) && !(object instanceof Rack) &&
            !(object instanceof ServiceRoot) && !(object instanceof Subnet) && !(object instanceof WirelessDomain) && !(object instanceof Zone))
         return null;

      final Menu dashboardsMenu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);

      List<AbstractObject> dashboards = object.getDashboards(true);
      if (dashboards.isEmpty())
         return null;

      Collections.sort(dashboards, (o1, o2) -> o1.getObjectName().compareToIgnoreCase(o2.getObjectName()));

      for(AbstractObject d : dashboards)
      {
         final MenuItem item = new MenuItem(dashboardsMenu, SWT.PUSH);
         item.setText(d.getObjectName());
         item.setData(d.getObjectId());
         item.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               viewPlacement.openView(new AdHocDashboardView(contextId, (Dashboard)d, object));
            }
         });
      }

      if (dashboardsMenu.getItemCount() == 0)
      {
         dashboardsMenu.dispose();
         return null;
      }

      return dashboardsMenu;
   }

   /**
    * Create map menu for given selection of objects
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param viewPlacement view placement (can be used for displaying messages and selecting perspective for new views)
    * @return newly constructed menu
    */
   public static Menu createMapsMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
   {
      if (selection.size() > 1)
         return null;

      final AbstractObject object = (AbstractObject)selection.getFirstElement();
      if (!(object instanceof Condition) &&
          !(object instanceof Container) &&
          !(object instanceof DataCollectionTarget) &&
          !(object instanceof EntireNetwork) &&
          !(object instanceof Rack) &&
          !(object instanceof ServiceRoot) &&
          !(object instanceof Subnet) &&
          !(object instanceof WirelessDomain) &&
          !(object instanceof Zone))
         return null;

      final Menu mapsMenu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);

      List<AbstractObject> maps = object.getNetworkMaps(true);
      if (maps.isEmpty())
         return null;

      // If context ID is not set that menas we are in context of selected object
      final long effectiveContextId = (contextId == 0) ? object.getObjectId() : contextId;

      Collections.sort(maps, (o1, o2) -> o1.getObjectName().compareToIgnoreCase(o2.getObjectName()));

      for(AbstractObject m : maps)
      {
         final MenuItem item = new MenuItem(mapsMenu, SWT.PUSH);
         item.setText(m.getObjectName());
         item.setData(m.getObjectId());
         item.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               viewPlacement.openView(new AdHocPredefinedMapView(effectiveContextId, (NetworkMap)m));
            }
         });
      }

      if (mapsMenu.getItemCount() == 0)
      {
         mapsMenu.dispose();
         return null;
      }

      return mapsMenu;
   }

   /**
    * Create graph template for given selection of objects
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param viewPlacement view placement (can be used for displaying messages and selecting perspective for new views)
    * @return newly constructed menu
    */
   public static Menu createGraphTemplatesMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
   {
      I18n i18n = LocalizationHelper.getI18n(ObjectMenuFactory.class);
      if (selection.size() != 1)
         return null;

      final AbstractNode node = getNode(selection);
      if (node == null)
         return null;

      final Menu graphMenu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);
      GraphDefinition[] templates = GraphTemplateCache.getInstance().getGraphTemplates(); //array should be already sorted

      Map<String, Menu> menus = new HashMap<String, Menu>();
      int added = 0;
      for(int i = 0; i < templates.length; i++)
      {
         if (templates[i].isApplicableForObject(node))
         {
            String[] path = templates[i].getName().split("\\-\\>"); //$NON-NLS-1$

            Menu rootMenu = graphMenu;
            for(int j = 0; j < path.length - 1; j++)
            {
               final String key = rootMenu.hashCode() + "@" + path[j].replace("&", ""); //$NON-NLS-1$ //$NON-NLS-2$ //$NON-NLS-3$
               Menu currMenu = menus.get(key);
               if (currMenu == null)
               {
                  currMenu = new Menu(rootMenu);
                  MenuItem item = new MenuItem(rootMenu, SWT.CASCADE);
                  item.setText(path[j]);
                  item.setMenu(currMenu);
                  menus.put(key, currMenu);
               }
               rootMenu = currMenu;
            }

            NXCSession session = Registry.getSession();
            final MenuItem item = new MenuItem(rootMenu, SWT.PUSH);
            item.setText(path[path.length - 1]);
            item.setData(templates[i]);
            item.addSelectionListener(new SelectionAdapter() {
               @Override
               public void widgetSelected(SelectionEvent e)
               {
                  final GraphDefinition gs = (GraphDefinition)item.getData();
                  Job job = new Job(String.format(i18n.tr("Display graph from template for node %s"), node.getObjectName()), null) {
                     @Override
                     protected String getErrorMessage()
                     {
                        return String.format(i18n.tr("Cannot create graph from template for node %s"), node.getObjectName());
                     }

                     @Override
                     protected void run(IProgressMonitor monitor) throws Exception
                     {
                        final DciValue[] data = session.getLastValues(node.getObjectId());
                        GraphTemplateCache.instantiate(node, contextId, gs, data, session, viewPlacement);
                     }
                  };
                  job.setUser(false);
                  job.start();
               }
            });

            added++;
         }
      }

      if (added == 0)
      {
         graphMenu.dispose();
         return null;
      }

      return graphMenu;
   }

   /**
    * Create summary table for given selection of objects
    *
    * @param selection selection of objects
    * @param parentMenu parent menu
    * @param viewPlacement view placement (can be used for displaying messages and selecting perspective for new views)
    * @return newly constructed menu
    */
   public static Menu createSummaryTableMenu(IStructuredSelection selection, long contextId, Menu parentMenu, Control parentControl, final ViewPlacement viewPlacement)
   {
      if (selection.size() == 0)
         return null;

      final Object selectedElement = selection.getFirstElement();
      final AbstractObject baseObject = (selectedElement instanceof ObjectQueryResult) ? ((ObjectQueryResult)selectedElement).getObject() : (AbstractObject)selectedElement;
      if (!(baseObject instanceof Cluster) &&
          !(baseObject instanceof DataCollectionContainer) &&
          !(baseObject instanceof Container) &&
          !(baseObject instanceof EntireNetwork) &&
          !(baseObject instanceof ServiceRoot) &&
          !(baseObject instanceof Subnet) &&
          !(baseObject instanceof WirelessDomain) &&
          !(baseObject instanceof Zone))
         return null;

      final Menu tablesMenu = (parentMenu != null) ? new Menu(parentMenu) : new Menu(parentControl);

      DciSummaryTableDescriptor[] tables = SummaryTablesCache.getInstance().getTables();
      Arrays.sort(tables, new Comparator<DciSummaryTableDescriptor>() {
         @Override
         public int compare(DciSummaryTableDescriptor d1, DciSummaryTableDescriptor d2)
         {
            return d1.getMenuPath().replace("&", "").compareToIgnoreCase(d2.getMenuPath().replace("&", ""));
         }
      });

      Map<String, Menu> menus = new HashMap<String, Menu>();
      int added = 0;
      for(int i = 0; i < tables.length; i++)
      {
         if (tables[i].getMenuPath().isEmpty())
            continue;

         String[] path = tables[i].getMenuPath().split("\\-\\>");

         Menu rootMenu = tablesMenu;
         for(int j = 0; j < path.length - 1; j++)
         {
            String key = rootMenu.hashCode() + "@" + path[j].replace("&", "");
            Menu currMenu = menus.get(key);
            if (currMenu == null)
            {
               currMenu = new Menu(rootMenu);
               MenuItem item = new MenuItem(rootMenu, SWT.CASCADE);
               item.setText(path[j]);
               item.setMenu(currMenu);
               menus.put(key, currMenu);
            }
            rootMenu = currMenu;
         }

         final MenuItem item = new MenuItem(rootMenu, SWT.PUSH);
         item.setText(path[path.length - 1]);
         item.setData(tables[i]);
         item.addSelectionListener(new SelectionAdapter() {
            @Override
            public void widgetSelected(SelectionEvent e)
            {
               SummaryTablesCache.queryTable(baseObject.getObjectId(), contextId, ((DciSummaryTableDescriptor)item.getData()).getId(), viewPlacement);
            }
         });

         added++;
      }

      if (added == 0)
      {
         tablesMenu.dispose();
         return null;
      }

      return tablesMenu;
   }

   /**
    * Build node set from selection
    *
    * @param selection
    * @return
    */
   private static Set<ObjectContext> buildObjectSet(IStructuredSelection selection, long contextId)
   {
      final Set<ObjectContext> nodes = new HashSet<ObjectContext>();
      final NXCSession session = Registry.getSession();

      for(Object o : selection.toList())
      {
         if (o instanceof AbstractNode)
         {
            nodes.add(new ObjectContext((AbstractNode)o, null, contextId));
         }
         else if ((o instanceof Interface) || (o instanceof Sensor) || (o instanceof AccessPoint))
         {
            nodes.add(new ObjectContext((AbstractObject)o, null, contextId));
         }
         else if ((o instanceof AbstractObject) && ObjectTool.isContainerObject((AbstractObject)o))
         {
            nodes.add(new ObjectContext((AbstractObject)o, null, contextId));
            for(AbstractObject n : ((AbstractObject)o).getAllChildren(AbstractObject.OBJECT_NODE))
               nodes.add(new ObjectContext(n, null, contextId));
         }
         else if (o instanceof Alarm)
         {
            AbstractNode n = (AbstractNode)session.findObjectById(((Alarm)o).getSourceObjectId(), AbstractNode.class);
            if (n != null)
               nodes.add(new ObjectContext(n, (Alarm)o, contextId));
         }
         else if (o instanceof ObjectWrapper)
         {
            AbstractObject n = ((ObjectWrapper)o).getObject();
            if ((n != null) && (n instanceof AbstractNode))
               nodes.add(new ObjectContext((AbstractNode)n, null, contextId));
         }
      }
      return nodes;
   }

   /**
    * Build node set from selection
    *
    * @param selection
    * @return
    */
   private static AbstractNode getNode(IStructuredSelection selection)
   {
      AbstractNode node = null;
      final NXCSession session = Registry.getSession();

      for(Object o : selection.toList())
      {
         if (o instanceof AbstractNode)
         {
            node = (AbstractNode)o;
         }
         else if (o instanceof Alarm)
         {
            node = (AbstractNode)session.findObjectById(((Alarm)o).getSourceObjectId(), AbstractNode.class);
         }
         else if (o instanceof ObjectWrapper)
         {
            AbstractObject n = ((ObjectWrapper)o).getObject();
            if ((n != null) && (n instanceof AbstractNode))
               node = (AbstractNode)n;
         }
      }
      return node;
   }
}
