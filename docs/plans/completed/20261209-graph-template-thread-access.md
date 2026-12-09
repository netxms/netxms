# Web console: graph template fails with "Invalid thread access" (issue #4246)

## Overview

In the web console, a graph template selected in the object **Graphs** menu does nothing. The log has
`IllegalStateException: Invalid thread access` from `RWT.getLocale()`.

Cause: `ObjectContext` has a per-instance field `i18n = LocalizationHelper.getI18n(...)` (it changed from
static in dbf89283a8). The RWT `LocalizationHelper` calls `RWT.getLocale()`, which needs the RAP UI session
and so throws on a background thread. `GraphTemplateCache.instantiate` constructs an `ObjectContext` inside a
`Job`. The job has no view, so the user sees no error. The desktop console is not affected, because the SWT
`LocalizationHelper` uses `Locale.getDefault()`.

The same constructor runs in two other Jobs, which the fix also repairs: the restore of
`ObjectToolResultView` and `MultiNodeCommandExecutor.restoreContextObjects`.

## Decisions

- Scope is `ObjectContext` and its only caller. Not in scope: running RWT Jobs with the UI session context
  (`JobManager`), an audit of the other non-view classes with per-instance i18n fields, an error report for
  failed view-less Jobs.
- Ruled out: a static field (in the web console it fixes the locale of the first user for all sessions;
  this is why dbf89283a8 removed `static`); a lazy field or a lookup inside the method alone (the only caller
  runs in a Job, so the crash moves to the multi-node confirmation); a fix in `GraphTemplateCache` only (the
  two view restores stay broken); `display.syncExec` inside `ObjectContext` (Codex's proposal: works, but a
  model class does a UI round trip, while the caller already runs on the UI thread before the Job).
- Delivery: master, then cherry-pick to stable-7.0, milestone 7.1.0. The three files are the same on both
  branches.

## Facts from discovery

- `ObjectToolExecutor.execute` runs on the UI thread: it opens the input-field dialog before it starts the
  Job "Execute object tool". The only call of `substituteMacrosForMultipleNodes` is inside that Job, in the
  branch for `ASK_CONFIRMATION` with a target count other than 1. Today it works only because the
  `ObjectContext` objects were constructed on the UI thread.
- The multi-node expansion uses only local data (custom attributes of the cached object, input values); no
  server call. `session.substituteMacros` (server round trip) needs no RAP session and stays in the Job.
- The `Display` parameter of `substituteMacrosForMultipleNodes` is not used.
- The filtered target set can be empty: the dashboard `ObjectTools` widget (`executeTool`) calls `execute`
  without an applicability check, and a container target can have no nodes. Today, for a tool with
  `ASK_CONFIRMATION`, the Job then throws from `iterator().next()`. A container target with nodes does not get
  to `execute`: it throws `ClassCastException` in `executeTool` first (open issue #4225, separate).
- nxmc has no unit test tree.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |

## Implementation Steps

### Task 1: Construct ObjectContext without the UI session

Layers: Java UI (nxmc, shared `main` source set; affects web and desktop builds).

**Files:**
- Modify: `src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/objects/ObjectContext.java`
- Modify: `src/client/nxmc/java/src/main/java/org/netxms/nxmc/modules/objecttools/ObjectToolExecutor.java`

`substituteMacrosForMultipleNodes(String source, Map<String, String> inputValues)` gets its `I18n` itself and
translates `<multiple nodes>` once per call; callers call it on the UI thread. In `execute`, the multi-node
confirmation text is computed before the Job is created, with the same condition as the Job's branch for a
set of more than one target with `ASK_CONFIRMATION`, the first context object and the collected
`inputValues`. The Job uses the precomputed text; its other branches do not change.

- [x] `ObjectContext` has no `i18n` field; construction makes no RWT call
- [x] `substituteMacrosForMultipleNodes` has no `Display` parameter and translates `<multiple nodes>` once per call
- [x] `execute` returns at once when no target passes the applicability filter, before input fields are collected
- [x] `execute` computes the multi-node confirmation text on the UI thread; the Job uses it
- [x] web build passes and the web probe passes, in this order (see Verification)
- [x] desktop build passes and the two desktop probes pass (see Verification)
- [x] commit: `fixed "Invalid thread access" error when opening graph from template in web console (issue #4246)`;
  the same commit moves this plan to `docs/plans/completed/`
- ⚠️ the move to `docs/plans/completed/` is done after the tandem revmux round, as a fixup into this commit

## Verification

The probes are scratch Java `main` programs, not committed. Each `clean package` replaces `target/classes`,
so run each probe right after its own build. Install `netxms-base` and `netxms-client` first if the local
Maven repository does not have them.

1. Web build: `mvn -f src/client/nxmc/java/pom.xml clean package -Pweb -Dnetxms.build.disablePlatformProfile=true`
   (the flag keeps the native SWT jar out, as `build/build_java_components.sh` does).
2. Web probe: call `new ObjectContext(null, null, 42)`. Class path: `target/classes` plus the output of
   `mvn -f src/client/nxmc/java/pom.xml dependency:build-classpath -Pweb -Dnetxms.build.disablePlatformProfile=true`
   (brings netxms-client, netxms-base, slf4j, RAP). Before the fix it must fail with
   `IllegalStateException: Invalid thread access` from `RWT.getLocale` (a `NoClassDefFoundError` means the class
   path is wrong). After the fix it completes and `contextId == 42`.
3. Desktop build: `mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone`.
4. Desktop probe, empty target set: call `ObjectToolExecutor.execute` with one context and a test `ObjectTool`
   whose `isApplicableForObject` returns false and whose `getInputFields` throws `AssertionError`. Before the fix
   it hits the assertion; after the fix the call returns normally.
5. Desktop probe, expansion: with `Locale.GERMAN`, expand `"%a %g %i %I %n %% %(field)"` with
   `field = "entered"`. Before and after the fix the output is five `<Mehrere Knoten>` followed by `% entered`
   (after the fix, through the two-argument method).

## Post-Completion

Manual checks in the web console:
1. Object **Graphs** menu → a graph template that matches DCIs of the node: the graph opens with the expanded
   title.
2. Two nodes selected, object tool with a confirmation text that contains `%n` twice, in a non-English session
   (for example German): both show the translated `<multiple nodes>`. Choose **No**.
3. Single-node tool with confirmation: no change.
4. Dashboard Object Tools button on a node target, with a tool that has `ASK_CONFIRMATION` and an input field
   and does not apply to that node: nothing happens, no input dialog, no exception in the log. Do not use a
   container that has nodes: it fails with #4225 before this code.
5. Ten applicable targets, tool without `ASK_CONFIRMATION`: the warning shows 10 objects. Choose **No**.
6. Pin an object tool result view and a multi-node command view, log out and in again: both views restore.

Delivery: after the master commit lands, cherry-pick it to stable-7.0; set milestone 7.1.0 on issue #4246.
