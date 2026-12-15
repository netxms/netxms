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
package org.netxms.client.assess;

import java.util.Date;
import org.netxms.base.NXCPMessage;

/**
 * Record of import history of assessment bundles. A bundle is recorded when it is authentic (signed by an enabled key
 * from trust store), whether it was imported or rejected.
 */
public class AssessmentBundle
{
   private int id;
   private BundleType type;
   private String publisher;
   private String packId;
   private long sequence;
   private String keyId;
   private Date creationTime;
   private Date importTime;
   private int userId;
   private boolean forced;
   private boolean imported;
   private int recordCount;
   private int skippedRecordCount;
   private BundleEnrichmentState enrichmentState;
   private String importReport;

   /**
    * Create record from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public AssessmentBundle(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt32(baseId);
      type = BundleType.getByValue(msg.getFieldAsInt32(baseId + 1));
      publisher = msg.getFieldAsString(baseId + 2);
      packId = msg.getFieldAsString(baseId + 3);
      sequence = msg.getFieldAsInt64(baseId + 4);
      keyId = msg.getFieldAsString(baseId + 5);
      creationTime = msg.getFieldAsDate(baseId + 6);
      importTime = msg.getFieldAsDate(baseId + 7);
      userId = msg.getFieldAsInt32(baseId + 8);
      forced = msg.getFieldAsBoolean(baseId + 9);
      imported = msg.getFieldAsBoolean(baseId + 10);
      recordCount = msg.getFieldAsInt32(baseId + 11);
      skippedRecordCount = msg.getFieldAsInt32(baseId + 12);
      enrichmentState = BundleEnrichmentState.getByValue(msg.getFieldAsInt32(baseId + 13));
      importReport = msg.isFieldPresent(baseId + 14) ? msg.getFieldAsString(baseId + 14) : null;
   }

   /**
    * @return ID of the record in import history (0 if record could not be written)
    */
   public int getId()
   {
      return id;
   }

   /**
    * @return bundle type
    */
   public BundleType getType()
   {
      return type;
   }

   /**
    * @return name of bundle publisher
    */
   public String getPublisher()
   {
      return publisher;
   }

   /**
    * @return ID of policy pack (empty for other types of bundle)
    */
   public String getPackId()
   {
      return packId;
   }

   /**
    * @return sequence number of the bundle
    */
   public long getSequence()
   {
      return sequence;
   }

   /**
    * @return ID of the key the bundle is signed with
    */
   public String getKeyId()
   {
      return keyId;
   }

   /**
    * @return time when bundle was created by its publisher
    */
   public Date getCreationTime()
   {
      return creationTime;
   }

   /**
    * @return time of import
    */
   public Date getImportTime()
   {
      return importTime;
   }

   /**
    * @return ID of user that imported the bundle (0 for import from server console)
    */
   public int getUserId()
   {
      return userId;
   }

   /**
    * @return true if bundle was imported with rollback protection turned off
    */
   public boolean isForced()
   {
      return forced;
   }

   /**
    * @return true if bundle was imported, false if it was rejected
    */
   public boolean isImported()
   {
      return imported;
   }

   /**
    * @return number of records in the bundle (vulnerability records, or enrichment records for enrichment bundle)
    */
   public int getRecordCount()
   {
      return recordCount;
   }

   /**
    * @return number of records left out as invalid
    */
   public int getSkippedRecordCount()
   {
      return skippedRecordCount;
   }

   /**
    * @return what was done with enrichment data of the bundle
    */
   public BundleEnrichmentState getEnrichmentState()
   {
      return enrichmentState;
   }

   /**
    * Get import report: JSON document with number of processed and left out records of every kind, messages on records
    * that were left out and, for rejected bundle, reason of rejection (element "error"). Report is not included in list
    * of all records.
    *
    * @return import report or null if it was not requested
    */
   public String getImportReport()
   {
      return importReport;
   }
}
