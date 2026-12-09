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
package org.netxms.nxmc.modules.dashboards.widgets;

import org.eclipse.jface.resource.JFaceResources;
import org.eclipse.swt.SWT;
import org.eclipse.swt.events.MouseEvent;
import org.eclipse.swt.events.MouseListener;
import org.eclipse.swt.graphics.GC;
import org.eclipse.swt.graphics.Point;
import org.eclipse.swt.graphics.Rectangle;
import org.eclipse.swt.layout.GridData;
import org.eclipse.swt.layout.GridLayout;
import org.eclipse.swt.widgets.Canvas;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.ObjectStatus;
import org.netxms.client.dashboards.DashboardElement;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Dashboard;
import org.netxms.client.objects.NetworkMap;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.modules.dashboards.config.AbstractStatusIndicatorConfig;
import org.netxms.nxmc.modules.dashboards.views.AbstractDashboardView;
import org.netxms.nxmc.modules.dashboards.views.DrilldownDashboardView;
import org.netxms.nxmc.modules.networkmaps.views.AdHocPredefinedMapView;
import org.netxms.nxmc.modules.objects.views.ObjectView;
import org.netxms.nxmc.resources.StatusDisplayInfo;
import org.netxms.nxmc.tools.ViewRefreshController;

/**
 * Common base for status indicator elements: grid of status items drawn according to appearance settings.
 *
 * @param <C> element configuration class
 */
public abstract class AbstractStatusIndicatorElement<C extends AbstractStatusIndicatorConfig> extends ElementWidget
{
   private static final int ITEM_HEIGHT = 36;

   protected final NXCSession session = Registry.getSession();
   protected final C config;

   private ViewRefreshController refreshController = null;

   /**
    * Create element.
    *
    * @param parent parent dashboard control
    * @param element dashboard element
    * @param view owning view
    * @param config element configuration
    */
   protected AbstractStatusIndicatorElement(DashboardControl parent, DashboardElement element, AbstractDashboardView view, C config)
   {
      super(parent, element, view);
      this.config = config;

      processCommonSettings(config);

      GridLayout layout = new GridLayout();
      layout.marginHeight = 16;
      layout.marginWidth = 16;
      layout.verticalSpacing = 16;
      layout.horizontalSpacing = 16;
      layout.numColumns = config.getNumColumns();
      layout.makeColumnsEqualWidth = true;
      getContentArea().setLayout(layout);

      addDisposeListener((e) -> {
         if (refreshController != null)
            refreshController.dispose();
      });
   }

   /**
    * Refresh element data. Called periodically after refresh timer is started.
    */
   protected abstract void refreshData();

   /**
    * Start refresh timer and do initial refresh.
    *
    * @param interval refresh interval in seconds
    */
   protected void startRefreshTimer(int interval)
   {
      refreshController = new ViewRefreshController(view, interval, () -> {
         if (!isDisposed())
            refreshData();
      });
      refreshData();
   }

   /**
    * Create new status item in element's content area.
    *
    * @param label item label
    * @param drillDownObjectId ID of drill-down object (dashboard or network map) or 0
    * @return new status item
    */
   protected StatusItem createItem(String label, long drillDownObjectId)
   {
      StatusItem item = new StatusItem(label, drillDownObjectId);
      item.setLayoutData(new GridData(SWT.FILL, SWT.FILL, true, false));
      return item;
   }

   /**
    * Open drill-down object
    */
   private void openDrillDownObject(long drillDownObjectId)
   {
      if ((view == null) || (drillDownObjectId == 0))
         return;

      AbstractObject object = session.findObjectById(drillDownObjectId);
      if (object == null)
         return;

      if (object instanceof Dashboard)
      {
         Dashboard dashboard = (Dashboard)object;
         AbstractObject dashboardContext = (view instanceof AbstractDashboardView) ? ((AbstractDashboardView)view).getDashboardContext() : null;
         long dashboardContextId = (dashboardContext != null) ? dashboardContext.getObjectId() : 0;
         long contextObjectId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
         view.openView(new DrilldownDashboardView(dashboard, dashboardContextId, contextObjectId));
      }
      else if (object instanceof NetworkMap)
      {
         NetworkMap map = (NetworkMap)object;
         long contextObjectId = (view instanceof ObjectView) ? ((ObjectView)view).getObjectId() : 0;
         view.openView(new AdHocPredefinedMapView(contextObjectId, map));
      }
   }

   /**
    * Widget that draws single status item
    */
   protected class StatusItem extends Canvas
   {
      private String label;
      private long drillDownObjectId;
      private ObjectStatus status = ObjectStatus.UNKNOWN;
      private boolean mouseDown = false;

