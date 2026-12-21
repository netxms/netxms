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
package org.netxms.nxmc.modules.traffic.widgets;

import java.net.InetAddress;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.ControlAdapter;
import org.eclipse.swt.events.ControlEvent;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.events.MouseListener;
import org.eclipse.swt.events.MouseTrackListener;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.GC;
import org.eclipse.swt.graphics.Path;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.RGB;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swt.widgets.Canvas;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.Table;
import org.netxms.client.TableRow;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.charts.api.ChartColor;
import org.netxms.nxmc.tools.ColorCache;
import org.netxms.nxmc.tools.WidgetHelper;
import org.xnap.commons.i18n.I18n;

/**
 * Conversations of an observation point drawn on a ring: local hosts on the left half, remote hosts on the
 * right half, one line per host pair. Line width shows volume, line colour the dominant application.
 */
public class TrafficConversationCircle extends Canvas
{
   private static final int MAX_LEGEND_APPLICATIONS = 8;
   private static final int DOT_RADIUS = 4;
   private static final int LABEL_GAP = 6;
   private static final int MAX_LABEL_WIDTH = 220;
   private static final int MARGIN = 8;
   private static final int DIMMED_ALPHA = 35;
   private static final int DENSE_ALPHA = 150;
   private static final int DENSE_CONVERSATION_COUNT = 300;
   private static final RGB RING_COLOR = new RGB(200, 210, 222);

   private final I18n i18n = LocalizationHelper.getI18n(TrafficConversationCircle.class);

   /**
    * Host on the ring
    */
   public static class Host
   {
      public final String key;
      public final String ip;
      public final String name;
      public final boolean local;
      public final long nodeId;
      public final String nodeName;
      public long bytesSent = 0;
      public long bytesReceived = 0;
      public int peers = 0;

      private String label;
      private String displayLabel;

      private byte[] address;
      private int x;
      private int y;
      private boolean leftSide;
      private Rectangle labelBounds = null;

      private Host(String key, String ip, String name, boolean local, long nodeId, String nodeName)
      {
         this.key = key;
         this.ip = ip;
         this.name = name;
         this.local = local;
         this.nodeId = nodeId;
         this.nodeName = nodeName;
         label = ((name != null) && !name.isEmpty()) ? name : ip;
         try
         {
            address = InetAddress.getByName(ip).getAddress();   // literal address, no name resolution
         }
         catch(Exception e)
         {
            address = new byte[0];
         }
      }

      /**
       * @return total bytes sent and received by this host in shown conversations
       */
      public long getTotalBytes()
      {
         return bytesSent + bytesReceived;
      }

      /**
       * @return label shown next to the host
       */
      public String getLabel()
      {
         return label;
      }
   }

   /**
    * Host pair
    */
   private static class Conversation
   {
      Host a;
      Host b;
      long bytesAtoB;
      long bytesBtoA;
      long flows;
      double throughput;
      String application;
      int[] points;   // sampled curve for hit testing

      long getTotalBytes()
      {
         return bytesAtoB + bytesBtoA;
      }
   }

   /**
    * Listener for changes of host selection (click on host)
    */
   public interface SelectionListener
   {
      void hostSelected(Host host);
   }

   /**
    * Listener for double click on host
    */
   public interface DoubleClickListener
   {
      void hostDoubleClicked(Host host);
   }

   private ColorCache colors;
   private List<Host> hosts = new ArrayList<>(0);
   private List<Conversation> conversations = new ArrayList<>(0);
   private Map<String, Color> applicationColors = new HashMap<>();
   private List<String> legendApplications = new ArrayList<>(0);
   private String message = null;
   private int totalHostCount = 0;
   private long totalBytes = 0;
   private long shownBytes = 0;
   private int hiddenHostCount = 0;
   private Host hoverHost = null;
   private Conversation hoverConversation = null;
   private Host selectedHost = null;
   private Host contextHost = null;
   private boolean layoutValid = false;
   private double minLogBytes = 0;
   private double maxLogBytes = 0;
   private int ringRadius = 0;
   private SelectionListener selectionListener = null;
   private DoubleClickListener doubleClickListener = null;

