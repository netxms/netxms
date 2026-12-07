# EPP: a failed filtering script means "no match" (issue #4221)

## Overview

`EPRule::matchScript` (`src/server/core/epp.cpp`) returns "match" when the filtering script of a rule fails. Three cases are affected:

- runtime error: `vm->run` fails, the error is reported, and the result stays at its initial `true`
- VM load failure: `CreateServerScriptVM` fails with `SCRIPT_LOAD_ERROR`, for example because an `import` names a library script that does not exist
- compile error: the source is not empty but `m_filterScript` is `nullptr`, so the early return gives "match"

In each case the rule matches on its other criteria and applies its alarm, actions, persistent-storage changes, chain calls and *Stop processing*. After the change, a script that fails means "no match". The maintainer comment on the issue says that users who want to ignore runtime errors wrap the script in `try` / `catch`.

## Decisions

- **All three failures mean "no match"** (approach A). Two alternatives were ruled out. One kept "match" for compile errors; that contradicts the maintainer comment. The other added a console flag for load failures. `NXSL_VM::load` resolves imports again on every run, so a flag recorded from one failure can be stale, and a check made when the policy is sent would need a test load of every rule.
- **"No filter" stays "match"** in two cases: the source is null or empty, or the program compiles to nothing (`SCRIPT_IS_EMPTY`: only comments or whitespace, which `NXSL_Program::isEmpty` treats as empty). If these returned `false`, valid rules would stop matching without any error.
- **Reporting does not change.** Load and run failures still go to `ReportScriptError` (`SYS_SCRIPT_ERROR`; a server-wide limit of 999 events per 10-minute interval, then one overflow event) and to an ERROR log line. A compile error is not reported per event. The console already flags the rule (`EPP_ERROR_FILTER_SCRIPT`), and the server logs the compile error when the rule loads.
- **`isFilterEmpty()` does not change.** A rule whose only filter is a script that does not compile stays "filter is empty" and is skipped.
- **Branches:** master, then cherry-pick to stable-7.0 (milestone 7.1.0). `matchScript` is the same on both branches.
- **Out of scope:** the documentation in the netxms-doc repository (its backlog file `upstream-audit-2026-12-defects.md` lists #4221), and closing the issue.

Known effect on upgrade: a stored rule whose script does not compile, but which has other filters, stops firing. The console already shows the error on that rule. This is the intended correction.

## Implementation Steps

### Task 1: Failed filter script does not match

Components: server core (`EPRule::matchScript`), WebAPI spec (`openapi.yaml`), server tests (`tests/test-server`). No protocol, schema, client or NXSL binding changes.

Test first. A new `tests/test-server/epp_filter.cpp` has `TestEPPFilterScriptFailure()`. Add it to `test_server_SOURCES` in `Makefile.am`, to `SOURCES` in `Makefile.w32`, and to the declarations and calls in `test-server.cpp`.

Fixture facts found in review:
- Build each rule with `EPRule(json_t*, nullptr)` from `events: [EVENT_NODE_UP]`, `flags: RF_STOP_PROCESSING | RF_SEVERITY_INFO` and `filterScript`. `processEvent` checks the severity flags before the script, and `SYS_NODE_UP` has severity NORMAL, so without `RF_SEVERITY_INFO` every case returns `false`. The explicit event criterion prevents a rule whose script does not compile from being "filter is empty".
- The rule has no actions, so `processEvent(event, &context)` returns `true` only on a match. `EventProcessingContext context{}` is sufficient, because `processEvent` reads it only for chain calls.
- Make the event with `EventBuilder(EVENT_NODE_UP, *node).post(&queue)` into a local `ObjectQueue<Event>`. Check that `post` succeeds. `post` gives ownership to the queue, so the test deletes the event after use. The node is unpublished and inserted with `NetObjInsert(node, true, false)`, as in `node_ip_change.cpp`; the test deletes it at the end with `deleteObject()`. Do not use anything from `correlation.cpp`, because stable-7.0 does not have it. The `EPRule` constructor only reads the JSON, so release the JSON after each one.
- `SYS_SCRIPT_ERROR` events from the failure cases go to the running event processor. The test rules are not in that policy, so nothing more is necessary.

Expected `processEvent` result for each filter script:

| Filter script | Result | Before the fix |
|---|---|---|
| `return true;` | true | true |
| `return false;` | false | false |
| `abort "EPP test";` (runtime error `NXSL_ERR_EXECUTION_ABORTED`) | false | true |
| `import EppTestMissingModule4221; return true;` (load error; `return true` keeps the program from being empty) | false | true |
| `return (1 +;` (compile error) | false | true |
| comment only | true | true |
| empty | true | true |

- [x] `TestEPPFilterScriptFailure()` added and wired into `test-server` (Makefile.am, Makefile.w32, test-server.cpp); before the fix, each of the three failure rows fails on its own (a failed `Assert` ends the process, so one run shows only the first)
- [x] `matchScript`: compile error (source not empty, no program), VM failure other than `SCRIPT_IS_EMPTY`, and run failure return `false`; null or empty source and `SCRIPT_IS_EMPTY` return `true`; reporting and `CUSTOM_MESSAGE` handling are unchanged
- [x] the comment above `matchScript` says that a script that fails does not match
- [x] `src/server/webapi/openapi.yaml`, rule `errors` schema: the description of `filterScriptCompilationError` no longer says the rule matches all events; it says the rule does not match (stable-7.0 has the same text, so the cherry-pick carries it)
- [x] `test-server` passes. The worktree has no configured build: run `./init-source-tree`, then `configure` with at least `--with-server --with-sqlite --with-tests --enable-debug` and a scratch `--prefix` (on macOS this also needs the Homebrew paths for OpenSSL, PCRE, libmicrohttpd, libssh and argon2), then `make -j && make install` and `<prefix>/bin/test-server`. For a sanitizer build, start it the way `tests/suite/netxms-test-suite.in` does

Commit subject example: `failed EPP filter script no longer makes rule match (issue #4221)`.

## Post-Completion

- Cherry-pick the commit to stable-7.0. `tests/test-server` has a different source list in `Makefile.am` and `Makefile.w32` there, and different registrations in `test-server.cpp`. When the conflict is resolved, add only `epp_filter.cpp` and `TestEPPFilterScriptFailure()` to the stable-7.0 versions. Build and run `test-server` on stable-7.0.
Follow-ups tracked elsewhere, not part of executing this plan:

- Closing #4221 with milestone 7.1.0.
- The netxms-doc pages listed in its audit backlog (`events/epp-reference.adoc`, nxsl `script-contexts.adoc`).

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |
