/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2022 Raden Solutions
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
package org.netxms.nxmc.modules.objects.widgets;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.events.MouseListener;
import org.eclipse.swt.events.MouseTrackListener;
import org.eclipse.swt.events.PaintEvent;
import org.eclipse.swt.events.PaintListener;
import org.eclipse.swt.graphics.Color;
import org.eclipse.swt.graphics.Font;
import org.eclipse.swt.graphics.GC;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.RGB;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swt.widgets.Canvas;
import org.eclipse.swt.widgets.Composite;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Interface;
import org.netxms.client.topology.Port;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortCalculator;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortCalculatorDownUpLeftRight;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortCalculatorLeftRightDownUp;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortCalculatorLeftRightUpDown;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortCalculatorUpDownLeftRight;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortInfo;
import org.netxms.nxmc.modules.objects.widgets.helpers.PortSelectionListener;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.resources.ThemeEngine;
import org.netxms.nxmc.tools.ColorCache;
import org.netxms.nxmc.tools.FontTools;
import org.netxms.nxmc.tools.WidgetHelper;

/**
 * Widget for displaying single slot in device view
 */
public class SlotViewWidget extends Canvas implements PaintListener, MouseListener, MouseTrackListener
{
   // Slot layouts
   private static final int NDD_PN_UNKNOWN = 0; // port layout not known to driver, default used (layout 4)
   private static final int NDD_PN_CUSTOM = 1;  // custom layout, driver defines location of each port
   private static final int NDD_PN_LR_UD = 2;   // left-to-right, then up-down:
                                                //  1 2 3 4
                                                //  5 6 7 8
   private static final int NDD_PN_LR_DU = 3;   // left-to-right, then down-up:
                                                //  5 6 7 8
                                                //  1 2 3 4
   private static final int NDD_PN_UD_LR = 4;   // up-down, then left-right:
                                                //  1 3 5 7
                                                //  2 4 6 8
   private static final int NDD_PN_DU_LR = 5;   // down-up, then left-right:
                                                //  2 4 6 8
                                                //  1 3 5 7
   
	public static final int DISPLAY_MODE_NONE = 0;
   public static final int DISPLAY_MODE_STATE = 1;
   public static final int DISPLAY_MODE_STATUS = 2;

	private List<PortInfo> ports = new ArrayList<PortInfo>();
	private int rowCount;
	private int numberingScheme;
	private String slotName;
	private Point nameSize;
	private int displayMode = DISPLAY_MODE_NONE;
   private int scale = 100;
   private int portWidth = PortCalculator.DEFAULT_PORT_WIDTH;
   private int portHeight = PortCalculator.DEFAULT_PORT_HEIGHT;
   private Font labelFont = null;
	private PortInfo selection = null;
	private Set<PortSelectionListener> selectionListeners = new HashSet<PortSelectionListener>();
	private ColorCache colors;
	private PortLocationFinder finder = new PortLocationFinder();
   private AbstractObject tooltipObject = null;
   private ObjectPopupDialog tooltipDialog = null;
   private RGB colorBackground = ThemeEngine.getBackgroundColorDefinition("DeviceView.Port");
   private RGB colorHighlight = ThemeEngine.getBackgroundColorDefinition("DeviceView.PortHighlight");
   private Map<Long, RGB> aggregateColors = null;

	/**
	 * @param parent
	 * @param style
	 */
	public SlotViewWidget(Composite parent, int style, String slotName, int rowCount, int numberingScheme)
	{
		super(parent, style | SWT.BORDER | SWT.DOUBLE_BUFFERED);
		this.slotName = slotName;
		this.numberingScheme = numberingScheme;
		if (rowCount == 0)
		   this.rowCount = 2; // For when row count is not yet received from driver
		else
		   this.rowCount = rowCount;

		colors = new ColorCache(this);

		GC gc = new GC(getDisplay());
		nameSize = gc.textExtent(slotName);
		gc.dispose();

		addPaintListener(this);
		addMouseListener(this);
      WidgetHelper.attachMouseTrackListener(this, this);
	}

   /**
    * @see org.eclipse.swt.widgets.Widget#dispose()
    */
	@Override
   public void dispose()
   {
      removePaintListener(this);
      if (labelFont != null)
         labelFont.dispose();
      super.dispose();
   }

   /**
    * Set port size scale. Port boxes, spacing between them, and port number font are scaled proportionally.
    *
    * @param scale scale in percents (100 = default size)
    */
   public void setScale(int scale)
   {
      this.scale = scale;
      portWidth = PortCalculator.scaled(PortCalculator.DEFAULT_PORT_WIDTH, scale);
      portHeight = PortCalculator.scaled(PortCalculator.DEFAULT_PORT_HEIGHT, scale);

      if (labelFont != null)
      {
         labelFont.dispose();
         labelFont = null;
      }
      int baseHeight = getFont().getFontData()[0].getHeight();
      int adjustment = Math.max(baseHeight * scale / 100, 4) - baseHeight;
      if (adjustment != 0)
         labelFont = FontTools.createAdjustedFont(getFont(), adjustment);
   }

   /**
    * Get port size scale.
    *
    * @return scale in percents
    */
   public int getScale()
   {
      return scale;
   }

   /**
    * Set colors for marking members of link aggregation interfaces.
    *
    * @param aggregateColors marker colors by object ID of link aggregation interface
    */
   public void setAggregateColors(Map<Long, RGB> aggregateColors)
   {
      this.aggregateColors = aggregateColors;
   }

   /**
    * Add port to view
    *
    * @param p port information
    */
	public void addPort(PortInfo p)
	{
		ports.add(p);
	}

   /**
    * @see org.eclipse.swt.events.PaintListener#paintControl(org.eclipse.swt.events.PaintEvent)
    */
	@Override
	public void paintControl(PaintEvent e)
	{
		e.gc.drawText(slotName, PortCalculator.HORIZONTAL_MARGIN, (getSize().y - nameSize.y) / 2);
      if (labelFont != null)
         e.gc.setFont(labelFont);

      finder.clear();

      List<List<PortInfo>> cages = buildCages();
      int pic = 0;
      Point pos = null;
      PortCalculator portCalculator = createPortCalculator(nameSize.x, cages.size());
      for(List<PortInfo> cage : cages)
		{
         if (cage.get(0).getPIC() != pic)
         {
            pic = cage.get(0).getPIC();
            if (pos != null)
               portCalculator = createPortCalculator(pos.x + portWidth, cages.size());
         }
         pos = portCalculator.calculateNextPos();
         drawCage(cage, pos, e.gc);
		}
	}

   /**
    * Group ports into cages. Each cage corresponds to one port on device front panel and contains either single port or all
    * interfaces (lanes) of a split (breakout) port. Ports that are not split (with negative lane number) are never grouped, even
    * if they have same location (some drivers report same location for interfaces of different type with same number). Ports are
    * expected to be sorted by PIC, port, and lane, so within same location ports that are not split always precede lanes.
    *
    * @return list of cages
    */
   private List<List<PortInfo>> buildCages()
   {
      List<List<PortInfo>> cages = new ArrayList<List<PortInfo>>();
      List<PortInfo> cage = null;
      for(PortInfo p : ports)
      {
         if ((cage == null) || (cage.get(0).getLane() < 0) || (cage.get(0).getPIC() != p.getPIC()) || (cage.get(0).getPort() != p.getPort()))
         {
            cage = new ArrayList<PortInfo>(4);
            cages.add(cage);
         }
         cage.add(p);
      }
      return cages;
   }

   /**
    * Draw single cage. Cage with one port is drawn as single rectangle, and lanes of split port are drawn as subdivisions of the
    * cage rectangle (in one row for two lanes, in two rows otherwise).
    *
    * @param cage ports in cage
    * @param point coordinates of top left corner
    * @param gc graphics context
    */
   private void drawCage(List<PortInfo> cage, Point point, GC gc)
   {
      final String label = Integer.toString(cage.get(0).getPort());
      if (cage.size() == 1)
      {
         drawPort(cage.get(0), new Rectangle(point.x, point.y, portWidth, portHeight), gc);
      }
      else
      {
         int rows = (cage.size() > 2) ? 2 : 1;
         int columns = (cage.size() + rows - 1) / rows;
         for(int i = 0; i < cage.size(); i++)
         {
            int row = i / columns;
            int column = i % columns;
            int x1 = point.x + portWidth * column / columns;
            int x2 = point.x + portWidth * (column + 1) / columns;
            int y1 = point.y + portHeight * row / rows;
            int y2 = point.y + portHeight * (row + 1) / rows;
            drawPort(cage.get(i), new Rectangle(x1, y1, x2 - x1, y2 - y1), gc);
         }

         int width = gc.getLineWidth();
         gc.setLineWidth(2);
         gc.drawRectangle(point.x, point.y, portWidth, portHeight);
         gc.setLineWidth(width);
      }

      Point ext = gc.textExtent(label);
      gc.drawText(label, point.x + (portWidth - ext.x) / 2, point.y + (portHeight - ext.y) / 2, true);
   }

   /**
    * Create new port calculator based on numbering scheme
    *
    * @param baseX base X coordinate
    * @param portCount number of ports on device front panel shown in this slot
    * @return port calculator
    */
   private PortCalculator createPortCalculator(int baseX, int portCount)
   {
      switch(numberingScheme)
      {
         case NDD_PN_DU_LR:
            return new PortCalculatorDownUpLeftRight(baseX, rowCount, scale);
         case NDD_PN_LR_UD:
            return new PortCalculatorLeftRightUpDown(baseX, portCount, rowCount, scale);
         case NDD_PN_LR_DU:
            return new PortCalculatorLeftRightDownUp(baseX, portCount, rowCount, scale);
         case NDD_PN_CUSTOM:
         case NDD_PN_UNKNOWN:
         case NDD_PN_UD_LR:
         default:
            return new PortCalculatorUpDownLeftRight(baseX, rowCount, scale);
      }
   }

	/**
    * Draw single port (or single lane of a split port)
    *
    * @param p port information
    * @param rect rectangle occupied by the port
    * @param gc graphics context
    */
   private void drawPort(PortInfo p, Rectangle rect, GC gc)
	{
		finder.addPortLocation(rect, p);

		if (displayMode == DISPLAY_MODE_STATE)
		{
			ObjectStatus status = ObjectStatus.UNKNOWN;
			switch(p.getAdminState())
			{
				case Interface.ADMIN_STATE_DOWN:
				case Interface.ADMIN_STATE_TESTING:
					status = ObjectStatus.DISABLED;
					break;
				case Interface.ADMIN_STATE_UP:
					switch(p.getOperState())
					{
						case Interface.OPER_STATE_DOWN:
							status = ObjectStatus.CRITICAL;
							break;
						case Interface.OPER_STATE_TESTING:
						case Interface.OPER_STATE_DORMANT:
							status = ObjectStatus.MINOR;
							break;
						case Interface.OPER_STATE_UP:
							status = ObjectStatus.NORMAL;
							break;
					}
					break;
			}
			gc.setBackground(StatusDisplayInfo.getStatusColor(status));
		}
      else if (displayMode == DISPLAY_MODE_STATUS)
      {
         gc.setBackground(StatusDisplayInfo.getStatusColor(p.getStatus()));
      }
      else if (p.isHighlighted())
      {
         gc.setBackground(colors.create(colorHighlight));
      }
		else
		{
         gc.setBackground(colors.create(colorBackground));
		}
      gc.setAlpha(127);
      gc.fillRectangle(rect);
      gc.setAlpha(255);

      // Members of same link aggregation interface are marked with bar of same color
      RGB aggregateColor = ((aggregateColors != null) && (p.getAggregateId() != 0)) ? aggregateColors.get(p.getAggregateId()) : null;
      if (aggregateColor != null)
      {
         int height = Math.max(rect.height / 5, 3);
         gc.setBackground(colors.create(aggregateColor));
         gc.fillRectangle(rect.x, rect.y + rect.height - height, rect.width, height);
         gc.drawLine(rect.x, rect.y + rect.height - height, rect.x + rect.width, rect.y + rect.height - height);
      }

		gc.drawRectangle(rect);
		
      if (p.isHighlighted() && displayMode != DISPLAY_MODE_NONE)
      {
         Color c = gc.getForeground();
         int width = gc.getLineWidth();
         gc.setLineWidth(4);
         gc.setForeground(colors.create(colorHighlight));
         gc.drawRectangle(rect.x, rect.y, rect.width, rect.height);
         gc.setForeground(c);
         gc.setLineWidth(width);
      }
		
		if (selection == p)
		{
			gc.setLineStyle(SWT.LINE_DOT);
			gc.drawRectangle(rect.x + 2, rect.y + 2, rect.width - 4, rect.height - 4);
			gc.setLineStyle(SWT.LINE_SOLID);
		}
	}

   /**
    * @see org.eclipse.swt.widgets.Composite#computeSize(int, int, boolean)
    */
	@Override
	public Point computeSize(int wHint, int hHint, boolean changed)
	{
      int pic = 0;
      int maxX = 0;
      int maxY = 0;
      Point pos = null;
      List<List<PortInfo>> cages = buildCages();
      PortCalculator portCalculator = createPortCalculator(nameSize.x, cages.size());
      for(List<PortInfo> cage : cages)
      {
         if (cage.get(0).getPIC() != pic)
         {
            pic = cage.get(0).getPIC();
            if (pos != null)
               portCalculator = createPortCalculator(pos.x + portWidth, cages.size());
         }
         pos = portCalculator.calculateNextPos();
         if (pos.x > maxX)
            maxX = pos.x;
         if (pos.y > maxY)
            maxY = pos.y;
      }

      return new Point(maxX + portWidth + PortCalculator.HORIZONTAL_MARGIN, maxY + portHeight + PortCalculator.VERTICAL_MARGIN);
	}

	/**
	 * @return the portStatusVisible
	 */
	public int getPortDisplayMode()
	{
		return displayMode;
	}

	/**
	 * @param portStatusVisible the portStatusVisible to set
	 */
	public void setPortDisplayMode(int displayMode)
	{
		this.displayMode = displayMode;
	}

	/**
	 * Clear port highlight
	 */
	void clearHighlight()
	{
		for(PortInfo pi : ports)
			pi.setHighlighted(false);
	}

	/**
	 * Add port highlight
	 * 
	 * @param p
	 */
	void addHighlight(Port p)
	{
		for(PortInfo pi : ports)
         if ((pi.getPIC() == p.getPIC()) && (pi.getPort() == p.getPort()) && (pi.getLane() == p.getLane()))
				pi.setHighlighted(true);
	}

   /**
    * @see org.eclipse.swt.events.MouseListener#mouseDoubleClick(org.eclipse.swt.events.MouseEvent)
    */
	@Override
	public void mouseDoubleClick(MouseEvent e)
	{
	}

   /**
    * @see org.eclipse.swt.events.MouseListener#mouseDown(org.eclipse.swt.events.MouseEvent)
    */
	@Override
	public void mouseDown(MouseEvent e)
	{
		PortInfo p = finder.findPortInfo(e.x, e.y);
		if (p != null && p != selection)
		{
			selection = p;
			redraw();
			for(PortSelectionListener listener : selectionListeners)
				listener.portSelected(p);
		}
	}

   /**
    * @see org.eclipse.swt.events.MouseListener#mouseUp(org.eclipse.swt.events.MouseEvent)
    */
	@Override
	public void mouseUp(MouseEvent e)
	{
	}

