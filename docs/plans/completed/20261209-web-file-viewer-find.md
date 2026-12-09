# Web UI: Find bar in file viewers (issue #4252)

## Overview

In the web UI the Find bar of `BaseFileViewer` does nothing: `doSearch()` and `doReverseSearch()` in the RWT variant are empty. The Find bar opens from `AgentFileViewer` (file view, with tail through `DynamicFileViewer`) and `AgentLogViewer` (downloaded log snapshot). The desktop variant selects the current match. This plan makes the web Find bar find, mark and scroll to the current match, as on the desktop.

The web `StyledText` (RWT) is a `Browser` whose page holds `<pre id="textArea">`. Java builds its HTML (`WidgetHelper.escapeText()`: `\n` becomes `<br>`, `\r` is dropped, `&<>"` escaped) and sends it with blocking `Browser.execute()` from `refresh()`. The search therefore runs in the page, not in Java.

All paths below are under `src/client/nxmc/java/src/`. Only the web (RWT) client changes: `rwt/java/org/netxms/nxmc/base/widgets/StyledText.java`, `rwt/java/org/netxms/nxmc/modules/filemanager/widgets/BaseFileViewer.java`, and a new resource under `rwt/resources/`. No server, client library, NXSL, WebAPI or schema change. The desktop variant (`swt/...`) is the behaviour reference and is not changed.

## Decisions

