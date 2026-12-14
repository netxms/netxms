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
package org.netxms.client.ai;

import java.util.Date;
import org.netxms.base.NXCPMessage;

/**
 * Summary information about saved AI assistant chat
 */
public class AiChatInfo
{
   private long id;
   private String title;
   private boolean pinned;
   private long incidentId;
   private Date creationTime;
   private Date lastUpdateTime;
   private AiContextUsage contextUsage;

   /**
    * Create chat information object from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public AiChatInfo(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt64(baseId);
      title = msg.getFieldAsString(baseId + 1);
      pinned = msg.getFieldAsBoolean(baseId + 2);
      incidentId = msg.getFieldAsInt64(baseId + 3);
      creationTime = msg.getFieldAsDate(baseId + 4);
      lastUpdateTime = msg.getFieldAsDate(baseId + 5);
      contextUsage = AiContextUsage.create(msg.getFieldAsInt64(baseId + 6), msg.getFieldAsInt32(baseId + 7));
   }

   /**
    * Get chat ID.
    *
    * @return chat ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * Get chat title.
    *
    * @return chat title
    */
   public String getTitle()
   {
      return title;
   }

   /**
    * Check if chat is pinned (pinned chats are not deleted by retention).
    *
    * @return true if chat is pinned
    */
   public boolean isPinned()
   {
      return pinned;
   }

   /**
    * Get ID of incident chat is bound to.
    *
    * @return incident ID or 0 if chat is not bound to incident
    */
   public long getIncidentId()
   {
      return incidentId;
   }

   /**
    * Get chat creation time.
    *
    * @return chat creation time
    */
   public Date getCreationTime()
   {
      return creationTime;
   }

   /**
    * Get time of last request in this chat.
    *
    * @return time of last update
    */
   public Date getLastUpdateTime()
   {
      return lastUpdateTime;
   }

   /**
    * Get context window usage after last request.
    *
    * @return context window usage or null if not known
    */
   public AiContextUsage getContextUsage()
   {
      return contextUsage;
   }
}
