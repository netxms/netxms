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
package org.netxms.nxmc.modules.charts.widgets;

import java.text.DateFormat;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.events.MouseListener;
import org.eclipse.swt.events.MouseMoveListener;
import org.eclipse.swt.events.MouseTrackListener;
import org.eclipse.swt.events.PaintEvent;
import org.eclipse.swt.events.PaintListener;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.GC;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.RGB;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Control;
import org.eclipse.swtchart.IAxis;
import org.eclipse.swtchart.IAxis.Direction;
import org.eclipse.swtchart.IAxisSet;
import org.eclipse.swtchart.IAxisTick;
import org.eclipse.swtchart.ICustomPaintListener;
import org.eclipse.swtchart.ILineSeries;
import org.eclipse.swtchart.ILineSeries.PlotSymbolType;
import org.eclipse.swtchart.IPlotArea;
import org.eclipse.swtchart.ISeries;
import org.eclipse.swtchart.ISeries.SeriesType;
import org.eclipse.swtchart.ISeriesSet;
import org.eclipse.swtchart.LineStyle;
import org.eclipse.swtchart.Range;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.DciTier;
import org.netxms.client.datacollection.ChartConfiguration;
import org.netxms.client.datacollection.ChartDciConfig;
import org.netxms.client.datacollection.DataFormatter;
import org.netxms.client.datacollection.DataSeries;
import org.netxms.client.datacollection.MeasurementUnit;
import org.netxms.client.datacollection.DciDataRow;
import org.netxms.client.datacollection.SampleAttributes;
import org.netxms.client.datacollection.Threshold;
import org.netxms.client.events.EventTemplate;
import org.netxms.nxmc.PreferenceStore;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.localization.DateFormatFactory;
import org.netxms.nxmc.modules.charts.api.ChartColor;
import org.netxms.nxmc.modules.charts.api.ChartMarker;
import org.netxms.nxmc.modules.charts.api.DataPoint;
import org.netxms.nxmc.modules.charts.widgets.internal.SampleProvenance;
import org.netxms.nxmc.modules.charts.widgets.internal.SelectionRectangle;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ColorCache;
import org.netxms.nxmc.tools.ColorConverter;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * Line chart widget
 */
public class LineChart extends org.eclipse.swtchart.Chart implements PlotArea
{
   private static final Logger logger = LoggerFactory.getLogger(LineChart.class);

   private static final int MAX_ZOOM_LEVEL = 16;

   private Chart chart;
   private ChartConfiguration configuration;
   private ColorCache colorCache;
   private PreferenceStore preferenceStore;
	private long timeFrom;
	private long timeTo;
	private boolean showToolTips;
	private boolean selectionActive = false;
	private int zoomLevel = 0;
	private MouseMoveListener moveListener;
	private SelectionRectangle selection = new SelectionRectangle();
	private MouseListener zoomMouseListener = null;
	private PaintListener zoomPaintListener = null;
	private boolean tooltipShown = false;
	private boolean zoomedToSelectionX = false;
   private boolean zoomedToSelectionY = false;
   private Date delayedRangeFrom;
   private Date delayedRangeTo;

   private static final int MARKER_HIT_TOLERANCE = 4;
   private final List<ChartMarker> markers = new ArrayList<ChartMarker>();
   private final Map<Integer, SampleProvenance> provenance = new HashMap<Integer, SampleProvenance>();
   private ChartMarker draggedMarker = null;
   private MouseMoveListener markerDragListener = null;

