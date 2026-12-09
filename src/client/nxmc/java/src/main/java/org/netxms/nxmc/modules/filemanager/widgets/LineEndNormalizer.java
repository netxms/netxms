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
 * Converts lone CR to LF in a text stream. CRLF stays as is, also when it is split between two calls to normalize(): a CR
 * at the end of one part is held back until the next part shows whether LF follows it.
 */
class LineEndNormalizer
{
   private boolean pendingCR = false;

   /**
    * Normalize next part of the stream.
    *
    * @param s next part of the stream
    * @return normalized text
    */
   String normalize(String s)
   {
      if (s.isEmpty())
         return s;

      StringBuilder sb = new StringBuilder(s.length() + 1);
      if (pendingCR)
      {
         sb.append((s.charAt(0) == '\n') ? '\r' : '\n');
         pendingCR = false;
      }

      int last = s.length() - 1;
      for(int i = 0; i < last; i++)
      {
         char ch = s.charAt(i);
         sb.append(((ch == '\r') && (s.charAt(i + 1) != '\n')) ? '\n' : ch);
      }

      if (s.charAt(last) == '\r')
         pendingCR = true;
      else
         sb.append(s.charAt(last));
      return sb.toString();
   }

   /**
    * End the stream at this point: a CR held back from the previous part becomes LF.
    *
    * @return LF if a CR was held back, empty string otherwise
    */
   String flush()
   {
      if (!pendingCR)
         return "";
      pendingCR = false;
      return "\n";
   }

   /**
    * Drop CR held back from the previous part.
    */
   void reset()
   {
      pendingCR = false;
   }
}
