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

import org.eclipse.swt.SWT;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Composite;
import org.eclipse.swt.widgets.Label;
import org.netxms.nxmc.base.widgets.Section;
import org.netxms.nxmc.tools.FontTools;

/**
 * Row of cards, each showing current value of one traffic metric.
 */
public class TrafficStatTiles extends Composite
{
   private Label[] values;

   /**
    * Create tile row.
    *
    * @param parent parent composite
    * @param spacing spacing between tiles
    * @param titles tile titles
    */
   public TrafficStatTiles(Composite parent, int spacing, String[] titles)
   {
      super(parent, SWT.NONE);
      setBackground(parent.getBackground());

      GridLayout layout = new GridLayout(titles.length, true);
      layout.marginWidth = 0;
      layout.marginHeight = 0;
      layout.horizontalSpacing = spacing;
      setLayout(layout);

      values = new Label[titles.length];
      for(int i = 0; i < titles.length; i++)
      {
         Section tile = new Section(this, titles[i], false);
         tile.setLayoutData(new GridData(SWT.FILL, SWT.TOP, true, false));
         Composite clientArea = tile.getClient();
         clientArea.setBackground(tile.getBackground());
         clientArea.setLayout(new GridLayout());
         values[i] = new Label(clientArea, SWT.CENTER);
         values[i].setBackground(tile.getBackground());
         values[i].setFont(FontTools.getTitleFont());
         values[i].setText("-");
         values[i].setLayoutData(new GridData(SWT.CENTER, SWT.CENTER, true, false));
      }
   }

   /**
    * Set displayed values. Null value is shown as "-". Does not update layout.
    *
    * @param index tile index
    * @param value new value
    */
   public void setValue(int index, String value)
   {
      values[index].setText((value != null) ? value : "-");
   }

   /**
    * Reset all tiles to "no value" state.
    */
   public void clear()
   {
      for(Label l : values)
         l.setText("-");
      layout(true, true);
   }
}
