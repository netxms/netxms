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
import java.time.ZoneOffset;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.UUID;
import org.junit.jupiter.api.Test;
import org.netxms.client.AccessListElement;
import org.netxms.client.NXCException;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCObjectModificationData;
import org.netxms.client.NXCSession;
import org.netxms.client.Table;
import org.netxms.client.constants.ColumnFilterType;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.RCC;
import org.netxms.client.constants.UserAccessRights;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.SampleAttributes;
import org.netxms.client.kpi.KpiCatalog;
import org.netxms.client.kpi.KpiConfiguration;
import org.netxms.client.kpi.KpiLevel;
import org.netxms.client.kpi.KpiMeteringProfileRecord;
import org.netxms.client.kpi.KpiModelParameterSet;
import org.netxms.client.kpi.KpiProxyDeclaration;
import org.netxms.client.kpi.KpiComputationResult;
import org.netxms.client.kpi.KpiSnapshot;
import org.netxms.client.kpi.KpiSnapshots;
import org.netxms.client.kpi.KpiDailyRecord;
import org.netxms.client.kpi.KpiEngineStatus;
import org.netxms.client.kpi.KpiGapMap;
import org.netxms.client.kpi.KpiLedgerEntry;
import org.netxms.client.kpi.KpiLedgerQualification;
import org.netxms.client.kpi.KpiWindow;
import org.netxms.client.log.ColumnFilter;
import org.netxms.client.log.Log;
import org.netxms.client.log.LogFilter;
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
         assertTrue(map.getModelParameters().isEmpty());   // no computation provider selected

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

   /**
    * Set direct access list entry of the logged in user on given object (overrides inherited rights of that user).
    */
   private static void setOwnRights(NXCSession session, long objectId, long rights) throws Exception
   {
      NXCObjectModificationData md = new NXCObjectModificationData(objectId);
      md.setInheritAccessRights(true);
      md.setACL(Collections.singletonList(new AccessListElement(session.getUserId(), rights)));
      session.modifyObject(md);
   }

   /**
    * Count audit log records of given object written by given user with message starting with given text. Records are
    * written by background writer, so they are waited for up to 10 seconds.
    */
   private static int countAuditRecords(NXCSession session, long objectId, int userId, String prefix, int expected) throws Exception
   {
      int count = 0;
      long deadline = System.currentTimeMillis() + 10000;
      while(true)
      {
         Log log = session.openServerLog("AuditLog");
         try
         {
            LogFilter filter = new LogFilter();
            filter.setColumnFilter("object_id", new ColumnFilter(ColumnFilterType.EQUALS, objectId));
            log.query(filter);
            Table data = log.retrieveData(0, 1000);
            int userColumn = log.getColumnIndex("user_id");
            int messageColumn = log.getColumnIndex("message");
            count = 0;
            for(int i = 0; i < data.getRowCount(); i++)
               if ((Integer.parseInt(data.getCellValue(i, userColumn)) == userId) && data.getCellValue(i, messageColumn).startsWith(prefix))
                  count++;
         }
         finally
         {
            log.close();
         }
         if ((count >= expected) || (System.currentTimeMillis() > deadline))
            return count;
         Thread.sleep(500);
      }
   }

   @Test
   public void testConfiguration() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      final long facilityId = createFacility(session);
      final long baseRights = UserAccessRights.OBJECT_ACCESS_READ | UserAccessRights.OBJECT_ACCESS_MODIFY | UserAccessRights.OBJECT_ACCESS_DELETE | UserAccessRights.OBJECT_ACCESS_ACL;
      try
      {
         // Every change needs KPI management right
         setOwnRights(session, facilityId, baseRights);
         NXCException e = assertThrows(NXCException.class, () -> session.setKpiDeclaration(facilityId, "dcType", null, "colocation"));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> session.recomputeKpiDays(facilityId, null, null, "test"));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         assertNotNull(session.getKpiConfiguration(facilityId));   // read is allowed

         setOwnRights(session, facilityId, baseRights | UserAccessRights.OBJECT_ACCESS_MANAGE_KPI);

         // Metering profile
         session.setKpiMeteringProfileRecord(facilityId, new KpiMeteringProfileRecord("eed.eit", "METERED", 2, new KpiLevel("PowerDomain", "PDU"), "two PDUs"));
         e = assertThrows(NXCException.class,
               () -> session.setKpiMeteringProfileRecord(facilityId, new KpiMeteringProfileRecord("eed.edc", "METERED", 0, null, "")));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         assertTrue(e.getMessage().contains("Metered slot requires expected number of bindings"), e.getMessage());
         session.setKpiMeteringProfileRecord(facilityId, new KpiMeteringProfileRecord("eed.win", "NOT_APPLICABLE", 0, null, null));
         session.deleteKpiMeteringProfileRecord(facilityId, "eed.win");

         // Declarations
         session.setKpiDeclaration(facilityId, "dcType", LocalDate.of(2026, 1, 1), "colocation");
         e = assertThrows(NXCException.class, () -> session.setKpiDeclaration(facilityId, "gridFlexibility", null, "maybe"));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

         // Proxy declarations
         long id = session.addKpiProxyDeclaration(facilityId, new KpiProxyDeclaration("eed.win", "ADD", 12.5, LocalDate.of(2026, 2, 1), null, "garden tap"));
         long newId = session.supersedeKpiProxyDeclaration(facilityId, id, 14, LocalDate.of(2026, 2, 1), null, "measured once");
         long endedId = session.endKpiProxyDeclaration(facilityId, newId, LocalDate.of(2026, 6, 30));
         e = assertThrows(NXCException.class, () -> session.endKpiProxyDeclaration(facilityId, id, LocalDate.of(2026, 6, 30)));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

         // Sets of model parameters: providers of the server declare none, so only rejection can be tested
         e = assertThrows(NXCException.class, () -> session.addKpiModelParameterSet(facilityId,
               new KpiModelParameterSet("kpidirect", null, LocalDate.of(2026, 1, 1), Collections.singletonMap("no.such.parameter", 1.5), "test")));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         assertTrue(e.getMessage().contains("does not declare model parameter \"no.such.parameter\""), e.getMessage());
         e = assertThrows(NXCException.class,
               () -> session.supersedeKpiModelParameterSet(facilityId, 1, LocalDate.of(2026, 1, 1), Collections.singletonMap("no.such.parameter", 1.5), "test"));
         assertTrue(e.getMessage().contains("no set of model parameters with given ID"), e.getMessage());

         KpiConfiguration configuration = session.getKpiConfiguration(facilityId);
         assertTrue(configuration.getModelParameterSets().isEmpty());
         assertEquals(1, configuration.getProfile().size());
         KpiMeteringProfileRecord record = configuration.getProfile().get(0);
         assertEquals("eed.eit", record.getSlot());
         assertEquals(2, record.getExpectedBindings());
         assertEquals("PowerDomain", record.getSummingLevel().getObjectClass());
         assertEquals("PDU", record.getSummingLevel().getDomainType());
         assertEquals(1, configuration.getDeclarations().size());
         assertEquals(LocalDate.of(2026, 1, 1), configuration.getDeclarations().get(0).getEffectiveFrom());
         assertEquals(session.getUserId(), configuration.getDeclarations().get(0).getCreatedBy());
         assertEquals(3, configuration.getProxies().size());
         assertEquals(Long.valueOf(newId), configuration.getProxies().get(0).getSupersededBy());
         assertEquals(endedId, configuration.getProxies().get(2).getId());
         assertTrue(configuration.getProxies().get(2).isCurrent());
         assertEquals(LocalDate.of(2026, 6, 30), configuration.getProxies().get(2).getValidTo());
         assertEquals(session.getUserId(), configuration.getProxies().get(2).getCreatedBy());

         // Engine does not process facility without computation provider
         e = assertThrows(NXCException.class, () -> session.computeKpiDays(facilityId, LocalDate.of(2026, 1, 1), LocalDate.of(2026, 1, 31)));
         assertEquals(RCC.INCOMPATIBLE_OPERATION, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> session.recomputeKpiDays(facilityId, LocalDate.of(2026, 1, 1), LocalDate.of(2026, 1, 31), " "));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

         // Changes are audited with the calling user
         assertEquals(3, countAuditRecords(session, facilityId, session.getUserId(), "Proxy declaration [", 3));
         assertEquals(3, countAuditRecords(session, facilityId, session.getUserId(), "Metering profile of facility", 3));
         assertEquals(1, countAuditRecords(session, facilityId, session.getUserId(), "Declaration dcType", 1));
      }
      finally
      {
         session.deleteObject(facilityId);
         session.disconnect();
      }
   }

   @Test
   public void testLedgerAndSnapshots() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      final long facilityId = createFacility(session);
      try
      {
         setOwnRights(session, facilityId, UserAccessRights.OBJECT_ACCESS_READ | UserAccessRights.OBJECT_ACCESS_DELETE |
               UserAccessRights.OBJECT_ACCESS_ACL | UserAccessRights.OBJECT_ACCESS_MANAGE_KPI);

         KpiLedgerEntry entry = new KpiLedgerEntry("PPA", "RENEWABLE", 3650, LocalDate.of(2024, 1, 1), LocalDate.of(2024, 12, 31), LocalDate.of(2023, 6, 1),
               null, null, false, "PPA-2024-1", "supply contract");
         long id = session.addKpiLedgerEntry(facilityId, entry);
         KpiLedgerEntry correction = new KpiLedgerEntry("PPA", "RENEWABLE", 3000, LocalDate.of(2024, 1, 1), LocalDate.of(2024, 12, 31), LocalDate.of(2023, 6, 1),
               null, null, false, "PPA-2024-1", "final invoice");
         long newId = session.supersedeKpiLedgerEntry(facilityId, id, correction);
         NXCException e = assertThrows(NXCException.class, () -> session.supersedeKpiLedgerEntry(facilityId, id, correction));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         assertTrue(e.getMessage().contains("already superseded"), e.getMessage());
         e = assertThrows(NXCException.class, () -> session.addKpiLedgerEntry(facilityId,
               new KpiLedgerEntry("PPA", "RENEWABLE", 1, LocalDate.of(2024, 1, 1), LocalDate.of(2024, 1, 31), null, LocalDate.of(2024, 1, 1), LocalDate.of(2024, 1, 31), false, "", "x")));
         assertTrue(e.getMessage().contains("Production period is allowed only for guarantees of origin"), e.getMessage());

         List<KpiLedgerEntry> ledger = session.getKpiLedger(facilityId, 2024, 2024);
         assertEquals(2, ledger.size());
         assertEquals(Long.valueOf(newId), ledger.get(0).getSupersededBy());
         assertTrue(ledger.get(1).isCurrent());
         assertEquals(LocalDate.of(2023, 6, 1), ledger.get(1).getAssetCommissioned());
         assertEquals(session.getUserId(), ledger.get(1).getCreatedBy());
         assertTrue(session.getKpiLedger(facilityId, 2025, 0).isEmpty());

         KpiLedgerQualification qualification = session.getKpiLedgerQualification(facilityId, 2024, null);
         assertEquals(1, qualification.getContributions().size());
         assertEquals(newId, qualification.getContributions().get(0).getEntry().getId());
         assertTrue(qualification.getContributions().get(0).isQualifies());
         assertTrue(qualification.getContributions().get(0).isNc());   // asset commissioned in 2023
         assertEquals(3000, qualification.getVolumes().get("ERES_PPA"), 1e-6);

         // Year without settled records cannot be frozen
         KpiSnapshots snapshots = session.getKpiSnapshots(facilityId);
         assertTrue(snapshots.getSnapshots().isEmpty());
         e = assertThrows(NXCException.class, () -> session.freezeKpiSnapshot(facilityId, 2024, "test"));
         assertEquals(RCC.INCOMPATIBLE_OPERATION, e.getErrorCode());
         assertTrue(e.getMessage().contains("cannot be frozen"), e.getMessage());

         assertEquals(2, countAuditRecords(session, facilityId, session.getUserId(), "Energy attribute ledger entry [", 2));
      }
      finally
      {
         session.deleteObject(facilityId);
         session.disconnect();
      }
   }

   @Test
   public void testSnapshotFreezeAndDownload() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      final long facilityId = createFacility(session);
      try
      {
         setOwnRights(session, facilityId, UserAccessRights.OBJECT_ACCESS_READ | UserAccessRights.OBJECT_ACCESS_MODIFY | UserAccessRights.OBJECT_ACCESS_DELETE |
               UserAccessRights.OBJECT_ACCESS_ACL | UserAccessRights.OBJECT_ACCESS_MANAGE_KPI);
         NXCObjectModificationData md = new NXCObjectModificationData(facilityId);
         md.setProviderId("kpidirect");
         md.setTimeZone("UTC");
         session.modifyObject(md);

         // Facility in operation since December of a past year; days without bindings are computed as missing and settled
         int year = LocalDate.now().getYear() - 1;
         session.setKpiDeclaration(facilityId, "entryIntoOperation", LocalDate.of(year, 1, 1), year + "-12");
         session.setKpiMeteringProfileRecord(facilityId, new KpiMeteringProfileRecord("eed.edc", "PROXIED", 0, null, null));
         session.addKpiProxyDeclaration(facilityId, new KpiProxyDeclaration("eed.edc", "ADD", 240, LocalDate.of(year, 12, 1), null, "estimated supply"));
         KpiComputationResult result = session.computeKpiDays(facilityId, LocalDate.of(year, 12, 1), LocalDate.of(year, 12, 31));
         assertNull(result.getTaskId());
         assertEquals(31, result.getComputedDays().intValue());

         // Mirror DCI of total energy has a proxy sample for each day; sample attributes are returned for it
         DciValue mirror = null;
         for(DciValue v : session.getLastValues(facilityId))
            if (v.getName().equals("KPI.Component.EDC_GROSS"))
               mirror = v;
         assertNotNull(mirror);
         assertEquals(DataOrigin.COMPUTED, mirror.getSource());
         List<SampleAttributes> attributes = session.getDciSampleAttributes(facilityId, mirror.getId(),
               Date.from(LocalDate.of(year, 11, 30).atStartOfDay(ZoneOffset.UTC).toInstant()), Date.from(LocalDate.of(year + 1, 1, 2).atStartOfDay(ZoneOffset.UTC).toInstant()));
         assertEquals(31, attributes.size());
         assertEquals("PROXY", attributes.get(0).getQuality());
         assertEquals(Date.from(LocalDate.of(year, 12, 1).atStartOfDay(ZoneOffset.UTC).toInstant()), attributes.get(0).getTimestamp());
         assertFalse(attributes.get(0).isBounded());

         long id = session.freezeKpiSnapshot(facilityId, year, null);
         NXCException e = assertThrows(NXCException.class, () -> session.freezeKpiSnapshot(facilityId, year, ""));
         assertTrue(e.getMessage().contains("Reason is required"), e.getMessage());
         long id2 = session.freezeKpiSnapshot(facilityId, year, "test re-freeze");

         KpiSnapshots snapshots = session.getKpiSnapshots(facilityId);
         assertEquals(2, snapshots.getSnapshots().size());
         assertEquals(Long.valueOf(id), snapshots.getSnapshots().get(1).getSupersedes());
         assertEquals(session.getUserId(), snapshots.getSnapshots().get(1).getFrozenBy());
         assertTrue(snapshots.getYears().stream().anyMatch(y -> (y.getYear() == year) && y.getStatus().equals("FROZEN") && (y.getSnapshotId() == id2)));

         KpiSnapshot snapshot = session.getKpiSnapshot(facilityId, id2);
         assertEquals(id2, snapshot.getInfo().getId());
         assertEquals("test re-freeze", snapshot.getInfo().getReason());
         assertEquals(4, snapshot.getFormat());
         KpiWindow window = snapshot.getWindow();
         assertEquals(LocalDate.of(year, 12, 1), window.getDayFrom());
         assertEquals(7440, window.getComponents().get("EDC_GROSS").getValue(), 1e-6);
         assertEquals("PROXY", window.getComponents().get("EDC_GROSS").getQuality());
         assertEquals(window.getKpis().get("PUE").getUndefined(), session.deriveKpiWindow(facilityId, LocalDate.of(year, 1, 1), LocalDate.of(year, 12, 31), null).getKpis().get("PUE").getUndefined());
      }
      finally
      {
         session.deleteObject(facilityId);
         session.disconnect();
      }
   }
}
