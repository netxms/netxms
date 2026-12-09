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
package org.netxms.nxmc.modules.dashboards.config;

import org.simpleframework.xml.Element;

/**
 * Appearance settings common for status indicator and scripted status indicator
 */
public abstract class AbstractStatusIndicatorConfig extends DashboardElementConfig
{
   public static final int SHAPE_CIRCLE = 0;
   public static final int SHAPE_RECTANGLE = 1;
   public static final int SHAPE_ROUNDED_RECTANGLE = 2;

   public static final int LABEL_NONE = 0;
   public static final int LABEL_INSIDE = 1;
   public static final int LABEL_OUTSIDE = 2;

   @Element(required = false)
   private int numColumns = 1;

   @Element(required = false)
   private boolean fullColorRange = false;

   @Element(required = false)
   private int shape = SHAPE_CIRCLE;

   @Element(required = false)
   private int labelType = LABEL_NONE;

   /**
    * @return the fullColorRange
    */
   public boolean isFullColorRange()
   {
      return fullColorRange;
   }

   /**
    * @param fullColorRange the fullColorRange to set
    */
   public void setFullColorRange(boolean fullColorRange)
   {
      this.fullColorRange = fullColorRange;
   }

   /**
    * @return the numColumns
    */
   public int getNumColumns()
   {
      return numColumns;
   }

   /**
    * @param numColumns the numColumns to set
    */
   public void setNumColumns(int numColumns)
   {
      this.numColumns = numColumns;
   }

   /**
    * @return the shape
    */
   public int getShape()
   {
      return shape;
   }

   /**
    * @param shape the shape to set
    */
   public void setShape(int shape)
   {
      this.shape = shape;
   }

   /**
    * @return the labelType
    */
   public int getLabelType()
   {
      return labelType;
   }

   /**
    * @param labelType the labelType to set
    */
   public void setLabelType(int labelType)
   {
      this.labelType = labelType;
   }
}