	/**
	 * @param parent
	 */
   public LineChart(Chart parent)
	{
      super(parent, SWT.NONE);

      chart = parent;
      configuration = chart.getConfiguration();
      colorCache = chart.getColorCache();

      preferenceStore = PreferenceStore.getInstance();
      showToolTips = preferenceStore.getAsBoolean("Chart.ShowToolTips", true);
      setBackground(parent.getBackground());
      selection.setColor(ThemeEngine.getBackgroundColor("Chart.Selection"));

      getTitle().setVisible(false);
      getLegend().setVisible(false);

      setTranslucent(configuration.isTranslucent());
      setUseMultipliers(configuration.isUseMultipliers());

		// Default time range
		timeTo = System.currentTimeMillis();
		timeFrom = timeTo - 3600000;

      // Setup X and Y axis
      Color axisColor = ThemeEngine.getForegroundColor("Chart.PlotArea");
		IAxisSet axisSet = getAxisSet();
		final IAxis xAxis = axisSet.getXAxis(0);
		xAxis.getTitle().setVisible(false);
		xAxis.setRange(new Range(timeFrom, timeTo));
		IAxisTick xTick = xAxis.getTick();
      xTick.setForeground(axisColor);
      DateFormat format = DateFormatFactory.getShortTimeFormat();
		xTick.setFormat(format);
      // FIXME: xTick.setFont(Activator.getDefault().getChartFont());

		final IAxis yAxis = axisSet.getYAxis(0);
		yAxis.getTitle().setVisible(false);
      yAxis.getTick().setForeground(axisColor);
      // FIXME: yAxis.getTick().setFont(Activator.getDefault().getChartFont());
      yAxis.enableLogScale(configuration.isLogScale());
      if (!configuration.isAutoScale())
      {
         yAxis.setRange(new Range(configuration.getMinYScaleValue(), configuration.getMaxYScaleValue()));
      }

      if (!configuration.getYAxisLabel().isBlank())
      {
         yAxis.getTitle().setText(configuration.getYAxisLabel());
         yAxis.getTitle().setVisible(true);
         yAxis.getTitle().setForeground(axisColor);
      }

		// Setup grid
      Color gridColor = ThemeEngine.getForegroundColor("Chart.Grid");
      xAxis.getGrid().setStyle(getLineStyleFromPreferences("Chart.Grid.X.Style"));
      xAxis.getGrid().setForeground(gridColor);
      yAxis.getGrid().setStyle(getLineStyleFromPreferences("Chart.Grid.Y.Style"));
      yAxis.getGrid().setForeground(gridColor);
      setGridVisible(configuration.isGridVisible());

		// Setup plot area
      getPlotArea().setBackground(ThemeEngine.getBackgroundColor("Chart.PlotArea"));
      final IPlotArea plotArea = getPlotArea();
		if (showToolTips)
		{
			plotArea.addMouseTrackListener(new MouseTrackListener() {
				@Override
				public void mouseEnter(MouseEvent e)
				{
				}

				@Override
				public void mouseExit(MouseEvent e)
				{
				   if (tooltipShown)
				   {
   				   getPlotArea().setToolTipText(null);
   				   tooltipShown = false;
				   }
				}

				@Override
				public void mouseHover(MouseEvent e)
				{
               ISeries<?> series = getSeriesAtPoint(e.x, e.y);
				   if (series != null)
				   {
   					Date timestamp = new Date((long)xAxis.getDataCoordinate(e.x));
   					double value = yAxis.getDataCoordinate(e.y);
   					MeasurementUnit unit = chart.getDataSeries().isEmpty() ? null : chart.getDataSeries().get(0).getMeasurementUnit();
   					String text = series.getDescription() + "\n" + DateFormatFactory.getDateTimeFormat().format(timestamp) + "\n" +
   					      (useMultipliers ? DataFormatter.roundDecimalValue(value, cachedTickStep, 5, unit) : Double.toString(value));
   					String sampleInfo = formatSampleCountForTooltip(series, timestamp);
   					if (sampleInfo != null)
   					   text = text + "\n" + sampleInfo;
   					String provenanceInfo = formatProvenanceForTooltip(series, timestamp, unit);
   					if (provenanceInfo != null)
   					   text = text + "\n" + provenanceInfo;
   					getPlotArea().setToolTipText(text);
   					tooltipShown = true;
				   }
				}
			});

			plotArea.addMouseMoveListener(new MouseMoveListener() {
            @Override
            public void mouseMove(MouseEvent e)
            {
               if (tooltipShown)
               {
                  plotArea.setToolTipText(null);
                  tooltipShown = false;
               }
            }
         });
		}

      // Marker drag listener is registered before the zoom listener, so it runs first and can claim a
      // button-1 press that lands on an existing marker; the zoom listener then skips zoom selection.
      markerDragListener = new MouseMoveListener() {
         @Override
         public void mouseMove(MouseEvent e)
         {
            if (draggedMarker != null)
            {
               draggedMarker.setTimestamp((long)getAxisSet().getXAxis(0).getDataCoordinate(e.x));
               redraw();
            }
         }
      };

      plotArea.addMouseListener(new MouseListener() {
         @Override
         public void mouseUp(MouseEvent e)
         {
            if ((e.button == 1) && (draggedMarker != null))
            {
               getPlotArea().removeMouseMoveListener(markerDragListener);
               draggedMarker = null;
            }
         }

         @Override
         public void mouseDown(MouseEvent e)
         {
            if (e.button == 1)
            {
               if ((e.stateMask & SWT.MOD1) != 0)
               {
                  // Ctrl+click places a new marker at the clicked position.
                  addMarker((long)getAxisSet().getXAxis(0).getDataCoordinate(e.x));
                  return;
               }
               ChartMarker m = markerAtPixel(e.x);
               if (m != null)
               {
                  draggedMarker = m;
                  getPlotArea().addMouseMoveListener(markerDragListener);
               }
            }
         }

         @Override
         public void mouseDoubleClick(MouseEvent e)
         {
            chart.fireDoubleClickListeners();
         }
      });

		zoomMouseListener = new MouseListener() {
			@Override
			public void mouseDoubleClick(MouseEvent e)
			{
			}

			@Override
			public void mouseDown(MouseEvent e)
			{
				if ((e.button == 1) && (draggedMarker == null) && ((e.stateMask & SWT.MOD1) == 0))
					startSelection(e);
			}

			@Override
			public void mouseUp(MouseEvent e)
			{
				if (e.button == 1)
					endSelection();
			}
		};

		zoomPaintListener = new PaintListener() {
			@Override
			public void paintControl(PaintEvent e)
			{
				if (selectionActive)
					selection.draw(e.gc);
			}
		};

      setZoomEnabled(parent.getConfiguration().isZoomEnabled());

      // Sample quality and uncertainty bands are drawn behind everything else.
      ((IPlotArea)plotArea).addCustomPaintListener(new ICustomPaintListener() {
         @Override
         public void paintControl(PaintEvent e)
         {
            paintSampleProvenance(e, xAxis, yAxis);
         }

         @Override
         public boolean drawBehindSeries()
         {
            return true;
         }
      });

		((IPlotArea)plotArea).addCustomPaintListener(new ICustomPaintListener() {
			@Override
			public void paintControl(PaintEvent e)
			{
				paintThresholds(e, yAxis);
			}

			@Override
			public boolean drawBehindSeries()
			{
				return true;
			}
		});

      // 95th percentile lines are drawn on top of the series so they stay visible over filled areas.
      ((IPlotArea)plotArea).addCustomPaintListener(new ICustomPaintListener() {
         @Override
         public void paintControl(PaintEvent e)
         {
            paintPercentile(e, yAxis);
         }

         @Override
         public boolean drawBehindSeries()
         {
            return false;
         }
      });

      // Caption naming sample qualities and uncertainty band is drawn on top of the series.
      ((IPlotArea)plotArea).addCustomPaintListener(new ICustomPaintListener() {
         @Override
         public void paintControl(PaintEvent e)
         {
            paintSampleProvenanceCaption(e);
         }

         @Override
         public boolean drawBehindSeries()
         {
            return false;
         }
      });

      // User-defined markers are drawn on top of everything.
      ((IPlotArea)plotArea).addCustomPaintListener(new ICustomPaintListener() {
         @Override
         public void paintControl(PaintEvent e)
         {
            paintMarkers(e, xAxis);
         }

         @Override
         public boolean drawBehindSeries()
         {
            return false;
         }
      });

      // Indicate that a marker can be grabbed when hovering over it.
      plotArea.addMouseMoveListener(new MouseMoveListener() {
         @Override
         public void mouseMove(MouseEvent e)
         {
            if (draggedMarker == null)
               plotArea.getControl().setCursor(getDisplay().getSystemCursor((markerAtPixel(e.x) != null) ? SWT.CURSOR_SIZEWE : SWT.CURSOR_ARROW));
         }
      });
	}

