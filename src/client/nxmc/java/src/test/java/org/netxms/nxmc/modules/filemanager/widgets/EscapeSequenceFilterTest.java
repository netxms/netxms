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

import static org.junit.jupiter.api.Assertions.assertEquals;
import org.junit.jupiter.api.Test;

/**
 * Tests for escape sequence filter
 */
public class EscapeSequenceFilterTest
{
   private static final String LINE = "\u001B[1;31mERROR\u001B[0m: \u001B(Bdisk\u001B)0 full\u001Bc\tdone\u0007\r\n";
   private static final String VISIBLE = "ERROR: disk full\tdone\r\n";

   @Test
   public void testCompleteSequences()
   {
      assertEquals(VISIBLE, new EscapeSequenceFilter().filter(LINE));
   }

   @Test
   public void testSplitAtEveryPosition()
   {
      for(int i = 0; i <= LINE.length(); i++)
      {
         EscapeSequenceFilter filter = new EscapeSequenceFilter();
         String output = filter.filter(LINE.substring(0, i)) + filter.filter(LINE.substring(i));
         assertEquals(VISIBLE, output, "split at " + i);
      }
   }

   @Test
   public void testOneCharacterPerUpdate()
   {
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      StringBuilder output = new StringBuilder();
      for(int i = 0; i < LINE.length(); i++)
         output.append(filter.filter(LINE.substring(i, i + 1)));
      assertEquals(VISIBLE, output.toString());
   }

   @Test
   public void testUpdateEndsWithEscape()
   {
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      assertEquals("abc", filter.filter("abc\u001B"));
      assertEquals("", filter.filter(""));
      assertEquals("text", filter.filter("[31mtext"));
   }

   @Test
   public void testLineBreakEndsIncompleteSequence()
   {
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      assertEquals("a\nnext\n", filter.filter("a\u001B[31\nnext\n"));
      assertEquals("b\rnext\n", filter.filter("b\u001B[31\rnext\n"));
   }

   @Test
   public void testLineBreakAfterEscapeIsConsumed()
   {
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      assertEquals("a", filter.filter("a\u001B"));
      assertEquals("b", filter.filter("\nb"));
   }

   @Test
   public void testReset()
   {
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      assertEquals("a", filter.filter("a\u001B"));
      filter.reset();
      assertEquals("[31mtext", filter.filter("[31mtext"));
   }
}
