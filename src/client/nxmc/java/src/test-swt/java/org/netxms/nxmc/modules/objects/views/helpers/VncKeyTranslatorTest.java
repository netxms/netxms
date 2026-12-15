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
import static org.netxms.nxmc.modules.objects.views.helpers.VncKeyTranslator.characterKeysym;
import static org.netxms.nxmc.modules.objects.views.helpers.VncKeyTranslator.specialKeysym;
import org.eclipse.swt.SWT;
import org.junit.jupiter.api.Test;

/**
 * SWT to VNC keysym translation without a display.
 */
public class VncKeyTranslatorTest
{
   @Test
   public void modifiersUseLocation()
   {
      assertEquals(0xffe1, specialKeysym(SWT.SHIFT, SWT.NONE));
      assertEquals(0xffe1, specialKeysym(SWT.SHIFT, SWT.LEFT));
      assertEquals(0xffe2, specialKeysym(SWT.SHIFT, SWT.RIGHT));
      assertEquals(0xffe3, specialKeysym(SWT.CTRL, SWT.LEFT));
      assertEquals(0xffe4, specialKeysym(SWT.CTRL, SWT.RIGHT));
      assertEquals(0xffe9, specialKeysym(SWT.ALT, SWT.LEFT));
      assertEquals(0xffea, specialKeysym(SWT.ALT, SWT.RIGHT));
      assertEquals(0xffea, specialKeysym(SWT.ALT_GR, SWT.NONE));
      assertEquals(0xffeb, specialKeysym(SWT.COMMAND, SWT.LEFT));
      assertEquals(0xffec, specialKeysym(SWT.COMMAND, SWT.RIGHT));
   }

   @Test
   public void keypadNavigationHasDistinctKeysyms()
   {
      checkNavigationKey(SWT.HOME, 0xff50, 0xff95);
      checkNavigationKey(SWT.ARROW_LEFT, 0xff51, 0xff96);
      checkNavigationKey(SWT.ARROW_UP, 0xff52, 0xff97);
      checkNavigationKey(SWT.ARROW_RIGHT, 0xff53, 0xff98);
      checkNavigationKey(SWT.ARROW_DOWN, 0xff54, 0xff99);
      checkNavigationKey(SWT.PAGE_UP, 0xff55, 0xff9a);
      checkNavigationKey(SWT.PAGE_DOWN, 0xff56, 0xff9b);
      checkNavigationKey(SWT.END, 0xff57, 0xff9c);
      checkNavigationKey(SWT.INSERT, 0xff63, 0xff9e);
      checkNavigationKey(SWT.DEL, 0xffff, 0xff9f);
   }

   private static void checkNavigationKey(int keyCode, int dedicated, int keypad)
   {
      assertEquals(dedicated, specialKeysym(keyCode, SWT.NONE));
      assertEquals(keypad, specialKeysym(keyCode, SWT.KEYPAD));
   }

   @Test
   public void keypadDigitsAndOperators()
   {
      assertEquals(0xffb0, specialKeysym(SWT.KEYPAD_0, SWT.KEYPAD));
      assertEquals(0xffb5, specialKeysym(SWT.KEYPAD_5, SWT.NONE));
      assertEquals(0xffb9, specialKeysym(SWT.KEYPAD_9, SWT.KEYPAD));
      assertEquals(0xffaa, specialKeysym(SWT.KEYPAD_MULTIPLY, SWT.KEYPAD));
      assertEquals(0xffab, specialKeysym(SWT.KEYPAD_ADD, SWT.KEYPAD));
      assertEquals(0xffad, specialKeysym(SWT.KEYPAD_SUBTRACT, SWT.KEYPAD));
      assertEquals(0xffae, specialKeysym(SWT.KEYPAD_DECIMAL, SWT.KEYPAD));
      assertEquals(0xffaf, specialKeysym(SWT.KEYPAD_DIVIDE, SWT.KEYPAD));
      assertEquals(0xffbd, specialKeysym(SWT.KEYPAD_EQUAL, SWT.KEYPAD));
      assertEquals(0xff8d, specialKeysym(SWT.KEYPAD_CR, SWT.KEYPAD));
   }

   @Test
   public void controlAndFunctionKeys()
   {
      assertEquals(0xff08, specialKeysym(SWT.BS, SWT.NONE));
      assertEquals(0xff09, specialKeysym(SWT.TAB, SWT.NONE));
      assertEquals(0xff0d, specialKeysym(SWT.CR, SWT.NONE));
      assertEquals(0xff1b, specialKeysym(SWT.ESC, SWT.NONE));
      assertEquals(0xffbe, specialKeysym(SWT.F1, SWT.NONE));
      assertEquals(0xffc9, specialKeysym(SWT.F12, SWT.NONE));
      assertEquals(0xffd1, specialKeysym(SWT.F20, SWT.NONE));
      assertEquals(0xffe5, specialKeysym(SWT.CAPS_LOCK, SWT.NONE));
      assertEquals(0xff7f, specialKeysym(SWT.NUM_LOCK, SWT.KEYPAD));
      assertEquals(0xff14, specialKeysym(SWT.SCROLL_LOCK, SWT.NONE));
      assertEquals(0xff61, specialKeysym(SWT.PRINT_SCREEN, SWT.NONE));
      assertEquals(0xff13, specialKeysym(SWT.PAUSE, SWT.NONE));
      assertEquals(0xff6b, specialKeysym(SWT.BREAK, SWT.NONE));
      assertEquals(0xff6a, specialKeysym(SWT.HELP, SWT.NONE));
   }

   @Test
   public void ordinaryKeysFallThroughToCharacterTranslation()
   {
      assertEquals(0, specialKeysym(0, SWT.NONE));
      assertEquals(0, specialKeysym(' ', SWT.NONE));
      assertEquals(0, specialKeysym('a', SWT.NONE));
      assertEquals(0, specialKeysym('1', SWT.NONE));
      assertEquals(0x20, characterKeysym(' '));
      assertEquals(0x41, characterKeysym('A'));
      assertEquals(0x21, characterKeysym('!'));
   }

   @Test
   public void latin1AndUnicode()
   {
      assertEquals(0x7e, characterKeysym('~'));
      assertEquals(0xa0, characterKeysym('\u00a0'));
      assertEquals(0xe9, characterKeysym('é'));
      assertEquals(0xff, characterKeysym('ÿ'));
      assertEquals(0x01000100, characterKeysym('Ā'));
      assertEquals(0x01000416, characterKeysym('Ж'));
      assertEquals(0x010020ac, characterKeysym('€'));
   }

   @Test
   public void controlsAndSurrogateHalvesAreNotText()
   {
      assertEquals(0, characterKeysym('\0'));
      assertEquals(0, characterKeysym('\u001f'));
      assertEquals(0, characterKeysym('\u007f'));
      assertEquals(0, characterKeysym('\u0080'));
      assertEquals(0, characterKeysym('\u009f'));
      assertEquals(0, characterKeysym('\ud800'));
      assertEquals(0, characterKeysym('\udfff'));
   }
}