	/**
	 * Selection start handler
	 * @param e
	 */
	private void startSelection(MouseEvent e)
	{
		if (zoomLevel >= MAX_ZOOM_LEVEL)
			return;

		selectionActive = true;
		selection.setStartPoint(e.x, e.y);
		selection.setEndPoint(e.x, e.y);

      final IPlotArea plotArea = getPlotArea();
		moveListener = new MouseMoveListener() {
			@Override
			public void mouseMove(MouseEvent e)
			{
				selection.setEndPoint(e.x, e.y);
            plotArea.getControl().redraw();
			}
		};
		plotArea.addMouseMoveListener(moveListener);
	}

	/**
	 * Selection end handler
	 */
	private void endSelection()
	{
		if (!selectionActive)
			return;

		selectionActive = false;
      final IPlotArea plotArea = getPlotArea();
		plotArea.removeMouseMoveListener(moveListener);

		if (selection.isUsableSize())
		{
			for(IAxis axis : getAxisSet().getAxes())
			{
				Point range = null;
				if ((getOrientation() == SWT.HORIZONTAL && axis.getDirection() == Direction.X) ||
				    (getOrientation() == SWT.VERTICAL && axis.getDirection() == Direction.Y))
				{
					range = selection.getHorizontalRange();
				}
				else
				{
					range = selection.getVerticalRange();
				}

				if (range != null && range.x != range.y)
				{
					setRange(range, axis);
				}
			}
			zoomedToSelectionX = true;
			zoomedToSelectionY = true;
		}

		selection.dispose();
		redraw();
	}

   /**
    * Sets the axis range.
    *
    * @param range
    *            the axis range in pixels
    * @param axis
    *            the axis to set range
    */
	private void setRange(Point range, IAxis axis)
	{
		double min = axis.getDataCoordinate(range.x);
		double max = axis.getDataCoordinate(range.y);
		axis.setRange(new Range(min, max));
	}

	/**
	 * Return line style object matching given label. If no match found, LineStyle.NONE is returned.
	 *
	 * @param name Line style label
	 * @return Line style object
	 */
	private LineStyle getLineStyleFromPreferences(final String name)
	{
      String value = preferenceStore.getAsString(name);
		for(LineStyle s : LineStyle.values())
			if (s.label.equalsIgnoreCase(value))
				return s;
		return LineStyle.NONE;
	}

	/**
	 * Add line series to chart
	 *
	 * @param description Description
	 * @param xSeries X axis data
	 * @param ySeries Y axis data
	 */
   @SuppressWarnings("deprecation")
   private ILineSeries<?> addLineSeries(int index, String description, Date[] xSeries, double[] ySeries)
	{
		ISeriesSet seriesSet = getSeriesSet();
      ILineSeries<?> series = (ILineSeries<?>)seriesSet.createSeries(SeriesType.LINE, Integer.toString(index));

      series.setDescription(description);
		series.setSymbolType(PlotSymbolType.NONE);
      series.setLineWidth(configuration.getLineWidth());
      series.setLineColor(ThemeEngine.getForegroundColor("Chart.Data." + Integer.toString((index % ChartConfiguration.DEFAULT_PALETTE_SIZE) + 1)));

		series.setXDateSeries(xSeries);
		series.setYSeries(ySeries);

		try
		{
         series.enableStack(configuration.isStacked());
		}
		catch(IllegalStateException e)
		{
         logger.error("Exception while adding chart series", e);
		}

		return series;
	}

   /**
    * Set time range
    *
    * @param from start time
    * @param to end time
    */
	public void setTimeRange(final Date from, final Date to)
	{
	   if (zoomedToSelectionX)
	   {
	      delayedRangeFrom = from;
	      delayedRangeTo = to;
	      return;
	   }

      delayedRangeFrom = null;
      delayedRangeTo = null;

		timeFrom = from.getTime();
		timeTo = to.getTime();
		getAxisSet().getXAxis(0).setRange(new Range(timeFrom, timeTo));

      // Tick positions are aligned to calendar boundaries by the chart; when ticks are placed on day
      // or longer boundaries (depends on range and chart width), date only labels are used
		int seconds = (int)((timeTo - timeFrom) / 1000);
      DateFormat format;
		if (seconds <= 600)
		{
         format = DateFormatFactory.getTimeFormat();
		}
		else if (seconds <= 86400)
		{
         format = DateFormatFactory.getShortTimeFormat();
		}
      else
      {
         SimpleDateFormat sdf = (SimpleDateFormat)DateFormatFactory.getShortTimeFormat();
         String timePattern = sdf.toPattern();
         sdf.applyPattern((seconds <= 86400 * 7) ? "E " + timePattern : ((SimpleDateFormat)DateFormatFactory.getDateFormat()).toPattern() + " " + timePattern);
         format = sdf;
      }

		IAxisTick xTick = getAxisSet().getXAxis(0).getTick();
		xTick.setFormat(format);
      xTick.setDayStepFormat(DateFormatFactory.getDateFormat());
	}

