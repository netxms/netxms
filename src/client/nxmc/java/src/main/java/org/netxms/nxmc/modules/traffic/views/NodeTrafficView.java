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
import org.eclipse.jface.action.Action;
import org.eclipse.jface.action.IMenuManager;
import org.eclipse.jface.action.IToolBarManager;
import org.eclipse.jface.viewers.IStructuredSelection;
import org.eclipse.jface.viewers.StructuredSelection;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.SashForm;
import org.eclipse.swt.graphics.RGB;
import org.eclipse.swt.layout.FillLayout;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.Table;
import org.netxms.client.TableRow;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.objects.AbstractNode;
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
import org.netxms.nxmc.tools.ColorCache;
import org.netxms.nxmc.tools.ColorConverter;
import org.xnap.commons.i18n.I18n;

/**
 * "Traffic" tab for nodes observed by traffic observation points: observation point
 * records for the node with per-host live statistics, application breakdown, and peers.
 */
public class NodeTrafficView extends ObjectView
{
   private final I18n i18n = LocalizationHelper.getI18n(NodeTrafficView.class);

   private static final String[] STAT_METRICS = { "Throughput", "BytesIn", "BytesOut", "ActiveFlows", "TcpRetransmits", "Alerts" };
   private static final RGB SEPARATOR_COLOR_LIGHT = new RGB(216, 218, 222);
   private static final RGB SEPARATOR_COLOR_DARK = new RGB(80, 81, 85);

   private TrafficQueryTable hostRecordsTable;
   private TrafficStatTiles statTiles;
   private TrafficHistoryChart historyChart;
   private TrafficBreakdownChart l7Chart;
   private TrafficQueryTable l7Table;
   private TrafficQueryTable peersTable;
   private volatile String selectedInstance = null;
   private String selectedApplication = null;
   private Action actionConversationMap;

   /**
    * Create view
    */
   public NodeTrafficView()
   {
      super(LocalizationHelper.getI18n(NodeTrafficView.class).tr("Traffic"),
            ResourceManager.getImageDescriptor("icons/object-views/chart-bar.png"), "objects.node-traffic", false);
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
      return 70;
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#isValidForContext(java.lang.Object)
    */
   @Override
   public boolean isValidForContext(Object context)
   {
      return (context instanceof AbstractNode) && ((AbstractNode)context).hasObservationPoints();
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

      SashForm content = ObservationPointView.createSashForm(parent, SWT.VERTICAL);

      Section recordsCard = ObservationPointView.createCard(content, i18n.tr("Observation points"));
      hostRecordsTable = new TrafficQueryTable(recordsCard.getClient(), SWT.NONE, this, "NodeTrafficRecords", i18n.tr("Reading observation point records"),
            () -> (getObject() != null) ? session.queryTable(getObjectId(), DataOrigin.INTERNAL, "Traffic.ObservationPoints") : null);
      hostRecordsTable.getViewer().addSelectionChangedListener((event) -> {
         IStructuredSelection selection = (IStructuredSelection)event.getSelection();
         String instance = null;
         if (selection.getFirstElement() instanceof TableRow)
         {
            Table data = hostRecordsTable.getCurrentData();
            int column = (data != null) ? data.getColumnIndex("INSTANCE") : -1;
            if (column != -1)
               instance = ((TableRow)selection.getFirstElement()).getValue(column);
         }
         // Rows are replaced on every table refresh, which transiently empties the selection;
         // keep the current record while it still exists (it is re-selected after the refresh)
         if ((instance == null) && (selectedInstance != null) && (findRecordRow(selectedInstance) != null))
            return;
         if ((instance != null) ? !instance.equals(selectedInstance) : (selectedInstance != null))
         {
            selectedInstance = instance;
            selectedApplication = null;   // application selection belongs to previous record
            refreshHostDetails();
         }
      });

      Composite details = new Composite(content, SWT.NONE);
      details.setBackground(content.getBackground());
      GridLayout detailsLayout = new GridLayout();
      detailsLayout.marginWidth = 0;
      detailsLayout.marginHeight = 0;
      detailsLayout.verticalSpacing = ObservationPointView.SPACING;
      details.setLayout(detailsLayout);

      statTiles = new TrafficStatTiles(details, ObservationPointView.SPACING, new String[] {
            i18n.tr("Throughput"),
            i18n.tr("Bytes (in)"),
            i18n.tr("Bytes (out)"),
            i18n.tr("Active flows"),
            i18n.tr("TCP retransmits"),
            i18n.tr("Alerts")
      });
      statTiles.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));

