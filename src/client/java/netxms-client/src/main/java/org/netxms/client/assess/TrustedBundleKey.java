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
 * Key trusted for signatures of assessment bundles. A bundle is accepted only when it is signed with an enabled key
 * from trust store and names the publisher that key belongs to.
 */
public class TrustedBundleKey
{
   private String id;
   private String publisher;
   private String publicKey;
   private boolean enabled;
   private int createdBy;
   private Date creationTime;

   /**
    * Create key from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public TrustedBundleKey(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsString(baseId);
      publisher = msg.getFieldAsString(baseId + 1);
      publicKey = msg.getFieldAsString(baseId + 2);
      enabled = msg.getFieldAsBoolean(baseId + 3);
      createdBy = msg.getFieldAsInt32(baseId + 4);
      creationTime = msg.getFieldAsDate(baseId + 5);
   }

   /**
    * @return key ID (derived from public key)
    */
   public String getId()
   {
      return id;
   }

   /**
    * @return name of the publisher the key belongs to
    */
   public String getPublisher()
   {
      return publisher;
   }

   /**
    * @return Ed25519 public key (32 bytes, base64 encoded)
    */
   public String getPublicKey()
   {
      return publicKey;
   }

   /**
    * @return true if key is enabled (bundles signed with disabled key are not accepted)
    */
   public boolean isEnabled()
   {
      return enabled;
   }

   /**
    * @return ID of user that added the key (0 if it was added from server console)
    */
   public int getCreatedBy()
   {
      return createdBy;
   }

   /**
    * @return time when key was added
    */
   public Date getCreationTime()
   {
      return creationTime;
   }
}
