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
import org.eclipse.jface.viewers.ViewerFilter;
import org.netxms.client.topology.LinkLayerNeighborRecord;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.views.AbstractViewerFilter;
import org.netxms.nxmc.modules.objects.views.LinkLayerNeighborsView;

/**
 * Filter for link layer neighbor records
 */
public class LinkLayerNeighborFilter extends ViewerFilter implements AbstractViewerFilter
{
   private LinkLayerNeighborLabelProvider labelProvider;
   private TokenizedFilter filter = new TokenizedFilter(null);

   /**
    * Create filter.
    *
    * @param labelProvider label provider used to get text for matching
    */
   public LinkLayerNeighborFilter(LinkLayerNeighborLabelProvider labelProvider)
   {
      this.labelProvider = labelProvider;
   }

   /**
    * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
    */
   @Override
   public boolean select(Viewer viewer, Object parentElement, Object element)
   {
      if (filter.isEmpty())
         return true;

      LinkLayerNeighborRecord r = (LinkLayerNeighborRecord)element;
      return filter.matches(labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_SOURCE),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_PROTOCOL),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_LOCAL_PORT),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_LOCAL_INTERFACE),
            r.getRemoteSystemName(), r.getRemoteChassisId(),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_REMOTE_PORT),
            r.getRemotePortName(),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_REMOTE_ADDRESS),
            r.getRemoteSystemDescription(),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_PEER),
            labelProvider.getColumnText(r, LinkLayerNeighborsView.COLUMN_PEER_INTERFACE));
   }

   /**
    * @see org.netxms.nxmc.base.views.AbstractViewerFilter#setFilterString(java.lang.String)
    */
   @Override
   public void setFilterString(String filterString)
   {
      this.filter = new TokenizedFilter(filterString);
   }
}