      /**
       * Create new status item.
       *
       * @param label item label
       * @param drillDownObjectId ID of drill-down object or 0
       */
      StatusItem(String label, long drillDownObjectId)
      {
         super(getContentArea(), SWT.NONE);

         this.label = (label != null) ? label : "";
         setDrillDownObjectId(drillDownObjectId);

         setBackground(getContentArea().getBackground());
         addPaintListener((e) -> drawContent(e.gc));

         addMouseListener(new MouseListener() {
            @Override
            public void mouseDown(MouseEvent e)
            {
               if (e.button == 1)
                  mouseDown = true;
            }

            @Override
            public void mouseUp(MouseEvent e)
            {
               if ((e.button == 1) && mouseDown)
               {
                  mouseDown = false;
                  openDrillDownObject(StatusItem.this.drillDownObjectId);
               }
            }

            @Override
            public void mouseDoubleClick(MouseEvent e)
            {
               mouseDown = false;
            }
         });
      }

      /**
       * Draw item content
       *
       * @param gc graphics context
       */
      private void drawContent(GC gc)
      {
         gc.setAntialias(SWT.ON);
         ObjectStatus displayedStatus = config.isFullColorRange() ? status : ((status == ObjectStatus.NORMAL) ? ObjectStatus.NORMAL : ObjectStatus.CRITICAL);
         gc.setBackground(StatusDisplayInfo.getStatusColor(displayedStatus));

         Rectangle clientArea = getClientArea();
         Rectangle indicatorRect;
         switch(config.getLabelType())
         {
            case AbstractStatusIndicatorConfig.LABEL_INSIDE:
               indicatorRect = new Rectangle(0, (clientArea.height - ITEM_HEIGHT) / 2, clientArea.width, ITEM_HEIGHT);
               break;
            case AbstractStatusIndicatorConfig.LABEL_OUTSIDE:
               indicatorRect = new Rectangle(0, (clientArea.height - ITEM_HEIGHT) / 2, ITEM_HEIGHT, ITEM_HEIGHT);
               break;
            case AbstractStatusIndicatorConfig.LABEL_NONE:
               indicatorRect = new Rectangle((clientArea.width - ITEM_HEIGHT) / 2, (clientArea.height - ITEM_HEIGHT) / 2, ITEM_HEIGHT, ITEM_HEIGHT);
               break;
            default:
               return; // invalid configuration
         }

         switch(config.getShape())
         {
            case AbstractStatusIndicatorConfig.SHAPE_CIRCLE:
               gc.fillOval(indicatorRect.x, indicatorRect.y, indicatorRect.width, indicatorRect.height);
               break;
            case AbstractStatusIndicatorConfig.SHAPE_RECTANGLE:
               gc.fillRectangle(indicatorRect);
               break;
            case AbstractStatusIndicatorConfig.SHAPE_ROUNDED_RECTANGLE:
               gc.fillRoundRectangle(indicatorRect.x, indicatorRect.y, indicatorRect.width, indicatorRect.height, 8, 8);
               break;
         }

         if (config.getLabelType() != AbstractStatusIndicatorConfig.LABEL_NONE)
         {
            gc.setFont(JFaceResources.getBannerFont());
            Point textExtent = gc.textExtent(label);
            if (config.getLabelType() == AbstractStatusIndicatorConfig.LABEL_INSIDE)
            {
               gc.setForeground(StatusDisplayInfo.getStatusFillTextColor(displayedStatus));
               gc.drawText(label, (clientArea.width - textExtent.x) / 2, (clientArea.height - textExtent.y) / 2);
            }
            else
            {
               gc.setBackground(getBackground());
               gc.drawText(label, ITEM_HEIGHT + 4, (clientArea.height - textExtent.y) / 2);
            }
         }
      }

      /**
       * @see org.eclipse.swt.widgets.Control#computeSize(int, int, boolean)
       */
      @Override
      public Point computeSize(int wHint, int hHint, boolean changed)
      {
         return new Point((wHint == SWT.DEFAULT) ? ITEM_HEIGHT : wHint, ITEM_HEIGHT);
      }

      /**
       * Get item label.
       *
       * @return item label
       */
      public String getLabel()
      {
         return label;
      }

      /**
       * Set item label and redraw if it was changed.
       *
       * @param label new label
       */
      public void setLabel(String label)
      {
         if (label == null)
            label = "";
         if (!this.label.equals(label))
         {
            this.label = label;
            redraw();
         }
      }

      /**
       * Set drill-down object.
       *
       * @param drillDownObjectId ID of drill-down object or 0
       */
      public void setDrillDownObjectId(long drillDownObjectId)
      {
         this.drillDownObjectId = drillDownObjectId;
         setCursor(getDisplay().getSystemCursor((drillDownObjectId != 0) ? SWT.CURSOR_HAND : SWT.CURSOR_ARROW));
      }

      /**
       * Set new status and redraw if it was changed.
       *
       * @param status new status
       */
      public void setStatus(ObjectStatus status)
      {
         if (this.status != status)
         {
            this.status = status;
            redraw();
         }
      }

      /**
       * Show or hide item. Hidden item is excluded from layout.
       *
       * @param visible true to show item
       */
      public void setItemVisible(boolean visible)
      {
         setVisible(visible);
         ((GridData)getLayoutData()).exclude = !visible;
      }
   }
}