   /**
    * Create widget.
    *
    * @param parent parent composite
    * @param style widget style
    */
   public TrafficConversationCircle(Composite parent, int style)
   {
      super(parent, style | SWT.DOUBLE_BUFFERED);
      colors = new ColorCache(this);
      setBackground(getDisplay().getSystemColor(SWT.COLOR_LIST_BACKGROUND));

      addPaintListener((e) -> paint(e.gc));
      addControlListener(new ControlAdapter() {
         @Override
         public void controlResized(ControlEvent e)
         {
            layoutValid = false;
            redraw();
         }
      });

      addMouseListener(new MouseListener() {
         @Override
         public void mouseDown(MouseEvent e)
         {
            setToolTipText(null);   // tooltip would cover context menu
            Host host = findHost(e.x, e.y);
            if (e.button == 1)
            {
               setSelectedHost(host);
            }
            else if (e.button == 3)
            {
               contextHost = host;
            }
         }

         @Override
         public void mouseUp(MouseEvent e)
         {
         }

         @Override
         public void mouseDoubleClick(MouseEvent e)
         {
            Host host = findHost(e.x, e.y);
            if ((host != null) && (doubleClickListener != null))
               doubleClickListener.hostDoubleClicked(host);
         }
      });

      WidgetHelper.attachMouseTrackListener(this, new MouseTrackListener() {
         @Override
         public void mouseHover(MouseEvent e)
         {
            updateHover(e.x, e.y);
         }

         @Override
         public void mouseExit(MouseEvent e)
         {
            setHover(null, null);
         }

         @Override
         public void mouseEnter(MouseEvent e)
         {
         }
      });
      WidgetHelper.attachMouseMoveListener(this, (e) -> updateHover(e.x, e.y));
   }

