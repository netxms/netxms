# Desktop remote control: send resulting characters and the full keyboard

## Overview

In the desktop (SWT) management client, remote control types `a` for Shift+a and `1` for Shift+1.
`RemoteControlView.sendKeyUpdate()` sends `e.keyCode`, which is the unshifted key. Shift goes out as Shift_L,
but the keysym after it is still `a`. Windows VNC servers (TightVNC, UltraVNC) apply the keysym literally and
release Shift on their side. RFC 6143 §7.5.4 asks the client to send the keysym of the resulting character.

The view also drops non-Latin characters (`keyCode > 127`), keypad, lock keys, Print Screen and Cmd, and keys
held when the canvas loses focus stay down on the server.

Issue: #4288. The web client uses noVNC and is not affected. Component: desktop UI only (`src/client/nxmc/java/src/swt`),
plus the desktop Maven profile for tests. No server, client library or protocol change.

## Decisions

1. Send the keysym of the resulting character (`e.character`): Latin-1 as is, other BMP characters as
   `0x01000000 | codepoint`, surrogate halves dropped. Legacy keysym tables (Cyrillic 0x6xx, as noVNC does)
   are ruled out: TightVNC 2.8 and UltraVNC both accept Unicode keysyms, and UltraVNC needs
   `EnableUnicodeInput` for the legacy form too.
2. Character keys are taps (down and up on each press, also on auto-repeat), on all platforms. Only special
   keys (modifiers, navigation, function, lock keys) are held; keypad keys are taps (decision 10). SWT on Win32 often
   drops the key-up of a key that produces a character: `Widget.wmKeyUp` clears `lastKey` after any key-up, so
   after Shift-up the letter's key-up is never delivered, and overlapping letters lose key-ups too. The same
   happens to BS, Tab, Return, keypad Enter, Esc (they produce characters, so they are not virtual keys;
   `Display.numpadKey` does not cover Return), so these special keys are taps too, on all platforms. Holding
   such a key on the remote side is given up.
3. Held special keys are keyed by (`keyCode`, `keyLocation`). Left and right modifiers, `ALT_GR` and right
   Alt are separate entries. GTK maps `KP_Left` and `Left` to the same `ARROW_LEFT` and only the location
   tells them apart: the dedicated key is held, the keypad key is tapped (decision 10).
4. A modifier key-up (Shift, Ctrl, Alt, Cmd) releases the held side it names. It releases every held side of
   that modifier when the side is unknown (location NONE: Win32 reads the side of Shift from the current Shift
   state in `Widget.setLocationMask`) and always on Cocoa, which sends a modifier key-up only when the
   aggregate flag clears (`Control.flagsChanged`), so with both sides held one key-up stands for both. GTK
   and Win32 (Ctrl, Alt) report sides reliably, and a still-held other side must stay held.
   ➕ A key-up with a side that matches no held entry releases the held entry without side, if any: GTK maps
   `Meta_L`/`Meta_R` to `SWT.ALT` with location NONE (`Display.KeyTable`, `Widget.setLocationState`), so Alt
   pressed while Shift is held is stored without side and released as Alt_L after Shift goes up (revmux
   round 1).
5. Modifier state is taken from the held keys, not from `stateMask`. GTK never puts `ALT_GR` in `stateMask`
   (`Widget.setInputState`).
6. Composed text (AltGr on Windows and Linux, Option on macOS) is sent with the modifiers released around the
   character tap and pressed again after it, so the server does not see Ctrl+Alt+@ as a shortcut (RFC 6143
   §7.5.4). On Win32 a character equal to its base key stays a shortcut: Ctrl+Alt+1 arrives as printable `1`,
   because `Display.controlKey` converts only `@`..`_` to control characters. On GTK a held `ALT_GR` alone is
   enough: GTK4 takes `keyCode` from the current keyval (`Widget.setKeyState`), so AltGr+q can arrive as
   `keyCode` `@`, and a base-key comparison would miss it.
7. The platform (`WIN32`, `GTK`, `COCOA`) is a constructor argument of the keyboard state, taken from
   `SWT.getPlatform()` in the view, so tests cover all three on one OS.
8. Win key: only macOS Cmd (`SWT.COMMAND`) maps to Super. The Win32 and GTK `Display.KeyTable` have no
   `COMMAND` entry, so the Win key never reaches the listener there. No extra Super button.
9. Release of held keys on Disconnect and dispose is best effort: `VncConnection.close()` shuts the local port
   forwarder right after, and the last bytes may not reach the server. A graceful drain is out of scope.
10. ➕ Keypad keys (location `KEYPAD`) are taps, like character keys. GTK computes `keyCode` from the keyval at
    release, so Shift+KP_4 is pressed as KP_Left and released as KP_4 when Shift goes up first; the same
    happens when NumLock changes during a hold (revmux round 1; replaces "focus-loss release covers it").
11. Print Screen on Win32 can arrive as a key-up with no key-down (Windows does not send `WM_KEYDOWN` for
    `VK_SNAPSHOT`). A Print Screen key-up with no saved press sends one tap; a normal pair sends one tap too.

