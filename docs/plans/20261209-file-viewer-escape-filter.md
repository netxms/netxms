# File viewer: escape sequences split across updates (issue #4260)

## Overview

`BaseFileViewer.removeEscapeSequences()` reads the character after ESC without a length check. When a file tail update ends with ESC, `charAt()` throws `StringIndexOutOfBoundsException` and the viewer drops that update. The same root cause makes a sequence split inside CSI (`ESC[3` | `1m`) show its tail (`1m`) as text at the start of the next update.

The agent (`SendFileUpdatesOverNXCP` in `src/agent/subagents/filemgr/logmonitoring.cpp`) sends what the file grew by, in chunks of up to 65535 bytes, at any byte boundary. A writer with block buffering splits sequences anywhere.

This plan replaces the two identical static parsers (SWT and RWT `BaseFileViewer`) with one stateful filter that carries an unfinished sequence over to the next update. In the same change, the web viewer stops showing an empty line when a CRLF is split between two updates (same root cause, for CR).

The client joins updates that arrive while the viewer is busy (`NXCSession.processFileUpdate` concatenates pending data before `waitForFileUpdate` returns it), so a split shows only when its two parts reach `append()` in separate deliveries.

Layer: management console only (`src/client/nxmc/java`). No server, agent, client library, NXSL, WebAPI or schema change.

## Decisions

- One package-private class `EscapeSequenceFilter` in `src/main/java/org/netxms/nxmc/modules/filemanager/widgets/`, one instance per viewer. Both `BaseFileViewer` variants are in the same package and are compiled with `src/main` into one artifact (build-helper `add-source`), so package-private access works.
- The filter keeps only a parser state between calls (TEXT, ESCAPE, CSI, CHARSET), no text. ESC at the end of an update gives no output; the next update continues the sequence.
- Output for complete sequences stays as it is now: CSI ends at a letter; `ESC(`/`ESC)` consume one more character; any other character after ESC is consumed; control characters other than CR, LF, TAB are dropped.
- New: CR or LF inside an unfinished CSI ends the sequence and is kept, so a broken sequence cannot delete the next log line.
- Kept: the character right after ESC is consumed even when it is LF (old behavior; documented by a test).
- The static `removeEscapeSequences()` is removed from both variants. No compatibility wrapper: there are no external subclasses.
- Reset points: `setContent()` (new snapshot), and `DynamicFileViewer.restartTracking()` before `append(loadFile(...))`, where `lineRemainder` is also cleared: the new download of the last 1 KB does not continue the earlier updates. `clear()` does not reset (the same monitor continues); on RWT it ends a held back CR as LF and passes it through the escape and line filters, discarding the output, so that the next update neither starts with an empty line nor loses its first character to an escape sequence waiting for that CR. `replaceContent()` copies visible text only; the clone has its own filter.
- RWT keeps its lone-CR → LF conversion for both `setContent()` and `append()` (the old code did `\r(?!\n)` → `\n` inside `removeEscapeSequences()`), conversion runs before the escape filter, as before. `setContent()` treats its input as complete and keeps the one-shot conversion: `AgentLogViewer.refresh()` and a non-followed `AgentFileViewer` show a snapshot that never gets an append, and the viewer does not know the follow mode (`scrollToEnd` is not the follow mode). `append()` uses a second package-private stateful class `LineEndNormalizer` in the same package, used by RWT only: a CR at the end of an update is held back; if the next update starts with LF, the pair stays CRLF, otherwise the CR becomes LF. SWT has no CR conversion and does not change in this respect (SWT `StyledText` treats CR, LF and CRLF as line breaks).
- Trade-offs (accepted): on web, a line that ends with a lone CR at the end of an update gets its line break, and passes an append filter, only with the next update. A CRLF split exactly between the snapshot and the first update still gives one empty line, as it does now; fixing it needs the follow mode passed through `showFile()`/`showContent()`, which is ruled out.
- Both variants get one package-private method that resets the stream state (escape filter and `lineRemainder`; on RWT also the normalizer). `setContent()` and `DynamicFileViewer.restartTracking()` call it. `DynamicFileViewer` is in `src/main` and compiles against both variants, so it cannot touch RWT-only fields directly.
- Ruled out: a bounds guard only (still leaks `[31m` text when the split is right after ESC); carry-over in both variants without a shared class (duplicated, not testable without a display).
- Branches: master, then stable-7.0. The parsers and `DynamicFileViewer` are identical on both branches. The `BaseFileViewer` files differ in whitespace and the SWT `showContent()` extraction, so the cherry-pick can give context conflicts there; resolving them by hand is expected. Issue milestone: 7.1.0.

## Testing

nxmc has no unit tests yet. This plan adds `junit-jupiter` 5.12.2 (test scope, `project/dependencies`) and `maven-surefire-plugin` 3.3.1 (`project/build/plugins`) to `src/client/nxmc/java/pom.xml`, the same versions as netxms-base and netxms-client. The test is in the filter's package under `src/test/java` and needs no display.

Gate (two separate clean runs, because both profiles compile a different `BaseFileViewer` into the same `target/classes`):

```
mvn -f src/java-common/netxms-base/pom.xml install
mvn -f src/client/java/netxms-client/pom.xml install
mvn -f src/client/nxmc/java/pom.xml clean test -Pdesktop
mvn -f src/client/nxmc/java/pom.xml clean test -Pweb -Dnetxms.build.disablePlatformProfile=true
```

