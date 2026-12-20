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

import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import org.eclipse.core.runtime.IProgressMonitor;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.StackLayout;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Combo;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.HistoricalDataType;
import org.netxms.client.datacollection.ChartConfiguration;
import org.netxms.client.datacollection.ChartDciConfig;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.DataSeries;
import org.netxms.client.datacollection.DciDataRow;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.MeasurementUnit;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.jobs.Job;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.charts.api.ChartType;
import org.netxms.nxmc.modules.charts.widgets.Chart;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.xnap.commons.i18n.I18n;

/**
 * Line chart of traffic history. Each series is read from the traffic analyzer's own timeseries when the
 * analyzer keeps them, otherwise from data collected by a DCI on the same object; series without any source
 * are left out, and when none has data the chart is replaced by a hint.
 */
public class TrafficHistoryChart extends Composite
{
   private static final int MAX_POINTS = 300;
   private static final long[] TIME_RANGES = { 3600000L, 86400000L, 7 * 86400000L };

   /**
    * Chart series definition
    */
   public static class Series
   {
      String label;
      String metric;
      String dciName;
      String tableDciPrefix;
      String tableInstance;

      /**
       * Series read from analyzer timeseries, with optional fallback to a DCI with given name on the same object.
       *
       * @param label series label
       * @param metric analyzer timeseries metric (see NXCSession.getTrafficTimeseries)
       * @param dciName name of DCI on the same object to read history from when the analyzer has none (null for no fallback)
       */
      public Series(String label, String metric, String dciName)
      {
         this.label = label;
         this.metric = metric;
         this.dciName = dciName;
      }

      /**
       * Series read from analyzer timeseries, with fallback to a row of table DCI whose name starts with given prefix.
       * Table DCI must have cumulative byte counters in columns BYTES_SENT and BYTES_RCVD; their change rate is shown.
       *
       * @param label series label
       * @param metric analyzer timeseries metric
       * @param tableDciPrefix name prefix of table DCI on the same object
       * @param tableInstance row instance in the table DCI
       */
      public Series(String label, String metric, String tableDciPrefix, String tableInstance)
      {
         this.label = label;
         this.metric = metric;
         this.tableDciPrefix = tableDciPrefix;
         this.tableInstance = tableInstance;
      }
   }

   private final I18n i18n = LocalizationHelper.getI18n(TrafficHistoryChart.class);

   private ObjectView view;
   private Label titleLabel;
   private Label sourceLabel;
   private Combo timeRangeSelector;
   private Composite chartArea;
   private StackLayout chartAreaLayout;
   private Chart chart;
   private Label messageLabel;
   private ChartConfiguration chartConfiguration;
   private List<String> chartItems = new ArrayList<>();
   private long objectId = 0;
   private String instance = null;
   private boolean analyzerHistory = false;
   private List<Series> series = new ArrayList<>();
   private String noDataMessage;
   private long requestId = 0;