## Translation rules

On key press, the first rule that gives a keysym wins:

1. Special key by `keyCode` and `keyLocation`, held (BS, Tab, CR, Esc and keypad keys: tap, decisions 2
   and 10):
   - Shift_L/R 0xffe1/0xffe2, Control_L/R 0xffe3/0xffe4, Alt_L/R 0xffe9/0xffea, `ALT_GR` 0xffea (as today),
     `COMMAND` Super_L/R 0xffeb/0xffec.
   - Keypad: `KP_0..9` 0xffb0..0xffb9, `+` 0xffab, `-` 0xffad, `*` 0xffaa, `/` 0xffaf, `.` 0xffae,
     `=` 0xffbd, Enter 0xff8d; navigation keys with location `KEYPAD` (NumLock off) → `KP_Home`..`KP_Delete`
     0xff95..0xff9f.
   - Caps Lock 0xffe5, Num Lock 0xff7f, Scroll Lock 0xff14, Print Screen 0xff61, Break 0xff6b, Help 0xff6a.
   - The keys mapped today: BS, Tab, CR, Esc, Del, arrows, Home/End, PgUp/PgDn, Insert, Pause, F1–F20.
2. Printable character, also with Alt or AltGr held (also `keyCode` 0, text committed by the input method on
   GTK and Cocoa): tap. ➕ When it is not composed text, Ctrl, Alt or Cmd is held, the character is above
   0x7e and `keyCode` is ASCII, the base key is sent as in rule 3: Ctrl+C on a Russian layout gives
   `keyCode` `c` with character `с` on GTK and Win32, and the shortcut must reach the server as Ctrl+C
   (revmux round 1).
3. Shortcut fallback, only when Ctrl or Cmd is held and the character is a control character or 0 (Ctrl+a
   gives 0x01, Ctrl+Space gives 0): `keyCode` in 32..126, uppercase for a letter when Shift is held: tap.
4. Otherwise drop. This covers the dead-key press (Option+e on macOS gives character 0).

Composed text applies to rule 2 when:

- WIN32: a Ctrl key and the right Alt are held (Windows reports AltGr as Control_L + Alt_R), and the character
  differs from the base key (`keyCode`, ignoring case);
- GTK: the `ALT_GR` key is held;
- COCOA: an Alt (Option) key is held, with no Ctrl and no Cmd, and the character differs from the base key.

Then: up for each held Ctrl/Alt/AltGr keysym, the character tap, down again for the same keysyms.

## Testing

- Unit tests (JUnit 5) in a new `src/test-swt/java`, run by the desktop profile. The helpers live in `src/swt`
  and not in `src/main`, because RWT's `SWT` class has no `ALT_GR`.
- Gate for every task: `mvn -f src/client/nxmc/java/pom.xml clean test -Pdesktop -Pstandalone` (needs
  `netxms-base` and `netxms-client` installed, see CLAUDE.md). Always `clean` when switching profiles: both
  profiles compile tests into the same `target/test-classes`, so a run can pick up the other profile's
  leftover test classes.
- `VncKeyboardState` is tested with a recording sink that asserts the whole keysym trace, per platform where
  the behaviour differs. Every outcome promised in Task 2 has a test. The sequences from discovery that must be
  covered as a minimum:
  - Shift-up before the letter, and on Win32 no letter key-up at all, then an unshifted letter;
  - Ctrl down, Return down, Ctrl up, no Return key-up (and the same with keypad Enter): one Return tap, nothing
    stranded, nothing sent on a late key-up;
  - Win32 with Ctrl_L + Alt_R held: AltGr+q → `@` composed, and `1` with character `1` kept as a shortcut
    (the same modifiers on both, so the base-key guard is what decides);
  - GTK AltGr+q composed from held keys only, with GTK3 (`q`, `@`) and GTK4 (`@`, `@`) key codes;
  - Cocoa Shift_L, Shift_R, Shift_L down again, one Shift up → both released; GTK Ctrl_L, Ctrl_R, Ctrl_L up →
    Ctrl_R still held;
  - dedicated Left held while keypad Left taps; GTK Shift+KP_4 released as KP_4;
  - Cocoa dead key followed by a `keyCode` 0 composed character;
  - Win32 Print Screen key-up only, and a normal pair: one 0xff61 tap each;
  - space, Shift+Tab, Ctrl+Return, keypad Enter, Cocoa Cmd+Shift+a with character `A` and with character 0.

## Implementation Steps

### Task 1: Desktop test sources and key translation table

Components: desktop UI helper, desktop Maven profile.

`VncKeyTranslator` in `src/swt/java/org/netxms/nxmc/modules/objects/views/helpers/`: static, no state.
`specialKeysym(keyCode, keyLocation)` holds the rule 1 table (it replaces `KEYMAP` in the view in Task 3);
`characterKeysym(char)` implements decision 1. The desktop profile gets a build-helper `add-test-source`
execution for `src/test-swt/java`, as the web profile does for `src/test-rwt/java`.