The BUILD_ALL packaging in `build/build_java_components.sh` skips tests; its `clean install -Pdesktop` path and `build/build_java_components.cmd` run them. This is expected.

## Tandem

| Task | Writer | Reviewer |
|------|--------|----------|
| 1 | claude | codex |

## Implementation Steps

### Task 1: Stateful escape sequence filter in both file viewers

Layer: management console (desktop and web `BaseFileViewer`, shared `DynamicFileViewer`), Maven build.

Escape filter test cases the gate must cover: complete sequences (`ESC[31m`, `ESC(B`, `ESC)0`, `"\u001Bc"`, dropped control characters); a sample line with sequences split into two updates at every position, joined output equal to the expected text; the same line one character per update; ESC at the end of an update, then an empty update, then `[31mtext` (the #4260 case); broken CSI ended by LF and, separately, by CR; ESC then LF in the next update (LF consumed); `reset()` after a lone ESC.

Line end normalizer test cases: lone CR inside an update becomes LF; CRLF inside an update stays; `"a\r"` + `"\nb"` gives one line break; `"a\r"` + `"b"` gives `a`, LF, `b`; CR at the end, then an empty update, then LF; `reset()` drops a held CR.

The one-shot snapshot conversion has no separate test (it is the old `replaceAll`); the web lone-CR manual case covers it.

Commit subject: `fixed file viewer exception when a file update ends with ESC (issue #4260)`.

**Files:**
- Create: `src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/filemanager/widgets/EscapeSequenceFilter.java`
- Create: `src/client/nxmc/java/src/test/java/org/netxms/nxmc/modules/filemanager/widgets/EscapeSequenceFilterTest.java`
- Create: `src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/filemanager/widgets/LineEndNormalizer.java`
- Create: `src/client/nxmc/java/src/test/java/org/netxms/nxmc/modules/filemanager/widgets/LineEndNormalizerTest.java`
- Modify: `src/client/nxmc/java/src/swt/java/org/netxms/nxmc/modules/filemanager/widgets/BaseFileViewer.java`
- Modify: `src/client/nxmc/java/src/rwt/java/org/netxms/nxmc/modules/filemanager/widgets/BaseFileViewer.java`
- Modify: `src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/filemanager/widgets/DynamicFileViewer.java`
- Modify: `src/client/nxmc/java/pom.xml`

- [x] `EscapeSequenceFilter` with the state rules from Decisions
- [x] `LineEndNormalizer` with the held-back CR rule from Decisions
- [x] both `BaseFileViewer` variants use a per-viewer filter in `setContent()` and `append()`; static `removeEscapeSequences()` removed; RWT converts lone CR before the filter on both paths (one-shot in `setContent()`, normalizer in `append()`)
- [x] stream-state reset method in both variants, called from `setContent()` and from `restartTracking()` before appending the new download
- [x] junit and surefire in the nxmc pom; both test classes with the cases above
- [x] both gate runs pass
- ➕ RWT `append()` returns before touching the widget when nothing is left after the filters: `StyledText.append("")` after text ending in LF adds a duplicate line offset, and the history limit then removes a line. The same duplicate happens for every append that starts at a line start (pre-existing, filed as #4271, out of scope).
- ⚠️ manual cases in Post-Completion not run in the tandem run: they need a local server and agent outside this worktree

## Post-Completion

Manual check, desktop and web. The client joins updates that arrive close together, so each split needs a visible pause between the writes. For the dashboard cases, start the file with a complete matching marker line and wait until it shows before the first write: tracking starts while the snapshot still loads.

- Split ESC and Clear output: write a visible marker that ends in ESC (`printf 'MARK\033' >> f`), wait until `MARK` shows, use "Clear output", then write `[31mOK` and LF. The cleared viewer shows exactly `OK`.
- Dashboard File Monitor with filter `^MATCH`: write `MATCH \033[3`, pause, then `1mred\033[0m` and LF, then a non-matching line. Exactly one line `MATCH red` shows.
- Reconnect: with the same dashboard element, leave an unmatched partial line ending in ESC, stop the agent, replace the file contents with exactly `MATCH fresh` and LF (the reconnect downloads the last 1 KB, so old bytes in the file would legitimately change the result), start the agent. After the reconnect banner, `MATCH fresh` shows intact.
- Web, split CRLF: write `line1\r`, pause, then `\nline2\r\n`. No empty line between `line1` and `line2`.
- Web, lone CR: dashboard `^MATCH` with an initial file holding `MATCH first` and a lone CR (shows at once); then append `MATCH second`, a lone CR, pause, and `MATCH third` with LF. All three lines show; `MATCH second` shows when the third write arrives.
- Web, Clear output with a held CR: write `line` and a lone CR, wait until `line` shows, use "Clear output", write `next` and LF: the cleared viewer shows `next` on its first line. Repeat with `line`, ESC, lone CR: same result.
- Web, history limit: dashboard File Monitor with a history limit of 2 lines and a file holding `A` and LF; write a lone ESC, pause, write a lone CR, pause. `A` stays. (A normal line appended after it shows the #4271 effect, which this change does not fix.)
- Web, log snapshot: `AgentLogViewer` on a log whose last line ends with a lone CR shows that line with its break.

Backport: cherry-pick to stable-7.0 and run the same gate there. Close #4260 with milestone 7.1.0.