   /**
    * @see org.eclipse.swt.events.MouseTrackListener#mouseEnter(org.eclipse.swt.events.MouseEvent)
    */
   @Override
   public void mouseEnter(MouseEvent e)
   {
   }

   /**
    * @see org.eclipse.swt.events.MouseTrackListener#mouseExit(org.eclipse.swt.events.MouseEvent)
    */
   @Override
   public void mouseExit(MouseEvent e)
   {
      if ((tooltipDialog != null) && (tooltipDialog.getShell() != null) && !tooltipDialog.getShell().isDisposed() && (e.display.getActiveShell() != tooltipDialog.getShell()))
      {
         tooltipDialog.close();
         tooltipDialog = null;
      }
      tooltipObject = null;
   }

   /**
    * @see org.eclipse.swt.events.MouseTrackListener#mouseHover(org.eclipse.swt.events.MouseEvent)
    */
   @Override
   public void mouseHover(MouseEvent e)
   {
      PortInfo p = finder.findPortInfo(e.x, e.y);
      AbstractObject object = (p != null) ? Registry.getSession().findObjectById(p.getInterfaceObjectId()) : null;
      if ((object != null) && ((object != tooltipObject) || (tooltipDialog == null) || (tooltipDialog.getShell() == null) || tooltipDialog.getShell().isDisposed()))
      {
         if ((tooltipDialog != null) && (tooltipDialog.getShell() != null) && !tooltipDialog.getShell().isDisposed())
            tooltipDialog.close();
      
         tooltipObject = object;
         tooltipDialog = new ObjectPopupDialog(getShell(), object, toDisplay(e.x, e.y));
         tooltipDialog.open();
      }
      else if ((object == null) && (tooltipDialog != null) && (tooltipDialog.getShell() != null) && !tooltipDialog.getShell().isDisposed())
      {
         tooltipDialog.close();
         tooltipDialog = null;
      }
   }
	
	/**
	 * @return the selection
	 */
	public PortInfo getSelection()
	{
		return selection;
	}
	
	/**
	 * Add selection listener
	 * 
	 * @param listener
	 */
	public void addSelectionListener(PortSelectionListener listener)
	{
		selectionListeners.add(listener);
	}
	
	/**
	 * Remove selection listener
	 * 
	 * @param listener
	 */
	public void removeSelectionListener(PortSelectionListener listener)
	{
		selectionListeners.remove(listener);
	}

	@SuppressWarnings("rawtypes")
	private class PortLocationFinder
	{
	   private HashMap<Rectangle, PortInfo> portLocations = new HashMap<Rectangle, PortInfo>();
	   private List<Rectangle> sortedRectangles = new ArrayList<Rectangle>();
      private Comparator rectangleComparator;
	   
	   public PortLocationFinder()
	   {
	      rectangleComparator = new Comparator<Rectangle>() {
            @Override
            public int compare(Rectangle r1, Rectangle r2)
            {
               return r1.x - r2.x;
            }
	      };
	   }

      /**
       * Remove all registered port locations
       */
      private void clear()
      {
         portLocations.clear();
         sortedRectangles.clear();
      }

	   /**
	    * Add port and its rectangle to the map
	    * @param rect
	    * @param port
	    */
      @SuppressWarnings("unchecked")
      private void addPortLocation(Rectangle rect, PortInfo port)
	   {
         portLocations.put(rect, port);
	      sortedRectangles.add(rect);
	      Collections.sort(sortedRectangles, rectangleComparator);
	   }
	   
	   /**
	    * Find PortInfo by coordinates
	    * @param x
	    * @param y
	    * @return PortInfo
	    */
	   private PortInfo findPortInfo(int x, int y)
	   {
	      for(Rectangle r : sortedRectangles)
	      {
	         if ((x >= r.x) && x < (r.x + r.width))
	         {
               if (r.contains(x, y))
                  return portLocations.get(r);
	         }
	      }
	         
	      return null;	            
	   }
	}
}
