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
package org.netxms.nxmc.modules.traffic.views;

import java.util.HashSet;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.FillLayout;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.Table;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.ObservationPoint;
import org.netxms.client.objects.TrafficObserver;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.widgets.Section;
import org.netxms.nxmc.base.windows.MainWindow;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.modules.traffic.widgets.TrafficConversationCircle;
import org.netxms.nxmc.modules.traffic.widgets.TrafficConversationCircle.Host;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ViewRefreshController;
import org.xnap.commons.i18n.I18n;

/**
 * Conversations of an observation point on a ring ("conversation circle")
 */
public class TrafficConversationsView extends ObjectView
{
   private static final int REFRESH_INTERVAL = 30;
   private static final int[] HOST_LIMITS = { 50, 100, 200, 500 };
   private static final int DEFAULT_HOST_LIMIT = 100;
   private static final int MAX_CONVERSATIONS = 2500;
   private static final String PREF_HOST_LIMIT = "TrafficConversations.HostLimit";

   private final I18n i18n = LocalizationHelper.getI18n(TrafficConversationsView.class);

   private TrafficConversationCircle circle;
   private Combo hostLimitSelector;
   private Label statusLabel;
   private Label infoLabel;
   private ViewRefreshController refreshController;
   private Set<String> hiddenHosts = new HashSet<>();
   private int hostLimit;
   private long dataPointId = 0;
   private Action actionHideHost;
   private Action actionShowHiddenHosts;
   private Action actionOpenNode;
   private Action actionConversationMap;

