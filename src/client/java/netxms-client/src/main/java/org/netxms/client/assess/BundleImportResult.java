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

import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;

/**
 * Result of assessment bundle import. A file that is not an authentic bundle (not a bundle at all, signature that does
 * not verify, signing key that is not in trust store or is disabled) is not accepted and leaves no record in import
 * history. Authentic bundle is recorded in import history whether it was imported or rejected.
 */
public class BundleImportResult
{
   private boolean verified;
   private String message;
   private boolean publisherChanged;
   private AssessmentBundle bundle;

   /**
    * Create result from NXCP message.
    *
    * @param msg NXCP message
    */
   public BundleImportResult(NXCPMessage msg)
   {
      verified = msg.getFieldAsBoolean(NXCPCodes.VID_IS_VERIFIED);
      message = msg.getFieldAsString(NXCPCodes.VID_ERROR_TEXT);
      publisherChanged = msg.getFieldAsBoolean(NXCPCodes.VID_PUBLISHER_CHANGED);
      bundle = verified ? new AssessmentBundle(msg, NXCPCodes.VID_ELEMENT_LIST_BASE) : null;
   }

   /**
    * @return true if file is an authentic bundle
    */
   public boolean isVerified()
   {
      return verified;
   }

   /**
    * @return true if bundle was imported
    */
   public boolean isImported()
   {
      return (bundle != null) && bundle.isImported();
   }

   /**
    * @return why the file was not accepted or the bundle was not imported (empty if bundle was imported)
    */
   public String getMessage()
   {
      return message;
   }

   /**
    * @return true if imported bundle is from another publisher than the bundle of the same type imported before
    */
   public boolean isPublisherChanged()
   {
      return publisherChanged;
   }

   /**
    * @return record made in import history, with import report, or null if file is not an authentic bundle
    */
   public AssessmentBundle getBundle()
   {
      return bundle;
   }
}