   /**
    * Create chart.
    *
    * @param parent parent composite
    * @param style widget style
    * @param view owning view
    * @param title chart title
    */
   public TrafficHistoryChart(Composite parent, int style, ObjectView view, String title)
   {
      super(parent, style);
      this.view = view;
      noDataMessage = i18n.tr("No history available");

      GridLayout layout = new GridLayout(3, false);
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      setLayout(layout);

      titleLabel = new Label(this, SWT.NONE);
      titleLabel.setText(title);
      titleLabel.setLayoutData(new GridData(SWT.LEFT, SWT.CENTER, false, false));

      sourceLabel = new Label(this, SWT.NONE);
      sourceLabel.setLayoutData(new GridData(SWT.RIGHT, SWT.CENTER, true, false));

      timeRangeSelector = new Combo(this, SWT.READ_ONLY | SWT.DROP_DOWN);
      timeRangeSelector.add(i18n.tr("Last hour"));
      timeRangeSelector.add(i18n.tr("Last 24 hours"));
      timeRangeSelector.add(i18n.tr("Last 7 days"));
      timeRangeSelector.select(0);
      timeRangeSelector.addModifyListener((e) -> refresh());

      chartArea = new Composite(this, SWT.NONE);
      chartAreaLayout = new StackLayout();
      chartArea.setLayout(chartAreaLayout);
      GridData gd = new GridData(SWT.FILL, SWT.FILL, true, true);
      gd.horizontalSpan = 3;
      chartArea.setLayoutData(gd);

      chartConfiguration = new ChartConfiguration();
      chartConfiguration.setTitleVisible(false);
      chartConfiguration.setLegendVisible(true);
      chartConfiguration.setLegendPosition(ChartConfiguration.POSITION_BOTTOM);
      chartConfiguration.setUseMultipliers(true);
      chartConfiguration.setAutoScale(true);
      chartConfiguration.setZoomEnabled(false);
      chart = new Chart(chartArea, SWT.NONE, ChartType.LINE, chartConfiguration, null);

      messageLabel = new Label(chartArea, SWT.CENTER | SWT.WRAP);
      chartAreaLayout.topControl = messageLabel;
   }

   /**
    * Set message shown when none of the series has data.
    *
    * @param message message text
    */
   public void setNoDataMessage(String message)
   {
      noDataMessage = message;
   }

   /**
    * Set data source and series. Does not refresh the chart.
    *
    * @param objectId observation point or node object ID
    * @param instance host record instance for node, null for observation point
    * @param analyzerHistory true if traffic analyzer serves history (observer has CAP_HISTORICAL_TIMESERIES)
    * @param series chart series
    */
   public void setSeries(long objectId, String instance, boolean analyzerHistory, List<Series> series)
   {
      this.objectId = objectId;
      this.instance = instance;
      this.analyzerHistory = analyzerHistory;
      this.series = new ArrayList<>(series);
   }

   /**
    * Clear chart and show given message instead.
    *
    * @param message message text
    */
   public void clear(String message)
   {
      requestId++;
      objectId = 0;
      series.clear();
      sourceLabel.setText("");
      showMessage(message);
   }

   /**
    * Refresh chart in background
    */
   public void refresh()
   {
      if ((objectId == 0) || series.isEmpty())
         return;

      final long currentRequest = ++requestId;
      final long objectId = this.objectId;
      final String instance = this.instance;
      final boolean analyzerHistory = this.analyzerHistory;
      final List<Series> series = new ArrayList<>(this.series);
      final long timeRange = TIME_RANGES[Math.max(timeRangeSelector.getSelectionIndex(), 0)];
      final NXCSession session = Registry.getSession();

      Job job = new Job(i18n.tr("Reading traffic history"), view) {
         @Override
         protected void run(IProgressMonitor monitor) throws Exception
         {
            final Date to = new Date();
            final Date from = new Date(to.getTime() - timeRange);
            final List<String> labels = new ArrayList<>();
            final List<DataSeries> data = new ArrayList<>();
            boolean fromAnalyzer = false, fromDci = false;
            DciValue[] dciList = null;
            for(Series s : series)
            {
               DataSeries d = null;
               if (analyzerHistory)
               {
                  try
                  {
                     d = session.getTrafficTimeseries(objectId, instance, s.metric, from, to, MAX_POINTS);
                     if (d.getValues().length == 0)
                        d = null;
                     else
                        fromAnalyzer = true;
                  }
                  catch(Exception e)
                  {
                     d = null;
                  }
               }
               if ((d == null) && ((s.dciName != null) || (s.tableDciPrefix != null)))
               {
                  if (dciList == null)
                     dciList = session.getLastValues(objectId);
                  d = readDciHistory(session, objectId, dciList, s, from, to);
                  if (d != null)
                     fromDci = true;
               }
               if (d != null)
               {
                  labels.add(s.label);
                  data.add(d);
               }
            }

            final String source = fromAnalyzer ? (fromDci ? i18n.tr("Source: traffic analyzer and collected data") : i18n.tr("Source: traffic analyzer"))
                  : (fromDci ? i18n.tr("Source: collected data") : "");
            runInUIThread(() -> {
               if (isDisposed() || (currentRequest != requestId))
                  return;
               sourceLabel.setText(source);
               layout(true, false);
               if (data.isEmpty())
               {
                  showMessage(noDataMessage);
                  return;
               }

               if (!labels.equals(chartItems))
               {
                  chart.removeAllParameters();
                  for(String label : labels)
                  {
                     ChartDciConfig item = new ChartDciConfig();
                     item.name = label;
                     item.lineChartType = ChartDciConfig.DEFAULT;
                     chart.addParameter(item);
                  }
                  chartItems = labels;
                  chart.rebuild();
               }
               chart.setTimeRange(from, to);
               for(int i = 0; i < data.size(); i++)
                  chart.updateParameter(i, data.get(i), false);
               chartAreaLayout.topControl = chart;
               chartArea.layout();
               chart.refresh();
            });
         }

         @Override
         protected String getErrorMessage()
         {
            return i18n.tr("Cannot read traffic history");
         }
      };
      job.setUser(false);
      job.start();
   }