   /**
    * Paint sample quality bands and uncertainty bands of DCIs with sample attributes.
    */
   private void paintSampleProvenance(PaintEvent e, IAxis xAxis, IAxis yAxis)
   {
      if (provenance.isEmpty())
         return;

      GC gc = e.gc;
      Rectangle clientArea = ((Composite)getPlotArea().getControl()).getClientArea();
      List<ChartDciConfig> items = chart.getItems();
      for(int i = 0; i < items.size(); i++)
      {
         SampleProvenance p = provenance.get(i);
         if ((p != null) && chart.isItemEnabled(i))
            p.paintQualityBands(gc, xAxis, clientArea);
      }

      // Bounds of individual series do not apply to stacked values
      if (configuration.isStacked())
         return;

      for(int i = 0; i < items.size(); i++)
      {
         SampleProvenance p = provenance.get(i);
         if ((p != null) && p.hasBounds() && chart.isItemEnabled(i))
            p.paintUncertaintyBand(gc, xAxis, yAxis, items.get(i).invertValues, getSeriesColor(i));
      }
   }

   /**
    * Paint caption naming sample qualities and uncertainty band shown on chart.
    */
   private void paintSampleProvenanceCaption(PaintEvent e)
   {
      if (provenance.isEmpty())
         return;

      Set<String> qualities = new HashSet<String>();
      Color uncertaintyColor = null;
      List<ChartDciConfig> items = chart.getItems();
      for(int i = 0; i < items.size(); i++)
      {
         SampleProvenance p = provenance.get(i);
         if ((p == null) || !chart.isItemEnabled(i))
            continue;
         p.collectShadedQualities(qualities);
         if ((uncertaintyColor == null) && p.hasBounds() && !configuration.isStacked())
            uncertaintyColor = getSeriesColor(i);
      }
      SampleProvenance.paintCaption(e.gc, ((Composite)getPlotArea().getControl()).getClientArea(), qualities, uncertaintyColor);
   }

   /**
    * Get line color of series for given item.
    */
   private Color getSeriesColor(int index)
   {
      ISeries<?> series = getSeriesSet().getSeries(Integer.toString(index));
      return (series instanceof ILineSeries) ? ((ILineSeries<?>)series).getLineColor() : ThemeEngine.getForegroundColor("Chart.PlotArea");
   }

   /**
    * Format sample quality and bounds for tooltip. Returns null when sample at given time is measured and unbounded.
    */
   private String formatProvenanceForTooltip(ISeries<?> series, Date timestamp, MeasurementUnit unit)
   {
      int index;
      try
      {
         index = Integer.parseInt(series.getId());
      }
      catch(NumberFormatException e)
      {
         return null;
      }
      SampleProvenance p = provenance.get(index);
      if (p == null)
         return null;
      return p.getTooltipText(timestamp.getTime(), (v) -> useMultipliers ? DataFormatter.roundDecimalValue(v, cachedTickStep, 5, unit) : Double.toString(v));
   }

   /**
     * Paint DCI thresholds
    */
   private void paintThresholds(PaintEvent e, IAxis axis)
   {
      GC gc = e.gc;
      Rectangle clientArea = ((Composite)getPlotArea().getControl()).getClientArea();
      NXCSession session = Registry.getSession();

      List<ChartDciConfig> items = chart.getItems();
      for(int i = 0; i < items.size(); i++)
      {
         Threshold[] tr = chart.getThreshold(i);
         if (items.get(i).showThresholds && !configuration.isStacked() && (tr != null) && chart.isItemEnabled(i))
         {
            boolean inverted = items.get(i).invertValues;
            for (int j = 0; j < tr.length; j++)
            {
               try
               {
                  double value = Double.parseDouble(tr[j].getValue());
                  int y = axis.getPixelCoordinate(inverted ? -value : value);
                  final EventTemplate event = (EventTemplate)session.findEventTemplateByCode(((Threshold)tr[j]).getFireEvent());
                  gc.setForeground(StatusDisplayInfo.getStatusColor(event.getSeverity()));
                  gc.setLineStyle(SWT.LINE_DOT);
                  gc.setLineWidth(3);
                  gc.drawLine(0, y, clientArea.width, y);
               }
               catch (Exception ex)
               {
                  //Do nothing for String thresholds
               }
            }
         }
      }
   }

   /**
    * Paint 95th percentile lines (one per data source, for burstable billing). Mirrors the per-line
    * threshold rendering. Skipped for stacked charts, where the individual lines do not represent the
    * stacked total; the value is still shown in the extended legend in that case.
    */
   private void paintPercentile(PaintEvent e, IAxis axis)
   {
      if (!configuration.isShow95thPercentile() || configuration.isStacked())
         return;

      GC gc = e.gc;
      Rectangle clientArea = ((Composite)getPlotArea().getControl()).getClientArea();

      List<ChartDciConfig> items = chart.getItems();
      List<DataSeries> dataSeries = chart.getDataSeries();
      gc.setLineStyle(SWT.LINE_DASH);
      gc.setLineWidth(2);
      for(int i = 0; i < items.size() && i < dataSeries.size(); i++)
      {
         DataSeries data = dataSeries.get(i);
         if ((data.getValues().length == 0) || !chart.isItemEnabled(i))
            continue;

         double value = data.getPercentile95();
         if (items.get(i).invertValues)
            value = -value;
         int y = axis.getPixelCoordinate(value);

         ISeries<?> series = getSeriesSet().getSeries(Integer.toString(i));
         if (series instanceof ILineSeries)
            gc.setForeground(((ILineSeries<?>)series).getLineColor());
         gc.drawLine(0, y, clientArea.width, y);
      }
   }

