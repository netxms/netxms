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
package org.netxms.tests;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assertions.fail;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import org.junit.jupiter.api.Test;
import org.netxms.client.BackgroundTaskInfo;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.DataType;
import org.netxms.client.constants.DciTier;
import org.netxms.client.constants.NodeType;
import org.netxms.client.constants.RCC;
import org.netxms.client.constants.Severity;
import org.netxms.client.datacollection.DataCollectionConfiguration;
import org.netxms.client.datacollection.DataCollectionItem;
import org.netxms.client.datacollection.DataExportMetric;
import org.netxms.client.datacollection.DataExportRequest;
import org.netxms.client.datacollection.DataExportResult;
import org.netxms.client.events.EventTemplate;
import org.netxms.client.objects.Node;
import org.netxms.utilities.TestHelper;
import org.netxms.utilities.TestHelperForEpp;

/**
 * Tests for export of tagged DCI history and events
 */
public class DataExportTest extends AbstractSessionTest
{
   private static final String DCI_ENERGY = "DataExportTest-IT-Energy";
   private static final String DCI_POWER = "DataExportTest-Feed-Power";
   private static final int PUSHED_VALUES = 3;
   private static final String EVENT_NAME = "DATA_EXPORT_TEST_EVENT";

   /**
    * Read ZIP entry as UTF-8 text
    */
   private static String readEntry(ZipFile zip, String name) throws Exception
   {
      ZipEntry entry = zip.getEntry(name);
      assertNotNull(entry, "missing archive member " + name);
      return new String(zip.getInputStream(entry).readAllBytes(), StandardCharsets.UTF_8);
   }

   /**
    * Calculate SHA-256 digest of ZIP entry content as lowercase hex string
    */
   private static String entryDigest(ZipFile zip, String name) throws Exception
   {
      byte[] digest = MessageDigest.getInstance("SHA-256").digest(zip.getInputStream(zip.getEntry(name)).readAllBytes());
      StringBuilder sb = new StringBuilder();
      for(byte b : digest)
         sb.append(String.format("%02x", b));
      return sb.toString();
   }

   /**
    * Parse CSV text into rows (RFC 4180 quoting, line breaks allowed inside quoted fields)
    */
   private static List<String[]> parseCsv(String text)
   {
      List<String[]> rows = new ArrayList<>();
      List<String> fields = new ArrayList<>();
      StringBuilder field = new StringBuilder();
      boolean quoted = false;
      for(int i = 0; i < text.length(); i++)
      {
         char ch = text.charAt(i);
         if (quoted)
         {
            if (ch != '"')
               field.append(ch);
            else if ((i + 1 < text.length()) && (text.charAt(i + 1) == '"'))
               field.append(text.charAt(++i));
            else
               quoted = false;
         }
         else if (ch == '"')
         {
            quoted = true;
         }
         else if (ch == ',')
         {
            fields.add(field.toString());
            field.setLength(0);
         }
         else if (ch == '\n')
         {
            fields.add(field.toString());
            field.setLength(0);
            rows.add(fields.toArray(new String[fields.size()]));
            fields.clear();
         }
         else
         {
            field.append(ch);
         }
      }
      return rows;
   }

   /**
    * Map CSV header names to column indexes
    */
   private static Map<String, Integer> columnIndexes(String[] header)
   {
      Map<String, Integer> columns = new HashMap<>();
      for(int i = 0; i < header.length; i++)
         columns.put(header[i], i);
      return columns;
   }

