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

import org.eclipse.swt.SWT;

/**
 * Translate SWT keys to the X11 keysyms used by VNC (RFC 6143 section 7.5.4).
 */
final class VncKeyTranslator
{
   private VncKeyTranslator()
   {
   }

   /**
    * Get the keysym for a special key, or zero if the caller should check the event character.
    *
    * @param keyCode SWT key code
    * @param keyLocation SWT key location
    * @return X11 keysym or zero
    */
   static int specialKeysym(int keyCode, int keyLocation)
   {
      // Both SWT and X11 assign consecutive codes to these two groups.
      if ((keyCode >= SWT.F1) && (keyCode <= SWT.F20))
         return 0xffbe + (keyCode - SWT.F1);
      if ((keyCode >= SWT.KEYPAD_0) && (keyCode <= SWT.KEYPAD_9))
         return 0xffb0 + (keyCode - SWT.KEYPAD_0);

      boolean right = (keyLocation == SWT.RIGHT);
      boolean keypad = (keyLocation == SWT.KEYPAD);
      return switch(keyCode)
      {
         case SWT.SHIFT -> right ? 0xffe2 : 0xffe1;
         case SWT.CTRL -> right ? 0xffe4 : 0xffe3;
         case SWT.ALT -> right ? 0xffea : 0xffe9;
         case SWT.ALT_GR -> 0xffea;
         case SWT.COMMAND -> right ? 0xffec : 0xffeb;

         case SWT.BS -> 0xff08;
         case SWT.TAB -> 0xff09;
         case SWT.CR -> 0xff0d;
         case SWT.ESC -> 0xff1b;

         case SWT.HOME -> keypad ? 0xff95 : 0xff50;
         case SWT.ARROW_LEFT -> keypad ? 0xff96 : 0xff51;
         case SWT.ARROW_UP -> keypad ? 0xff97 : 0xff52;
         case SWT.ARROW_RIGHT -> keypad ? 0xff98 : 0xff53;
         case SWT.ARROW_DOWN -> keypad ? 0xff99 : 0xff54;
         case SWT.PAGE_UP -> keypad ? 0xff9a : 0xff55;
         case SWT.PAGE_DOWN -> keypad ? 0xff9b : 0xff56;
         case SWT.END -> keypad ? 0xff9c : 0xff57;
         case SWT.INSERT -> keypad ? 0xff9e : 0xff63;
         case SWT.DEL -> keypad ? 0xff9f : 0xffff;

         case SWT.KEYPAD_CR -> 0xff8d;
         case SWT.KEYPAD_MULTIPLY -> 0xffaa;
         case SWT.KEYPAD_ADD -> 0xffab;
         case SWT.KEYPAD_SUBTRACT -> 0xffad;
         case SWT.KEYPAD_DECIMAL -> 0xffae;
         case SWT.KEYPAD_DIVIDE -> 0xffaf;
         case SWT.KEYPAD_EQUAL -> 0xffbd;

         case SWT.CAPS_LOCK -> 0xffe5;
         case SWT.NUM_LOCK -> 0xff7f;
         case SWT.SCROLL_LOCK -> 0xff14;
         case SWT.PRINT_SCREEN -> 0xff61;
         case SWT.PAUSE -> 0xff13;
         case SWT.BREAK -> 0xff6b;
         case SWT.HELP -> 0xff6a;
         default -> 0;
      };
   }

   /**
    * Get the keysym for the resulting character, including any shift or layout changes.
    *
    * @param character SWT event character
    * @return Latin-1 or Unicode keysym, or zero for control characters and surrogate halves
    */
   static int characterKeysym(char character)
   {
      if (Character.isISOControl(character) || Character.isSurrogate(character))
         return 0;
      return (character <= 0xff) ? character : (0x01000000 | character);
   }
}