   /**
    * Paint user-defined vertical markers and, when two or more markers are present, the time (and
    * single-series value) delta between adjacent markers.
    */
   private void paintMarkers(PaintEvent e, IAxis xAxis)
   {
      if (markers.isEmpty())
         return;

      GC gc = e.gc;
      Rectangle clientArea = ((Composite)getPlotArea().getControl()).getClientArea();
      gc.setLineStyle(SWT.LINE_DASH);
      gc.setLineWidth(2);
      for(ChartMarker m : markers)
      {
         int x = xAxis.getPixelCoordinate(m.getTimestamp());
         if ((x < 0) || (x > clientArea.width))
            continue;
         gc.setForeground(colorCache.create(m.getColor()));
         gc.drawLine(x, 0, x, clientArea.height);
         if ((m.getLabel() != null) && !m.getLabel().isEmpty())
            gc.drawString(m.getLabel(), x + 3, 3, true);
      }

      paintMarkerDeltas(gc, xAxis, clientArea);
   }

   /**
    * Paint delta readouts between adjacent markers (sorted by time). Value delta is shown only when the
    * chart holds exactly one data series, where it is unambiguous.
    */
   private void paintMarkerDeltas(GC gc, IAxis xAxis, Rectangle clientArea)
   {
      if (markers.size() < 2)
         return;

      List<ChartMarker> sorted = new ArrayList<ChartMarker>(markers);
      sorted.sort((a, b) -> Long.compare(a.getTimestamp(), b.getTimestamp()));

      List<DataSeries> dataSeries = chart.getDataSeries();
      DataSeries single = (dataSeries.size() == 1) ? dataSeries.get(0) : null;
      MeasurementUnit unit = (single != null) ? single.getMeasurementUnit() : null;

      gc.setForeground(ThemeEngine.getForegroundColor("Chart.PlotArea"));
      for(int i = 1; i < sorted.size(); i++)
      {
         ChartMarker m1 = sorted.get(i - 1);
         ChartMarker m2 = sorted.get(i);
         int x1 = xAxis.getPixelCoordinate(m1.getTimestamp());
         int x2 = xAxis.getPixelCoordinate(m2.getTimestamp());
         if ((x2 < 0) || (x1 > clientArea.width))
            continue;

         StringBuilder text = new StringBuilder("Δt=").append(formatDuration(m2.getTimestamp() - m1.getTimestamp()));
         if (single != null)
         {
            DciDataRow r1 = findNearestRow(single, m1.getTimestamp());
            DciDataRow r2 = findNearestRow(single, m2.getTimestamp());
            if ((r1 != null) && (r2 != null))
            {
               double delta = r2.getValueAsDouble() - r1.getValueAsDouble();
               text.append("  Δ=").append(useMultipliers ? DataFormatter.roundDecimalValue(delta, cachedTickStep, 5, unit) : Double.toString(delta));
            }
         }

         Point ext = gc.textExtent(text.toString());
         gc.drawString(text.toString(), (x1 + x2) / 2 - ext.x / 2, clientArea.height - ext.y - 3, true);
      }
   }

   /**
    * Format duration (given in milliseconds) as a compact human-readable string, e.g. "1d 2h 5m".
    */
   private static String formatDuration(long ms)
   {
      long seconds = Math.abs(ms) / 1000;
      long days = seconds / 86400;
      seconds %= 86400;
      long hours = seconds / 3600;
      seconds %= 3600;
      long minutes = seconds / 60;
      seconds %= 60;

      StringBuilder sb = new StringBuilder();
      if (days > 0)
         sb.append(days).append("d ");
      if (hours > 0)
         sb.append(hours).append("h ");
      if (minutes > 0)
         sb.append(minutes).append("m ");
      if ((seconds > 0) || (sb.length() == 0))
         sb.append(seconds).append("s");
      return sb.toString().trim();
   }

   /**
    * Find marker whose vertical line is within the hit tolerance of the given plot-area X coordinate.
    *
    * @param px X coordinate in plot area
    * @return matching marker or null
    */
   private ChartMarker markerAtPixel(int px)
   {
      IAxis xAxis = getAxisSet().getXAxis(0);
      for(ChartMarker m : markers)
      {
         if (Math.abs(xAxis.getPixelCoordinate(m.getTimestamp()) - px) <= MARKER_HIT_TOLERANCE)
            return m;
      }
      return null;
   }

   /**
    * Get current cursor X coordinate relative to the plot area, or -1 if cursor is outside.
    */
   private int cursorXInPlotArea()
   {
      Control plot = getPlotArea().getControl();
      if (plot.isDisposed())
         return -1;
      Point local = plot.toControl(plot.getDisplay().getCursorLocation());
      Rectangle clientArea = ((Composite)plot).getClientArea();
      if ((local.x < 0) || (local.x > clientArea.width) || (local.y < 0) || (local.y > clientArea.height))
         return -1;
      return local.x;
   }

   /**
    * Get timestamp under the current cursor position, or Long.MIN_VALUE if cursor is outside plot area.
    */
   public long getTimestampAtCursor()
   {
      int x = cursorXInPlotArea();
      return (x < 0) ? Long.MIN_VALUE : (long)getAxisSet().getXAxis(0).getDataCoordinate(x);
   }

   /**
    * Get marker under the current cursor position, or null.
    */
   public ChartMarker getMarkerAtCursor()
   {
      int x = cursorXInPlotArea();
      return (x < 0) ? null : markerAtPixel(x);
   }

