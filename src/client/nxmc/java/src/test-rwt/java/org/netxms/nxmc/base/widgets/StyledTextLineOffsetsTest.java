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
package org.netxms.nxmc.base.widgets;

import static org.junit.jupiter.api.Assertions.assertEquals;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

/**
 * Line offset bookkeeping of StyledText. The widget is created without calling its constructor
 * (which needs an SWT display); only the text and line offset state is set up.
 */
public class StyledTextLineOffsetsTest
{
   @Test
   public void appendAfterLineEndDoesNotDuplicateOffset() throws Exception
   {
      StyledText st = createWithoutDisplay();
      appendText(st, "A\n");
      appendText(st, "B\n");
      assertEquals(List.of(0, 2, 4), offsets(st));
      assertEquals(3, st.getLineCount());
   }

   @Test
   public void appendEmptyStringAfterLineEndDoesNotAddLine() throws Exception
   {
      StyledText st = createWithoutDisplay();
      appendText(st, "A\n");
      st.updateLineOffsets(2);
      assertEquals(List.of(0, 2), offsets(st));
   }

   private static void appendText(StyledText st, String text) throws Exception
   {
      int pos = content(st).length();
      content(st).append(text);
      st.updateLineOffsets(pos);
   }

   private static StringBuilder content(StyledText st) throws Exception
   {
      Field f = StyledText.class.getDeclaredField("content");
      f.setAccessible(true);
      return (StringBuilder)f.get(st);
   }

   @SuppressWarnings("unchecked")
   private static List<Integer> offsets(StyledText st) throws Exception
   {
      Field f = StyledText.class.getDeclaredField("lineOffsets");
      f.setAccessible(true);
      return (List<Integer>)f.get(st);
   }

   private static StyledText createWithoutDisplay() throws Exception
   {
      Class<?> unsafeClass = Class.forName("sun.misc.Unsafe");
      Field theUnsafe = unsafeClass.getDeclaredField("theUnsafe");
      theUnsafe.setAccessible(true);
      Object unsafe = theUnsafe.get(null);
      StyledText st = (StyledText)unsafeClass.getMethod("allocateInstance", Class.class).invoke(unsafe, StyledText.class);
      Field content = StyledText.class.getDeclaredField("content");
      content.setAccessible(true);
      content.set(st, new StringBuilder());
      Field lineOffsets = StyledText.class.getDeclaredField("lineOffsets");
      lineOffsets.setAccessible(true);
      lineOffsets.set(st, new ArrayList<Integer>());
      return st;
   }
}