   /**
    * Set data to show. Hosts are ranked by bytes over all conversations in the table; the top hosts that are
    * not hidden are shown, with conversations between them.
    *
    * @param table conversation table (columns HOST_A_*, HOST_B_*, BYTES_A_TO_B, BYTES_B_TO_A, FLOWS, THROUGHPUT, APPLICATION)
    * @param maxHosts maximum number of hosts to show
    * @param hiddenHosts keys of hosts hidden by user
    */
   public void setData(Table table, int maxHosts, Set<String> hiddenHosts)
   {
      message = null;

      Map<String, Host> allHosts = new HashMap<>();
      List<Conversation> allConversations = new ArrayList<>();
      int cAKey = table.getColumnIndex("HOST_A_KEY"), cAIp = table.getColumnIndex("HOST_A_IP"), cAName = table.getColumnIndex("HOST_A_NAME"),
            cALocal = table.getColumnIndex("HOST_A_LOCAL"), cANodeId = table.getColumnIndex("HOST_A_NODE_ID"), cANode = table.getColumnIndex("HOST_A_NODE");
      int cBKey = table.getColumnIndex("HOST_B_KEY"), cBIp = table.getColumnIndex("HOST_B_IP"), cBName = table.getColumnIndex("HOST_B_NAME"),
            cBLocal = table.getColumnIndex("HOST_B_LOCAL"), cBNodeId = table.getColumnIndex("HOST_B_NODE_ID"), cBNode = table.getColumnIndex("HOST_B_NODE");
      int cAtoB = table.getColumnIndex("BYTES_A_TO_B"), cBtoA = table.getColumnIndex("BYTES_B_TO_A"), cFlows = table.getColumnIndex("FLOWS"),
            cThroughput = table.getColumnIndex("THROUGHPUT"), cApplication = table.getColumnIndex("APPLICATION");
      if ((cAKey == -1) || (cBKey == -1) || (cAtoB == -1) || (cBtoA == -1))
      {
         clear(i18n.tr("Unexpected data format"));
         return;
      }

      totalBytes = 0;
      for(int i = 0; i < table.getRowCount(); i++)
      {
         TableRow row = table.getRow(i);
         Conversation c = new Conversation();
         c.a = getHost(allHosts, row, cAKey, cAIp, cAName, cALocal, cANodeId, cANode);
         c.b = getHost(allHosts, row, cBKey, cBIp, cBName, cBLocal, cBNodeId, cBNode);
         c.bytesAtoB = row.getValueAsLong(cAtoB);
         c.bytesBtoA = row.getValueAsLong(cBtoA);
         c.flows = (cFlows != -1) ? row.getValueAsLong(cFlows) : 0;
         c.throughput = (cThroughput != -1) ? row.getValueAsDouble(cThroughput) : 0;
         c.application = (cApplication != -1) ? row.getValue(cApplication) : "";
         allConversations.add(c);
         totalBytes += c.getTotalBytes();

         c.a.bytesSent += c.bytesAtoB;
         c.a.bytesReceived += c.bytesBtoA;
         c.b.bytesSent += c.bytesBtoA;
         c.b.bytesReceived += c.bytesAtoB;
      }
      totalHostCount = allHosts.size();

      // Select top hosts among not hidden
      List<Host> candidates = new ArrayList<>(allHosts.size());
      hiddenHostCount = 0;
      for(Host h : allHosts.values())
      {
         if (hiddenHosts.contains(h.key))
            hiddenHostCount++;
         else
            candidates.add(h);
      }
      candidates.sort((h1, h2) -> Long.compare(h2.getTotalBytes(), h1.getTotalBytes()));
      Set<Host> shown = new HashSet<>(candidates.subList(0, Math.min(maxHosts, candidates.size())));

      // Conversations between shown hosts; per-host counters are recalculated for shown conversations only
      for(Host h : shown)
      {
         h.bytesSent = 0;
         h.bytesReceived = 0;
         h.peers = 0;
      }
      List<Conversation> shownConversations = new ArrayList<>();
      Map<String, Long> applicationBytes = new HashMap<>();
      shownBytes = 0;
      for(Conversation c : allConversations)
      {
         if (!shown.contains(c.a) || !shown.contains(c.b))
            continue;
         shownConversations.add(c);
         shownBytes += c.getTotalBytes();
         c.a.bytesSent += c.bytesAtoB;
         c.a.bytesReceived += c.bytesBtoA;
         c.a.peers++;
         c.b.bytesSent += c.bytesBtoA;
         c.b.bytesReceived += c.bytesAtoB;
         c.b.peers++;
         applicationBytes.merge(c.application, c.getTotalBytes(), Long::sum);
      }

      // Hosts without shown conversations (all their peers are hidden or not in top N) are not drawn
      hosts = new ArrayList<>(shown.size());
      Map<String, Integer> labelCount = new HashMap<>();
      for(Host h : shown)
      {
         if (h.peers > 0)
         {
            hosts.add(h);
            labelCount.merge(h.label, 1, Integer::sum);
         }
      }
      // Different hosts with same name (ntopng labels are not unique) are told apart by address
      for(Host h : hosts)
      {
         if ((labelCount.get(h.label) > 1) && !h.label.equals(h.ip))
            h.label = h.label + " (" + h.ip + ")";
      }

      // Smallest conversations first, so that large ones are drawn on top
      shownConversations.sort((c1, c2) -> Long.compare(c1.getTotalBytes(), c2.getTotalBytes()));
      conversations = shownConversations;
      if (!conversations.isEmpty())
      {
         minLogBytes = Math.log1p(conversations.get(0).getTotalBytes());
         maxLogBytes = Math.log1p(conversations.get(conversations.size() - 1).getTotalBytes());
      }

      legendApplications = new ArrayList<>(applicationBytes.keySet());
      legendApplications.remove("");
      legendApplications.sort((a1, a2) -> Long.compare(applicationBytes.get(a2), applicationBytes.get(a1)));
      if (legendApplications.size() > MAX_LEGEND_APPLICATIONS)
         legendApplications = new ArrayList<>(legendApplications.subList(0, MAX_LEGEND_APPLICATIONS));
      applicationColors.clear();
      for(int i = 0; i < legendApplications.size(); i++)
         applicationColors.put(legendApplications.get(i), colors.create(ChartColor.getDefaultColor(i).getRGBObject()));

      // Keep selection and hover on hosts that are still shown (host objects are recreated on every update)
      selectedHost = findHostByKey(selectedHost);
      hoverHost = findHostByKey(hoverHost);
      hoverConversation = null;
      contextHost = null;

      if (conversations.isEmpty())
         message = i18n.tr("No active conversations");

      layoutValid = false;
      redraw();
      if (selectionListener != null)
         selectionListener.hostSelected(selectedHost);
   }

