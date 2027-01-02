/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2027 Victor Kirhenshtein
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
package org.netxms.base;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;
import org.junit.jupiter.api.Test;

/**
 * Geolocation test
 */
public class GeoLocationTest
{
   @Test
   public void testCalculateDistance() throws Exception
   {
      GeoLocation origin = new GeoLocation(0.0, 0.0);
      assertEquals(0, origin.calculateDistance(origin));
      assertEquals(111195, origin.calculateDistance(new GeoLocation(0.0, 1.0)));
      assertEquals(111195, origin.calculateDistance(new GeoLocation(-1.0, 0.0)));
      assertEquals(111195, new GeoLocation(0.0, 179.5).calculateDistance(new GeoLocation(0.0, -179.5)));

      // Distance between antipodal points is half of the circumference at any latitude
      for(int lat = -90; lat <= 90; lat++)
      {
         int distance = new GeoLocation(lat, -60.0).calculateDistance(new GeoLocation(-lat, 120.0));
         assertTrue((distance >= 20015086) && (distance <= 20015088), "latitude " + lat + ", distance " + distance);
      }
   }
}
