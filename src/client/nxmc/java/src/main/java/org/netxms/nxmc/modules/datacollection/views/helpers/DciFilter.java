/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2024 Victor Kirhenshtein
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
import org.eclipse.jface.viewers.ViewerFilter;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.base.helpers.TokenizedFilter;
import org.netxms.nxmc.base.views.AbstractViewerFilter;

/**
 * Filter for DCi editor
 */
public class DciFilter extends ViewerFilter implements AbstractViewerFilter
{
   private TokenizedFilter filter = new TokenizedFilter(null);
   private boolean hideTemplateItems = false;

   /**
    * @see org.eclipse.jface.viewers.ViewerFilter#select(org.eclipse.jface.viewers.Viewer, java.lang.Object, java.lang.Object)
    */
	@Override
	public boolean select(Viewer viewer, Object parentElement, Object element)
	{
      if (element instanceof DciGroup)
         return ((DciGroup)element).hasVisibleElements(this, viewer);

      final DataCollectionObject dci = (DataCollectionObject)element;
      if (hideTemplateItems && dci.getTemplateId() != 0)
         return false;

      RetentionPolicy policy = (dci.getRetentionType() == DataCollectionObject.RETENTION_POLICY) ? Registry.getSession().findRetentionPolicyById(dci.getRetentionPolicyId()) : null;
      return filter.matches(dci.getDescription(), dci.getName(), Long.toString(dci.getId()), dci.getUserTag(), (policy != null) ? policy.getName() : "");
	}

	/**
	 * @return the filterString
	 */
	public String getFilterString()
	{
      return filter.getFilterString();
	}

	/**
	 * @param filterString the filterString to set
	 */
	public void setFilterString(String filterString)
	{
      this.filter = new TokenizedFilter(filterString);
	}

   /**
    * @param hideTemplateItems the hideTemplateItems to set
    */
   public void setHideTemplateItems(boolean hideTemplateItems)
   {
      this.hideTemplateItems = hideTemplateItems;
   }
}
