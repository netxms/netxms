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
import java.util.List;
import org.eclipse.swt.SWT;
import org.eclipse.swt.custom.StackLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.client.Table;
import org.netxms.client.TableRow;
import org.netxms.client.datacollection.ChartConfiguration;
import org.netxms.client.datacollection.ChartDciConfig;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.charts.api.ChartType;
import org.netxms.nxmc.modules.charts.widgets.Chart;
import org.xnap.commons.i18n.I18n;

/**
 * Bar or pie chart of current traffic breakdown built from a live traffic table: one item per row
 * (largest first), value is the sum of given numeric columns. Rows beyond the item limit are summed
 * up into one item.
 */
public class TrafficBreakdownChart extends Composite
{
   private final I18n i18n = LocalizationHelper.getI18n(TrafficBreakdownChart.class);

   private Chart chart;
   private Label messageLabel;
   private StackLayout stackLayout;
   private String labelColumn;
   private String[] valueColumns;
   private int maxItems;
   private List<String> chartItems = new ArrayList<>();

   /**
    * Create chart.
    *
    * @param parent parent composite
    * @param style widget style
    * @param type chart type (BAR or PIE)
    * @param labelColumn name of column with item labels
    * @param valueColumns names of numeric columns summed up into item value
    * @param maxItems maximum number of chart items
    */
   public TrafficBreakdownChart(Composite parent, int style, ChartType type, String labelColumn, String[] valueColumns, int maxItems)
   {
      super(parent, style);
      this.labelColumn = labelColumn;
      this.valueColumns = valueColumns;
      this.maxItems = maxItems;

      stackLayout = new StackLayout();
      setLayout(stackLayout);

      ChartConfiguration configuration = new ChartConfiguration();
      configuration.setTitleVisible(false);
      configuration.setLegendVisible(true);
      configuration.setLegendPosition((type == ChartType.PIE) ? ChartConfiguration.POSITION_BOTTOM : ChartConfiguration.POSITION_RIGHT);
      configuration.setUseMultipliers(true);
      configuration.setTranslucent(true);
      if (type == ChartType.PIE)
         configuration.setDoughnutRendering(true);
      chart = new Chart(this, SWT.NONE, type, configuration, null);

      messageLabel = new Label(this, SWT.CENTER | SWT.WRAP);
      stackLayout.topControl = messageLabel;
   }

   /**
    * Update chart from table data.
    *
    * @param data table data (null to clear the chart)
    * @param message message to show when there is no data
    */
   public void update(Table data, String message)
   {
      int labelIndex = (data != null) ? data.getColumnIndex(labelColumn) : -1;
      if ((labelIndex == -1) || (data.getRowCount() == 0))
      {
         messageLabel.setText(message);
         stackLayout.topControl = messageLabel;
         layout();
         return;
      }

      int[] valueIndexes = new int[valueColumns.length];
      for(int i = 0; i < valueColumns.length; i++)
         valueIndexes[i] = data.getColumnIndex(valueColumns[i]);

      List<String> labels = new ArrayList<>(data.getRowCount());
      List<Double> values = new ArrayList<>(data.getRowCount());
      for(int i = 0; i < data.getRowCount(); i++)
      {
         TableRow row = data.getRow(i);
         double value = 0;
         for(int index : valueIndexes)
         {
            if (index != -1)
               value += row.getValueAsDouble(index);
         }
         if (value <= 0)
            continue;

         // Insertion into list sorted by value (tables are small)
         int pos = 0;
         while((pos < values.size()) && (values.get(pos) >= value))
            pos++;
         labels.add(pos, row.getValue(labelIndex));
         values.add(pos, value);
      }

      if (labels.size() > maxItems)
      {
         double rest = 0;
         for(int i = maxItems - 1; i < values.size(); i++)
            rest += values.get(i);
         labels = new ArrayList<>(labels.subList(0, maxItems - 1));
         values = new ArrayList<>(values.subList(0, maxItems - 1));
         labels.add(i18n.tr("Rest"));
         values.add(rest);
      }

      if (labels.isEmpty())
      {
         messageLabel.setText(message);
         stackLayout.topControl = messageLabel;
         layout();
         return;
      }

      if (!labels.equals(chartItems))
      {
         chart.removeAllParameters();
         for(String label : labels)
         {
            ChartDciConfig item = new ChartDciConfig();
            item.name = label;
            chart.addParameter(item);
         }
         chartItems = labels;
         chart.rebuild();
      }
      for(int i = 0; i < values.size(); i++)
         chart.updateParameter(i, values.get(i), false);
      stackLayout.topControl = chart;
      layout();
      chart.refresh();
   }
}
