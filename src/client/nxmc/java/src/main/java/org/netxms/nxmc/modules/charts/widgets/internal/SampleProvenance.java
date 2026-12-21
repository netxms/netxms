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
package org.netxms.nxmc.modules.charts.widgets.internal;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Set;
import java.util.function.DoubleFunction;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.GC;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swtchart.IAxis;
import org.eclipse.swtchart.Range;
import org.netxms.client.datacollection.DataSeries;
import org.netxms.client.datacollection.DciDataRow;
import org.netxms.client.datacollection.SampleAttributes;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.resources.ThemeEngine;
import org.xnap.commons.i18n.I18n;

/**
 * Provenance (quality and bounds) of DCI history samples prepared for painting on line chart. Built from sparse list
 * of sample attributes - samples not present in the list are measured and unbounded. Period of a sample runs from its
 * timestamp to the timestamp of the next sample of the same DCI (from history data or from attributes list).
 */
public class SampleProvenance
{
   public static final String QUALITY_ESTIMATED = "ESTIMATED";
   public static final String QUALITY_PROXY = "PROXY";
   public static final String QUALITY_MISSING = "MISSING";

   /**
    * Qualities shaded on plot area, in caption order
    */
   public static final String[] SHADED_QUALITIES = { QUALITY_ESTIMATED, QUALITY_PROXY, QUALITY_MISSING };

   private static final int QUALITY_ALPHA = 48;
   private static final int UNCERTAINTY_ALPHA = 64;
   private static final int ERROR_BAR_ALPHA = 160;
   private static final int SWATCH_SIZE = 10;

   private List<SampleAttributes> attributes;
   private long[] periodEnds;
   private List<QualityPeriod> qualityPeriods = new ArrayList<QualityPeriod>();
   private List<List<SampleAttributes>> boundedRuns = new ArrayList<List<SampleAttributes>>();

   /**
    * Create provenance data for one data series.
    *
    * @param data history data of DCI
    * @param source attributes of samples with non-default attributes
    */
   public SampleProvenance(DataSeries data, List<SampleAttributes> source)
   {
      attributes = new ArrayList<SampleAttributes>(source);
      attributes.sort((a, b) -> a.getTimestamp().compareTo(b.getTimestamp()));

      // Timestamps of all known samples: history rows plus samples without value (quality MISSING)
      DciDataRow[] rows = data.getValues();
      long[] timestamps = new long[rows.length + attributes.size()];
      int n = 0;
      for(DciDataRow r : rows)
         timestamps[n++] = r.getTimestamp().getTime();
      for(SampleAttributes a : attributes)
         timestamps[n++] = a.getTimestamp().getTime();
      Arrays.sort(timestamps);
      int count = 0;
      for(int i = 0; i < timestamps.length; i++)
      {
         if ((count == 0) || (timestamps[i] != timestamps[count - 1]))
            timestamps[count++] = timestamps[i];
      }

      long defaultInterval = data.getPollingInterval() * 1000L;
      periodEnds = new long[attributes.size()];
      List<SampleAttributes> currentRun = null;
      int lastBoundedPosition = -2;
      for(int i = 0; i < attributes.size(); i++)
      {
         SampleAttributes a = attributes.get(i);
         long t = a.getTimestamp().getTime();
         int pos = Arrays.binarySearch(timestamps, 0, count, t);

         long end;
         if (pos + 1 < count)
            end = timestamps[pos + 1];
         else if (pos > 0)
            end = t + (t - timestamps[pos - 1]);
         else
            end = t + defaultInterval;
         periodEnds[i] = end;

         String quality = a.getQuality();
         if (isShadedQuality(quality))
         {
            QualityPeriod last = qualityPeriods.isEmpty() ? null : qualityPeriods.get(qualityPeriods.size() - 1);
            if ((last != null) && last.quality.equals(quality) && (last.end >= t))
               last.end = Math.max(last.end, end);
            else
               qualityPeriods.add(new QualityPeriod(t, end, quality));
         }

         if (a.isBounded())
         {
            // Bounded samples are joined into one band only when there is no other sample between them
            if ((currentRun == null) || (pos != lastBoundedPosition + 1))
            {
               currentRun = new ArrayList<SampleAttributes>();
               boundedRuns.add(currentRun);
            }
            currentRun.add(a);
            lastBoundedPosition = pos;
         }
      }
   }

   /**
    * Check if given quality is shaded on plot area.
    *
    * @param quality sample quality
    * @return true if quality is shaded
    */
   private static boolean isShadedQuality(String quality)
   {
      return QUALITY_ESTIMATED.equals(quality) || QUALITY_PROXY.equals(quality) || QUALITY_MISSING.equals(quality);
   }