      SashForm detailsArea = ObservationPointView.createSashForm(details, SWT.VERTICAL);
      detailsArea.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, true));

      Section historyCard = ObservationPointView.createCard(detailsArea, i18n.tr("Throughput history"));
      historyChart = new TrafficHistoryChart(historyCard.getClient(), SWT.NONE, this);
      historyChart.setNoDataMessage(i18n.tr("No history available. Traffic analyzer keeps no timeseries for this host (enable host timeseries in the traffic analyzer to get history of non-local hosts), and there is no DCI Host.Throughput for this record."));

      SashForm tables = ObservationPointView.createSashForm(detailsArea, SWT.HORIZONTAL);

      Section l7Card = ObservationPointView.createCard(tables, i18n.tr("Application breakdown"));
      Composite l7Area = new Composite(l7Card.getClient(), SWT.NONE);
      l7Area.setBackground(l7Card.getBackground());
      GridLayout l7Layout = new GridLayout(3, false);
      l7Layout.marginWidth = 0;
      l7Layout.marginHeight = 0;
      l7Layout.horizontalSpacing = 0;
      l7Area.setLayout(l7Layout);

      l7Chart = new TrafficBreakdownChart(l7Area, SWT.NONE, ChartType.PIE, "APPLICATION", new String[] { "BYTES_SENT", "BYTES_RCVD" }, 8);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 240;
      l7Chart.setLayoutData(gd);

      Composite separator = new Composite(l7Area, SWT.NONE);
      separator.setBackground(new ColorCache(separator).create(ColorConverter.isDarkColor(l7Card.getBackground()) ? SEPARATOR_COLOR_DARK : SEPARATOR_COLOR_LIGHT));
      gd = new GridData(SWT.CENTER, SWT.FILL, false, true);
      gd.widthHint = 1;
      separator.setLayoutData(gd);

      l7Table = new TrafficQueryTable(l7Area, SWT.NONE, this, "NodeTrafficL7", i18n.tr("Reading host application breakdown"),
            () -> queryHostTable("L7Breakdown", TrafficObserver.CAP_HOST_L7));
      gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.widthHint = 360;
      l7Table.setLayoutData(gd);
      l7Table.setNoDataMessage(i18n.tr("Select observation point record"));
      l7Table.setSortColumn("BYTES_RCVD", SWT.DOWN);
      l7Table.getViewer().addSelectionChangedListener((event) -> {
         IStructuredSelection selection = (IStructuredSelection)event.getSelection();
         // Rows are replaced on every refresh; selected application is kept and re-selected afterwards
         if (!(selection.getFirstElement() instanceof TableRow))
            return;
         String application = getApplication((TableRow)selection.getFirstElement());
         if ((application != null) && !application.equals(selectedApplication))
         {
            selectedApplication = application;
            refreshHistory();
         }
      });

      Section peersCard = ObservationPointView.createCard(tables, i18n.tr("Peers"));
      peersTable = new TrafficQueryTable(peersCard.getClient(), SWT.NONE, this, "NodeTrafficPeers", i18n.tr("Reading host peers"),
            () -> queryHostTable("Peers", TrafficObserver.CAP_HOST_PEERS));
      peersTable.setNoDataMessage(i18n.tr("Select observation point record"));
      peersTable.setSortColumn("BYTES_SENT", SWT.DOWN);
      peersTable.setObjectResolver((data, row) -> {
         int column = data.getColumnIndex("NODE_ID");
         return (column != -1) ? row.getValueAsLong(column) : 0;
      });

      detailsArea.setWeights(new int[] { 40, 60 });
      content.setWeights(new int[] { 20, 80 });

      actionConversationMap = new Action(i18n.tr("&Conversation map"), ResourceManager.getImageDescriptor("icons/object-views/quickmap.png")) {
         @Override
         public void run()
         {
            openConversationMap();
         }
      };
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalToolBar(org.eclipse.jface.action.IToolBarManager)
    */
   @Override
   protected void fillLocalToolBar(IToolBarManager manager)
   {
      manager.add(actionConversationMap);
      super.fillLocalToolBar(manager);
   }

   /**
    * @see org.netxms.nxmc.base.views.View#fillLocalMenu(org.eclipse.jface.action.IMenuManager)
    */
   @Override
   protected void fillLocalMenu(IMenuManager manager)
   {
      manager.add(actionConversationMap);
      super.fillLocalMenu(manager);
   }

   /**
    * Open conversation map centered on this node at the observation point of selected record
    */
   private void openConversationMap()
   {
      long pointId = 0;
      String hostKey = null;
      String instance = selectedInstance;
      if (instance != null)
      {
         int separator = instance.indexOf(':');
         if (separator > 0)
         {
            try
            {
               pointId = Long.parseLong(instance.substring(0, separator));
               hostKey = instance.substring(separator + 1);
            }
            catch(NumberFormatException e)
            {
            }
         }
      }
      openView(new TrafficConversationMapView(getObjectId(), pointId, hostKey));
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
    * Get observer of observation point referenced by record instance.
    *
    * @param instance record instance (point ID and host key)
    * @return traffic observer or null
    */
   private TrafficObserver getObserver(String instance)
   {
      int separator = instance.indexOf(':');
      if (separator <= 0)
         return null;
      try
      {
         AbstractObject point = session.findObjectById(Long.parseLong(instance.substring(0, separator)));
         if (point instanceof ObservationPoint)
         {
            AbstractObject observer = session.findObjectById(((ObservationPoint)point).getObserverId());
            if (observer instanceof TrafficObserver)
               return (TrafficObserver)observer;
         }
      }
      catch(NumberFormatException e)
      {
      }
      return null;
   }

   /**
    * Refresh throughput history chart for selected record (with history of selected application, if any)
    */
   private void refreshHistory()
   {
      String instance = selectedInstance;
      if ((instance == null) || (getObject() == null))
      {
         historyChart.clear(i18n.tr("Select observation point record"));
         return;
      }
      TrafficObserver observer = getObserver(instance);
      boolean analyzerHistory = (observer != null) && observer.hasCapability(TrafficObserver.CAP_HISTORICAL_TIMESERIES);
      List<TrafficHistoryChart.Series> series = new ArrayList<>(2);
      series.add(new TrafficHistoryChart.Series(i18n.tr("Throughput"), "Throughput", "Host.Throughput(" + instance + ")"));
      if (selectedApplication != null)
         series.add(new TrafficHistoryChart.Series(selectedApplication, "L7:" + selectedApplication, null));
      historyChart.setSeries(getObjectId(), instance, analyzerHistory, series);
      historyChart.refresh();
   }

   /**
    * Find row of observation point record table for given instance
    *
    * @param instance instance identifier (INSTANCE column value)
    * @return matching row or null
    */
   private TableRow findRecordRow(String instance)
   {
      Table data = hostRecordsTable.getCurrentData();
      if (data == null)
         return null;
      int column = data.getColumnIndex("INSTANCE");
      if (column == -1)
         return null;
      for(int i = 0; i < data.getRowCount(); i++)
      {
         TableRow row = data.getRow(i);
         if (instance.equals(row.getValue(column)))
            return row;
      }
      return null;
   }

   /**
    * Query host-level table for currently selected observation point record.
    *
    * @param name host table base name
    * @param requiredCapability backend capability required to serve the table
    * @return table or null if nothing is selected
    * @throws Exception on query failure
    */
   private Table queryHostTable(String name, long requiredCapability) throws Exception
   {
      String instance = selectedInstance;
      if ((instance == null) || (getObject() == null))
         return null;

      // Skip query if the backend serving the selected point lacks the capability
      TrafficObserver observer = getObserver(instance);
      if ((observer != null) && !observer.hasCapability(requiredCapability))
         return null;

      return session.queryTable(getObjectId(), DataOrigin.TRAFFIC_OBSERVER, "Host." + name + "(" + instance + ")");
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
    * Refresh per-host statistics and tables for the selected record
    */
   private void refreshHostDetails()
   {
      final String instance = selectedInstance;
      final long objectId = getObjectId();

      l7Table.refresh(() -> {
         l7Chart.update(l7Table.getCurrentData(), (instance != null) ? i18n.tr("No data") : i18n.tr("Select observation point record"));
         restoreApplicationSelection();
      });
      peersTable.refresh(null);
      refreshHistory();

      if ((instance == null) || (objectId == 0))
      {
         statTiles.clear();
         return;
      }

      new Job(i18n.tr("Reading host traffic statistics"), this) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final String[] values = new String[STAT_METRICS.length];
            for(int i = 0; i < STAT_METRICS.length; i++)
            {
               try
               {
                  values[i] = session.queryMetric(objectId, DataOrigin.TRAFFIC_OBSERVER, "Host." + STAT_METRICS[i] + "(" + instance + ")");
               }
               catch(Exception e)
               {
                  values[i] = null;
               }
            }
            runInUIThread(() -> {
               if (statTiles.isDisposed() || !instance.equals(selectedInstance))
                  return;
               for(int i = 0; i < STAT_METRICS.length; i++)
               {
                  if ((values[i] != null) && STAT_METRICS[i].equals("Throughput"))
                     statTiles.setValue(i, ObservationPointView.formatThroughput(values[i], i18n));
                  else
                     statTiles.setValue(i, values[i]);
               }
               statTiles.layout(true, true);
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read host traffic statistics");
         }
      }.start();
   }

   /**
    * @see org.netxms.nxmc.base.views.View#refresh()
    */
   @Override
   public void refresh()
   {
      hostRecordsTable.refresh(() -> {
         // Restore selection on the fresh row set, or clear details if the record is gone;
         // without selection the first record is selected
         if (selectedInstance == null)
         {
            Table data = hostRecordsTable.getCurrentData();
            if ((data != null) && (data.getRowCount() > 0))
               hostRecordsTable.getViewer().setSelection(new StructuredSelection(data.getRow(0)), true);
            return;
         }
         TableRow row = findRecordRow(selectedInstance);
         if (row != null)
         {
            hostRecordsTable.getViewer().setSelection(new StructuredSelection(row), true);
         }
         else
         {
            selectedInstance = null;
            refreshHostDetails();
         }
      });
      refreshHostDetails();
   }

   /**
    * @see org.netxms.nxmc.modules.objects.views.ObjectView#onObjectChange(org.netxms.client.objects.AbstractObject)
    */
   @Override
   protected void onObjectChange(AbstractObject object)
   {
      selectedInstance = null;
      selectedApplication = null;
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
