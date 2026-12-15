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
package org.netxms.nxmc.modules.objects.views.helpers;

import static org.junit.jupiter.api.Assertions.assertEquals;
import java.util.ArrayList;
import java.util.List;
import org.eclipse.swt.SWT;
import org.junit.jupiter.api.Test;
import org.netxms.nxmc.modules.objects.views.helpers.VncKeyboardState.Platform;

/**
 * Key event sequences as SWT reports them on each platform, and the VNC key events they must produce.
 * Trace entries are "+keysym" for press and "-keysym" for release, keysym in hex.
 */
public class VncKeyboardStateTest
{
   private final List<String> trace = new ArrayList<>();

   private VncKeyboardState create(Platform platform)
   {
      trace.clear();
      return new VncKeyboardState(platform, (keysym, pressed) -> trace.add((pressed ? "+" : "-") + Integer.toHexString(keysym)));
   }

   private void assertTrace(String... expected)
   {
      assertEquals(List.of(expected), trace);
      trace.clear();
   }

   @Test
   public void platformFromSwtName()
   {
      assertEquals(Platform.WIN32, Platform.fromName("win32"));
      assertEquals(Platform.COCOA, Platform.fromName("cocoa"));
      assertEquals(Platform.GTK, Platform.fromName("gtk"));
   }

