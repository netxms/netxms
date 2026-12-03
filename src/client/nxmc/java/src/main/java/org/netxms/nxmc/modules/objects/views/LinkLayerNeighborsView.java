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
package org.netxms.nxmc.modules.objects.views;

import java.util.HashSet;
import java.util.List;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.eclipse.jface.viewers.ArrayContentProvider;
import org.eclipse.swt.SWT;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Menu;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.AbstractNode;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Node;
import org.netxms.client.topology.LinkLayerNeighborRecord;
import org.netxms.nxmc.base.actions.CopyTableRowsAction;
import org.netxms.nxmc.base.actions.ExportToCsvAction;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.views.helpers.LinkLayerNeighborComparator;
import org.netxms.nxmc.modules.objects.views.helpers.LinkLayerNeighborFilter;
import org.netxms.nxmc.modules.objects.views.helpers.LinkLayerNeighborLabelProvider;
import org.netxms.nxmc.resources.ResourceManager;
import org.xnap.commons.i18n.I18n;

/**
 * Link layer neighbors view - neighbors as reported by each data source (driver, LLDP, CDP, NDP, STP, FDB), including
 * unresolved ones, with result of their resolution to objects
 */
public class LinkLayerNeighborsView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(LinkLayerNeighborsView.class);

   public static final int COLUMN_SOURCE = 0;
   public static final int COLUMN_PROTOCOL = 1;
   public static final int COLUMN_LOCAL_PORT = 2;
   public static final int COLUMN_LOCAL_INTERFACE = 3;
   public static final int COLUMN_REMOTE_SYSTEM = 4;
   public static final int COLUMN_REMOTE_CHASSIS_ID = 5;
   public static final int COLUMN_REMOTE_PORT = 6;
   public static final int COLUMN_REMOTE_PORT_NAME = 7;
   public static final int COLUMN_REMOTE_ADDRESS = 8;
   public static final int COLUMN_REMOTE_DESCRIPTION = 9;
   public static final int COLUMN_PEER = 10;
   public static final int COLUMN_PEER_INTERFACE = 11;
   public static final int COLUMN_SELECTED = 12;

   private SortableTableViewer viewer;
   private boolean refreshPending = true;
   private Action actionExportToCsv;
   private Action actionExportAllToCsv;
   private Action actionCopyRowToClipboard;

   /**
    * Default constructor
    */
   public LinkLayerNeighborsView()
   {
      super(LocalizationHelper.getI18n(LinkLayerNeighborsView.class).tr("Neighbors"), ResourceManager.getImageDescriptor("icons/object-views/layer2.png"), "objects.link-layer-neighbors", true);
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return (context != null) && (context instanceof Node) &&
            (((Node)context).hasSnmpAgent() || ((((Node)context).getCapabilities() & AbstractNode.NC_HAS_AGENT_LLDP) != 0));
   }

   /**
    * @see org.netxms.nxmc.base.views.View#getPriority()
    */
   @Override
   public int getPriority()
   {
      return 155;
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      final String[] names = {
            i18n.tr("Source"), i18n.tr("Protocol"), i18n.tr("Local port"), i18n.tr("Local interface"), i18n.tr("Remote system"),
            i18n.tr("Chassis ID"), i18n.tr("Remote port"), i18n.tr("Remote port name"), i18n.tr("Remote address"),
            i18n.tr("Remote system description"), i18n.tr("Peer"), i18n.tr("Peer interface"), i18n.tr("Selected")
         };
      final int[] widths = { 110, 80, 100, 150, 180, 160, 150, 180, 140, 250, 180, 150, 80 };
      viewer = new SortableTableViewer(parent, names, widths, -1, SWT.UP, SWT.FULL_SELECTION | SWT.MULTI, "LinkLayerNeighbors");
      LinkLayerNeighborLabelProvider labelProvider = new LinkLayerNeighborLabelProvider();
      viewer.setContentProvider(new ArrayContentProvider());
      viewer.setLabelProvider(labelProvider);
      viewer.setComparator(new LinkLayerNeighborComparator(labelProvider));
      LinkLayerNeighborFilter filter = new LinkLayerNeighborFilter(labelProvider);
      setFilterClient(viewer, filter);
      viewer.addFilter(filter);

      createActions();
      createPopupMenu();
   }

   /**
    * Create actions
    */
   private void createActions()
   {
      actionCopyRowToClipboard = new CopyTableRowsAction(viewer, true);
      actionExportToCsv = new ExportToCsvAction(this, viewer, true);
      actionExportAllToCsv = new ExportToCsvAction(this, viewer, false);
   }

   /**
    * Create pop-up menu
    */
   private void createPopupMenu()
   {
      MenuManager menuMgr = new MenuManager();
      menuMgr.setRemoveAllWhenShown(true);
      menuMgr.addMenuListener((m) -> fillContextMenu(m));
      Menu menu = menuMgr.createContextMenu(viewer.getControl());
      viewer.getControl().setMenu(menu);
   }

   /**
    * Fill context menu
    *
    * @param manager menu manager
    */
   private void fillContextMenu(IMenuManager manager)
   {
      manager.add(actionCopyRowToClipboard);
      manager.add(actionExportToCsv);
      manager.add(actionExportAllToCsv);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionExportAllToCsv);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      Action resetAction = viewer.getResetColumnOrderAction();
      if (resetAction != null)
         manager.add(resetAction);
      Action showAllAction = viewer.getShowAllColumnsAction();
      if (showAllAction != null)
         manager.add(showAllAction);
      Action autoSizeAction = viewer.getAutoSizeColumnsAction();
      if (autoSizeAction != null)
      {
         manager.add(new Separator());
         manager.add(autoSizeAction);
      }
      manager.add(new Separator());
      manager.add(actionExportAllToCsv);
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

      new Job(i18n.tr("Reading link layer neighbors"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final List<LinkLayerNeighborRecord> records = session.getLinkLayerNeighborRecords(objectId);

            // Interfaces of this node and of remote nodes may not be synchronized yet
            Set<Long> objectIds = new HashSet<Long>();
            for(LinkLayerNeighborRecord r : records)
            {
               if (r.getLocalInterfaceId() != 0)
                  objectIds.add(r.getLocalInterfaceId());
               if (r.getRemoteObjectId() != 0)
                  objectIds.add(r.getRemoteObjectId());
               if (r.getRemoteInterfaceId() != 0)
                  objectIds.add(r.getRemoteInterfaceId());
            }
            if (!objectIds.isEmpty())
               session.syncMissingObjects(objectIds, NXCSession.OBJECT_SYNC_WAIT);

            runInUIThread(() -> viewer.setInput(records.toArray()));
         }

         @Override
         protected String getErrorMessage()
         {
            return String.format(i18n.tr("Cannot get link layer neighbors for node %s"), session.getObjectName(objectId));
         }
      }.start();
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
      if (isActive())
         refresh();
      else
         refreshPending = true;
   }
}