   /**
    * Run export, wait for completion, and download archive
    */
   private static DataExportResult runExport(NXCSession session, DataExportRequest request) throws Exception
   {
      long taskId = session.startDataExport(request);
      for(int i = 0; i < 120; i++)
      {
         BackgroundTaskInfo info = session.getBackgroundTaskInfo(taskId);
         if (info.isFinished())
         {
            assertFalse(info.isFailed(), "export failed: " + info.getFailureReason());
            break;
         }
         Thread.sleep(500);
      }
      DataExportResult result = session.downloadDataExportFile(taskId, false, 60000);
      if (request.isKeepMapping())
      {
         DataExportResult mapping = session.downloadDataExportFile(taskId, true, 60000);
         String text = new String(java.nio.file.Files.readAllBytes(mapping.getFile().toPath()), StandardCharsets.UTF_8);
         assertTrue(text.startsWith("pseudonym,type,id,name\n"));
         assertTrue(text.contains(",metric,"));
         assertTrue(text.contains(",object,"));
         mapping.getFile().delete();
      }

      // Files are removed once every produced file has been downloaded
      try
      {
         session.downloadDataExportFile(taskId, false, 10000);
         fail("second download must fail");
      }
      catch(NXCException e)
      {
         assertEquals(RCC.INVALID_TASK_ID, e.getErrorCode());
      }
      return result;
   }

