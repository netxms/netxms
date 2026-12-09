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
 * Tests for line end normalizer
 */
public class LineEndNormalizerTest
{
   @Test
   public void testWithinUpdate()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a\nb\r\nc\n\nd", normalizer.normalize("a\rb\r\nc\r\rd"));
   }

   @Test
   public void testSplitCRLF()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a", normalizer.normalize("a\r"));
      assertEquals("\r\nb", normalizer.normalize("\nb"));
   }

   @Test
   public void testTrailingLoneCR()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a", normalizer.normalize("a\r"));
      assertEquals("\nb", normalizer.normalize("b"));
      assertEquals("c", normalizer.normalize("c"));
   }

   @Test
   public void testEmptyUpdateKeepsHeldCR()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a", normalizer.normalize("a\r"));
      assertEquals("", normalizer.normalize(""));
      assertEquals("\r\nb", normalizer.normalize("\nb"));
   }

   @Test
   public void testUpdateOfSingleCR()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a", normalizer.normalize("a\r"));
      assertEquals("\n", normalizer.normalize("\r"));
      assertEquals("\nb", normalizer.normalize("b"));
   }

   @Test
   public void testFlush()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("", normalizer.flush());
      assertEquals("a", normalizer.normalize("a\r"));
      assertEquals("\n", normalizer.flush());
      assertEquals("b", normalizer.normalize("b"));
   }

   @Test
   public void testFlushThroughEscapeFilter()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      EscapeSequenceFilter filter = new EscapeSequenceFilter();
      assertEquals("line", filter.filter(normalizer.normalize("line\u001B\r")));
      filter.filter(normalizer.flush());
      assertEquals("next", filter.filter(normalizer.normalize("next")));
   }

   @Test
   public void testReset()
   {
      LineEndNormalizer normalizer = new LineEndNormalizer();
      assertEquals("a", normalizer.normalize("a\r"));
      normalizer.reset();
      assertEquals("b", normalizer.normalize("b"));
   }
}
