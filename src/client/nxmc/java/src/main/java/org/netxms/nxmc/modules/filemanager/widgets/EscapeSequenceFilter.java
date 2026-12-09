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
package org.netxms.nxmc.modules.filemanager.widgets;

/**
 * Removes terminal escape sequences and control characters from a text stream. A sequence split between two calls to
 * filter() is continued in the next call.
 */
class EscapeSequenceFilter
{
   private enum State
   {
      TEXT, ESCAPE, CSI, CHARSET
   }

   private State state = State.TEXT;

   /**
    * Get visible text of the next part of the stream.
    *
    * @param s next part of the stream
    * @return visible text
    */
   String filter(String s)
   {
      StringBuilder sb = new StringBuilder(s.length());
      for(int i = 0; i < s.length(); i++)
      {
         char ch = s.charAt(i);
         switch(state)
         {
            case TEXT:
               if (ch == 27)
                  state = State.ESCAPE;
               else if ((ch >= 32) || (ch == '\r') || (ch == '\n') || (ch == '\t'))
                  sb.append(ch);
               break;
            case ESCAPE:
               if (ch == '[')
                  state = State.CSI;
               else if ((ch == '(') || (ch == ')'))
                  state = State.CHARSET;
               else
                  state = State.TEXT;
               break;
            case CSI:
               if (((ch >= 'A') && (ch <= 'Z')) || ((ch >= 'a') && (ch <= 'z')))
               {
                  state = State.TEXT;
               }
               else if ((ch == '\r') || (ch == '\n'))
               {
                  // Line break ends an incomplete sequence, so that it does not swallow the next line
                  sb.append(ch);
                  state = State.TEXT;
               }
               break;
            case CHARSET:
               state = State.TEXT;
               break;
         }
      }
      return sb.toString();
   }

   /**
    * Forget any unfinished sequence.
    */
   void reset()
   {
      state = State.TEXT;
   }
}