- Mark only the current match (desktop parity), not all matches.
- Search in the page with a JS helper. Ruled out: searching in Java and mapping Java offsets to DOM positions (fragile: `\n`→`<br>`, dropped `\r`, hidden style ranges in `TextConsole`); marking with `setStyleRange()` (each change before the write position re-sends the whole document, up to 64 MB, and `applyStyleRanges()` duplicates text when ranges overlap).
- Run the find script with the non-blocking `Browser.evaluate(String, BrowserCallback)`, not the blocking `evaluate(String)`, which runs a nested `Display.readAndDispatch()` loop where a second keystroke or a refresh can run.
- One pending-request slot; a newer request replaces it. Typing is coalesced; a fast double click on Next during a refresh can become one step (accepted). No request serial: "the slot is empty when the result arrives" is the same test.
- When the content is replaced (file load, refresh of a log snapshot, clone), the current query runs again on the new content. A query typed before the file arrives can show red until then (accepted).
- Same change set fixes the `refresh()` bookkeeping that find depends on: append with `insertAdjacentHTML`, generation counter for the existing lost-update race, `setStyleRange()` during a refresh, and the unordered style map in `replaceContent()`.
- Out of scope, filed separately: line styler never applied on web (#4255); "scroll to end" lost and tail starting without follow (#4256).
- Branches: master, then stable-7.0, stable-6.2, stable-6.1. The RWT `StyledText` is identical on all four; `BaseFileViewer` differs only in whitespace and the `showContent()` extraction. RAP is 4.3.0 on stable-6.1 and 4.5.0 elsewhere; all use `OperationMode.SWT_COMPATIBILITY`. Issue milestone: 7.1.0.

## Facts from discovery

- RAP allows one script per `Browser`: `execute()` and `evaluate()` (both forms) throw `IllegalStateException("Another script is already pending")` while `executeScript` is set.
- RAP `Browser$1.run()` (4.3.0 and 4.5.0) calls `BrowserCallback.evaluationSucceeded()`/`evaluationFailed()` before it clears `browserCallback`, `executeScript` and `executePending`, outside a `finally`. Starting a script from inside the callback throws; an exception from the callback strands the `Browser`.
- RAP gives no callback when the `Browser` is disposed while a script is pending. Check `isDisposed()` in every posted runnable.
- `refresh()` reads `content.length()` before the blocking `execute()`. `setText()`, `replaceTextRange()`, `replaceContent()` or `setStyleRange()` running in the nested loop are lost when the older refresh commits `writePosition` and clears `refreshContent`. `append()` in the nested loop is safe (its text is after the captured length). On a busy tail, each `execute()` can pump one more append, so `writePosition == content.length()` may never hold after a refresh.
- `setStyleRange()` callers: `ObjectPollerView.addPollerMessage()` (append, then a range at the start of the new text) and `DiffViewer.setContent()`. Its dirty test `range.start <= writePosition` also rebuilds when `range.start == writePosition`, which is not sent yet.
- `replaceContent()` copies `styleRanges` into a `HashMap`; `applyStyleRanges()` needs ascending order. Callers: `postClone()` of `ObjectPollerView`, `AgentFileViewer`, `AgentLogViewer`.
- `scrollToBottom()` has no callers; `forceScroll` is set only there.
- `innerHTML += fragment` re-parses the whole `<pre>` on each append, so `Range` objects die and the cost grows with the file size.
- `fireLineStyleListeners()` skips `styleLine()` when there are no line style listeners, so the web file viewer has no styler spans (#4255). Spans exist in `TextConsole` (ANSI colors, line style listener) and the object poller (`setStyleRange()`). In a file viewer, a match crosses text nodes only when a line arrives in two appends.
- Only `FileMonitorElement` (dashboard) sets a line limit and an append filter; it has no Find bar. A trim is `replaceTextRange(0, n, "")`, a full rebuild.
- `BaseFileViewer` keeps a lowercased copy `content` only for search; after this change nothing reads it.
- The Highlight API (`CSS.highlights`) exists in Chrome 105+, Safari 17.2+, Firefox 140+. Firefox 128 ESR needs the selection fallback.

## Testing

The web client has no automated UI tests. Each task is gated by the builds:

```
mvn -f src/java-common/netxms-base/pom.xml install
mvn -f src/client/java/netxms-client/pom.xml install
mvn -f src/client/nxmc/java/pom.xml clean package -Pweb -Dnetxms.build.disablePlatformProfile=true
mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone
```

(`disablePlatformProfile` keeps native SWT from shadowing RAP, as `build/build_java_components.sh` does; the desktop build must still compile because `main/` compiles against both variants.) Then by hand in the web client (`mvn -f src/client/nxmc/java/pom.xml jetty:run -Pweb -Dnetxms.build.disablePlatformProfile=true`) against a local server with an agent. The cases are listed in each task. Run a case on unmodified master first when a failure could be an existing bug (#4255, #4256).

## Tandem

| Task | Writer | Reviewer |
|------|--------|----------|
| 1 | claude | codex |
| 2 | claude | codex |
| 3 | claude | codex |

## Implementation Steps

### Task 1: Fix lost updates in StyledText.refresh()

Layer: web UI (RWT `StyledText`).

- `contentGeneration` counter, incremented by `setText()`, `replaceTextRange()` and `replaceContent()`. After a successful `execute()`, `refresh()` commits `writePosition` and clears `refreshContent` only if the generation is unchanged since the script was built; otherwise it reschedules through `refreshTimer`. Plain `append()` does not increment it.
- `refresh()` keeps the length it is sending in a field while `execute()` runs. `setStyleRange()` requests a full rebuild (and increments the generation) only when `range.start` is below that length during a refresh, or below `writePosition` otherwise (`<`, not `<=`).
- `replaceContent()` copies the style ranges into a `TreeMap`.
- `scrollToBottom()` becomes `forceScroll = true; refreshTimer.execute();`, so `refresh()` is the only caller of `execute()`. No other scroll change (#4256).
- Commit subject: `fixed web text viewers losing content or colors when updated during a refresh (issue #4252)`.

- [x] generation check in `refresh()`, increments in the three replace methods
- [x] in-flight length field; `setStyleRange()` dirty test uses it
- [x] `TreeMap` in `replaceContent()`; `scrollToBottom()` through `refresh()`
- [x] web and desktop builds pass
- ⚠️ manual cases not run in the tandem run: they need a local server and agent, which are outside this worktree; they stay open for the user's review
- [ ] by hand: dashboard File Monitor element with a history limit on a fast-growing file shows complete last lines after trims; object poller configuration poll shows complete lines with correct colors; a `DiffViewer` user (device config backup diff) shows correct colors; a clone (pop-out) of a running object poller and of a tailed file view keeps the colors, and a later append shows once; server console (`TextConsole`) output and auto-scroll unchanged

### Task 2: Append without re-parsing the page

Layer: web UI (RWT `StyledText`).

- The append path in `refresh()` sends `document.getElementById('textArea').insertAdjacentHTML('beforeend', '<fragment>')` instead of `innerHTML += '<fragment>'`. Existing nodes stay; the full rebuild path keeps `innerHTML = ...`. Follow-tail scrolling is unchanged.
- Commit subject: `web text viewers no longer re-render all content on each append (issue #4252)`.

- [x] append path uses `insertAdjacentHTML`
- [x] web build passes
- [ ] by hand: file tail and server console append correctly; `TextConsole` colors and hidden ranges and object poller colors look as before; a mouse text selection in a tail survives an append

### Task 3: Find in the web file viewer

Layers: web UI (RWT `StyledText`, RWT `BaseFileViewer`, new resource).

Page helper:

- New resource `rwt/resources/js/styledtext-find.js` defines `window.nxFind`. It is not registered with `addJsLibrary()` (that loads into the main RAP document); `StyledText` reads it once with `ResourceManager.getResourceAsString()` and inlines it into the document it gives `Browser.setText()` in the constructor, together with a `<style>` holding `::highlight(nxmc-find) { background-color: Highlight; color: HighlightText; }` (CSS system colors: works in light and dark themes, no theme key). No `<!DOCTYPE>`: the rendering mode stays as it is.
- `nxFind` keeps the current match `[start, end)` as offsets in the page's plain text, plus a cache of that text with an index of text nodes and `<br>` elements (each `<br>` is `\n`).
- `nxFind.find(query, mode)` returns a boolean; mode is `incremental` (start at the current match start, so a longer query keeps the same match), `next` (start at the current match end) or `previous` (last match that starts before the current match start; with no current match, from the end of the text). Matching is a literal, case-insensitive RegExp over the original text, so offsets stay DOM offsets (a lowercased copy shifts offsets, for example after "İ"). `previous` scans windows that end at the current match start and double in size until a match starts inside one (cost follows the distance to the previous match, not its position), stepping `lastIndex = m.index + 1` so overlapping matches behave as `lastIndexOf` on the desktop; a match may extend past the window end. No wrap-around. Empty query: clear the mark and the state, return `true`. Not found: keep the old mark, return `false`.
- Found: build a `Range`; mark it with `CSS.highlights.set('nxmc-find', new Highlight(range))`, or, without the Highlight API, `removeAllRanges()` then `addRange(range)` on the iframe selection. Focus stays in the Find field. Scroll so that the range's bounding rectangle is visible on both axes (scrolling the parent element into view would go to the start of the `<pre>`).
- `nxFind.invalidate()` drops the text cache; `nxFind.reset()` also drops the mark and the current match, and in the fallback clears the iframe selection only if it still holds the find range.

Java side (`StyledText`):

- Nested `enum FindMode { INCREMENTAL, NEXT, PREVIOUS }` and `find(String text, FindMode mode, Consumer<Boolean> resultHandler)`; the handler may be `null`. These are used by `BaseFileViewer` only.
- `find()` stores the request (text, mode, handler, and the `contentGeneration` and `content.length()` at that moment) in a single slot, replacing an older one, and calls `drainFind()`. A request that replaces an empty-query (or itself resetting) request inherits its reset, and the script then starts with `nxFind.reset();`; a failed resetting request passes its reset to a newer waiting one.
- `drainFind()` takes the slot as it is when it runs, and only if: the page has loaded (`ProgressListener.completed` on the `Browser` sets `pageReady`); no script is pending (find `findInProgress`, `refreshInProgress`); and the last successful render covers the request: its generation is newer than the request's, or equal with its length at or above the request's length. `refresh()` records the generation and length of each script that `execute()` reports as successful as a pair (`renderedGeneration`, `renderedLength`), also when a newer generation arrived during `execute()`. Do not use `writePosition` here: `replaceTextRange()` resets it to 0 and `replaceContent()` copies it from the source, so it does not describe what the page shows. Later appends or trims do not hold a waiting request back. `drainFind()` is called from `find()`, after each successful `refresh()`, from `ProgressListener.completed`, and after a successful find result.
- The script is `return nxFind.find(<query>, '<mode>');` (mode name lowercased with `Locale.ROOT`) with the query encoded by `org.eclipse.rap.json.JsonValue.valueOf(text).toString()` (not `escapeText()`, which HTML-escapes and would change the query).
- The callback only posts a runnable with `getDisplay().asyncExec()` and returns. The runnable returns if the widget is disposed, clears `findInProgress`, calls the handler only if the slot is still empty (no newer request), then calls `drainFind()`. On `evaluationFailed` or a synchronous exception from `evaluate()`: `findInProgress` is cleared; the handler is not called (a not-ready page never colors a valid query red); if the slot is empty and the request has not been retried yet, it goes back into the slot once and `refreshTimer` schedules a refresh, whose `drainFind()` retries it (or the page load does); a request that fails twice is dropped; if a newer request is in the slot, `drainFind()` runs it.
- `refresh()` reschedules through `refreshTimer` while `findInProgress` is set, instead of calling `execute()`.
- `refresh()` puts `nxFind.invalidate();` before the DOM change in the append script and `nxFind.reset();` before it in the full rebuild script (a rebuild moves all offsets). If the helper is missing, the script then fails before it changes the DOM, and the retry does not duplicate text. No guard for a missing helper: it ships in the same jar as `StyledText`; the WAR check and the first manual case catch a packaging error.

`BaseFileViewer` (RWT):

- `doSearch(typing)` calls `find()` with `INCREMENTAL` or `NEXT`; `doReverseSearch()` with `PREVIOUS`. The handler sets the Find field background to `null` or `ThemeEngine.getBackgroundColor("TextInput.Error")` (desktop behaviour) and returns if the field is disposed.
- `setContent()` and `replaceContent()` call `doSearch(true)` when the Find bar is visible (its own `getVisible()`, so a viewer in a hidden tab still re-runs) and its text is not empty, so the query runs again on the new content.
- `hideSearchBar()` clears the mark with an empty-query `find()`. `showSearchBar()` already clears through the modify listener when it empties the field.
- Delete the lowercased `content` field and its updates in `setContent()`, `append()` and `clear()`.
- Commit subject: `implemented Find bar in web UI file viewers (issue #4252)`.

- [x] `styledtext-find.js` with `find`, `invalidate`, `reset`; inlined into the initial page with the highlight style
- [x] `StyledText.find()`, request slot, `drainFind()` conditions, `ProgressListener`, callback through `asyncExec`, `findInProgress` check in `refresh()`
- [x] `refresh()` scripts call `invalidate()` / `reset()` before the DOM change
- [x] `BaseFileViewer` wiring, error color, re-run on content replacement, clear on hide, `content` copy removed
- [x] web and desktop builds pass; `WEB-INF/classes/js/styledtext-find.js` is in the WAR
- ➕ headless Chrome check of `styledtext-find.js` on markup as `StyledText` builds it (scratch page, not committed): previous with overlap, `x[1]&` after "İ" and `<br>`, match across a span, incremental extend, next past last keeps the mark, empty clears, mark survives `insertAdjacentHTML`, word split across appends, case-insensitive; selection fallback replaces its range and keeps a user selection on reset. All passed.
- [ ] by hand, Chrome, `AgentFileViewer` and `AgentLogViewer`: type a query (incremental match, extends while it matches), Enter and Down (next), Up (previous), not found (red, old mark stays), clear the field (mark gone, normal color), Previous at the first match (no wrap, red), a match on a long line off screen to the right, "aa" in "aaa" with Previous from the end, the query `x[1]&` in a file with "İ" and CRLF line ends before it (exactly those five characters marked), hide and show the Find bar
- [ ] by hand, tail: the mark stays while the file grows; a word split across two appends (`printf 'abc' >> f`, wait for the update, `printf 'def\n' >> f`, search `cd`) is found; Next during a sustained fast tail gets a result while the file still grows; "Clear output" during a tail removes the mark and Next starts at the top
- [ ] by hand, replacement: type a query while a large file or the agent log is still downloading, then wait without another key: the match is marked when the content arrives; F5 in the agent log viewer marks the query in the new content; Find in a clone (pop-out) right after it opens finds existing text
- [ ] by hand, spans: in the server console iframe devtools, `nxFind.find('<text across a color change>', 'next')` marks it
- [ ] by hand, a browser without the Highlight API (Firefox 128 ESR, or Safari before 17.2): selection fallback marks one match, a mouse selection is kept when the Find bar opens

## Post-Completion

### Backport to stable branches

⚠️ Moved out of the tandem run (agreed with Codex at kickoff): the cherry-picks make commits on three other branches, so they start from the finalized squash on master after the user's final review, which also carries any revmux fixes. Not a tandem task.

Layer: web UI, release branches.

- Cherry-pick the finalized commit(s) to stable-7.0, stable-6.2 and stable-6.1 in that order. Conflicts are expected only in `BaseFileViewer` (whitespace, `showContent()` exists only on master; on the stable branches the re-run goes into `setContent()`, which the `showFile()` runnable calls). `ResourceManager.getResourceAsString()`, `org.eclipse.rap.json.JsonValue` and the async `Browser.evaluate()` exist on all three; both 6.x POMs add `src/rwt/resources` and target Java 17.
- Set milestone 7.1.0 on issue #4252 when the fix is on stable-7.0.

- [x] stable-7.0: cherry-picks applied (85e0a0fefc whitespace, ae56b550ae feature), web build passes
- [x] stable-6.2: same (b539eedb73, 62f97bc25b)
- [x] stable-6.1: same (0758f4fa9b, 8a65a42a31; RAP 4.3.0)
- ⚠️ the whitespace commits also clean `BaseFileViewer.java`, which has trailing whitespace only on the stable branches; the `AgentFileViewer` Find smoke test on the stable branches was not run

- Pushing the four branches is done by the user (done 2026-12-09).
- Close issue #4252 with milestone 7.1.0 after the push (done 2026-12-09).

### Verification

⚠️ The user tested master live in the web client on 2026-12-09: Find (type, next, previous, not found, long lines), Find during a file tail (mark, split word, clear output), colors in the object poller, diff view and clones, and the server console. The remaining by-hand boxes above stay open because they were not run: File Monitor dashboard trims, typing during a download, the console devtools span check, and a browser without the Highlight API.