   /**
    * Remove all data and show given message instead.
    *
    * @param message message to show (can be null)
    */
   public void clear(String message)
   {
      this.message = message;
      hosts = new ArrayList<>(0);
      conversations = new ArrayList<>(0);
      legendApplications = new ArrayList<>(0);
      totalHostCount = 0;
      hiddenHostCount = 0;
      totalBytes = 0;
      shownBytes = 0;
      hoverHost = null;
      hoverConversation = null;
      contextHost = null;
      layoutValid = false;
      redraw();
      if (selectedHost != null)
      {
         selectedHost = null;
         if (selectionListener != null)
            selectionListener.hostSelected(null);
      }
   }

   /**
    * Get host object for table row, creating it if needed.
    */
   private static Host getHost(Map<String, Host> hosts, TableRow row, int cKey, int cIp, int cName, int cLocal, int cNodeId, int cNode)
   {
      String key = row.getValue(cKey);
      Host h = hosts.get(key);
      if (h == null)
      {
         String ip = (cIp != -1) ? row.getValue(cIp) : key.replaceFirst("@.*$", "");
         h = new Host(key, ip, (cName != -1) ? row.getValue(cName) : "", (cLocal != -1) && (row.getValueAsInteger(cLocal) != 0),
               (cNodeId != -1) ? row.getValueAsLong(cNodeId) : 0, (cNode != -1) ? row.getValue(cNode) : "");
         hosts.put(key, h);
      }
      return h;
   }

   /**
    * Find shown host with same key as given host.
    */
   private Host findHostByKey(Host host)
   {
      if (host == null)
         return null;
      for(Host h : hosts)
         if (h.key.equals(host.key))
            return h;
      return null;
   }

   /**
    * Compute positions of hosts, labels and conversation curves for current size.
    */
   private void computeLayout(GC gc)
   {
      layoutValid = true;
      Rectangle area = getCircleArea(gc);

      List<Host> left = new ArrayList<>();
      List<Host> right = new ArrayList<>();
      for(Host h : hosts)
      {
         if (h.local)
            left.add(h);
         else
            right.add(h);
      }
      // All hosts on one side would leave half of the ring empty
      if (left.isEmpty() || right.isEmpty())
      {
         List<Host> all = left.isEmpty() ? right : left;
         all.sort((h1, h2) -> compareAddresses(h1.address, h2.address));
         int half = (all.size() + 1) / 2;
         left = new ArrayList<>(all.subList(0, half));
         right = new ArrayList<>(all.subList(half, all.size()));
      }
      else
      {
         left.sort((h1, h2) -> compareAddresses(h1.address, h2.address));
         right.sort((h1, h2) -> compareAddresses(h1.address, h2.address));
      }

      int labelWidth = 0;
      for(Host h : hosts)
      {
         h.displayLabel = shortenText(gc, h.getLabel(), MAX_LABEL_WIDTH);
         labelWidth = Math.max(labelWidth, gc.textExtent(h.displayLabel).x);
      }
      int textHeight = gc.getFontMetrics().getHeight();

      int radius = Math.max(20, Math.min((area.width - 2 * (labelWidth + LABEL_GAP + DOT_RADIUS)) / 2, area.height / 2 - textHeight / 2));
      int cx = area.x + area.width / 2;
      int cy = area.y + area.height / 2;
      ringRadius = radius;

      placeSide(left, true, cx, cy, radius, textHeight, gc);
      placeSide(right, false, cx, cy, radius, textHeight, gc);

      for(Conversation c : conversations)
         c.points = sampleCurve(c.a.x, c.a.y, c.b.x, c.b.y, cx, cy);
   }

   /**
    * Place hosts of one half of the ring. Hosts are spaced evenly in height, so that labels are evenly spaced
    * too. When not all labels fit, labels of the busiest hosts are shown.
    */
   private void placeSide(List<Host> side, boolean leftSide, int cx, int cy, int radius, int textHeight, GC gc)
   {
      int count = side.size();
      for(int i = 0; i < count; i++)
      {
         Host h = side.get(i);
         double dy = radius * 0.96 * (-1.0 + (2.0 * i + 1.0) / count);   // gap where the halves meet
         double dx = Math.sqrt(Math.max(0, (double)radius * radius - dy * dy));
         h.x = (int)Math.round(leftSide ? cx - dx : cx + dx);
         h.y = (int)Math.round(cy + dy);
         h.leftSide = leftSide;
         h.labelBounds = null;
      }

      List<Host> byVolume = new ArrayList<>(side);
      byVolume.sort((h1, h2) -> Long.compare(h2.getTotalBytes(), h1.getTotalBytes()));
      List<Rectangle> placed = new ArrayList<>();
      for(Host h : byVolume)
      {
         int width = gc.textExtent(h.displayLabel).x;
         Rectangle r = new Rectangle(leftSide ? h.x - DOT_RADIUS - LABEL_GAP - width : h.x + DOT_RADIUS + LABEL_GAP, h.y - textHeight / 2, width, textHeight);
         boolean overlaps = false;
         for(Rectangle p : placed)
         {
            if (p.intersects(r))
            {
               overlaps = true;
               break;
            }
         }
         if (!overlaps)
         {
            placed.add(r);
            h.labelBounds = r;
         }
      }
   }