   @Test
   public void testDataExport() throws Exception
   {
      final NXCSession session = connectAndLogin();
      Node node = TestHelper.findManagementServer(session);
      assertNotNull(node);

      TestHelper.findAndDeleteDci(session, node, DCI_ENERGY);
      TestHelper.findAndDeleteDci(session, node, DCI_POWER);

      DataCollectionConfiguration dcc = session.openDataCollectionConfiguration(node.getObjectId());
      DataCollectionItem energy = new DataCollectionItem(dcc, 0);
      energy.setOrigin(DataOrigin.PUSH);
      energy.setDataType(DataType.FLOAT);
      energy.setName("DataExportTest.Energy");
      energy.setDescription(DCI_ENERGY);
      energy.setSystemTag("eed.eit");
      energy.setDeltaCalculation(DataCollectionItem.DELTA_SIMPLE);
      long energyId = dcc.modifyObject(energy);

      DataCollectionItem power = new DataCollectionItem(dcc, 0);
      power.setOrigin(DataOrigin.PUSH);
      power.setDataType(DataType.FLOAT);
      power.setName("DataExportTest.Power");
      power.setDescription(DCI_POWER);
      power.setSystemTag("power.in");
      long powerId = dcc.modifyObject(power);
      dcc.close();

      try
      {
         for(int i = 0; i < PUSHED_VALUES; i++)
         {
            session.pushDciData(node.getObjectId(), energyId, String.valueOf(1000.5 + i));
            session.pushDciData(node.getObjectId(), powerId, String.valueOf(42.25 + i));
            Thread.sleep(50);
         }

         Date timeFrom = new Date(System.currentTimeMillis() - 3600000L);
         Date timeTo = new Date(System.currentTimeMillis() + 60000L);

         // Preview of selection must list both tagged DCIs with their tags and the tier that will be read
         DataExportRequest preview = new DataExportRequest();
         preview.setRootObjectId(node.getObjectId());
         preview.setTagPatterns(Arrays.asList("eed.*", "power.*"));
         preview.setTimeFrom(timeFrom);
         preview.setTimeTo(timeTo);
         preview.setTier(DciTier.RAW);
         Map<Long, DataExportMetric> previewed = new HashMap<>();
         for(DataExportMetric m : session.getDataExportMetrics(preview))
            previewed.put(m.getDciId(), m);
         assertTrue(previewed.containsKey(energyId), "preview must contain energy DCI");
         assertTrue(previewed.containsKey(powerId), "preview must contain power DCI");
         assertEquals("eed.eit", previewed.get(energyId).getTag());
         assertEquals("power.in", previewed.get(powerId).getTag());
         assertEquals(node.getObjectId(), previewed.get(energyId).getOwnerId());
         assertEquals(DCI_ENERGY, previewed.get(energyId).getDescription());
         assertEquals(DataOrigin.PUSH, previewed.get(energyId).getOrigin());
         assertEquals(DciTier.RAW, previewed.get(energyId).getTier());

         // Pushed values reach the database on DB writer flush; retry export until all rows are present
         DataExportRequest request = new DataExportRequest();
         request.setRootObjectId(node.getObjectId());
         request.setTagPatterns(Arrays.asList("eed.*", "power.*"));
         request.setTimeFrom(timeFrom);
         request.setTimeTo(timeTo);
         request.setTier(DciTier.RAW);

         DataExportResult result = null;
         for(int attempt = 0; attempt < 12; attempt++)
         {
            if (result != null)
               result.getFile().delete();
            result = runExport(session, request);
            if (result.getSampleCount() >= PUSHED_VALUES * 2)
               break;
            Thread.sleep(10000);
         }
         assertEquals(2, result.getMetricCount());
         assertTrue(result.getSampleCount() >= PUSHED_VALUES * 2, "expected pushed samples in export, got " + result.getSampleCount());

         String energyMetricId;
         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            String manifest = readEntry(zip, "manifest.json");
            assertTrue(manifest.contains("\"formatVersion\": 4"));
            assertTrue(manifest.contains("\"eventsIncluded\": false"));
            assertTrue(zip.getEntry("events.csv") == null, "events must not be exported unless requested");
            assertTrue(manifest.contains("\"sha256\": \"" + entryDigest(zip, "metrics.csv") + "\""), "manifest must contain digest of metrics.csv");
            assertTrue(manifest.contains("\"sha256\": \"" + entryDigest(zip, "objects.csv") + "\""), "manifest must contain digest of objects.csv");
            assertTrue(manifest.contains("\"sha256\": \"" + entryDigest(zip, "data.csv") + "\""), "manifest must contain digest of data.csv");
            assertTrue(manifest.contains("\"anonymized\": false"));
            assertTrue(manifest.contains("\"metricCount\": 2"));

            List<String[]> metrics = parseCsv(readEntry(zip, "metrics.csv"));
            assertEquals(3, metrics.size());
            assertEquals("metric_id", metrics.get(0)[0]);
            assertEquals("tag", metrics.get(0)[1]);
            Map<String, Integer> columns = columnIndexes(metrics.get(0));
            Map<String, String[]> byTag = new HashMap<>();
            for(int i = 1; i < metrics.size(); i++)
               byTag.put(metrics.get(i)[1], metrics.get(i));
            assertTrue(byTag.containsKey("eed.eit"));
            assertTrue(byTag.containsKey("power.in"));
            String[] energyRow = byTag.get("eed.eit");
            energyMetricId = energyRow[0];
            assertEquals(36, energyMetricId.length());   // DCI GUID
            assertEquals(String.valueOf(node.getObjectId()), energyRow[2]);
            assertEquals(node.getObjectName(), energyRow[3]);
            assertEquals(DCI_ENERGY, energyRow[columns.get("description")]);
            assertEquals("float", energyRow[columns.get("data_type")]);
            assertEquals("push", energyRow[columns.get("origin")]);
            assertEquals("simple", energyRow[columns.get("delta_method")]);
            assertEquals("original", byTag.get("power.in")[columns.get("delta_method")]);
            assertEquals("false", energyRow[columns.get("transformation")]);
            assertEquals("", energyRow[columns.get("polling_interval")], "pushed DCI has no polling interval");
            assertEquals("raw", energyRow[columns.get("tier")]);
            assertEquals((node.getTimeZone() != null) ? node.getTimeZone() : "", energyRow[columns.get("time_zone")]);
            assertEquals((node.getTimeZoneRule() != null) ? node.getTimeZoneRule() : "", energyRow[columns.get("time_zone_rule")]);
            assertEquals("facility_path", metrics.get(0)[metrics.get(0).length - 1]);

            List<String[]> objects = parseCsv(readEntry(zip, "objects.csv"));
            assertEquals(2, objects.size(), "both metrics are owned by one node");
            Map<String, Integer> objectColumns = columnIndexes(objects.get(0));
            String[] nodeRow = objects.get(1);
            assertEquals(String.valueOf(node.getObjectId()), nodeRow[objectColumns.get("object_id")]);
            assertEquals(node.getObjectName(), nodeRow[objectColumns.get("name")]);
            assertEquals("Node", nodeRow[objectColumns.get("class")]);
            assertEquals((node.getNodeType() == NodeType.UNKNOWN) ? "" : node.getNodeType().name().toLowerCase(), nodeRow[objectColumns.get("hardware_type")]);
            assertEquals(emptyIfNull(node.getHardwareVendor()), nodeRow[objectColumns.get("vendor")]);
            assertEquals(emptyIfNull(node.getHardwareProductName()), nodeRow[objectColumns.get("model")]);
            assertEquals(emptyIfNull(node.getHardwareSerialNumber()), nodeRow[objectColumns.get("serial_number")]);
            assertEquals(emptyIfNull(node.getSnmpOID()), nodeRow[objectColumns.get("snmp_object_id")]);
            assertEquals(emptyIfNull(node.getPlatformName()), nodeRow[objectColumns.get("platform")]);
            assertEquals(emptyIfNull(node.getAgentVersion()), nodeRow[objectColumns.get("agent_version")]);

            List<String[]> data = parseCsv(readEntry(zip, "data.csv"));
            assertEquals("metric_id,timestamp,value,min,max,count,quality,lower_bound,upper_bound,completeness,method_id", String.join(",", data.get(0)));
            int energyRows = 0;
            String previousTimestamp = "";
            for(int i = 1; i < data.size(); i++)
            {
               String[] row = data.get(i);
               if (row[0].equals(energyMetricId))
               {
                  energyRows++;
                  assertTrue(row[1].compareTo(previousTimestamp) >= 0, "samples must be ordered oldest first");
                  previousTimestamp = row[1];
                  assertTrue(row[1].endsWith("Z"));
                  // Simple delta between consecutive pushes; first sample after DCI creation is stored as 0
                  assertEquals((energyRows == 1) ? 0.0 : 1.0, Double.parseDouble(row[2]), 0.0001);
                  assertEquals("", row[6]);   // default quality is not written
               }
            }
            assertTrue(energyRows >= PUSHED_VALUES);
         }
         result.getFile().delete();

         // Anonymized export with mapping file and explicit DCI selection
         request = new DataExportRequest();
         request.setDciList(Arrays.asList(new DataExportRequest.DciReference(node.getObjectId(), energyId)));
         request.setTimeFrom(timeFrom);
         request.setTimeTo(timeTo);
         request.setTier(DciTier.RAW);
         request.setAnonymize(true);
         request.setKeepMapping(true);
         result = runExport(session, request);
         assertEquals(1, result.getMetricCount());

         String anonymizedId;
         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            String manifest = readEntry(zip, "manifest.json");
            assertTrue(manifest.contains("\"anonymized\": true"));
            assertTrue(manifest.contains("\"explicitSelection\": true"));
            assertTrue(manifest.contains("\"serverId\": null"), "anonymized manifest must not contain server ID");

            String metricsText = readEntry(zip, "metrics.csv");
            assertFalse(metricsText.contains(node.getObjectName()), "anonymized catalog must not contain object name");
            assertFalse(metricsText.contains(DCI_ENERGY), "anonymized catalog must not contain DCI description");
            List<String[]> metrics = parseCsv(metricsText);
            assertEquals(2, metrics.size());
            anonymizedId = metrics.get(1)[0];
            assertEquals(36, anonymizedId.length());
            assertNotEquals(energyMetricId, anonymizedId);
            assertEquals("eed.eit", metrics.get(1)[1]);
            assertEquals("", metrics.get(1)[2], "anonymized catalog must not contain owner ID");
            assertTrue(metrics.get(1)[3].startsWith("node-"), "owner name must be class-based pseudonym");

            String objectsText = readEntry(zip, "objects.csv");
            assertFalse(objectsText.contains(node.getObjectName()), "anonymized inventory must not contain object name");
            List<String[]> objects = parseCsv(objectsText);
            assertEquals(2, objects.size());
            Map<String, Integer> objectColumns = columnIndexes(objects.get(0));
            assertEquals("", objects.get(1)[objectColumns.get("object_id")], "anonymized inventory must not contain object ID");
            assertEquals(metrics.get(1)[3], objects.get(1)[objectColumns.get("name")], "inventory must use same pseudonym as catalog");
            assertEquals("", objects.get(1)[objectColumns.get("serial_number")], "anonymized inventory must not contain serial number");
            assertEquals(emptyIfNull(node.getSnmpOID()), objects.get(1)[objectColumns.get("snmp_object_id")]);
         }
         result.getFile().delete();

