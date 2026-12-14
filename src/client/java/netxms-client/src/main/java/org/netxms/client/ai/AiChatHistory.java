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

import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;

/**
 * History of saved AI assistant chat: chat information, user prompts and final answers of assistant
 */
public class AiChatHistory
{
   private AiChatInfo info;
   private List<Message> messages;

   /**
    * Create chat history object from NXCP message.
    *
    * @param msg NXCP message
    */
   public AiChatHistory(NXCPMessage msg)
   {
      info = new AiChatInfo(msg, NXCPCodes.VID_ELEMENT_LIST_BASE);
      int count = msg.getFieldAsInt32(NXCPCodes.VID_NUM_ELEMENTS);
      messages = new ArrayList<>(count);
      long fieldId = NXCPCodes.VID_ELEMENT_LIST_BASE + 10;
      for(int i = 0; i < count; i++, fieldId += 10)
         messages.add(new Message(msg.getFieldAsDate(fieldId), msg.getFieldAsBoolean(fieldId + 1), msg.getFieldAsString(fieldId + 2)));
   }

   /**
    * Get chat information.
    *
    * @return chat information
    */
   public AiChatInfo getInfo()
   {
      return info;
   }

   /**
    * Get messages in chronological order.
    *
    * @return messages
    */
   public List<Message> getMessages()
   {
      return Collections.unmodifiableList(messages);
   }

   /**
    * Single message in chat history
    */
   public static class Message
   {
      private Date timestamp;
      private boolean prompt;
      private String text;

      /**
       * Create message.
       *
       * @param timestamp message timestamp
       * @param prompt true if this is user's prompt
       * @param text message text
       */
      protected Message(Date timestamp, boolean prompt, String text)
      {
         this.timestamp = timestamp;
         this.prompt = prompt;
         this.text = text;
      }

      /**
       * Get message timestamp.
       *
       * @return message timestamp
       */
      public Date getTimestamp()
      {
         return timestamp;
      }

      /**
       * Check if this message is user's prompt (otherwise it is assistant's answer).
       *
       * @return true if this message is user's prompt
       */
      public boolean isPrompt()
      {
         return prompt;
      }

      /**
       * Get message text.
       *
       * @return message text
       */
      public String getText()
      {
         return text;
      }
   }
}
