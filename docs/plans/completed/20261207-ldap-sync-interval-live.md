# Live LDAP.SyncInterval

## Overview

GH #4190. `LDAPSyncThread()` (`src/server/core/ldap.cpp`) reads `LDAP.SyncInterval` once at start and returns when it is 0. The config row has `need_server_restart=0` and `OnConfigVariableChange` has no branch for it, so a change has no effect until restart and the console does not ask for one. The other `LDAP.*` parameters are read again on each sync, login or user creation, so they are live already.

The fix makes the interval live. Target: master and stable-7.0.

## Decisions

- **Polling, not event-driven.** The thread wakes with `SleepAndCheckForShutdown(60)` and reads `ConfigReadInt(L"LDAP.SyncInterval", 0)` on each pass. Precedent: `AccountStatusUpdater()` in `userdb.cpp`. No branch in `OnConfigVariableChange`, no private `Condition` and no shutdown wakeup wiring. A due sync starts at the first poll at or after the deadline.
- **Ruled out:** an event-driven wakeup (a `Condition` plus a config handler plus a shutdown hook, because nothing wakes a private condition of a detached thread at shutdown). Also ruled out: marking the variable restart-required, which needs a DB upgrade on two branches and fixes nothing.
- **Schedule rules:**
  - The thread no longer exits when the interval is 0. A value <= 0 means disabled.
  - First sync: one interval after thread start, as today.
  - 0 -> N: the baseline is the poll that sees the change, so the first sync is N minutes later. The `ldapsync` console command covers "sync now".
  - N -> M (both > 0): the baseline stays. If M minutes have already passed, the sync runs on that poll; a longer M moves it later.
  - The baseline resets after every `syncUsers()` return, failed syncs included (today's cadence: from the end of one sync to the start of the next).
  - Elapsed time is measured with `GetMonotonicClockTime()` (milliseconds on all platforms), with `int64_t` arithmetic for `interval * 60000`. This also removes today's `uint32_t` overflow of `seconds * 1000` in `SleepAndCheckForShutdown` for intervals above about 71582 minutes. On platforms where `Condition::wait` uses the absolute POSIX timeout (`gettimeofday` + `pthread_cond_timedwait`), a backward clock step can delay one poll. This limitation applies to every `SleepAndCheckForShutdown` loop.
- **HA fence:** check `HACheckFence()` immediately before a due sync and leave the loop when it returns true, like the poll manager (`poll.cpp`) and the scheduler (`schedule.cpp`). Fencing is one-way and ends in `_exit` (fence handler in `ha.cpp`). The thread starts only in `ActivateServer()`, so a standby that was never active does not run it.
- **Logging:** `NXLOG_INFO` with `LDAP_DEBUG_TAG` when the thread starts (interval, or "synchronization disabled") and when the thread sees a changed value. These replace the "thread will not start" message.
- **Unchanged:** `main.cpp` (the thread stays detached), `config.cpp`, `sql/setup.in`, the DB schema. The in-tree `docs/admin/netxms-ldap-integration-guide.md` (Verification, steps 1 and 5) already tells admins to change the value with no restart; after the fix it is correct. The netxms-doc pages are a post-completion item.
- **Prerequisite, committed but not on master:** the cached config read race (`ConfigReadStrEx` / `ConfigReadStrUTF8` copied the value after the lock was released) is fixed outside this plan. It is `7299b1c08f` on worktree branch `wt-1206-8dbd` (not yet on master) and `e34803bdfb` on `stable-7.0` (pushed). The per-minute read depends on it. The master commit also terminates the cached UTF-8 copy (`ConfigReadStrUTF8` converts with an explicit length into `size - 1`); `e34803bdfb` on stable-7.0 still has the old unterminated conversion.
- **Out of scope:** concurrent full syncs from `ldapsync` and the thread (#4238); a sync in progress at shutdown running past `SaveUsers()` / `CleanupUsers()` (#4239).

## Verification

LDAP has no automated tests, and a unit test would need the due-time decision moved into a function that exists only for the test. By user decision, verification is manual.

Setup: run the server built from the branch with debug tag `ldap` at level 4. Change the value with the server console command `set LDAP.SyncInterval <n>` (through `nxadm -c`, or nxshell `console`), which writes through `ConfigWriteStr` and updates the cache. Configure an LDAP connection that fails on bind, for example `LDAP.ConnectionString` pointing at a closed port. Each sync attempt then logs "LDAP user synchronization: login failed" and returns at once. On a build without `WITH_LDAP` (check `config.h`), the attempt is the level-4 debug line "server was compiled without LDAP support" from the stub `syncUsers()`.

1. Startup with N > 0: with the server running, `set LDAP.SyncInterval 2` and confirm the new value with `get`. Restart the server and count time from the LDAP thread's startup log. The log shows the thread started with interval 2 minutes. No attempt at the first minute poll; first attempt at about minute 2; no attempt at minute 3; second attempt at about minute 4. This catches an immediate first sync and a missing baseline reset after a failed sync. With 1, a retry on every poll would look correct.
2. Disabled: set 0 and wait at least 3 minutes. "Disabled" is logged, and no attempts follow.
3. Startup with 0, then 0 -> N: restart the server with 0 still stored. The log must show that the thread started with synchronization disabled (not "will not start"). Wait at least 3 minutes, then on the same process set 1. Within about 60 s the change is logged, and an attempt follows about 1 minute after that poll. An attempt on the same poll means the baseline was not taken at the change.
4. N -> M keeps the baseline: within 30 s after an attempt at interval 1, set 3. The change is logged, and no attempt follows when the 1-minute deadline passes. After the poll that logged 3, set 1: the poll that logs the change makes an attempt at once, because the baseline is older than 1 minute. A loop that resets the baseline on each change fails this step.
5. Shut down the server: the log shows that the thread stopped, without a delay.

The fence break is checked by reading the code (`HACheckFence()` right before the due `syncUsers()` call): a real fence ends the process, so the break cannot be observed.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |
| 2 | claude | codex |

## Implementation Steps

### Task 1: Re-read LDAP.SyncInterval in the sync thread

Layers: server core (`src/server/core/ldap.cpp`, `LDAPSyncThread`).

- [x] `LDAPSyncThread()` polls once a minute and applies the schedule rules, the HA fence check and the logging from Decisions
- [x] server builds with no new warnings in `ldap.cpp`. This worktree has no generated build files: run `./init-source-tree`, configure (macOS recipe in memory `reference_scratch_build_macos`), then `make -j10`
- [x] manual verification cases 1-5 pass
- ➕ case 1 seeded `LDAP.SyncInterval` = 2 in the fresh SQLite DB before the first start instead of `set` + restart (same persisted startup path; agreed in review)
- [x] commit only `ldap.cpp` on this branch, without the plan file: subject ends with `(issue #4190)`

### Task 2: Port to stable-7.0

Layers: server core, on stable-7.0 (`/Users/alk/Development/netxms/netxms-7.0`, branch `stable-7.0`).

- [x] cherry-pick the task 1 commit on top of local `stable-7.0`. It must contain `e34803bdfb`, the config cache read race fix
- [x] stable-7.0 server builds; manual cases 1 and 3 pass there (case 3 needs 0 stored before the restart: `set LDAP.SyncInterval 0`, because the server may have a nonzero value from earlier runs)
- [x] set milestone of #4190 to the next 7.0.x release
- ➕ stable-7.0 commit `f0531cc6f2` (cherry-pick of `2da330b46d` without the `Tandem-Task` trailer), on top of #4240 commits from another session. `e34803bdfb` and #4237 were already pushed to `origin/stable-7.0` before the cherry-pick. Tested on a scratch DESTDIR install with SQLite and the EE license, so `~/netxms/7.0` is unchanged
- ➕ milestone 7.1.0: recent stable-7.0 fixes (#4237, #4181, #4240) use it

⚠️ Disputed; the user decided: no guard, fixup kept as is. `ConfigReadStrUTF8` cached path (fixup `57b77d75b3` of `7299b1c08f`) converts into `size - 1` with no `size > 0` check. Codex: the function is exported (`NXCORE_EXPORTABLE`), the old cached path wrote nothing at capacity 0, the fixup now wraps `size - 1` and writes; wants `if (cached && (size > 0))`. Claude: every caller in the tree and in `private/` passes a positive compile-time constant, the function has no null-buffer check either, and the user's rule forbids defensive code for states no existing caller reaches.

## Post-Completion

- Land on master: rebase `wt-1206-8dbd` (`7299b1c08f` plus the task 1 commit, without the plan commit if it should not land) onto `origin/master` and fast-forward local `master`. The hashes change on rebase. Then the user pushes master and stable-7.0 (`f0531cc6f2`).
- netxms-doc `main`: remove "The server reads this variable only at startup; restart the server after a change" for `LDAP.SyncInterval` from `admin/modules/ROOT/pages/reference/server-variables.adoc` and `admin/modules/ROOT/pages/server/user-management-reference.adoc`, and remove the #4190 line from `docs/backlog/upstream-audit-2026-12-defects.md`. Do the same on `v7.0` after a 7.0.x tag has the fix.
- Close #4190 with the milestone.