         // Pseudonym must be stable across exports
         result = runExport(session, request);
         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            List<String[]> metrics = parseCsv(readEntry(zip, "metrics.csv"));
            assertEquals(anonymizedId, metrics.get(1)[0]);
         }
         result.getFile().delete();
      }
      finally
      {
         dcc = session.openDataCollectionConfiguration(node.getObjectId());
         dcc.deleteObject(energyId);
         dcc.deleteObject(powerId);
         dcc.close();
         session.disconnect();
      }
   }

   /**
    * Find rows of events.csv produced by test event template
    */
   private static List<String[]> findTestEvents(List<String[]> events, Map<String, Integer> columns)
   {
      List<String[]> result = new ArrayList<>();
      for(int i = 1; i < events.size(); i++)
      {
         if (events.get(i)[columns.get("event_name")].equals(EVENT_NAME))
            result.add(events.get(i));
      }
      return result;
   }

   @Test
   public void testEventExport() throws Exception
   {
      final NXCSession session = connectAndLogin();
      try
      {
         Node node = TestHelper.findManagementServer(session);
         assertNotNull(node);

         EventTemplate template = TestHelperForEpp.findOrCreateEvent(session, EVENT_NAME);
         template.setMessage("Data export test %1");
         template.setSeverity(Severity.WARNING);
         session.modifyEventObject(template);
         template = TestHelperForEpp.findOrCreateEvent(session, EVENT_NAME);

         String marker = "marker-" + System.currentTimeMillis();
         session.sendEvent(0, EVENT_NAME, node.getObjectId(), new String[] { marker }, new String[] { "testParameter" }, null, null);

         // Events only: no tag patterns, no DCI list
         DataExportRequest request = new DataExportRequest();
         request.setRootObjectId(node.getObjectId());
         request.setTimeFrom(new Date(System.currentTimeMillis() - 3600000L));
         request.setTimeTo(new Date(System.currentTimeMillis() + 60000L));
         request.setIncludeEvents(true);

         // Event reaches the database on DB writer flush; retry export until it is present
         DataExportResult result = null;
         String[] eventRow = null;
         Map<String, Integer> columns = null;
         for(int attempt = 0; (attempt < 12) && (eventRow == null); attempt++)
         {
            if (result != null)
            {
               result.getFile().delete();
               Thread.sleep(5000);
            }
            result = runExport(session, request);
            try (ZipFile zip = new ZipFile(result.getFile()))
            {
               List<String[]> events = parseCsv(readEntry(zip, "events.csv"));
               assertEquals("event_id,timestamp,source_id,source_name,source_class,event_code,event_name,severity,origin,origin_timestamp,metric_id,root_event_id,tags,message,parameters",
                     String.join(",", events.get(0)));
               columns = columnIndexes(events.get(0));
               for(String[] row : findTestEvents(events, columns))
               {
                  if (row[columns.get("message")].equals("Data export test " + marker))
                     eventRow = row;
               }
            }
         }
         assertNotNull(eventRow, "sent event must be exported");
         assertEquals(0, result.getMetricCount());
         assertTrue(result.getEventCount() >= 1);

         String eventId = eventRow[columns.get("event_id")];
         assertTrue(Long.parseLong(eventId) > 0);
         assertTrue(eventRow[columns.get("timestamp")].endsWith("Z"));
         assertEquals(String.valueOf(node.getObjectId()), eventRow[columns.get("source_id")]);
         assertEquals(node.getObjectName(), eventRow[columns.get("source_name")]);
         assertEquals("Node", eventRow[columns.get("source_class")]);
         assertEquals(String.valueOf(template.getCode()), eventRow[columns.get("event_code")]);
         assertEquals("warning", eventRow[columns.get("severity")]);
         assertEquals("client", eventRow[columns.get("origin")]);
         assertEquals("", eventRow[columns.get("metric_id")]);
         assertEquals("", eventRow[columns.get("root_event_id")]);
         assertEquals("[{\"name\":\"testParameter\",\"value\":\"" + marker + "\"}]", eventRow[columns.get("parameters")]);

         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            String manifest = readEntry(zip, "manifest.json");
            assertTrue(manifest.contains("\"eventsIncluded\": true"));
            assertTrue(manifest.contains("\"eventCount\": " + result.getEventCount()));
            assertTrue(manifest.contains("\"sha256\": \"" + entryDigest(zip, "events.csv") + "\""), "manifest must contain digest of events.csv");

            assertEquals(1, parseCsv(readEntry(zip, "metrics.csv")).size(), "no metrics selected");
            assertEquals(1, parseCsv(readEntry(zip, "data.csv")).size(), "no samples exported");

            // Event sources are part of object inventory even without metrics
            List<String[]> objects = parseCsv(readEntry(zip, "objects.csv"));
            Map<String, Integer> objectColumns = columnIndexes(objects.get(0));
            boolean found = false;
            for(int i = 1; i < objects.size(); i++)
               found = found || objects.get(i)[objectColumns.get("object_id")].equals(String.valueOf(node.getObjectId()));
            assertTrue(found, "event source must be listed in object inventory");
         }
         result.getFile().delete();

         // Anonymized export: no names, no real identifiers, no free text
         request.setAnonymize(true);
         result = runExport(session, request);
         Set<String> pseudonyms = new HashSet<>();
         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            String eventsText = readEntry(zip, "events.csv");
            assertFalse(eventsText.contains(marker), "anonymized events must not contain parameters or message text");
            assertFalse(eventsText.contains(node.getObjectName()), "anonymized events must not contain object name");

            List<String[]> events = parseCsv(eventsText);
            columns = columnIndexes(events.get(0));
            List<String[]> testEvents = findTestEvents(events, columns);
            assertFalse(testEvents.isEmpty());

            Set<String> inventoryNames = new HashSet<>();
            List<String[]> objects = parseCsv(readEntry(zip, "objects.csv"));
            Map<String, Integer> objectColumns = columnIndexes(objects.get(0));
            for(int i = 1; i < objects.size(); i++)
               inventoryNames.add(objects.get(i)[objectColumns.get("name")]);

            for(String[] row : testEvents)
            {
               String pseudonym = row[columns.get("event_id")];
               assertTrue(pseudonym.matches("[0-9a-f]{16}"), "event ID must be replaced with pseudonym");
               assertNotEquals(eventId, pseudonym);
               pseudonyms.add(pseudonym);
               assertEquals("", row[columns.get("source_id")], "anonymized events must not contain source ID");
               assertTrue(row[columns.get("source_name")].startsWith("node-"), "source name must be class-based pseudonym");
               assertTrue(inventoryNames.contains(row[columns.get("source_name")]), "inventory must use same pseudonym as events");
               assertEquals("warning", row[columns.get("severity")]);
               assertEquals("", row[columns.get("message")]);
               assertEquals("", row[columns.get("parameters")]);
            }
         }
         result.getFile().delete();

         // Event pseudonyms must be stable across exports
         result = runExport(session, request);
         try (ZipFile zip = new ZipFile(result.getFile()))
         {
            List<String[]> events = parseCsv(readEntry(zip, "events.csv"));
            Set<String> repeated = new HashSet<>();
            for(String[] row : findTestEvents(events, columnIndexes(events.get(0))))
               repeated.add(row[0]);
            assertTrue(repeated.containsAll(pseudonyms));
         }
         result.getFile().delete();
      }
      finally
      {
         session.disconnect();
      }
   }

   /**
    * Convert null to empty string (CSV has no null values)
    */
   private static String emptyIfNull(String s)
   {
      return (s != null) ? s : "";
   }
}