   /**
    * Shorten text with ellipsis to fit given width.
    */
   private static String shortenText(GC gc, String text, int width)
   {
      if (gc.textExtent(text).x <= width)
         return text;
      int len = text.length();
      while((len > 1) && (gc.textExtent(text.substring(0, len) + "\u2026").x > width))
         len--;
      return text.substring(0, len) + "\u2026";
   }

   /**
    * Compare addresses (IPv4 before IPv6, then byte by byte).
    */
   private static int compareAddresses(byte[] a1, byte[] a2)
   {
      if (a1.length != a2.length)
         return Integer.compare(a1.length, a2.length);
      for(int i = 0; i < a1.length; i++)
      {
         int d = Integer.compare(a1[i] & 0xFF, a2[i] & 0xFF);
         if (d != 0)
            return d;
      }
      return 0;
   }

   /**
    * Sample quadratic curve between two hosts bent towards the centre (for hit testing).
    */
   private static int[] sampleCurve(int x1, int y1, int x2, int y2, int cx, int cy)
   {
      int[] ctrl = getControlPoint(x1, y1, x2, y2, cx, cy);
      int steps = 16;
      int[] points = new int[(steps + 1) * 2];
      for(int i = 0; i <= steps; i++)
      {
         double t = (double)i / steps;
         double u = 1 - t;
         points[i * 2] = (int)Math.round(u * u * x1 + 2 * u * t * ctrl[0] + t * t * x2);
         points[i * 2 + 1] = (int)Math.round(u * u * y1 + 2 * u * t * ctrl[1] + t * t * y2);
      }
      return points;
   }

   /**
    * Control point of conversation curve: middle of the chord pulled to the centre of the ring.
    */
   private static int[] getControlPoint(int x1, int y1, int x2, int y2, int cx, int cy)
   {
      double mx = (x1 + x2) / 2.0;
      double my = (y1 + y2) / 2.0;
      return new int[] { (int)Math.round(cx + (mx - cx) * 0.25), (int)Math.round(cy + (my - cy) * 0.25) };
   }

   /**
    * Get area for the ring (client area without margins and legend).
    */
   private Rectangle getCircleArea(GC gc)
   {
      Rectangle ca = getClientArea();
      int legendHeight = legendApplications.isEmpty() ? 0 : getLegendHeight(gc, ca.width - 2 * MARGIN) + MARGIN;
      return new Rectangle(ca.x + MARGIN, ca.y + MARGIN, Math.max(0, ca.width - 2 * MARGIN), Math.max(0, ca.height - 2 * MARGIN - legendHeight));
   }

   /**
    * Calculate legend height for given width.
    */
   private int getLegendHeight(GC gc, int width)
   {
      int lineHeight = gc.getFontMetrics().getHeight();
      int x = 0;
      int lines = 1;
      for(String name : getLegendItems())
      {
         int itemWidth = lineHeight + 4 + gc.textExtent(name).x + 16;
         if ((x > 0) && (x + itemWidth > width))
         {
            lines++;
            x = 0;
         }
         x += itemWidth;
      }
      return lines * lineHeight + (lines - 1) * 4;
   }

   /**
    * Get legend item names (applications with own colour and "Other" when some conversations are drawn grey).
    */
   private List<String> getLegendItems()
   {
      List<String> items = new ArrayList<>(legendApplications);
      for(Conversation c : conversations)
      {
         if (!applicationColors.containsKey(c.application))
         {
            items.add(i18n.tr("Other"));
            break;
         }
      }
      return items;
   }

