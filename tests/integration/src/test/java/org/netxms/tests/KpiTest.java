/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 * <p/>
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 * <p/>
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * <p/>
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.tests;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import java.time.LocalDate;
import java.util.List;
import java.util.UUID;
import org.junit.jupiter.api.Test;
import org.netxms.client.NXCException;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.RCC;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiDailyRecord;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.kpi.KpiGapMap;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.GenericObject;

/**
 * Tests for client access to KPI engine data of facilities
 */
public class KpiTest extends AbstractSessionTest
{
   /**
    * Create facility under infrastructure services and wait until it appears in object cache.
    */
   private static long createFacility(NXCSession session) throws Exception
   {
      NXCObjectCreationData cd = new NXCObjectCreationData(AbstractObject.OBJECT_FACILITY, "KpiTest-" + UUID.randomUUID().toString().substring(0, 8), GenericObject.SERVICEROOT);
      long id = session.createObject(cd);
      for(int i = 0; (i < 50) && (session.findObjectById(id) == null); i++)
         Thread.sleep(100);
      assertNotNull(session.findObjectById(id));
      return id;
   }

   @Test
   public void testCatalog() throws Exception
   {
      final NXCSession session = connectAndLogin();
      KpiCatalog catalog = session.getKpiCatalog();
      assertNotNull(catalog.findSlot("eed.eit"));
      assertEquals("kWh", catalog.findSlot("eed.eit").getUnit());
      assertTrue(catalog.findSlot("eed.eit").isFirstClass());
      assertTrue(catalog.findSlot("eed.ren").isRetired());
      assertTrue(catalog.getProviders().stream().anyMatch(p -> p.getId().equals("kpidirect")));
      assertEquals("EED-2026", catalog.getDefinitionSets().get(0).getId());
      assertFalse(catalog.getDeclarationKeys().isEmpty());
      session.disconnect();
   }

   @Test
   public void testReadViews() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      long facilityId = createFacility(session);
      try
      {
         KpiEngineStatus status = session.getKpiStatus(facilityId);
         assertEquals(facilityId, status.getFacilityId());
         assertFalse(status.isEnabled());   // no computation provider selected
         assertNull(status.getLastComputedDay());
         assertTrue(status.getSnapshots().isEmpty());

         LocalDate to = LocalDate.now().minusDays(1);
         LocalDate from = to.minusDays(6);
         List<KpiDailyRecord> records = session.getKpiDailyRecords(facilityId, from, to, true);
         assertTrue(records.isEmpty());

         KpiWindow window = session.deriveKpiWindow(facilityId, from, to, null);
         assertEquals(from, window.getDayFrom());
         assertEquals(to, window.getDayTo());
         assertEquals("EED-2026", window.getSetId());
         assertFalse(window.getKpis().get("PUE").isDefined());
         assertEquals("MISSING_INPUT", window.getKpis().get("PUE").getUndefined());
         assertEquals(7, window.getComponents().get("EIT").getDaysMissing());

         KpiGapMap map = session.getKpiGapMap(facilityId, from, to);
         assertEquals(facilityId, map.getFacilityId());
         assertEquals(from, map.getFirstDay());
         assertEquals(to, map.getLastDay());
         assertEquals(7, map.getDays().size());
         assertTrue(map.getSlots().stream().anyMatch(s -> s.getTag().equals("eed.eit") && s.getEffective().getState().equals("ABSENT")));
         assertFalse(map.getMissingDeclarations().isEmpty());

         // Default window: January 1 of the year of yesterday to yesterday
         window = session.deriveKpiWindow(facilityId, null, null, null);
         assertEquals(to, window.getDayTo());
         assertEquals(LocalDate.of(to.getYear(), 1, 1), window.getDayFrom());

         NXCException e = assertThrows(NXCException.class, () -> session.deriveKpiWindow(facilityId, to, from, null));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> session.deriveKpiWindow(facilityId, from, to, "NO-SUCH-SET"));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> session.getKpiStatus(GenericObject.SERVICEROOT));
         assertEquals(RCC.INVALID_OBJECT_ID, e.getErrorCode());
      }
      finally
      {
         session.deleteObject(facilityId);
         session.disconnect();
      }
   }
}
