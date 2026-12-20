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
package org.netxms.client.constants;

/**
 * Query types for live traffic data queries (CMD_QUERY_TRAFFIC_DATA). Point and host
 * metrics/tables are queried through the generic queryMetric/queryTable with origin
 * TRAFFIC_OBSERVER; this command covers live data with no DCI equivalent.
 */
public final class TrafficDataQueryType
{
   /**
    * Live active host list of an observation point
    */
   public static final int ACTIVE_HOSTS = 1;

   /**
    * Peers of a host seen at an observation point (matched to a node or not)
    */
   public static final int HOST_PEERS = 2;

   /**
    * Metric history of an observation point or of a node's host record
    */
   public static final int TIMESERIES = 3;

   private TrafficDataQueryType()
   {
   }
}