   /**
    * Paint widget.
    */
   private void paint(GC gc)
   {
      gc.setAntialias(SWT.ON);
      gc.setTextAntialias(SWT.ON);
      Rectangle ca = getClientArea();

      if (message != null)
      {
         Point size = gc.textExtent(message);
         gc.setForeground(getDisplay().getSystemColor(SWT.COLOR_WIDGET_FOREGROUND));
         gc.drawText(message, ca.x + (ca.width - size.x) / 2, ca.y + (ca.height - size.y) / 2, true);
         return;
      }
      if (hosts.isEmpty())
         return;

      if (!layoutValid)
         computeLayout(gc);

      Host focusHost = (hoverHost != null) ? hoverHost : selectedHost;
      boolean focus = (focusHost != null) || (hoverConversation != null);
      Color otherColor = colors.create(160, 160, 160);
      int normalAlpha = (conversations.size() > DENSE_CONVERSATION_COUNT) ? DENSE_ALPHA : 255;

      Rectangle area = getCircleArea(gc);
      int cx = area.x + area.width / 2;
      int cy = area.y + area.height / 2;
      // Ring on which hosts are placed
      gc.setForeground(colors.create(RING_COLOR));
      gc.setLineWidth(1);
      gc.drawOval(cx - ringRadius, cy - ringRadius, 2 * ringRadius, 2 * ringRadius);

      gc.setLineCap(SWT.CAP_ROUND);

      // Dimmed conversations first, then focused ones on top
      for(int pass = 0; pass < (focus ? 2 : 1); pass++)
      {
         for(Conversation c : conversations)
         {
            boolean focused = (c == hoverConversation) || (c.a == focusHost) || (c.b == focusHost);
            if (focus && ((pass == 0) == focused))
               continue;
            Color color = applicationColors.get(c.application);
            gc.setForeground((color != null) ? color : otherColor);
            gc.setAlpha(focus ? (focused ? 255 : DIMMED_ALPHA) : normalAlpha);
            gc.setLineWidth(getLineWidth(c));
            int[] ctrl = getControlPoint(c.a.x, c.a.y, c.b.x, c.b.y, cx, cy);
            Path path = new Path(getDisplay());
            path.moveTo(c.a.x, c.a.y);
            path.quadTo(ctrl[0], ctrl[1], c.b.x, c.b.y);
            gc.drawPath(path);
            path.dispose();
         }
      }
      gc.setAlpha(255);
      gc.setLineWidth(1);

      // Hosts and labels
      Color matchedColor = colors.create(new RGB(32, 96, 168));
      Color textColor = getDisplay().getSystemColor(SWT.COLOR_LIST_FOREGROUND);
      Color dimmedTextColor = colors.create(170, 170, 170);
      Color selectionColor = getDisplay().getSystemColor(SWT.COLOR_LIST_SELECTION);
      Color selectionTextColor = getDisplay().getSystemColor(SWT.COLOR_LIST_SELECTION_TEXT);
      Set<Host> focusPeers = new HashSet<>();
      if (focusHost != null)
      {
         for(Conversation c : conversations)
         {
            if (c.a == focusHost)
               focusPeers.add(c.b);
            else if (c.b == focusHost)
               focusPeers.add(c.a);
         }
      }
      else if (hoverConversation != null)
      {
         focusPeers.add(hoverConversation.a);
         focusPeers.add(hoverConversation.b);
      }

      for(Host h : hosts)
      {
         gc.setBackground((h.nodeId != 0) ? matchedColor : otherColor);
         gc.fillOval(h.x - DOT_RADIUS, h.y - DOT_RADIUS, DOT_RADIUS * 2, DOT_RADIUS * 2);

         // Hosts related to focused host or conversation are labelled even if their label does not fit
         boolean related = (h == focusHost) || focusPeers.contains(h);
         Rectangle r = h.labelBounds;
         if ((r == null) && !related)
            continue;
         String label = h.displayLabel;
         int width = gc.textExtent(label).x;
         if (r == null)
         {
            int textHeight = gc.getFontMetrics().getHeight();
            r = new Rectangle(h.leftSide ? h.x - DOT_RADIUS - LABEL_GAP - width : h.x + DOT_RADIUS + LABEL_GAP, h.y - textHeight / 2, width, textHeight);
         }
         if (h == focusHost)
         {
            gc.setBackground(selectionColor);
            gc.fillRectangle(r.x - 2, r.y, r.width + 4, r.height);
            gc.setForeground(selectionTextColor);
         }
         else
         {
            gc.setForeground((focus && !related) ? dimmedTextColor : textColor);
         }
         gc.drawText(label, r.x, r.y, true);
      }

      paintLegend(gc, ca, otherColor, textColor);
   }