   /**
    * Add a marker at given timestamp with an auto-generated label and the default marker color.
    *
    * @param timestamp marker position (milliseconds since epoch)
    * @return created marker
    */
   public ChartMarker addMarker(long timestamp)
   {
      RGB color = ThemeEngine.getForegroundColor("Chart.Marker").getRGB();
      ChartMarker marker = new ChartMarker(timestamp, DateFormatFactory.getDateTimeFormat().format(new Date(timestamp)), color);
      markers.add(marker);
      redraw();
      return marker;
   }

   /**
    * Remove given marker.
    *
    * @param marker marker to remove
    */
   public void removeMarker(ChartMarker marker)
   {
      markers.remove(marker);
      redraw();
   }

   /**
    * Remove all markers.
    */
   public void clearMarkers()
   {
      markers.clear();
      redraw();
   }

   /**
    * @return true if chart has at least one marker
    */
   public boolean hasMarkers()
   {
      return !markers.isEmpty();
   }

   /**
    * Redraw chart after a marker was modified externally (e.g. via properties dialog).
    */
   public void markerChanged()
   {
      redraw();
   }

   /**
    * @see org.netxms.ui.eclipse.charts.widgets.PlotArea#refresh()
    */
	public void refresh()
	{
      List<ChartDciConfig> items = chart.getItems();
      try
      {
         // While series are replaced one by one, each createSeries()/enableStack() call triggers
         // a full stack data recomputation over all series; suspend chart updates so it runs
         // only once on resume.
         suspendUpdate(true);
         for(int i = 0; i < items.size(); i++)
            updateSeries(i, items.get(i));

         List<DataSeries> dataSeries = chart.getDataSeries();
         MeasurementUnit unit = dataSeries.isEmpty() ? null : dataSeries.get(0).getMeasurementUnit();
         setUseBinaryMultipliers((unit != null) && unit.isBinary());
      }
      finally
      {
         suspendUpdate(false); // resume executes updateLayout() and updateStackAndRiserData()
      }

      provenance.clear();
      for(int i = 0; i < items.size(); i++)
      {
         List<SampleAttributes> attributes = chart.getSampleAttributes(i);
         if (attributes != null)
            provenance.put(i, new SampleProvenance(chart.getDataSeries().get(i), attributes));
      }

      if (configuration.isAutoScale() && !zoomedToSelectionY)
	      adjustYAxis(true);
	   else
	      redraw();
	}

   /**
    * Update data series on chart
    *
    * @param index item index
    * @param item graph item
    */
   private void updateSeries(int index, ChartDciConfig item)
	{
      DataSeries data = chart.getDataSeries().get(index);
      final DciDataRow[] values = data.getValues();

      // Purge any band companion series from a previous render. Without this they keep painting
      // their old data after the user disables the band toggle or switches to a non-aggregated tier.
      ISeriesSet seriesSet = getSeriesSet();
      if (seriesSet.getSeries(index + "_min") != null)
         seriesSet.deleteSeries(index + "_min");
      if (seriesSet.getSeries(index + "_max") != null)
         seriesSet.deleteSeries(index + "_max");

		// Create series
		Date[] xSeries = new Date[values.length];
		double[] ySeries = new double[values.length];
		for(int i = 0; i < values.length; i++)
		{
			xSeries[i] = values[i].getTimestamp();
			ySeries[i] = values[i].getValueAsDouble();
		}

      ILineSeries<?> series = addLineSeries(index, decorateLabel(item.getLabel(), data), xSeries, ySeries);
      if (item.getColorAsInt() != -1)
         series.setLineColor(ColorConverter.colorFromInt(item.getColorAsInt(), colorCache));
      series.enableArea(item.isArea(configuration.isArea()));
      series.setInverted(item.invertValues);
      series.setVisible(chart.isItemEnabled(index));

      // Gap threshold: 4x the inter-sample interval. For aggregated tiers the spacing is the bucket size,
      // not the polling interval — using pollingInterval here makes every aggregated point look like a gap.
      // Push and OTLP DCIs report polling interval 0, and store-changes-only DCIs have intentionally sparse
      // data; gap detection is meaningless for them on any tier, so skip it whenever it is disabled for raw.
      double gapThreshold = 0;
      int pollingInterval = data.getPollingInterval();
      if ((pollingInterval > 0) && !data.isStoreChangesOnly())
      {
         DciTier tier = data.getTierServed();
         if (tier == DciTier.HOURLY)
            gapThreshold = 4.0 * 3600.0 * 1000.0;
         else if (tier == DciTier.DAILY)
            gapThreshold = 4.0 * 86400.0 * 1000.0;
         else
            gapThreshold = pollingInterval * 4.0 * 1000.0;
      }
      if (gapThreshold > 0)
         series.setLineGapThreshold(gapThreshold);

      // Render min/max companion lines in the same color when the data carries band info
      // (aggregated rows from on-the-fly bucketing or tier reads with function=MINMAX).
      addMinMaxBandSeries(index, item, data, values, gapThreshold);
	}

   /**
    * Append a tier suffix to the legend label so the user can tell at a glance whether the
    * series is raw or aggregated (e.g. "Interface load (hourly)").
    */
   private static String decorateLabel(String baseLabel, DataSeries data)
   {
      DciTier tier = data.getTierServed();
      if ((tier == null) || (tier == DciTier.RAW))
         return baseLabel;
      switch(tier)
      {
         case HOURLY:
            return baseLabel + " (hourly)";
         case DAILY:
            return baseLabel + " (daily)";
         default:
            return baseLabel;
      }
   }

