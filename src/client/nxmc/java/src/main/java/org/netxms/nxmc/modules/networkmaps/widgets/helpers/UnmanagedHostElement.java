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

import org.netxms.client.maps.elements.NetworkMapElement;

/**
 * Map element for a host that is not a NetXMS object (for example a conversation peer seen by a traffic
 * analyzer), or for a group of such hosts. Exists only in ad-hoc maps built by the console and is never
 * sent to the server.
 */
public class UnmanagedHostElement extends NetworkMapElement
{
   private String label;
   private String toolTip;
   private boolean group;
   private Object data;

   /**
    * Create element.
    *
    * @param id element ID
    * @param label label shown under the icon
    * @param toolTip tooltip text (can be null)
    * @param group true if element represents group of hosts
    * @param data application data associated with element (can be null)
    */
   public UnmanagedHostElement(long id, String label, String toolTip, boolean group, Object data)
   {
      super(id);
      this.label = label;
      this.toolTip = toolTip;
      this.group = group;
      this.data = data;
   }

   /**
    * @return label shown under the icon
    */
   public String getLabel()
   {
      return label;
   }

   /**
    * @return tooltip text or null
    */
   public String getToolTip()
   {
      return toolTip;
   }

   /**
    * @return true if element represents group of hosts
    */
   public boolean isGroup()
   {
      return group;
   }

   /**
    * @return application data associated with element
    */
   public Object getData()
   {
      return data;
   }
}