   /**
    * Paint legend at the bottom of the widget.
    */
   private void paintLegend(GC gc, Rectangle ca, Color otherColor, Color textColor)
   {
      List<String> items = getLegendItems();
      if (items.isEmpty())
         return;

      int width = ca.width - 2 * MARGIN;
      int lineHeight = gc.getFontMetrics().getHeight();
      int x = 0;
      int y = ca.y + ca.height - MARGIN - getLegendHeight(gc, width);
      for(String name : items)
      {
         int itemWidth = lineHeight + 4 + gc.textExtent(name).x + 16;
         if ((x > 0) && (x + itemWidth > width))
         {
            x = 0;
            y += lineHeight + 4;
         }
         Color color = applicationColors.get(name);
         gc.setBackground((color != null) ? color : otherColor);
         gc.fillRectangle(ca.x + MARGIN + x, y + 2, lineHeight - 4, lineHeight - 4);
         gc.setForeground(textColor);
         gc.drawText(name, ca.x + MARGIN + x + lineHeight, y, true);
         x += itemWidth;
      }
   }

   /**
    * Line width for conversation: from 1 pixel to 8 pixels (4 pixels when there are many conversations) on
    * logarithmic scale between smallest and largest shown conversation.
    */
   private int getLineWidth(Conversation c)
   {
      int maxWidth = (conversations.size() > DENSE_CONVERSATION_COUNT) ? 4 : 8;
      if (maxLogBytes <= minLogBytes)
         return maxWidth / 2;
      return 1 + (int)Math.round((maxWidth - 1) * (Math.log1p(c.getTotalBytes()) - minLogBytes) / (maxLogBytes - minLogBytes));
   }

   /**
    * Find host at given point (dot or label).
    *
    * @param x X coordinate
    * @param y Y coordinate
    * @return host at given point or null
    */
   public Host findHost(int x, int y)
   {
      if (!layoutValid)
         return null;
      for(Host h : hosts)
      {
         if ((Math.abs(h.x - x) <= DOT_RADIUS + 2) && (Math.abs(h.y - y) <= DOT_RADIUS + 2))
            return h;
         if ((h.labelBounds != null) && h.labelBounds.contains(x, y))
            return h;
      }
      return null;
   }

   /**
    * Find conversation at given point. Largest conversations are checked first.
    */
   private Conversation findConversation(int x, int y)
   {
      if (!layoutValid)
         return null;
      for(int i = conversations.size() - 1; i >= 0; i--)
      {
         Conversation c = conversations.get(i);
         if ((selectedHost != null) && (c.a != selectedHost) && (c.b != selectedHost))
            continue;   // dimmed lines of other hosts are not hit while a host is selected
         double tolerance = Math.max(3, getLineWidth(c) / 2.0 + 2);
         int[] p = c.points;
         for(int j = 0; j + 3 < p.length; j += 2)
         {
            if (distanceToSegment(x, y, p[j], p[j + 1], p[j + 2], p[j + 3]) <= tolerance)
               return c;
         }
      }
      return null;
   }

   /**
    * Distance from point to segment.
    */
   private static double distanceToSegment(int px, int py, int x1, int y1, int x2, int y2)
   {
      double dx = x2 - x1;
      double dy = y2 - y1;
      double len2 = dx * dx + dy * dy;
      double t = (len2 > 0) ? Math.max(0, Math.min(1, ((px - x1) * dx + (py - y1) * dy) / len2)) : 0;
      double ex = x1 + t * dx - px;
      double ey = y1 + t * dy - py;
      return Math.sqrt(ex * ex + ey * ey);
   }

   /**
    * Update hover state for mouse position.
    */
   private void updateHover(int x, int y)
   {
      Host host = findHost(x, y);
      setHover(host, (host == null) ? findConversation(x, y) : null);
   }