   /**
    * Add shaded qualities present in this series to given set.
    *
    * @param qualities set to add qualities to
    */
   public void collectShadedQualities(Set<String> qualities)
   {
      for(QualityPeriod p : qualityPeriods)
         qualities.add(p.quality);
   }

   /**
    * @return true if series has at least one bounded sample
    */
   public boolean hasBounds()
   {
      return !boundedRuns.isEmpty();
   }

   /**
    * Shade plot area background for periods of samples with quality ESTIMATED, PROXY or MISSING.
    *
    * @param gc graphics context
    * @param xAxis X axis
    * @param clientArea plot area client area
    */
   public void paintQualityBands(GC gc, IAxis xAxis, Rectangle clientArea)
   {
      if (qualityPeriods.isEmpty())
         return;

      gc.setAlpha(QUALITY_ALPHA);
      for(QualityPeriod p : qualityPeriods)
      {
         int x1 = xAxis.getPixelCoordinate(p.start);
         int x2 = xAxis.getPixelCoordinate(p.end);
         if ((x2 < 0) || (x1 > clientArea.width))
            continue;
         x1 = Math.max(x1, 0);
         x2 = Math.min(x2, clientArea.width);
         gc.setBackground(getQualityColor(p.quality));
         gc.fillRectangle(x1, 0, Math.max(x2 - x1, 2), clientArea.height);
      }
      gc.setAlpha(255);
   }

   /**
    * Paint translucent band between lower and upper bounds of bounded samples. Isolated bounded sample is shown as
    * error bar.
    *
    * @param gc graphics context
    * @param xAxis X axis
    * @param yAxis Y axis
    * @param inverted true if series values are inverted
    * @param color series color
    */
   public void paintUncertaintyBand(GC gc, IAxis xAxis, IAxis yAxis, boolean inverted, Color color)
   {
      if (boundedRuns.isEmpty())
         return;

      gc.setBackground(color);
      gc.setForeground(color);
      gc.setLineStyle(SWT.LINE_SOLID);
      gc.setLineWidth(2);
      for(List<SampleAttributes> run : boundedRuns)
      {
         if (run.size() == 1)
         {
            SampleAttributes a = run.get(0);
            int x = xAxis.getPixelCoordinate(a.getTimestamp().getTime());
            int y1 = yPixel(yAxis, a.getLower(), inverted);
            int y2 = yPixel(yAxis, a.getUpper(), inverted);
            gc.setAlpha(ERROR_BAR_ALPHA);
            gc.drawLine(x, y1, x, y2);
            gc.drawLine(x - 3, y1, x + 3, y1);
            gc.drawLine(x - 3, y2, x + 3, y2);
            continue;
         }

         // Upper bounds left to right, then lower bounds right to left
         int size = run.size();
         int[] points = new int[size * 4];
         for(int i = 0; i < size; i++)
         {
            SampleAttributes a = run.get(i);
            int x = xAxis.getPixelCoordinate(a.getTimestamp().getTime());
            points[i * 2] = x;
            points[i * 2 + 1] = yPixel(yAxis, a.getUpper(), inverted);
            int j = (size * 2 - 1 - i) * 2;
            points[j] = x;
            points[j + 1] = yPixel(yAxis, a.getLower(), inverted);
         }
         gc.setAlpha(UNCERTAINTY_ALPHA);
         gc.fillPolygon(points);
      }
      gc.setAlpha(255);
   }

   /**
    * Get pixel coordinate for bound value. On logarithmic scale non-positive values are placed at the lower edge of the
    * axis range.
    */
   private static int yPixel(IAxis yAxis, double value, boolean inverted)
   {
      double v = inverted ? -value : value;
      if (yAxis.isLogScaleEnabled() && (v <= 0))
         v = yAxis.getRange().lower;
      return yAxis.getPixelCoordinate(v);
   }

   /**
    * Extend given value range so that all bounds fit.
    *
    * @param range range to extend
    * @param inverted true if series values are inverted
    */
   public void extendRange(Range range, boolean inverted)
   {
      for(List<SampleAttributes> run : boundedRuns)
      {
         for(SampleAttributes a : run)
         {
            double lower = inverted ? -a.getUpper() : a.getLower();
            double upper = inverted ? -a.getLower() : a.getUpper();
            if (lower < range.lower)
               range.lower = lower;
            if (upper > range.upper)
               range.upper = upper;
         }
      }
   }