   /**
    * Create view
    */
   public TrafficConversationsView()
   {
      super(LocalizationHelper.getI18n(TrafficConversationsView.class).tr("Conversations"),
            ResourceManager.getImageDescriptor("icons/object-views/netmap.png"), "objects.observation-point-conversations", false);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#postClone(org.netxms.nxmc.base.views.View)
    */
   @Override
   protected void postClone(View view)
   {
      super.postClone(view);
      refresh();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 31;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      if (!(context instanceof ObservationPoint))
         return false;
      AbstractObject observer = session.findObjectById(((ObservationPoint)context).getObserverId());
      return (observer instanceof TrafficObserver) && ((TrafficObserver)observer).hasCapability(TrafficObserver.CAP_POINT_CONVERSATIONS);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      parent.setBackground(ThemeEngine.getBackgroundColor("Dashboard"));
      FillLayout parentLayout = new FillLayout();
      parentLayout.marginWidth = ObservationPointView.SPACING;
      parentLayout.marginHeight = ObservationPointView.SPACING;
      parent.setLayout(parentLayout);

      Section card = ObservationPointView.createCard(parent, i18n.tr("Conversations"));
      Composite clientArea = card.getClient();
      clientArea.setBackgroundMode(SWT.INHERIT_DEFAULT);
      GridLayout layout = new GridLayout(3, false);
      clientArea.setLayout(layout);

      Label limitLabel = new Label(clientArea, SWT.NONE);
      limitLabel.setText(i18n.tr("Hosts:"));
      limitLabel.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      hostLimit = PreferenceStore.getInstance().getAsInteger(PREF_HOST_LIMIT, DEFAULT_HOST_LIMIT);
      hostLimitSelector = new Combo(clientArea, SWT.READ_ONLY | SWT.DROP_DOWN);
      int selection = 1;
      for(int i = 0; i < HOST_LIMITS.length; i++)
      {
         hostLimitSelector.add(i18n.tr("Top {0}", Integer.toString(HOST_LIMITS[i])));
         if (HOST_LIMITS[i] == hostLimit)
            selection = i;
      }
      hostLimit = HOST_LIMITS[selection];
      hostLimitSelector.select(selection);
      hostLimitSelector.addModifyListener((e) -> {
         hostLimit = HOST_LIMITS[hostLimitSelector.getSelectionIndex()];
         PreferenceStore.getInstance().set(PREF_HOST_LIMIT, hostLimit);
         refresh();
      });

      statusLabel = new Label(clientArea, SWT.NONE);
      statusLabel.setLayoutData(new GridData(SWT.FILL, SWT.CENTER, true, false));
      statusLabel.setToolTipText(i18n.tr("Share of traffic is relative to the largest conversations read from traffic analyzer, not to all traffic of the observation point"));

      circle = new TrafficConversationCircle(clientArea, SWT.NONE);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 3;
      circle.setLayoutData(gd);
      circle.setSelectionListener((host) -> updateInfo(host));
      circle.setDoubleClickListener((host) -> {
         if (host.nodeId != 0)
            MainWindow.switchToObject(host.nodeId, 0);
      });

      infoLabel = new Label(clientArea, SWT.NONE);
      gd = new GridData(SWT.FILL, SWT.CENTER, true, false);
      gd.horizontalSpan = 3;
      infoLabel.setLayoutData(gd);
      updateInfo(null);

      createActions();
      createContextMenu();

      refreshController = new ViewRefreshController(this, REFRESH_INTERVAL, () -> refresh());
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionHideHost = new Action(i18n.tr("&Hide host")) {
         @Override
         public void run()
         {
            Host host = circle.getContextHost();
            if (host != null)
            {
               hiddenHosts.add(host.key);
               refresh();
            }
         }
      };

      actionShowHiddenHosts = new Action(i18n.tr("&Show all hidden hosts")) {
         @Override
         public void run()
         {
            hiddenHosts.clear();
            refresh();
         }
      };

      actionOpenNode = new Action(i18n.tr("&Open node")) {
         @Override
         public void run()
         {
            Host host = circle.getContextHost();
            if ((host != null) && (host.nodeId != 0))
               MainWindow.switchToObject(host.nodeId, 0);
         }
      };

      actionConversationMap = new Action(i18n.tr("&Traffic conversations"), ResourceManager.getImageDescriptor("icons/object-views/quickmap.png")) {
         @Override
         public void run()
         {
            Host host = circle.getContextHost();
            if ((host != null) && (host.nodeId != 0))
               openView(new TrafficConversationMapView(host.nodeId, dataPointId, host.key));
         }
      };
   }

   /**
    * Create context menu for conversation circle
    */
   private void createContextMenu()
   {
      MenuManager manager = new MenuManager();
      manager.setRemoveAllWhenShown(true);
      manager.addMenuListener((m) -> fillContextMenu(m));
      Menu menu = manager.createContextMenu(circle);
      circle.setMenu(menu);
   }

   /**
    * Fill context menu
    *
    * @param manager menu manager
    */
   private void fillContextMenu(IMenuManager manager)
   {
      Host host = circle.getContextHost();
      if (host != null)
      {
         manager.add(actionHideHost);
         if (host.nodeId != 0)
         {
            manager.add(new Separator());
            manager.add(actionOpenNode);
            manager.add(actionConversationMap);
         }
      }
      if (!hiddenHosts.isEmpty())
      {
         if (host != null)
            manager.add(new Separator());
         manager.add(actionShowHiddenHosts);
      }
   }

   /**
    * Update information line for selected host
    *
    * @param host selected host or null
    */
   private void updateInfo(Host host)
   {
      infoLabel.setText((host != null) ? circle.getHostDescription(host).replace("\n", "  |  ") : i18n.tr("Click a host to highlight its conversations, right click for more actions"));
   }

   /**
    * Update status line
    */
   private void updateStatus()
   {
      if (circle.getTotalHostCount() == 0)
      {
         statusLabel.setText("");
         return;
      }
      String text = i18n.tr("Showing {0} of {1} hosts ({2}% of traffic)", Integer.toString(circle.getShownHostCount()),
            Integer.toString(circle.getTotalHostCount()), String.format("%.0f", circle.getShownTrafficShare()));
      if (circle.getHiddenHostCount() > 0)
         text = text + ", " + i18n.trn("{0} hidden", "{0} hidden", circle.getHiddenHostCount(), circle.getHiddenHostCount());
      statusLabel.setText(text);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      final long pointId = getObjectId();
      if ((pointId == 0) || (circle == null))
         return;

      final int limit = hostLimit;
      final String metric = "Conversations(" + Math.min(limit * 5, MAX_CONVERSATIONS) + ")";
      new Job(i18n.tr("Reading traffic conversations"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            Table table;
            String error;
            try
            {
               table = session.queryTable(pointId, DataOrigin.TRAFFIC_OBSERVER, metric);
               error = null;
            }
            catch(Exception e)
            {
               // Shown in the view and retried on next refresh, no error dialog every 30 seconds
               table = null;
               error = i18n.tr("Cannot read conversations from traffic analyzer ({0})", e.getLocalizedMessage());
            }
            final Table data = table;
            final String message = error;
            runInUIThread(() -> {
               if (circle.isDisposed() || (getObjectId() != pointId))
                  return;
               if (dataPointId != pointId)
               {
                  // Host keys are valid only within one observation point
                  hiddenHosts.clear();
                  circle.clear(null);
                  dataPointId = pointId;
               }
               if (data != null)
                  circle.setData(data, limit, hiddenHosts);
               else
                  circle.clear(message);
               updateStatus();
               statusLabel.getParent().layout(true, true);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read traffic conversations");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#onObjectChange(org.netxms.client.objects.AbstractObject)
    */
   @Override
   protected void onObjectChange(AbstractObject object)
   {
      if ((object != null) && isActive())
         refresh();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#activate()
    */
   @Override
   public void activate()
   {
      refresh();
      super.activate();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#dispose()
    */
   @Override
   public void dispose()
   {
      if (refreshController != null)
         refreshController.dispose();
      super.dispose();
   }
}