   /**
    * Set hovered host or conversation.
    */
   private void setHover(Host host, Conversation conversation)
   {
      if ((host == hoverHost) && (conversation == hoverConversation))
         return;
      hoverHost = host;
      hoverConversation = conversation;
      if (host != null)
         setToolTipText(getHostDescription(host));
      else if (conversation != null)
         setToolTipText(getConversationDescription(conversation));
      else
         setToolTipText(null);
      redraw();
   }

   /**
    * Set selected host (null to clear selection).
    *
    * @param host host to select or null
    */
   private void setSelectedHost(Host host)
   {
      if (host == selectedHost)
         return;
      selectedHost = host;
      redraw();
      if (selectionListener != null)
         selectionListener.hostSelected(host);
   }

   /**
    * Get description of host (for tooltip and information line).
    *
    * @param host host
    * @return description
    */
   public String getHostDescription(Host host)
   {
      StringBuilder sb = new StringBuilder(host.getLabel());
      if (!host.ip.equals(host.getLabel()))
         sb.append(" (").append(host.ip).append(")");
      if (host.nodeId != 0)
         sb.append("\n").append(i18n.tr("Node: {0}", host.nodeName));
      sb.append("\n").append(host.local ? i18n.tr("Local host") : i18n.tr("Remote host"));
      sb.append("\n").append(i18n.trn("{0} peer", "{0} peers", host.peers, host.peers));
      sb.append("\n").append(i18n.tr("Sent: {0}, received: {1}", formatBytes(host.bytesSent), formatBytes(host.bytesReceived)));
      return sb.toString();
   }

   /**
    * Get description of conversation (for tooltip).
    */
   private String getConversationDescription(Conversation c)
   {
      StringBuilder sb = new StringBuilder();
      sb.append(c.a.getLabel()).append(" \u2192 ").append(c.b.getLabel()).append(": ").append(formatBytes(c.bytesAtoB));
      sb.append("\n").append(c.b.getLabel()).append(" \u2192 ").append(c.a.getLabel()).append(": ").append(formatBytes(c.bytesBtoA));
      sb.append("\n").append(i18n.trn("{0} flow", "{0} flows", c.flows, c.flows));
      sb.append(", ").append(formatThroughput(c.throughput));
      if ((c.application != null) && !c.application.isEmpty())
         sb.append("\n").append(i18n.tr("Application: {0}", c.application));
      return sb.toString();
   }

   /**
    * Format byte count.
    */
   private static String formatBytes(long bytes)
   {
      if (bytes >= 1000000000L)
         return String.format("%.1f GB", bytes / 1000000000.0);
      if (bytes >= 1000000L)
         return String.format("%.1f MB", bytes / 1000000.0);
      if (bytes >= 1000L)
         return String.format("%.1f KB", bytes / 1000.0);
      return Long.toString(bytes) + " B";
   }

   /**
    * Format throughput in bits per second.
    */
   private static String formatThroughput(double bps)
   {
      if (bps >= 1000000000.0)
         return String.format("%.1f Gbps", bps / 1000000000.0);
      if (bps >= 1000000.0)
         return String.format("%.1f Mbps", bps / 1000000.0);
      if (bps >= 1000.0)
         return String.format("%.1f Kbps", bps / 1000.0);
      return String.format("%.0f bps", bps);
   }

   /**
    * @return host selected by click, or null
    */
   public Host getSelectedHost()
   {
      return selectedHost;
   }

   /**
    * @return host under cursor at last right click (for context menu), or null
    */
   public Host getContextHost()
   {
      return contextHost;
   }

   /**
    * @return number of distinct hosts in data (shown, not shown and hidden)
    */
   public int getTotalHostCount()
   {
      return totalHostCount;
   }

   /**
    * @return number of shown hosts
    */
   public int getShownHostCount()
   {
      return hosts.size();
   }

   /**
    * @return number of hosts in data that are hidden by user
    */
   public int getHiddenHostCount()
   {
      return hiddenHostCount;
   }

   /**
    * @return share of shown conversations in bytes of all conversations in data, in percents
    */
   public double getShownTrafficShare()
   {
      return (totalBytes > 0) ? shownBytes * 100.0 / totalBytes : 0;
   }

   /**
    * @param listener listener for host selection changes
    */
   public void setSelectionListener(SelectionListener listener)
   {
      selectionListener = listener;
   }

   /**
    * @param listener listener for double click on host
    */
   public void setDoubleClickListener(DoubleClickListener listener)
   {
      doubleClickListener = listener;
   }
}