   @Test
   public void shiftReleasedBeforeLetter()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('a', 'A', SWT.NONE);
      s.keyReleased(SWT.SHIFT, SWT.LEFT);
      // Win32 does not deliver key-up of the letter here
      s.keyPressed('a', 'a', SWT.NONE);
      s.keyReleased('a', SWT.NONE);
      assertTrace("+ffe1", "+41", "-41", "-ffe1", "+61", "-61");
   }

   @Test
   public void resultingCharacters()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('1', '!', SWT.NONE);
      s.keyReleased('1', SWT.NONE);
      s.keyReleased(SWT.SHIFT, SWT.LEFT);
      s.keyPressed(' ', ' ', SWT.NONE);
      s.keyPressed(0x43f, 'п', SWT.NONE);
      assertTrace("+ffe1", "+21", "-21", "-ffe1", "+20", "-20", "+100043f", "-100043f");
   }

   @Test
   public void characterSpecialKeysAreTapped()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.CR, '\r', SWT.NONE);
      s.keyReleased(SWT.CTRL, SWT.LEFT);
      s.keyReleased(SWT.CR, SWT.NONE);
      assertTrace("+ffe3", "+ff0d", "-ff0d", "-ffe3");

      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.KEYPAD_CR, '\r', SWT.KEYPAD);
      s.keyReleased(SWT.CTRL, SWT.LEFT);
      s.keyReleased(SWT.KEYPAD_CR, SWT.KEYPAD);
      assertTrace("+ffe3", "+ff8d", "-ff8d", "-ffe3");

      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.TAB, '\t', SWT.NONE);
      s.keyReleased(SWT.TAB, SWT.NONE);
      s.keyPressed(SWT.BS, '\b', SWT.NONE);
      s.keyPressed(SWT.ESC, '\u001b', SWT.NONE);
      assertTrace("+ffe1", "+ff09", "-ff09", "+ff08", "-ff08", "+ff1b", "-ff1b");
   }

   @Test
   public void shortcutFallback()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed('a', '\u0001', SWT.NONE);
      s.keyPressed(' ', '\0', SWT.NONE);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('a', '\u0001', SWT.NONE);
      assertTrace("+ffe3", "+61", "-61", "+20", "-20", "+ffe1", "+41", "-41");

      s.keyPressed('q', '\ud83d', SWT.NONE);
      s.keyPressed('q', '\ude00', SWT.NONE);
      assertTrace();

      s = create(Platform.WIN32);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('a', '\0', SWT.NONE);
      s.keyPressed('b', '\u0002', SWT.NONE);
      assertTrace("+ffe9");
   }

   @Test
   public void cocoaCommandShortcuts()
   {
      VncKeyboardState s = create(Platform.COCOA);
      s.keyPressed(SWT.COMMAND, '\0', SWT.LEFT);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('a', 'A', SWT.NONE);
      s.keyPressed('a', '\0', SWT.NONE);
      assertTrace("+ffeb", "+ffe1", "+41", "-41", "+41", "-41");
   }

   @Test
   public void win32AltGrComposesButCtrlAltShortcutDoesNot()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.RIGHT);
      s.keyPressed('q', '@', SWT.NONE);
      s.keyPressed('1', '1', SWT.NONE);
      assertTrace("+ffe3", "+ffea", "-ffe3", "-ffea", "+40", "-40", "+ffe3", "+ffea", "+31", "-31");

      s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('q', 'q', SWT.NONE);
      assertTrace("+ffe3", "+ffe9", "+71", "-71");
   }

   @Test
   public void gtkAltGrFromHeldKeyOnly()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.ALT_GR, '\0', SWT.NONE);
      s.keyPressed('q', '@', SWT.NONE);
      s.keyPressed('@', '@', SWT.NONE);
      s.keyReleased(SWT.ALT_GR, SWT.NONE);
      assertTrace("+ffea", "-ffea", "+40", "-40", "+ffea", "-ffea", "+40", "-40", "+ffea", "-ffea");

      s.keyPressed(SWT.ALT, '\0', SWT.RIGHT);
      s.keyPressed('q', 'q', SWT.NONE);
      assertTrace("+ffea", "+71", "-71");
   }

   @Test
   public void cocoaOptionDeadKey()
   {
      VncKeyboardState s = create(Platform.COCOA);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('e', '\0', SWT.NONE);
      s.keyPressed(0, 'é', SWT.NONE);
      s.keyReleased(SWT.ALT, SWT.LEFT);
      assertTrace("+ffe9", "-ffe9", "+e9", "-e9", "+ffe9", "-ffe9");
   }

   @Test
   public void cocoaModifierUpReleasesBothSides()
   {
      VncKeyboardState s = create(Platform.COCOA);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.SHIFT, '\0', SWT.RIGHT);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyReleased(SWT.SHIFT, SWT.RIGHT);
      assertTrace("+ffe1", "+ffe2", "+ffe1", "-ffe1", "-ffe2");
   }

   @Test
   public void modifierUpWithoutSideReleasesBothSides()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.SHIFT, '\0', SWT.RIGHT);
      s.keyReleased(SWT.SHIFT, SWT.NONE);
      assertTrace("+ffe1", "+ffe2", "-ffe1", "-ffe2");
   }

   @Test
   public void modifierUpWithSideKeepsOtherSide()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.CTRL, '\0', SWT.RIGHT);
      s.keyReleased(SWT.CTRL, SWT.LEFT);
      s.keyPressed('a', '\u0001', SWT.NONE);
      assertTrace("+ffe3", "+ffe4", "-ffe3", "+61", "-61");
   }

   @Test
   public void keypadKeysAreTapped()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.ARROW_LEFT, '\0', SWT.NONE);
      s.keyPressed(SWT.ARROW_LEFT, '\0', SWT.KEYPAD);
      s.keyReleased(SWT.ARROW_LEFT, SWT.KEYPAD);
      s.keyReleased(SWT.ARROW_LEFT, SWT.NONE);
      assertTrace("+ff51", "+ff96", "-ff96", "-ff51");

      // GTK: Shift+KP_4 is pressed as KP_Left and, after Shift goes up, released as KP_4
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.ARROW_LEFT, '\0', SWT.KEYPAD);
      s.keyReleased(SWT.SHIFT, SWT.LEFT);
      s.keyReleased(SWT.KEYPAD_4, SWT.KEYPAD);
      s.keyPressed(SWT.KEYPAD_4, '4', SWT.KEYPAD);
      s.releaseAll();
      assertTrace("+ffe1", "+ff96", "-ff96", "-ffe1", "+ffb4", "-ffb4");
   }

   @Test
   public void gtkAltPressedAsMetaReleasedWithSide()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.NONE);
      s.keyReleased(SWT.SHIFT, SWT.LEFT);
      s.keyReleased(SWT.ALT, SWT.LEFT);
      assertTrace("+ffe1", "+ffe9", "-ffe1", "-ffe9");
   }

   @Test
   public void modifierUpOfUnseenSideKeepsHeldSide()
   {
      // Ctrl_L was pressed before the canvas got focus
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.CTRL, '\0', SWT.RIGHT);
      s.keyReleased(SWT.CTRL, SWT.LEFT);
      s.keyPressed('a', '\u0001', SWT.NONE);
      assertTrace("+ffe4", "+61", "-61");
   }

   @Test
   public void shortcutsWithNonLatinLayout()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed('c', '\u0441', SWT.NONE);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed('c', '\u0441', SWT.NONE);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('c', '\u0421', SWT.NONE);
      assertTrace("+1000441", "-1000441", "+ffe3", "+63", "-63", "+ffe1", "+43", "-43");

      s = create(Platform.WIN32);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('f', '\u0430', SWT.NONE);
      assertTrace("+ffe9", "+66", "-66");

      // AltGr text keeps priority over the base key
      s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.RIGHT);
      s.keyPressed('e', '\u20ac', SWT.NONE);
      assertTrace("+ffe3", "+ffea", "-ffe3", "-ffea", "+10020ac", "-10020ac", "+ffe3", "+ffea");
   }

   @Test
   public void composedTextNeedsPlatformModifiers()
   {
      // Win32: Ctrl with left Alt is not AltGr
      VncKeyboardState s = create(Platform.WIN32);
      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('q', '@', SWT.NONE);
      assertTrace("+ffe3", "+ffe9", "+40", "-40");

      // Win32: right Alt without Ctrl is not AltGr
      s = create(Platform.WIN32);
      s.keyPressed(SWT.ALT, '\0', SWT.RIGHT);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed('1', '!', SWT.NONE);
      assertTrace("+ffea", "+ffe1", "+21", "-21");

      // Cocoa: Option with Cmd is a shortcut
      s = create(Platform.COCOA);
      s.keyPressed(SWT.COMMAND, '\0', SWT.LEFT);
      s.keyPressed(SWT.ALT, '\0', SWT.LEFT);
      s.keyPressed('a', '\u00e5', SWT.NONE);
      assertTrace("+ffeb", "+ffe9", "+61", "-61");

      // GTK: right Alt is not AltGr
      s = create(Platform.GTK);
      s.keyPressed(SWT.ALT, '\0', SWT.RIGHT);
      s.keyPressed('q', '@', SWT.NONE);
      assertTrace("+ffea", "+40", "-40");
   }

   @Test
   public void heldKeyRepeatAndUnmatchedRelease()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.F1, '\0', SWT.NONE);
      s.keyPressed(SWT.F1, '\0', SWT.NONE);
      s.keyReleased(SWT.F1, SWT.NONE);
      s.keyReleased(SWT.F1, SWT.NONE);
      s.keyReleased(SWT.F2, SWT.NONE);
      s.keyReleased('a', SWT.NONE);
      s.keyReleased(SWT.SHIFT, SWT.LEFT);
      assertTrace("+ffbe", "+ffbe", "-ffbe");
   }

   @Test
   public void printScreenWithAndWithoutKeyDown()
   {
      VncKeyboardState s = create(Platform.WIN32);
      s.keyReleased(SWT.PRINT_SCREEN, SWT.NONE);
      assertTrace("+ff61", "-ff61");

      s.keyPressed(SWT.PRINT_SCREEN, '\0', SWT.NONE);
      s.keyReleased(SWT.PRINT_SCREEN, SWT.NONE);
      assertTrace("+ff61", "-ff61");
   }

   @Test
   public void releaseAllAndReset()
   {
      VncKeyboardState s = create(Platform.GTK);
      s.keyPressed(SWT.SHIFT, '\0', SWT.LEFT);
      s.keyPressed(SWT.F1, '\0', SWT.NONE);
      s.releaseAll();
      s.releaseAll();
      assertTrace("+ffe1", "+ffbe", "-ffe1", "-ffbe");

      s.keyPressed(SWT.CTRL, '\0', SWT.LEFT);
      s.reset();
      s.keyReleased(SWT.CTRL, SWT.LEFT);
      s.keyPressed('a', '\u0001', SWT.NONE);
      s.releaseAll();
      assertTrace("+ffe3");
   }
}