   /**
    * Add two thin companion line series (min and max) for an aggregated band, sharing the parent
    * series color. The series are tagged with a "_min"/"_max" id suffix so we never collide with
    * the primary series id (which is the integer index).
    */
   private void addMinMaxBandSeries(int index, ChartDciConfig item, DataSeries data, DciDataRow[] values, double gapThreshold)
	{
	   if ((values.length == 0) || !values[0].isAggregated())
	      return;

	   double[] minSeries = new double[values.length];
	   double[] maxSeries = new double[values.length];
	   Date[] xSeries = new Date[values.length];
	   boolean anyValid = false;
	   for(int i = 0; i < values.length; i++)
	   {
	      xSeries[i] = values[i].getTimestamp();
	      double min = values[i].getMinValue();
	      double max = values[i].getMaxValue();
	      if (Double.isNaN(min) || Double.isNaN(max))
	      {
	         minSeries[i] = Double.NaN;
	         maxSeries[i] = Double.NaN;
	      }
	      else
	      {
	         minSeries[i] = min;
	         maxSeries[i] = max;
	         anyValid = true;
	      }
	   }
	   if (!anyValid)
	      return;

	   Color baseColor = (item.getColorAsInt() != -1)
	         ? ColorConverter.colorFromInt(item.getColorAsInt(), colorCache)
	         : ThemeEngine.getForegroundColor("Chart.Data." + Integer.toString((index % ChartConfiguration.DEFAULT_PALETTE_SIZE) + 1));

	   boolean visible = chart.isItemEnabled(index);
	   addBandLine(index + "_min", item.getLabel() + " (min)", xSeries, minSeries, baseColor, gapThreshold).setVisible(visible);
	   addBandLine(index + "_max", item.getLabel() + " (max)", xSeries, maxSeries, baseColor, gapThreshold).setVisible(visible);
	}

	/**
	 * Helper: add a thin dashed companion line for min/max band rendering.
	 */
   @SuppressWarnings("deprecation")
	private ILineSeries<?> addBandLine(String id, String description, Date[] xSeries, double[] ySeries, Color baseColor, double gapThreshold)
	{
	   ISeriesSet seriesSet = getSeriesSet();
	   ILineSeries<?> series = (ILineSeries<?>)seriesSet.createSeries(SeriesType.LINE, id);
	   series.setDescription(description);
	   series.setSymbolType(PlotSymbolType.NONE);
	   series.setLineWidth(1);
	   series.setLineStyle(LineStyle.DOT);
	   series.setLineColor(baseColor);
	   series.setXDateSeries(xSeries);
	   series.setYSeries(ySeries);
	   if (gapThreshold > 0)
	      series.setLineGapThreshold(gapThreshold);
	   return series;
	}

   /**
    * Look up the row matching the hovered timestamp in the underlying DataSeries and format
    * "samples: N" if a sample count is available. Returns null when the series carries no
    * aggregated data (e.g. raw tier).
    */
   private String formatSampleCountForTooltip(ISeries<?> series, Date timestamp)
   {
      List<DataSeries> dataSeriesList = chart.getDataSeries();
      String id = series.getId();
      int idx;
      try
      {
         idx = Integer.parseInt(id);
      }
      catch(NumberFormatException e)
      {
         return null; // band companion series — primary series carries the count
      }
      if ((idx < 0) || (idx >= dataSeriesList.size()))
         return null;
      DataSeries data = dataSeriesList.get(idx);
      if (!data.isAggregated())
         return null;
      DciDataRow nearest = findNearestRow(data, timestamp.getTime());
      if (nearest == null || nearest.getSampleCount() <= 0)
         return null;
      return "samples: " + nearest.getSampleCount();
   }

   /**
    * Linear scan for the row whose timestamp is closest to the given time. The series is small
    * enough (chart cap is ~5000 points) that a binary search is not warranted.
    */
   private static DciDataRow findNearestRow(DataSeries data, long targetTime)
   {
      DciDataRow best = null;
      long bestDiff = Long.MAX_VALUE;
      for(DciDataRow row : data.getValues())
      {
         long diff = Math.abs(row.getTimestamp().getTime() - targetTime);
         if (diff < bestDiff)
         {
            bestDiff = diff;
            best = row;
         }
      }
      return best;
   }

   /**
    * @param enableZoom
    */
   private void setZoomEnabled(boolean enableZoom)
	{
      final IPlotArea plotArea = getPlotArea();
		if (enableZoom)
		{
			plotArea.addMouseListener(zoomMouseListener);
         plotArea.getControl().addPaintListener(zoomPaintListener);
		}
		else
		{
			plotArea.removeMouseListener(zoomMouseListener);
         plotArea.getControl().removePaintListener(zoomPaintListener);
		}
	}

	/**
	 * Adjust upper border of current range
	 *
	 * @param upper
	 * @return
	 */
	private static double adjustRange(double upper)
	{
		double adjustedUpper = upper;
      for(double d = 0.00001; d < 10000000000000000000.0; d *= 10)
		{
         if ((upper > d) && (upper <= d * 10))
         {
         	adjustedUpper -= adjustedUpper % d;
         	adjustedUpper += d;
            break;
         }
		}
      return adjustedUpper;
	}

   /**
    * Set grid visible
    *
    * @param visible true to set grid visible
    */
   private void setGridVisible(boolean visible)
	{
		final LineStyle ls = visible ? LineStyle.DOT : LineStyle.NONE;
		getAxisSet().getXAxis(0).getGrid().setStyle(ls);
		getAxisSet().getYAxis(0).getGrid().setStyle(ls);
	}

   /**
    * Adjust X axis
    *
    * @param repaint true to repaint chart
    */
	public void adjustXAxis(boolean repaint)
	{
      zoomedToSelectionX = false;
      if (delayedRangeFrom != null)
      {
         setTimeRange(delayedRangeFrom, delayedRangeTo);
      }
      else
      {
   		for(final IAxis axis : getAxisSet().getXAxes())
   		{
   			axis.adjustRange();
   		}
      }
		if (repaint)
			redraw();
	}

