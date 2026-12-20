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

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.draw2d.geometry.Point;
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.action.MenuManager;
import org.eclipse.jface.action.Separator;
import org.netxms.client.Table;
import org.netxms.client.TableRow;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.maps.MapLayoutAlgorithm;
import org.netxms.client.maps.NetworkMapLink;
import org.netxms.client.maps.NetworkMapPage;
import org.netxms.client.maps.elements.NetworkMapElement;
import org.netxms.client.maps.elements.NetworkMapObject;
import org.netxms.client.objects.AbstractObject;
import org.netxms.nxmc.Memento;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.views.ViewNotRestoredException;
import org.netxms.nxmc.base.widgets.MessageArea;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.networkmaps.algorithms.LayoutAlgorithmFactory;
import org.netxms.nxmc.modules.networkmaps.algorithms.ManualLayout;
import org.netxms.nxmc.modules.networkmaps.views.AdHocTopologyMapView;
import org.netxms.nxmc.modules.networkmaps.widgets.helpers.UnmanagedHostElement;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.SharedIcons;
import org.netxms.nxmc.tools.ViewRefreshController;
import org.xnap.commons.i18n.I18n;

/**
 * Map of live conversations of a node as seen by one observation point of a traffic observer. The node is in the
 * middle, its top peers around it; peers can be expanded to show their own peers. Peers matched to nodes are shown as
 * objects, other hosts as unmanaged host elements. Edge width grows with traffic volume (logarithmic scale), arrows point
 * from client to server.
 */
public class TrafficConversationMapView extends AdHocTopologyMapView
{
   public static final String ID = "objects.maps.traffic-conversations";

   private static final int PEERS_PER_HOST = 10;
   private static final int MAX_ELEMENTS = 150;
   private static final int REFRESH_INTERVAL = 30;
   private static final int EXPANSION_RADIUS = 180;

   private final I18n i18n = LocalizationHelper.getI18n(TrafficConversationMapView.class);

   /**
    * Observation point record of the root node
    */
   private static class PointRecord
   {
      long pointId;
      String pointName;
      String hostKey;
   }

   /**
    * Host shown on the map
    */
   private static class Host
   {
      String key;
      String label;
      String ip;
      int vlan;
      long nodeId;
      String parentKey;   // expanded host that brought this host to the map

      Host(String key, String label, String ip, int vlan, long nodeId, String parentKey)
      {
         this.key = key;
         this.label = label;
         this.ip = ip;
         this.vlan = vlan;
         this.nodeId = nodeId;
         this.parentKey = parentKey;
      }
   }

   /**
    * Peer of expanded host, with traffic aggregated over both roles
    */
   private static class Peer
   {
      Host host;
      long bytesAsClient = 0;
      long flowsAsClient = 0;
      long bytesAsServer = 0;
      long flowsAsServer = 0;
      boolean client = false;
      boolean server = false;

      long total()
      {
         return bytesAsClient + bytesAsServer;
      }
   }

   /**
    * Conversation edge (client to server)
    */
   private static class Edge
   {
      String client;
      String server;
      long bytes;
      long flows;
   }

   /**
    * Map content computed from peer tables
    */
   private static class Graph
   {
      Map<String, Host> hosts = new LinkedHashMap<>();
      Map<String, Edge> edges = new LinkedHashMap<>();
      Map<String, Integer> groups = new LinkedHashMap<>();   // expanded host key -> number of hidden peers

      int elementCount()
      {
         return hosts.size() + groups.size();
      }
   }

   private long pointId = 0;
   private String rootKey = null;
   private List<PointRecord> pointRecords = new ArrayList<>();
   private Set<String> expandedHosts = new LinkedHashSet<>();
   private Set<String> fullyExpandedHosts = new HashSet<>();
   private String pendingExpansion = null;
   private Map<String, Table> peerTables = new HashMap<>();
   private Map<String, Long> elementIds = new HashMap<>();
   private Map<Long, String> elementKeys = new HashMap<>();
   private long nextElementId = 1;
   private boolean layoutDone = false;
   private ViewRefreshController refreshController;
   private Action actionShowPeers;
   private Action actionShowAllPeers;
   private Action actionHidePeers;
   private Action actionResetMap;

