/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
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
package org.netxms.nxmc.modules.datacollection.views.helpers;

import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.swt.SWT;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.modules.datacollection.views.RetentionPolicyManager;

/**
 * Comparator for DCI retention policy list
 */
public class RetentionPolicyComparator extends ViewerComparator
{
   /**
    * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
    */
   @Override
   public int compare(Viewer viewer, Object e1, Object e2)
   {
      RetentionPolicy p1 = (RetentionPolicy)e1;
      RetentionPolicy p2 = (RetentionPolicy)e2;

      int result;
      switch((Integer)((SortableTableViewer)viewer).getTable().getSortColumn().getData("ID"))
      {
         case RetentionPolicyManager.COLUMN_RAW:
            result = Integer.compare(p1.getRetentionTime(), p2.getRetentionTime());
            break;
         case RetentionPolicyManager.COLUMN_HOURLY:
            result = Integer.compare(p1.getHourlyRetention(), p2.getHourlyRetention());
            break;
         case RetentionPolicyManager.COLUMN_DAILY:
            result = Integer.compare(p1.getDailyRetention(), p2.getDailyRetention());
            break;
         case RetentionPolicyManager.COLUMN_DESCRIPTION:
            result = p1.getDescription().compareToIgnoreCase(p2.getDescription());
            break;
         default:
            result = p1.getName().compareToIgnoreCase(p2.getName());
            break;
      }
      return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
   }
}
