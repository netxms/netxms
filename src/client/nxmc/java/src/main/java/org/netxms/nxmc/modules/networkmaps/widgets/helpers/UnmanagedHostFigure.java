/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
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
package org.netxms.nxmc.modules.networkmaps.widgets.helpers;

import org.eclipse.draw2d.BorderLayout;
import org.eclipse.draw2d.Figure;
import org.eclipse.draw2d.Graphics;
import org.eclipse.draw2d.Label;
import org.eclipse.draw2d.PositionConstants;
import org.eclipse.draw2d.geometry.Dimension;
import org.eclipse.draw2d.geometry.Rectangle;
import org.eclipse.swt.SWT;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Image;
import org.eclipse.swt.widgets.Display;

/**
 * Figure for unmanaged host element: icon with label, dashed frame for host groups
 */
public class UnmanagedHostFigure extends Figure
{
   private static final int IMAGE_MARGIN_Y = 4;
   private static final int FRAME_MARGIN = 4;
   private static final Color SELECTION_COLOR = new Color(Display.getCurrent(), 132, 0, 200);

   private UnmanagedHostElement element;
   private MapLabelProvider labelProvider;
   private Image image;
   private Label label;

   /**
    * Create figure.
    *
    * @param element map element
    * @param labelProvider map label provider
    * @param image icon
    */
   public UnmanagedHostFigure(UnmanagedHostElement element, MapLabelProvider labelProvider, Image image)
   {
      this.element = element;
      this.labelProvider = labelProvider;
      this.image = image;

      setLayoutManager(new BorderLayout());
      label = new Label(element.getLabel());
      label.setFont(labelProvider.getLabelFont());
      label.setLabelAlignment(PositionConstants.CENTER);
      add(label, BorderLayout.BOTTOM);
      setOpaque(false);

      org.eclipse.swt.graphics.Rectangle imageBounds = image.getBounds();
      Dimension ls = label.getPreferredSize(-1, -1);
      setSize(Math.max(ls.width, imageBounds.width + FRAME_MARGIN * 2), imageBounds.height + IMAGE_MARGIN_Y * 2 + ls.height);
   }

   /**
    * @see org.eclipse.draw2d.Figure#paintFigure(org.eclipse.draw2d.Graphics)
    */
   @Override
   protected void paintFigure(Graphics gc)
   {
      gc.setAntialias(SWT.ON);
      Rectangle rect = getBounds();
      org.eclipse.swt.graphics.Rectangle imageBounds = image.getBounds();
      int imageOffset = (rect.width - imageBounds.width) / 2;
      Rectangle frame = new Rectangle(rect.x + imageOffset - FRAME_MARGIN, rect.y + IMAGE_MARGIN_Y - FRAME_MARGIN,
            imageBounds.width + FRAME_MARGIN * 2, imageBounds.height + FRAME_MARGIN * 2);
      if (labelProvider.isElementSelected(element))
      {
         gc.setForegroundColor(SELECTION_COLOR);
         gc.setLineWidth(3);
         gc.setLineStyle(SWT.LINE_DOT);
         gc.drawRoundRectangle(frame, 16, 16);
      }
      else if (element.isGroup())
      {
         gc.setForegroundColor(Display.getCurrent().getSystemColor(SWT.COLOR_DARK_GRAY));
         gc.setLineWidth(1);
         gc.setLineStyle(SWT.LINE_DASH);
         gc.drawRoundRectangle(frame, 16, 16);
      }
      gc.drawImage(image, rect.x + imageOffset, rect.y + IMAGE_MARGIN_Y);
   }
}