   /**
    * Create conversation map for given node and observation point record.
    *
    * @param rootObjectId node object ID
    * @param pointId observation point ID (0 to select point where node has most traffic)
    * @param hostKey host key of the node at given observation point (null if point is not given)
    */
   public TrafficConversationMapView(long rootObjectId, long pointId, String hostKey)
   {
      super(LocalizationHelper.getI18n(TrafficConversationMapView.class).tr("Traffic Conversations"),
            ResourceManager.getImageDescriptor("icons/object-views/quickmap.png"), ID, rootObjectId);
      this.pointId = pointId;
      this.rootKey = hostKey;
   }

   /**
    * Create view for cloning and state restore
    */
   protected TrafficConversationMapView()
   {
      super(LocalizationHelper.getI18n(TrafficConversationMapView.class).tr("Traffic Conversations"),
            ResourceManager.getImageDescriptor("icons/object-views/quickmap.png"), ID, 0);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AdHocTopologyMapView#cloneView()
    */
   @Override
   public View cloneView()
   {
      TrafficConversationMapView view = (TrafficConversationMapView)super.cloneView();
      view.pointId = pointId;
      view.rootKey = rootKey;
      return view;
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AdHocTopologyMapView#saveState(org.netxms.nxmc.Memento)
    */
   @Override
   public void saveState(Memento memento)
   {
      super.saveState(memento);
      memento.set("pointId", pointId);
      memento.set("hostKey", rootKey);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AdHocTopologyMapView#restoreState(org.netxms.nxmc.Memento)
    */
   @Override
   public void restoreState(Memento memento) throws ViewNotRestoredException
   {
      super.restoreState(memento);
      pointId = memento.getAsLong("pointId", 0);
      rootKey = memento.getAsString("hostKey", null);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#setupMapControl()
    */
   @Override
   protected void setupMapControl()
   {
      labelProvider.setShowLinkDirection(true);
      createTrafficActions();
      viewer.addDoubleClickListener((e) -> {
         Object element = viewer.getStructuredSelection().getFirstElement();
         if (element instanceof UnmanagedHostElement)
            toggleExpansion(elementKeys.get(((UnmanagedHostElement)element).getId()));
      });
      refreshController = new ViewRefreshController(this, REFRESH_INTERVAL, () -> refresh());
   }

   /**
    * Create actions specific to conversation map
    */
   private void createTrafficActions()
   {
      actionShowPeers = new Action(i18n.tr("Show &peers")) {
         @Override
         public void run()
         {
            String key = getSelectedHostKey();
            if ((key != null) && !key.startsWith("*"))
               expand(key);
         }
      };

      actionShowAllPeers = new Action(i18n.tr("Show &all peers")) {
         @Override
         public void run()
         {
            String key = getSelectedHostKey();
            if ((key != null) && key.startsWith("*"))
               toggleExpansion(key);
         }
      };

      actionHidePeers = new Action(i18n.tr("&Hide peers")) {
         @Override
         public void run()
         {
            String key = getSelectedHostKey();
            if (key != null)
               collapse(key.startsWith("*") ? key.substring(1) : key);
         }
      };

      actionResetMap = new Action(i18n.tr("&Reset to node peers"), SharedIcons.RESTART) {
         @Override
         public void run()
         {
            resetMap();
         }
      };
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

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionResetMap);
      manager.add(new Separator());
      super.fillLocalToolBar(manager);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      MenuManager pointsMenu = new MenuManager(i18n.tr("&Observation point"));
      pointsMenu.setRemoveAllWhenShown(true);
      pointsMenu.addMenuListener((m) -> {
         for(final PointRecord r : pointRecords)
         {
            Action action = new Action(r.pointName, Action.AS_RADIO_BUTTON) {
               @Override
               public void run()
               {
                  if (isChecked() && (r.pointId != pointId))
                     selectPoint(r);
               }
            };
            action.setChecked(r.pointId == pointId);
            m.add(action);
         }
      });
      manager.add(pointsMenu);
      manager.add(actionResetMap);
      manager.add(new Separator());
      super.fillLocalMenu(manager);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#fillElementContextMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillElementContextMenu(IMenuManager manager)
   {
      fillHostActions(manager);
      super.fillElementContextMenu(manager);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#fillObjectContextMenu(org.eclipse.jface.action.IMenuManager, boolean)
    */
   @Override
   protected void fillObjectContextMenu(IMenuManager manager, boolean isPartial)
   {
      fillHostActions(manager);
      super.fillObjectContextMenu(manager, isPartial);
   }

   /**
    * Add expand/collapse actions for selected host
    *
    * @param manager menu manager
    */
   private void fillHostActions(IMenuManager manager)
   {
      String key = getSelectedHostKey();
      if (key == null)
         return;
      if (key.startsWith("*"))
      {
         manager.add(actionShowAllPeers);
         if (!key.substring(1).equals(rootKey))
            manager.add(actionHidePeers);
      }
      else if (!expandedHosts.contains(key))
      {
         manager.add(actionShowPeers);
      }
      else if (!key.equals(rootKey) || fullyExpandedHosts.contains(key))
      {
         manager.add(actionHidePeers);
      }
      manager.add(new Separator());
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#isSelectableElement(java.lang.Object)
    */
   @Override
   protected boolean isSelectableElement(Object element)
   {
      return element instanceof UnmanagedHostElement;
   }

   /**
    * Get host key of selected map element. Groups of hidden peers are returned as "*" followed by key of their host.
    *
    * @return host key or null
    */
   private String getSelectedHostKey()
   {
      Object element = viewer.getStructuredSelection().getFirstElement();
      if (!(element instanceof NetworkMapElement) || (viewer.getStructuredSelection().size() != 1))
         return null;
      return elementKeys.get(((NetworkMapElement)element).getId());
   }

   /**
    * Expand or collapse host (double click on unmanaged host element)
    *
    * @param key host key
    */
   private void toggleExpansion(String key)
   {
      if (key == null)
         return;
      if (key.startsWith("*"))
      {
         // Group of hidden peers - show all peers of its host
         String hostKey = key.substring(1);
         fullyExpandedHosts.add(hostKey);
         pendingExpansion = key;
         refresh();
      }
      else if (expandedHosts.contains(key))
      {
         collapse(key);
      }
      else
      {
         expand(key);
      }
   }

   /**
    * Show peers of given host
    *
    * @param key host key
    */
   private void expand(String key)
   {
      if (expandedHosts.add(key))
      {
         pendingExpansion = key;
         refresh();
      }
   }

   /**
    * Hide peers of given host. Hosts brought to the map only by this host disappear. A host showing all its
    * peers returns to top peers first; peers of the root node are never hidden.
    *
    * @param key host key
    */
   private void collapse(String key)
   {
      if (!fullyExpandedHosts.remove(key) && !key.equals(rootKey))
      {
         expandedHosts.remove(key);
         peerTables.remove(key);
      }
      refresh();
   }

   /**
    * Reset map to peers of the root node
    */
   private void resetMap()
   {
      expandedHosts.clear();
      fullyExpandedHosts.clear();
      peerTables.clear();
      if (rootKey != null)
         expandedHosts.add(rootKey);
      layoutDone = false;
      refresh();
   }

   /**
    * Select observation point
    *
    * @param r point record of root node
    */
   private void selectPoint(PointRecord r)
   {
      pointId = r.pointId;
      rootKey = r.hostKey;
      resetMap();
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AdHocTopologyMapView#refresh()
    */
   @Override
   public void refresh()
   {
      // Page is replaced by the build job; no synchronous re-input of the old page, so element positions stay
      if (isActive() && (viewer != null))
         buildMapPage(mapPage);
   }

   /**
    * @see org.netxms.nxmc.modules.networkmaps.views.AbstractNetworkMapView#buildMapPage(org.netxms.client.maps.NetworkMapPage)
    */
   @Override
   protected void buildMapPage(NetworkMapPage oldMapPage)
   {
      if (mapPage == null)
         mapPage = new NetworkMapPage(ID + getObjectName());

      final long rootId = getObjectId();
      final String expansion = pendingExpansion;
      pendingExpansion = null;
      new Job(String.format(i18n.tr("Building traffic conversation map for %s"), getObjectName()), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            List<PointRecord> records = readPointRecords(rootId);
            if ((pointId == 0) || (rootKey == null) || !hasRecord(records, pointId, rootKey))
               selectBusiestPoint(rootId, records);
            if (rootKey == null)
            {
               runInUIThread(() -> {
                  pointRecords = records;
                  addMessage(MessageArea.WARNING, i18n.tr("Node is not observed by any observation point"));
               });
               return;
            }
            if (expandedHosts.isEmpty())
               expandedHosts.add(rootKey);

            final long currentPointId = pointId;
            final List<String> keys = new ArrayList<>(expandedHosts);
            final Map<String, Table> tables = new HashMap<>();
            for(String key : keys)
            {
               try
               {
                  tables.put(key, session.queryTrafficHostPeers(currentPointId, key));
               }
               catch(Exception e)
               {
                  // Host can disappear from analyzer's active host list; keep last known peers
                  Table previous = peerTables.get(key);
                  if (previous != null)
                     tables.put(key, previous);
               }
            }

            runInUIThread(() -> {
               if (isClientAreaDisposed() || (currentPointId != pointId))
                  return;
               pointRecords = records;
               peerTables.putAll(tables);
               Graph graph = buildGraph(rootId);
               if ((expansion != null) && (graph.elementCount() > MAX_ELEMENTS))
               {
                  // Expansion would make map unreadable - undo it
                  if (expansion.startsWith("*"))
                     fullyExpandedHosts.remove(expansion.substring(1));
                  else
                     expandedHosts.remove(expansion);
                  graph = buildGraph(rootId);
                  addMessage(MessageArea.WARNING, String.format(i18n.tr("Cannot show more peers: map would have more than %d elements"), MAX_ELEMENTS));
               }
               showGraph(graph, rootId);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return String.format(i18n.tr("Cannot build traffic conversation map for %s"), getObjectName());
         }
      }.start();
   }

   /**
    * Read observation point records of root node.
    */
   private List<PointRecord> readPointRecords(long rootId) throws Exception
   {
      List<PointRecord> records = new ArrayList<>();
      Table table = session.queryTable(rootId, DataOrigin.INTERNAL, "Traffic.ObservationPoints");
      int pointIdColumn = table.getColumnIndex("POINT_ID");
      int pointNameColumn = table.getColumnIndex("POINT");
      int hostKeyColumn = table.getColumnIndex("HOST_KEY");
      for(int i = 0; i < table.getRowCount(); i++)
      {
         TableRow row = table.getRow(i);
         PointRecord r = new PointRecord();
         r.pointId = row.getValueAsLong(pointIdColumn);
         r.pointName = row.getValue(pointNameColumn);
         r.hostKey = row.getValue(hostKeyColumn);
         records.add(r);
      }
      return records;
   }

   /**
    * Check if given point record exists
    */
   private static boolean hasRecord(List<PointRecord> records, long pointId, String hostKey)
   {
      for(PointRecord r : records)
         if ((r.pointId == pointId) && r.hostKey.equals(hostKey))
            return true;
      return false;
   }

   /**
    * Select observation point where root node has most traffic (called from background job)
    */
   private void selectBusiestPoint(long rootId, List<PointRecord> records)
   {
      PointRecord best = null;
      double bestTraffic = -1;
      for(PointRecord r : records)
      {
         double traffic = 0;
         String instance = r.pointId + ":" + r.hostKey;
         try
         {
            traffic = Double.parseDouble(session.queryMetric(rootId, DataOrigin.TRAFFIC_OBSERVER, "Host.BytesIn(" + instance + ")")) +
                  Double.parseDouble(session.queryMetric(rootId, DataOrigin.TRAFFIC_OBSERVER, "Host.BytesOut(" + instance + ")"));
         }
         catch(Exception e)
         {
         }
         if (traffic > bestTraffic)
         {
            best = r;
            bestTraffic = traffic;
         }
      }
      if (best != null)
      {
         pointId = best.pointId;
         rootKey = best.hostKey;
      }
      else
      {
         pointId = 0;
         rootKey = null;
      }
      expandedHosts.clear();
      fullyExpandedHosts.clear();
      peerTables.clear();
      layoutDone = false;
   }

   /**
    * Build map content from current peer tables.
    */
   private Graph buildGraph(long rootId)
   {
      Graph graph = new Graph();
      AbstractObject root = session.findObjectById(rootId);
      graph.hosts.put(rootKey, new Host(rootKey, (root != null) ? root.getObjectName() : rootKey, null, 0, rootId, null));

      for(String key : expandedHosts)
      {
         Table table = peerTables.get(key);
         if (table == null)
            continue;
         if (!graph.hosts.containsKey(key))
            graph.hosts.put(key, new Host(key, key, null, 0, 0, null));   // expanded host no longer reached from the root

         Map<String, Peer> peers = aggregatePeers(table, key);
         List<Peer> sorted = new ArrayList<>(peers.values());
         sorted.sort((a, b) -> Long.compare(b.total(), a.total()));
         int visible = fullyExpandedHosts.contains(key) ? sorted.size() : Math.min(sorted.size(), PEERS_PER_HOST);
         for(int i = 0; i < visible; i++)
         {
            Peer p = sorted.get(i);
            if (!graph.hosts.containsKey(p.host.key))
               graph.hosts.put(p.host.key, p.host);
            if (p.client)
               addEdge(graph, p.host.key, key, p.bytesAsClient, p.flowsAsClient);
            if (p.server)
               addEdge(graph, key, p.host.key, p.bytesAsServer, p.flowsAsServer);
         }
         if (visible < sorted.size())
            graph.groups.put(key, sorted.size() - visible);
      }
      return graph;
   }

   /**
    * Aggregate peer table rows by peer
    */
   private static Map<String, Peer> aggregatePeers(Table table, String hostKey)
   {
      int labelColumn = table.getColumnIndex("PEER");
      int vlanColumn = table.getColumnIndex("VLAN");
      int roleColumn = table.getColumnIndex("ROLE");
      int sentColumn = table.getColumnIndex("BYTES_SENT");
      int receivedColumn = table.getColumnIndex("BYTES_RCVD");
      int flowsColumn = table.getColumnIndex("FLOWS");
      int keyColumn = table.getColumnIndex("PEER_KEY");
      int ipColumn = table.getColumnIndex("IP");
      int nodeIdColumn = table.getColumnIndex("NODE_ID");

      Map<String, Peer> peers = new LinkedHashMap<>();
      if ((keyColumn == -1) || (roleColumn == -1))
         return peers;
      for(int i = 0; i < table.getRowCount(); i++)
      {
         TableRow row = table.getRow(i);
         String key = row.getValue(keyColumn);
         if ((key == null) || key.isEmpty() || key.equals(hostKey))
            continue;
         Peer p = peers.get(key);
         if (p == null)
         {
            p = new Peer();
            p.host = new Host(key, row.getValue(labelColumn), (ipColumn != -1) ? row.getValue(ipColumn) : null,
                  (vlanColumn != -1) ? (int)row.getValueAsLong(vlanColumn) : 0, (nodeIdColumn != -1) ? row.getValueAsLong(nodeIdColumn) : 0, hostKey);
            peers.put(key, p);
         }
         long bytes = ((sentColumn != -1) ? row.getValueAsLong(sentColumn) : 0) + ((receivedColumn != -1) ? row.getValueAsLong(receivedColumn) : 0);
         long flows = (flowsColumn != -1) ? row.getValueAsLong(flowsColumn) : 0;
         if ("client".equals(row.getValue(roleColumn)))
         {
            p.client = true;
            p.bytesAsClient += bytes;
            p.flowsAsClient += flows;
         }
         else
         {
            p.server = true;
            p.bytesAsServer += bytes;
            p.flowsAsServer += flows;
         }
      }
      return peers;
   }

   /**
    * Add conversation edge. Conversation between two expanded hosts is reported by both; the larger figure is kept.
    */
   private static void addEdge(Graph graph, String client, String server, long bytes, long flows)
   {
      String key = client + "\u0001" + server;
      Edge e = graph.edges.get(key);
      if (e == null)
      {
         e = new Edge();
         e.client = client;
         e.server = server;
         graph.edges.put(key, e);
      }
      e.bytes = Math.max(e.bytes, bytes);
      e.flows = Math.max(e.flows, flows);
   }

   /**
    * Get stable element ID for given key
    */
   private long getElementId(String key)
   {
      Long id = elementIds.get(key);
      if (id == null)
      {
         id = nextElementId++;
         elementIds.put(key, id);
         elementKeys.put(id, key);
      }
      return id;
   }

   /**
    * Show graph on the map, keeping positions of elements already shown. New elements of an existing map are placed
    * around the host that brought them; the first map is laid out automatically.
    */
   private void showGraph(Graph graph, long rootId)
   {
      // Remember positions of elements currently on the map
      Map<String, Point> positions = new HashMap<>();
      if (layoutDone && (mapPage != null))
      {
         updateObjectPositions();
         for(NetworkMapElement e : mapPage.getElements())
         {
            String key = elementKeys.get(e.getId());
            if (key != null)
               positions.put(key, new Point(e.getX(), e.getY()));
         }
      }

      NetworkMapPage page = new NetworkMapPage(ID + getObjectName());
      Map<String, List<NetworkMapElement>> newElements = new HashMap<>();   // parent key -> elements without position
      for(Host h : graph.hosts.values())
      {
         long id = getElementId(h.key);
         NetworkMapElement element;
         if ((h.nodeId != 0) && (session.findObjectById(h.nodeId) != null))
         {
            element = new NetworkMapObject(id, h.nodeId);
         }
         else
         {
            StringBuilder toolTip = new StringBuilder(h.label);
            if ((h.ip != null) && !h.ip.isEmpty() && !h.ip.equals(h.label))
               toolTip.append("\n").append(h.ip);
            if (h.vlan != 0)
               toolTip.append("\n").append(String.format(i18n.tr("VLAN %d"), h.vlan));
            toolTip.append("\n").append(expandedHosts.contains(h.key) ? i18n.tr("Double click to hide peers") : i18n.tr("Double click to show peers"));
            String label = (h.vlan != 0) ? h.label + " [" + h.vlan + "]" : h.label;
            element = new UnmanagedHostElement(id, label, toolTip.toString(), false, h.key);
         }
         placeElement(element, h.key, h.parentKey, positions, newElements);
         page.addElement(element);
      }

      for(Map.Entry<String, Integer> g : graph.groups.entrySet())
      {
         String groupKey = "*" + g.getKey();
         UnmanagedHostElement element = new UnmanagedHostElement(getElementId(groupKey), String.format(i18n.tr("%d other hosts"), g.getValue()),
               i18n.tr("Double click to show all peers"), true, groupKey);
         placeElement(element, groupKey, g.getKey(), positions, newElements);
         page.addElement(element);
         page.addLink(new NetworkMapLink(page.createLinkId(), NetworkMapLink.NORMAL, getElementId(g.getKey()), element.getId()));
      }

      long maxBytes = 1;
      for(Edge e : graph.edges.values())
         maxBytes = Math.max(maxBytes, e.bytes);
      for(Edge e : graph.edges.values())
      {
         NetworkMapLink link = new NetworkMapLink(page.createLinkId(), formatTraffic(e), NetworkMapLink.NORMAL,
               getElementId(e.client), 0, getElementId(e.server), 0, "", "", null, 0);
         link.getConfig().setWidth(1 + (int)Math.round(7.0 * Math.log1p(e.bytes) / Math.log1p(maxBytes)));
         page.addLink(link);
      }

      // Force directed layout cannot separate elements at the same point, so a new map starts from
      // the root in the middle and peers on circles around the hosts that brought them
      boolean firstLayout = !layoutDone || !positions.containsKey(rootKey);
      if (firstLayout)
      {
         positions.clear();
         positions.put(rootKey, new Point(500, 350));
         NetworkMapElement rootElement = page.getElement(getElementId(rootKey), NetworkMapElement.class);
         if (rootElement != null)
            rootElement.setLocation(500, 350);
         newElements.remove(null);   // root is the only element without parent
      }
      placeNewElements(newElements, positions);
      mapPage = page;
      viewer.setInput(page);
      viewer.setLayoutAlgorithm(firstLayout ? LayoutAlgorithmFactory.create(MapLayoutAlgorithm.SPRING) : new ManualLayout(), true);
      layoutDone = true;
   }

   /**
    * Set known position of element, or register it for placement around its parent
    */
   private static void placeElement(NetworkMapElement element, String key, String parentKey, Map<String, Point> positions, Map<String, List<NetworkMapElement>> newElements)
   {
      Point p = positions.get(key);
      if (p != null)
      {
         element.setLocation(p.x, p.y);
      }
      else
      {
         List<NetworkMapElement> list = newElements.get(parentKey);
         if (list == null)
         {
            list = new ArrayList<>();
            newElements.put(parentKey, list);
         }
         list.add(element);
      }
   }

   /**
    * Place elements without known position on circles around their parents, parents first. Elements whose parent
    * has no position (host not reachable from the root anymore) are placed around the root.
    */
   private void placeNewElements(Map<String, List<NetworkMapElement>> newElements, Map<String, Point> positions)
   {
      Map<String, List<NetworkMapElement>> pending = new HashMap<>(newElements);
      while(!pending.isEmpty())
      {
         String parentKey = null;
         for(String key : pending.keySet())
         {
            if ((key != null) && positions.containsKey(key))
            {
               parentKey = key;
               break;
            }
         }
         List<NetworkMapElement> list;
         Point center;
         if (parentKey != null)
         {
            list = pending.remove(parentKey);
            center = positions.get(parentKey);
         }
         else
         {
            String key = pending.keySet().iterator().next();
            list = pending.remove(key);
            center = positions.get(rootKey);
            if (center == null)
               center = new Point(500, 350);
         }
         for(int i = 0; i < list.size(); i++)
         {
            double angle = 2 * Math.PI * i / list.size();
            NetworkMapElement e = list.get(i);
            e.setLocation(center.x + (int)(EXPANSION_RADIUS * Math.cos(angle)), center.y + (int)(EXPANSION_RADIUS * Math.sin(angle)));
            String key = elementKeys.get(e.getId());
            if (key != null)
               positions.put(key, new Point(e.getX(), e.getY()));
         }
      }
   }

   /**
    * Format edge label
    */
   private String formatTraffic(Edge e)
   {
      double bytes = e.bytes;
      String volume;
      if (bytes >= 1000000000.0)
         volume = String.format("%.1f GB", bytes / 1000000000.0);
      else if (bytes >= 1000000.0)
         volume = String.format("%.1f MB", bytes / 1000000.0);
      else if (bytes >= 1000.0)
         volume = String.format("%.1f KB", bytes / 1000.0);
      else
         volume = String.format("%d B", e.bytes);
      return String.format(i18n.tr("%s, %d flows"), volume, e.flows);
   }
}
