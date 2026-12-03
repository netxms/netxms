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

import org.eclipse.jface.viewers.ITableLabelProvider;
import org.eclipse.jface.viewers.LabelProvider;
import org.eclipse.swt.graphics.Image;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.LinkLayerDataSource;
import org.netxms.client.topology.LinkLayerNeighborRecord;
import org.netxms.nxmc.Registry;
import org.netxms.nxmc.localization.LocalizationHelper;
import org.netxms.nxmc.modules.objects.views.LinkLayerNeighborsView;
import org.xnap.commons.i18n.I18n;

/**
 * Label provider for link layer neighbors view
 */
public class LinkLayerNeighborLabelProvider extends LabelProvider implements ITableLabelProvider
{
   private final I18n i18n = LocalizationHelper.getI18n(LinkLayerNeighborLabelProvider.class);

   private NXCSession session = Registry.getSession();

   /**
    * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnImage(java.lang.Object, int)
    */
   @Override
   public Image getColumnImage(Object element, int columnIndex)
   {
      return null;
   }

   /**
    * @see org.eclipse.jface.viewers.ITableLabelProvider#getColumnText(java.lang.Object, int)
    */
   @Override
   public String getColumnText(Object element, int columnIndex)
   {
      LinkLayerNeighborRecord r = (LinkLayerNeighborRecord)element;
      switch(columnIndex)
      {
         case LinkLayerNeighborsView.COLUMN_SOURCE:
            return getSourceName(r.getSource());
         case LinkLayerNeighborsView.COLUMN_PROTOCOL:
            return r.getProtocol().toString();
         case LinkLayerNeighborsView.COLUMN_LOCAL_PORT:
            return getLocalPortText(r);
         case LinkLayerNeighborsView.COLUMN_LOCAL_INTERFACE:
            return (r.getLocalInterfaceId() != 0) ? session.getObjectName(r.getLocalInterfaceId()) : "";
         case LinkLayerNeighborsView.COLUMN_REMOTE_SYSTEM:
            return r.getRemoteSystemName();
         case LinkLayerNeighborsView.COLUMN_REMOTE_CHASSIS_ID:
            return r.getRemoteChassisId();
         case LinkLayerNeighborsView.COLUMN_REMOTE_PORT:
            return getRemotePortText(r);
         case LinkLayerNeighborsView.COLUMN_REMOTE_PORT_NAME:
            return r.getRemotePortName();
         case LinkLayerNeighborsView.COLUMN_REMOTE_ADDRESS:
            if (r.getRemoteIpAddress() != null)
               return r.getRemoteIpAddress().getHostAddress();
            return (r.getRemoteMacAddress() != null) ? r.getRemoteMacAddress().toString() : "";
         case LinkLayerNeighborsView.COLUMN_REMOTE_DESCRIPTION:
            return r.getRemoteSystemDescription();
         case LinkLayerNeighborsView.COLUMN_PEER:
            return (r.getRemoteObjectId() != 0) ? session.getObjectNameWithAlias(r.getRemoteObjectId()) : "";
         case LinkLayerNeighborsView.COLUMN_PEER_INTERFACE:
            return (r.getRemoteInterfaceId() != 0) ? session.getObjectName(r.getRemoteInterfaceId()) : "";
         case LinkLayerNeighborsView.COLUMN_SELECTED:
            return r.isSelected() ? i18n.tr("Yes") : i18n.tr("No");
      }
      return null;
   }

   /**
    * Get display name for data source.
    *
    * @param source data source
    * @return display name
    */
   public String getSourceName(LinkLayerDataSource source)
   {
      switch(source)
      {
         case DRIVER:
            return i18n.tr("Driver");
         case LLDP:
            return "LLDP-MIB";
         case LLDP_V2:
            return "LLDP-V2-MIB";
         case LLDP_AGENT:
            return i18n.tr("Agent (LLDP)");
         case CDP:
            return "CDP";
         case NDP:
            return "NDP";
         case STP:
            return "STP";
         case FDB:
            return "FDB";
         default:
            return i18n.tr("Unknown");
      }
   }

   /**
    * Get local port as text. NDP reports slot and port.
    *
    * @param r neighbor record
    * @return local port as text
    */
   public static String getLocalPortText(LinkLayerNeighborRecord r)
   {
      if (!r.getLocalPortName().isEmpty())
         return r.getLocalPortName();
      if (r.getSource() == LinkLayerDataSource.NDP)
         return Integer.toString(r.getLocalPort() >> 16) + "/" + Integer.toString(r.getLocalPort() & 0xFFFF);
      return Integer.toString(r.getLocalPort());
   }

   /**
    * Get remote port as text: port ID if reported, otherwise port number (slot and port for NDP).
    *
    * @param r neighbor record
    * @return remote port as text
    */
   public static String getRemotePortText(LinkLayerNeighborRecord r)
   {
      if (!r.getRemotePortId().isEmpty())
         return r.getRemotePortId();
      if (r.getRemotePortNumber() == 0)
         return "";
      if (r.getSource() == LinkLayerDataSource.NDP)
         return Integer.toString(r.getRemotePortNumber() >> 16) + "/" + Integer.toString(r.getRemotePortNumber() & 0xFFFF);
      return Integer.toString(r.getRemotePortNumber());
   }
}