**Files:**
- Modify: `src/client/nxmc/java/pom.xml`
- Create: `src/client/nxmc/java/src/swt/java/org/netxms/nxmc/modules/objects/views/helpers/VncKeyTranslator.java`
- Create: `src/client/nxmc/java/src/test-swt/java/org/netxms/nxmc/modules/objects/views/helpers/VncKeyTranslatorTest.java`

- [x] desktop profile compiles and runs tests from `src/test-swt/java`; the web profile does not see them:
  `mvn -f src/client/nxmc/java/pom.xml clean test -Pweb -Dnetxms.build.disablePlatformProfile=true` passes and
  its fresh `target/surefire-reports` has no `VncKeyTranslatorTest`
- [x] `specialKeysym` covers rule 1, with sides by location and keypad navigation keys distinct from the dedicated ones
- [x] `characterKeysym` follows decision 1 (Latin-1, Unicode BMP, control characters and surrogates give 0)
- [x] unit tests for both methods
- [x] gate passes; check in the surefire output that `VncKeyTranslatorTest` ran

### Task 2: Keyboard state with taps, held keys and composed text

Components: desktop UI helper.

`VncKeyboardState` in the same package: constructed with the platform (decision 7) and a sink
`(keysym, pressed)`. `keyPressed(keyCode, character, keyLocation)`, `keyReleased(keyCode, keyLocation)`,
`releaseAll()` (key-up for every held key), `reset()` (forget held keys without sending). It applies the
translation rules and decisions 2–6, 10 and 11. A repeat press of a held special key sends down again with the
saved keysym; a key-up with no saved press, and every key-up of a tapped key, sends nothing, except the
Print Screen key-up of decision 11.

**Files:**
- Create: `src/client/nxmc/java/src/swt/java/org/netxms/nxmc/modules/objects/views/helpers/VncKeyboardState.java`
- Create: `src/client/nxmc/java/src/test-swt/java/org/netxms/nxmc/modules/objects/views/helpers/VncKeyboardStateTest.java`

- [x] character keys are sent as taps of the resulting character; the control-character fallback (rule 3) works
  only with Ctrl/Cmd, the non-ASCII shortcut path (rule 2 ➕) with Ctrl/Alt/Cmd
- [x] held special keys (rule 1 without the tapped ones) are kept per (`keyCode`, `keyLocation`) and released
  with the saved keysym
- [x] a modifier key-up releases as decision 4 says: the named side, or every held side on Cocoa and for
  location NONE
- [x] composed text is detected per platform and sent with modifiers released and restored
- [x] an unmatched Print Screen key-up sends one tap
- [x] `releaseAll()` and `reset()` behave as described
- [x] unit tests cover every outcome above, including the sequences listed in Testing
- [x] gate passes

### Task 3: Use the keyboard state in the remote control view

Components: desktop UI (`RemoteControlView`).

The key listener forwards press and release to a `VncKeyboardState` owned by the view (UI thread only); the
sink sends through `getActiveClient()` and does nothing when there is no running client. `KEYMAP` and
`sendKeyUpdate` go away. `releaseAll()` runs on canvas focus loss and before `connection.close()` in the
Disconnect action and in `dispose()`. `reset()` runs in `disconnected(c)` when that connection is current,
also after a failure. Nothing goes into `VncConnection.close()`, which runs on any thread. The Ctrl+Alt+Del
style buttons call `releaseAll()` before they send their sequence: on Cocoa a button click does not take the
focus from the canvas (NSButton does not accept first responder unless Full Keyboard Access is on).

**Files:**
- Modify: `src/client/nxmc/java/src/swt/java/org/netxms/nxmc/modules/objects/views/RemoteControlView.java`

- [x] key events go through `VncKeyboardState`; the old mapping code is gone
- [x] held keys are released on focus loss, Disconnect and view close; the state is reset when a connection ends
- [x] desktop build passes: `mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone`
- [x] manual check on the developer's OS: Shift+letter, hold Shift and click outside the canvas, a key
  combination button with Ctrl held, disconnect and reconnect (done by the user after the tandem run)

## Post-Completion

Manual verification with the desktop client against a Windows server running TightVNC or UltraVNC, through a
node with remote control enabled:

- Shift+letters and Shift+digits, also with Shift released before the letter
- typing fast with overlapping letters: no stuck or repeated characters
- a Cyrillic layout (UltraVNC: `EnableUnicodeInput` on)
- AltGr characters on a German layout (`@`, `€`, `{`) on a Windows desktop client; Ctrl+Alt+Del button still works
- keypad with NumLock on and off; Caps Lock
- Ctrl+C / Ctrl+V and Ctrl+Shift+Esc in the remote session
- hold Shift, click outside the canvas, release Shift: the remote side does not keep Shift down
- on macOS: Cmd forwarded as the Win key; Option+e then e gives `é`
- disconnect and reconnect: no keys held over from the previous session

Commit subjects end with `(issue #4288)`.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | codex | claude |
| 2 | claude | codex |
| 3 | claude | codex |