   /**
    * Read history of DCI fallback of given series.
    *
    * @return data series or null if there is no such DCI or it has no data
    */
   private static DataSeries readDciHistory(NXCSession session, long objectId, DciValue[] dciList, Series s, Date from, Date to)
   {
      try
      {
         for(DciValue dci : dciList)
         {
            if (dci.getSource() != DataOrigin.TRAFFIC_OBSERVER)
               continue;
            if ((s.dciName != null) && (dci.getDcObjectType() == DataCollectionObject.DCO_TYPE_ITEM) && dci.getName().equals(s.dciName))
            {
               DataSeries d = session.getCollectedData(objectId, dci.getId(), from, to, 0, HistoricalDataType.PROCESSED);
               return (d.getValues().length > 0) ? d : null;
            }
            if ((s.tableDciPrefix != null) && (dci.getDcObjectType() == DataCollectionObject.DCO_TYPE_TABLE) && dci.getName().startsWith(s.tableDciPrefix))
            {
               DataSeries sent = session.getCollectedTableData(objectId, dci.getId(), s.tableInstance, "BYTES_SENT", from, to, 0);
               DataSeries received = session.getCollectedTableData(objectId, dci.getId(), s.tableInstance, "BYTES_RCVD", from, to, 0);
               return counterRate(sent, received);
            }
         }
      }
      catch(Exception e)
      {
      }
      return null;
   }

   /**
    * Convert two series of cumulative byte counters (newest sample first, same sampling) into series of rate in bits per
    * second. A decrease of the sum is taken as counter reset and gives no sample.
    *
    * @return rate series or null if there are less than two samples
    */
   private static DataSeries counterRate(DataSeries sent, DataSeries received)
   {
      DciDataRow[] a = sent.getValues();
      DciDataRow[] b = received.getValues();
      int count = Math.min(a.length, b.length);
      if (count < 2)
         return null;

      DataSeries result = new DataSeries();
      result.setMeasurementUnit(MeasurementUnit.BPS_METRIC);
      for(int i = 0; i < count - 1; i++)
      {
         double current = a[i].getValueAsDouble() + b[i].getValueAsDouble();
         double previous = a[i + 1].getValueAsDouble() + b[i + 1].getValueAsDouble();
         long interval = a[i].getTimestamp().getTime() - a[i + 1].getTimestamp().getTime();
         if ((current < previous) || (interval <= 0))
            continue;
         result.addDataRow(new DciDataRow(a[i].getTimestamp(), Double.valueOf((current - previous) * 8000.0 / interval)));
      }
      return (result.getValues().length > 0) ? result : null;
   }

   /**
    * Show message instead of chart
    *
    * @param message message text
    */
   private void showMessage(String message)
   {
      messageLabel.setText(message);
      chartAreaLayout.topControl = messageLabel;
      chartArea.layout();
   }
}
