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

import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;
import org.eclipse.swt.SWT;

/**
 * Keyboard state of a remote control session: turns SWT key events into VNC key events. Keys that produce
 * characters are sent as press and release at once, because SWT on Win32 does not deliver their key-up reliably.
 * Other keys stay pressed on the remote system until their key-up, focus loss or disconnect.
 */
public class VncKeyboardState
{
   /**
    * SWT platform, for the differences in key event reporting.
    */
   public enum Platform
   {
      WIN32, GTK, COCOA;

      /**
       * Get platform from the name returned by SWT.getPlatform().
       *
       * @param name SWT platform name
       * @return platform
       */
      public static Platform fromName(String name)
      {
         return switch(name)
         {
            case "win32" -> WIN32;
            case "cocoa" -> COCOA;
            default -> GTK;
         };
      }
   }

   /**
    * Receiver of VNC key events.
    */
   @FunctionalInterface
   public interface KeySink
   {
      void send(int keysym, boolean pressed);
   }

   private record HeldKey(int keyCode, int location, int keysym)
   {
   }

   private final Platform platform;
   private final KeySink sink;
   private final List<HeldKey> heldKeys = new ArrayList<>();

   /**
    * Create keyboard state.
    *
    * @param platform SWT platform
    * @param sink receiver of VNC key events
    */
   public VncKeyboardState(Platform platform, KeySink sink)
   {
      this.platform = platform;
      this.sink = sink;
   }

   /**
    * Handle SWT key press (also auto-repeat).
    *
    * @param keyCode SWT key code
    * @param character SWT event character
    * @param keyLocation SWT key location
    */
   public void keyPressed(int keyCode, char character, int keyLocation)
   {
      int keysym = VncKeyTranslator.specialKeysym(keyCode, keyLocation);
      if (keysym != 0)
      {
         // Keypad keys are tapped because GTK may report key-up with another key code
         // (Shift+KP_4 is KP_Left on press and KP_4 on release when Shift goes up first)
         if (isCharacterKey(keyCode) || (keyLocation == SWT.KEYPAD))
         {
            tap(keysym);
            return;
         }
         if (findHeldKey(keyCode, keyLocation) == null)
            heldKeys.add(new HeldKey(keyCode, keyLocation, keysym));
         sink.send(keysym, true);
         return;
      }

      keysym = VncKeyTranslator.characterKeysym(character);
      if (keysym != 0)
      {
         if (isComposedText(keyCode, character))
            tapWithoutModifiers(keysym);
         else if ((character > 0x7e) && isAsciiKey(keyCode) && (isHeld(SWT.CTRL) || isHeld(SWT.ALT) || isHeld(SWT.COMMAND)))
            tapBaseKey(keyCode); // shortcut typed with non-Latin layout, like Ctrl+C on Russian layout
         else
            tap(keysym);
         return;
      }

      if (Character.isISOControl(character) && isAsciiKey(keyCode) && (isHeld(SWT.CTRL) || isHeld(SWT.COMMAND)))
         tapBaseKey(keyCode);
   }

   /**
    * Handle SWT key release.
    *
    * @param keyCode SWT key code
    * @param keyLocation SWT key location
    */
   public void keyReleased(int keyCode, int keyLocation)
   {
      if (isModifier(keyCode))
      {
         // Cocoa reports a modifier key-up only when no key of that modifier is pressed any more
         boolean allSides = (platform == Platform.COCOA) || (keyLocation == SWT.NONE);
         // GTK reports Alt pressed with Shift held as Meta without side, and its key-up after Shift release as Alt with side
         int location = (findHeldKey(keyCode, keyLocation) != null) ? keyLocation : SWT.NONE;
         Iterator<HeldKey> it = heldKeys.iterator();
         while(it.hasNext())
         {
            HeldKey k = it.next();
            if ((k.keyCode == keyCode) && (allSides || (k.location == location)))
            {
               sink.send(k.keysym, false);
               it.remove();
            }
         }
         return;
      }

      HeldKey k = findHeldKey(keyCode, keyLocation);
      if (k != null)
      {
         sink.send(k.keysym, false);
         heldKeys.remove(k);
      }
      else if (keyCode == SWT.PRINT_SCREEN)
      {
         // Windows sends only key-up for Print Screen
         tap(VncKeyTranslator.specialKeysym(keyCode, keyLocation));
      }
   }

