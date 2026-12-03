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
package org.netxms.nxmc.modules.objects.views.helpers;

import org.eclipse.jface.viewers.Viewer;
import org.eclipse.jface.viewers.ViewerComparator;
import org.eclipse.swt.SWT;
import org.eclipse.swt.widgets.TableColumn;
import org.netxms.client.constants.LinkLayerDataSource;
import org.netxms.client.topology.LinkLayerNeighborRecord;
import org.netxms.nxmc.base.widgets.SortableTableViewer;
import org.netxms.nxmc.modules.objects.views.LinkLayerNeighborsView;

/**
 * Comparator for link layer neighbor records. Records stay in collection order until a sort column is selected.
 */
public class LinkLayerNeighborComparator extends ViewerComparator
{
   private LinkLayerNeighborLabelProvider labelProvider;

   /**
    * Create comparator.
    *
    * @param labelProvider label provider used for text columns
    */
   public LinkLayerNeighborComparator(LinkLayerNeighborLabelProvider labelProvider)
   {
      this.labelProvider = labelProvider;
   }

   /**
    * @see org.eclipse.jface.viewers.ViewerComparator#compare(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
    */
   @Override
   public int compare(Viewer viewer, Object e1, Object e2)
   {
      TableColumn sortColumn = ((SortableTableViewer)viewer).getTable().getSortColumn();
      if (sortColumn == null)
         return 0;

      LinkLayerNeighborRecord r1 = (LinkLayerNeighborRecord)e1;
      LinkLayerNeighborRecord r2 = (LinkLayerNeighborRecord)e2;

      int column = (Integer)sortColumn.getData("ID");
      int result;
      if ((column == LinkLayerNeighborsView.COLUMN_LOCAL_PORT) && r1.getLocalPortName().isEmpty() && r2.getLocalPortName().isEmpty() &&
          (r1.getSource() != LinkLayerDataSource.NDP) && (r2.getSource() != LinkLayerDataSource.NDP))
      {
         result = Integer.compareUnsigned(r1.getLocalPort(), r2.getLocalPort());
      }
      else
      {
         result = labelProvider.getColumnText(r1, column).compareToIgnoreCase(labelProvider.getColumnText(r2, column));
      }
      return (((SortableTableViewer)viewer).getTable().getSortDirection() == SWT.UP) ? result : -result;
   }
}