   /**
    * Adjust Y axis
    *
    * @param repaint true to repaint chart
    */
	public void adjustYAxis(boolean repaint)
	{
      zoomedToSelectionY = false;
		final IAxis yAxis = getAxisSet().getYAxis(0);
		yAxis.adjustRange();
		final Range range = yAxis.getRange();
      if (!configuration.isStacked())
      {
         List<ChartDciConfig> items = chart.getItems();
         for(int i = 0; i < items.size(); i++)
         {
            ChartDciConfig item = items.get(i);
            if (!chart.isItemEnabled(i))
               continue;
            SampleProvenance p = provenance.get(i);
            if (p != null)
               p.extendRange(range, item.invertValues);
            if (!item.showThresholds)
               continue;
            Threshold[] tr = chart.getThreshold(i);
            if (tr == null)
               continue;
            for(int j = 0; j < tr.length; j++)
            {
               try
               {
                  double value = Double.parseDouble(tr[j].getValue());
                  if (item.invertValues)
                     value = -value;
                  if (value < range.lower)
                     range.lower = value;
                  if (value > range.upper)
                     range.upper = value;
               }
               catch(NumberFormatException ex)
               {
                  // ignore non-numeric thresholds
               }
            }
         }
      }
      if (!configuration.isModifyYBase())
      {
         if (range.lower > 0)
            range.lower = 0;
         if (range.upper < 0)
            range.upper = 0;
      }
      if (range.lower < 0)
         range.lower = -adjustRange(Math.abs(range.lower));
      if (range.upper > 0)
         range.upper = adjustRange(range.upper);
		yAxis.setRange(range);
		if (repaint)
			redraw();
	}

   /**
    * Zoom in
    */
	public void zoomIn()
	{
		getAxisSet().zoomIn();
		redraw();
	}

   /**
    * Zoom out
    */
	public void zoomOut()
	{
		getAxisSet().zoomOut();
		redraw();
	}

   /**
    * Set axis color.
    *
    * @param color new axis color
    */
	public void setAxisColor(ChartColor color)
	{
      final Color c = colorCache.create(color.getRGBObject());
		getAxisSet().getXAxis(0).getTick().setForeground(c);
		getAxisSet().getYAxis(0).getTick().setForeground(c);
      getAxisSet().getYAxis(0).getTitle().setForeground(c);
	}

   /**
    * Set grid color.
    *
    * @param color new grid color
    */
	public void setGridColor(ChartColor color)
	{
      final Color c = colorCache.create(color.getRGBObject());
		getAxisSet().getXAxis(0).getGrid().setForeground(c);
		getAxisSet().getYAxis(0).getGrid().setForeground(c);
	}

   /**
    * Get data point closest to given point in plot area
    *
    * @param px
    * @param py
    * @return
    */
   public DataPoint getClosestDataPoint(int px, int py)
   {
      IAxis xAxis = getAxisSet().getXAxis(0);
      IAxis yAxis = getAxisSet().getYAxis(0);

      double x = xAxis.getDataCoordinate(px);
      double y = yAxis.getDataCoordinate(py);

      double closestX = 0;
      double closestY = 0;
      double minDist = Double.MAX_VALUE;
      ISeries<?> closestSeries = null;

      /* over all series */
      ISeries<?>[] series = getSeriesSet().getSeries();
      for(ISeries<?> s : series)
      {
          if (!s.isVisible())
             continue;

          double[] xS = s.getXSeries();
          double[] yS = s.getYSeries();

          /* check all data points */
          for (int i = 0; i < xS.length; i++)
          {
              /* compute distance to mouse position */
              double newDist = Math.sqrt(Math.pow((x - xS[i]), 2) + Math.pow((y - yS[i]), 2));

              /* if closer to mouse, remember */
              if (newDist < minDist)
              {
                  minDist = newDist;
                  closestX = xS[i];
                  closestY = yS[i];
                  closestSeries = s;
              }
          }
      }

      return (closestSeries != null) ? new DataPoint(new Date((long)closestX), closestY, closestSeries) : null;
   }

   /**
    * Get series at given point
    *
    * @param px
    * @param py
    * @return
    */
   public ISeries<?> getSeriesAtPoint(int px, int py)
   {
      ISeries<?>[] series = getSeriesSet().getSeries();
      for(ISeries<?> s : series)
      {
         if (!s.isVisible())
            continue;

         int size = s.getSize();
         for(int i = 1; i < size; i++)
         {
            Point p1 = s.getPixelCoordinates(i - 1);
            Point p2 = s.getPixelCoordinates(i);
            if ((px > p1.x + 2) || (px < p2.x - 2) || (py < Math.min(p1.y, p2.y) - 2) || (py > Math.max(p1.y, p2.y) + 2))
               continue;
            if (pointToLineDistance(px, py, p2, p1) <= ((ILineSeries<?>)s).getLineWidth() * 3.0)
               return s;
         }
      }
      return null;
   }

   /**
    * Calculate distance from point to line.
    * https://en.wikipedia.org/wiki/Distance_from_a_point_to_a_line
    *
    * @param x
    * @param y
    * @param p1
    * @param p2
    * @return
    */
   private static double pointToLineDistance(int x, int y, Point p1, Point p2)
   {
      int dx = p2.x - p1.x;
      int dy = p2.y - p1.y;

      double area2 = (double)Math.abs(dy * x - dx * y + p2.x * p1.y - p2.y * p1.x);
      double dist = Math.sqrt(dx * dx + dy * dy);
      return area2 / dist;
   }
}