   /**
    * Release all keys held on the remote system.
    */
   public void releaseAll()
   {
      for(HeldKey k : heldKeys)
         sink.send(k.keysym, false);
      heldKeys.clear();
   }

   /**
    * Forget held keys without sending anything (connection is already closed).
    */
   public void reset()
   {
      heldKeys.clear();
   }

   /**
    * Check if given special key produces a character. SWT on Win32 loses key-up of such keys like for letters.
    */
   private static boolean isCharacterKey(int keyCode)
   {
      return (keyCode == SWT.BS) || (keyCode == SWT.TAB) || (keyCode == SWT.CR) || (keyCode == SWT.KEYPAD_CR) || (keyCode == SWT.ESC);
   }

   private static boolean isModifier(int keyCode)
   {
      return (keyCode == SWT.SHIFT) || (keyCode == SWT.CTRL) || (keyCode == SWT.ALT) || (keyCode == SWT.COMMAND);
   }

   /**
    * Check if character was composed by AltGr or Option rather than typed as a shortcut with these modifiers.
    */
   private boolean isComposedText(int keyCode, char character)
   {
      boolean changed = Character.toLowerCase(character) != Character.toLowerCase(keyCode);
      return switch(platform)
      {
         // Windows reports AltGr as left Ctrl and right Alt
         case WIN32 -> isHeld(SWT.CTRL) && (findHeldKey(SWT.ALT, SWT.RIGHT) != null) && changed;
         // GTK4 reports key code of the composed character, so it cannot be compared with the base key
         case GTK -> isHeld(SWT.ALT_GR);
         case COCOA -> isHeld(SWT.ALT) && !isHeld(SWT.CTRL) && !isHeld(SWT.COMMAND) && changed;
      };
   }

   /**
    * Send character with Ctrl, Alt and AltGr released on the remote system, so that it is not taken as a shortcut.
    */
   private void tapWithoutModifiers(int keysym)
   {
      List<HeldKey> modifiers = new ArrayList<>();
      for(HeldKey k : heldKeys)
      {
         if ((k.keyCode == SWT.CTRL) || (k.keyCode == SWT.ALT) || (k.keyCode == SWT.ALT_GR))
            modifiers.add(k);
      }
      for(HeldKey k : modifiers)
         sink.send(k.keysym, false);
      tap(keysym);
      for(HeldKey k : modifiers)
         sink.send(k.keysym, true);
   }

   /**
    * Send key without layout, as shortcuts expect: uppercase letter when Shift is held.
    */
   private void tapBaseKey(int keyCode)
   {
      if (isHeld(SWT.SHIFT) && (keyCode >= 'a') && (keyCode <= 'z'))
         tap(Character.toUpperCase(keyCode));
      else
         tap(keyCode);
   }

   private static boolean isAsciiKey(int keyCode)
   {
      return (keyCode >= 0x20) && (keyCode <= 0x7e);
   }

   private void tap(int keysym)
   {
      sink.send(keysym, true);
      sink.send(keysym, false);
   }

   private boolean isHeld(int keyCode)
   {
      for(HeldKey k : heldKeys)
      {
         if (k.keyCode == keyCode)
            return true;
      }
      return false;
   }

   private HeldKey findHeldKey(int keyCode, int keyLocation)
   {
      for(HeldKey k : heldKeys)
      {
         if ((k.keyCode == keyCode) && (k.location == keyLocation))
            return k;
      }
      return null;
   }
}
