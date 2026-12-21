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
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.Table;
import org.netxms.client.TableRow;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.ObservationPoint;
import org.netxms.client.objects.TrafficObserver;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.base.views.View;
import org.netxms.nxmc.base.widgets.Section;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.charts.api.ChartType;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.modules.traffic.widgets.TrafficBreakdownChart;
import org.netxms.nxmc.modules.traffic.widgets.TrafficHistoryChart;
import org.netxms.nxmc.modules.traffic.widgets.TrafficQueryTable;
import org.netxms.nxmc.modules.traffic.widgets.TrafficStatTiles;
import org.netxms.nxmc.resources.ResourceManager;
import org.netxms.nxmc.resources.ThemeEngine;
import org.xnap.commons.i18n.I18n;

/**
 * "Traffic" view for observation point objects: live stat header, throughput history, L7 breakdown
 * and top talkers (chart and table), and active hosts, served through the traffic connector.
 * Selecting an application adds its history to the throughput chart.
 */
public class ObservationPointView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(ObservationPointView.class);

   /**
    * Spacing between cards and around view content (same as in dashboards)
    */
   static final int SPACING = 8;

   private static final String[] STAT_METRICS = { "ThroughputIn", "ThroughputOut", "ActiveHosts", "ActiveFlows", "Drops", "TcpRetransmits" };

   private TrafficStatTiles statTiles;
   private TrafficHistoryChart historyChart;
   private TrafficQueryTable activeHostsTable;
   private TrafficBreakdownChart l7Chart;
   private TrafficQueryTable l7Table;
   private TrafficBreakdownChart topTalkersChart;
   private TrafficQueryTable topTalkersTable;
   private String selectedApplication = null;
   private long historyPointId = 0;

   /**
    * Create view
    */
   public ObservationPointView()
   {
      super(LocalizationHelper.getI18n(ObservationPointView.class).tr("Traffic"),
            ResourceManager.getImageDescriptor("icons/object-views/performance.png"), "objects.observation-point-traffic", false);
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
      return 30;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return (context instanceof ObservationPoint);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#createContent(org.eclipse.swt.widgets.Composite)
    */
   @Override
   protected void createContent(Composite parent)
   {
      parent.setBackground(ThemeEngine.getBackgroundColor("Dashboard"));
      GridLayout layout = new GridLayout();
      layout.marginWidth = SPACING;
      layout.marginHeight = SPACING;
      layout.verticalSpacing = SPACING;
      parent.setLayout(layout);

      statTiles = new TrafficStatTiles(parent, SPACING, new String[] {
            i18n.tr("Throughput (in)"),
            i18n.tr("Throughput (out)"),
            i18n.tr("Active hosts"),
            i18n.tr("Active flows"),
            i18n.tr("Drops"),
            i18n.tr("TCP retransmits")
      });
      statTiles.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));

      SashForm content = createSashForm(parent, SWT.VERTICAL);
      content.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      Section historyCard = createCard(content, i18n.tr("Throughput history"));
      historyChart = new TrafficHistoryChart(historyCard.getClient(), SWT.NONE, this);
      historyChart.setNoDataMessage(i18n.tr("No history available. Traffic analyzer keeps no timeseries for this observation point, and there are no DCIs ThroughputIn and ThroughputOut on it."));

      SashForm breakdown = createSashForm(content, SWT.HORIZONTAL);

      Section l7Card = createCard(breakdown, i18n.tr("Application breakdown"));
      SashForm l7Area = new SashForm(l7Card.getClient(), SWT.VERTICAL);
      l7Area.setBackground(l7Card.getBackground());
      l7Chart = new TrafficBreakdownChart(l7Area, SWT.NONE, ChartType.BAR, "APPLICATION", new String[] { "BYTES_SENT", "BYTES_RCVD" }, 10);
      l7Table = new TrafficQueryTable(l7Area, SWT.NONE, this, "PointL7", i18n.tr("Reading application breakdown"),
            () -> queryPointTable("L7Breakdown", TrafficObserver.CAP_POINT_L7));
      l7Table.setNoDataMessage(i18n.tr("Not supported by traffic analyzer"));
      l7Table.setSortColumn("BYTES_RCVD", SWT.DOWN);
      l7Table.getViewer().addSelectionChangedListener((event) -> {
         IStructuredSelection selection = (IStructuredSelection)event.getSelection();
         // Rows are replaced on every table refresh, which transiently empties the selection;
         // the selected application is kept and re-selected after the refresh
         if (!(selection.getFirstElement() instanceof TableRow))
            return;
         String application = getApplication((TableRow)selection.getFirstElement());
         if ((application != null) && !application.equals(selectedApplication))
         {
            selectedApplication = application;
            refreshHistory();
         }
      });
      l7Area.setWeights(new int[] { 50, 50 });

      Section topTalkersCard = createCard(breakdown, i18n.tr("Top talkers"));
      SashForm topTalkersArea = new SashForm(topTalkersCard.getClient(), SWT.VERTICAL);
      topTalkersArea.setBackground(topTalkersCard.getBackground());
      topTalkersChart = new TrafficBreakdownChart(topTalkersArea, SWT.NONE, ChartType.BAR, "HOST", new String[] { "BYTES" }, 10);
      topTalkersTable = new TrafficQueryTable(topTalkersArea, SWT.NONE, this, "TopTalkers", i18n.tr("Reading top talkers"),
            () -> queryPointTable("TopTalkers", TrafficObserver.CAP_POINT_TOP_TALKERS));
      topTalkersTable.setNoDataMessage(i18n.tr("Not supported by traffic analyzer"));
      topTalkersTable.setSortColumn("BYTES", SWT.DOWN);
      topTalkersTable.setObjectResolver((data, row) -> {
         int column = data.getColumnIndex("NODE_ID");
         return (column != -1) ? row.getValueAsLong(column) : 0;
      });
      topTalkersArea.setWeights(new int[] { 50, 50 });

      Section activeHostsCard = createCard(content, i18n.tr("Active hosts"));
      activeHostsTable = new TrafficQueryTable(activeHostsCard.getClient(), SWT.NONE, this, "ActiveHosts", i18n.tr("Reading active host list"),
            () -> (getObject() != null) ? session.getActiveTrafficHosts(getObjectId()) : null);
      activeHostsTable.setObjectResolver((data, row) -> {
         int column = data.getColumnIndex("NODE_ID");
         return (column != -1) ? row.getValueAsLong(column) : 0;
      });

      content.setWeights(new int[] { 30, 40, 30 });
   }

   /**
    * Create sash form for placing cards, with dashboard background between them.
    *
    * @param parent parent composite
    * @param style sash form style
    * @return new sash form
    */
   static SashForm createSashForm(Composite parent, int style)
   {
      SashForm sashForm = new SashForm(parent, style);
      sashForm.setBackground(parent.getBackground());
      sashForm.setSashWidth(SPACING);
      return sashForm;
   }

   /**
    * Create card with client area background matching card background.
    *
    * @param parent parent composite
    * @param title card title
    * @return new card
    */
   static Section createCard(Composite parent, String title)
   {
      Section card = new Section(parent, title, false);
      card.getClient().setBackground(card.getBackground());
      return card;
   }

   /**
    * Get application name from L7 table row.
    *
    * @param row table row
    * @return application name or null
    */
   private String getApplication(TableRow row)
   {
      Table data = l7Table.getCurrentData();
      int column = (data != null) ? data.getColumnIndex("APPLICATION") : -1;
      return (column != -1) ? row.getValue(column) : null;
   }

   /**
    * Re-select selected application after L7 table refresh, or forget it if it is not in the table anymore
    */
   private void restoreApplicationSelection()
   {
      if (selectedApplication == null)
         return;
      Table data = l7Table.getCurrentData();
      if (data != null)
      {
         for(int i = 0; i < data.getRowCount(); i++)
         {
            TableRow row = data.getRow(i);
            if (selectedApplication.equals(getApplication(row)))
            {
               l7Table.getViewer().setSelection(new StructuredSelection(row), true);
               return;
            }
         }
      }
      selectedApplication = null;
      refreshHistory();
   }

   /**
    * Refresh throughput history chart (with history of selected application, if any)
    */
   private void refreshHistory()
   {
      ObservationPoint point = (ObservationPoint)getObject();
      if (point == null)
         return;
      if (point.getObjectId() != historyPointId)
      {
         selectedApplication = null;   // application selection belongs to the previous point
         historyPointId = point.getObjectId();
      }
      AbstractObject observer = session.findObjectById(point.getObserverId());
      boolean analyzerHistory = (observer instanceof TrafficObserver) && ((TrafficObserver)observer).hasCapability(TrafficObserver.CAP_HISTORICAL_TIMESERIES);

      List<TrafficHistoryChart.Series> series = new ArrayList<>(3);
      series.add(new TrafficHistoryChart.Series(i18n.tr("In"), "ThroughputIn", "ThroughputIn"));
      series.add(new TrafficHistoryChart.Series(i18n.tr("Out"), "ThroughputOut", "ThroughputOut"));
      if (selectedApplication != null)
         series.add(new TrafficHistoryChart.Series(selectedApplication, "L7:" + selectedApplication, "L7Breakdown", selectedApplication));
      historyChart.setSeries(point.getObjectId(), null, analyzerHistory, series);
      historyChart.refresh();
   }

   /**
    * Query point-level table if the owning observer's backend has the required capability.
    *
    * @param name table metric name
    * @param requiredCapability required backend capability
    * @return table or null if not available
    * @throws Exception on query failure
    */
   private Table queryPointTable(String name, long requiredCapability) throws Exception
   {
      ObservationPoint point = (ObservationPoint)getObject();
      if (point == null)
         return null;
      AbstractObject observer = session.findObjectById(point.getObserverId());
      if ((observer instanceof TrafficObserver) && !((TrafficObserver)observer).hasCapability(requiredCapability))
         return null;
      return session.queryTable(point.getObjectId(), DataOrigin.TRAFFIC_OBSERVER, name);
   }

   /**
    * Format throughput value in bps for display.
    *
    * @param value raw metric value
    * @param i18n localization helper of calling view
    * @return formatted text
    */
   static String formatThroughput(String value, I18n i18n)
   {
      try
      {
         double bps = Double.parseDouble(value);
         if (bps >= 1000000000.0)
            return String.format(i18n.tr("%.1f Gbps"), bps / 1000000000.0);
         if (bps >= 1000000.0)
            return String.format(i18n.tr("%.1f Mbps"), bps / 1000000.0);
         if (bps >= 1000.0)
            return String.format(i18n.tr("%.1f Kbps"), bps / 1000.0);
         return String.format(i18n.tr("%.0f bps"), bps);
      }
      catch(NumberFormatException e)
      {
         return value;
      }
   }

   /**
    * Refresh live stat header in background
    */
   private void refreshStats()
   {
      final long objectId = getObjectId();
      if (objectId == 0)
         return;

      new Job(i18n.tr("Reading observation point statistics"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final String[] values = new String[STAT_METRICS.length];
            for(int i = 0; i < STAT_METRICS.length; i++)
            {
               try
               {
                  values[i] = session.queryMetric(objectId, DataOrigin.TRAFFIC_OBSERVER, STAT_METRICS[i]);
               }
               catch(Exception e)
               {
                  values[i] = null;
               }
            }
            runInUIThread(() -> {
               if (statTiles.isDisposed() || (getObjectId() != objectId))
                  return;
               for(int i = 0; i < STAT_METRICS.length; i++)
               {
                  if ((values[i] != null) && STAT_METRICS[i].startsWith("Throughput"))
                     statTiles.setValue(i, formatThroughput(values[i], i18n));
                  else
                     statTiles.setValue(i, values[i]);
               }
               statTiles.layout(true, true);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read observation point statistics");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      refreshStats();
      refreshHistory();
      activeHostsTable.refresh(null);
      l7Table.refresh(() -> {
         l7Chart.update(l7Table.getCurrentData(), i18n.tr("No data"));
         restoreApplicationSelection();
      });
      topTalkersTable.refresh(() -> topTalkersChart.update(topTalkersTable.getCurrentData(), i18n.tr("No data")));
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
}