   /**
    * Get tooltip text describing provenance of the sample whose period contains given time.
    *
    * @param timestamp time (milliseconds since epoch)
    * @param formatter value formatter for bounds
    * @return tooltip text or null if sample at given time is measured and unbounded
    */
   public String getTooltipText(long timestamp, DoubleFunction<String> formatter)
   {
      for(int i = 0; i < attributes.size(); i++)
      {
         SampleAttributes a = attributes.get(i);
         long start = a.getTimestamp().getTime();
         if ((timestamp >= start) && (timestamp < Math.max(periodEnds[i], start + 1)))
         {
            I18n i18n = LocalizationHelper.getI18n(SampleProvenance.class);
            StringBuilder sb = new StringBuilder(String.format(i18n.tr("Quality: %s"), getQualityName(a.getQuality())));
            if (a.isBounded())
            {
               sb.append('\n');
               sb.append(String.format(i18n.tr("Bounds: %s .. %s"), formatter.apply(a.getLower()), formatter.apply(a.getUpper())));
            }
            return sb.toString();
         }
      }
      return null;
   }

   /**
    * Paint caption naming shaded qualities and uncertainty band in the top right corner of plot area.
    *
    * @param gc graphics context
    * @param clientArea plot area client area
    * @param qualities shaded qualities present on chart
    * @param uncertaintyColor color for uncertainty band entry or null if no bounds are shown
    */
   public static void paintCaption(GC gc, Rectangle clientArea, Set<String> qualities, Color uncertaintyColor)
   {
      List<String> labels = new ArrayList<String>();
      List<Color> colors = new ArrayList<Color>();
      for(String q : SHADED_QUALITIES)
      {
         if (qualities.contains(q))
         {
            labels.add(getQualityName(q));
            colors.add(getQualityColor(q));
         }
      }
      if (uncertaintyColor != null)
      {
         labels.add(LocalizationHelper.getI18n(SampleProvenance.class).tr("Uncertainty"));
         colors.add(uncertaintyColor);
      }
      if (labels.isEmpty())
         return;

      int[] widths = new int[labels.size()];
      int height = SWATCH_SIZE;
      int totalWidth = 0;
      for(int i = 0; i < labels.size(); i++)
      {
         Point ext = gc.textExtent(labels.get(i));
         widths[i] = ext.x;
         height = Math.max(height, ext.y);
         totalWidth += SWATCH_SIZE + 4 + ext.x + ((i > 0) ? 12 : 0);
      }

      int x = clientArea.width - totalWidth - 6;
      int y = 4;
      Color textColor = ThemeEngine.getForegroundColor("Chart.PlotArea");
      gc.setLineStyle(SWT.LINE_SOLID);
      gc.setLineWidth(1);
      for(int i = 0; i < labels.size(); i++)
      {
         if (i > 0)
            x += 12;
         int sy = y + (height - SWATCH_SIZE) / 2;
         gc.setBackground(colors.get(i));
         gc.setAlpha(128);
         gc.fillRectangle(x, sy, SWATCH_SIZE, SWATCH_SIZE);
         gc.setAlpha(255);
         gc.setForeground(colors.get(i));
         gc.drawRectangle(x, sy, SWATCH_SIZE, SWATCH_SIZE);
         x += SWATCH_SIZE + 4;
         gc.setForeground(textColor);
         gc.drawString(labels.get(i), x, y, true);
         x += widths[i];
      }
   }

   /**
    * Get background color for shaded quality.
    *
    * @param quality sample quality
    * @return color
    */
   private static Color getQualityColor(String quality)
   {
      switch(quality)
      {
         case QUALITY_ESTIMATED:
            return ThemeEngine.getBackgroundColor("Chart.Quality.Estimated");
         case QUALITY_PROXY:
            return ThemeEngine.getBackgroundColor("Chart.Quality.Proxy");
         default:
            return ThemeEngine.getBackgroundColor("Chart.Quality.Missing");
      }
   }

   /**
    * Get display name for sample quality.
    *
    * @param quality sample quality
    * @return display name
    */
   private static String getQualityName(String quality)
   {
      I18n i18n = LocalizationHelper.getI18n(SampleProvenance.class);
      if (quality == null)
         return i18n.tr("Measured");
      switch(quality)
      {
         case "MEASURED":
            return i18n.tr("Measured");
         case QUALITY_ESTIMATED:
            return i18n.tr("Estimated");
         case QUALITY_PROXY:
            return i18n.tr("Proxy");
         case "INTERPOLATED":
            return i18n.tr("Interpolated");
         case QUALITY_MISSING:
            return i18n.tr("Missing");
         default:
            return quality;
      }
   }

   /**
    * Period of consecutive samples with same shaded quality
    */
   private static class QualityPeriod
   {
      long start;
      long end;
      String quality;

      QualityPeriod(long start, long end, String quality)
      {
         this.start = start;
         this.end = end;
         this.quality = quality;
      }
   }
}
