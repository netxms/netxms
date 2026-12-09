# Oxidized module: per-node group support (issue #4201)

## Overview

The Oxidized integration module (`src/server/oxidized`) reads the custom attribute `$oxidized.group`, sends it as `group` in
`/oxidized/nodes` and uses it in backup paths (`group/name`), but nothing ever sets it. This plan adds a user-settable
per-node group and makes the parts around it correct: reload of the Oxidized node list, the version cache, the "not found"
response bodies that Oxidized returns as content, and the `"default"` special case.

Component: server module only (`src/server/oxidized`). No client, NXSL, WebAPI schema, DB or libnxsrv change.

## Decisions

- **Input and published value.** The admin sets the user attribute `oxidized.group` (directly, through a template or by
  script), like the existing `oxidized.model` override. The module copies it to the system attribute `$oxidized.group` at
  registration and at each configuration poll (validation). `$oxidized.group` is the value published by NetXMS to the
  Oxidized HTTP source. All readers (`H_OxidizedNodes`, every path in `backups.cpp`) keep reading only `$oxidized.group`.
  No reader of either `$` attribute exists outside `src/server/oxidized`. Reading `oxidized.group` directly was rejected:
  nothing would trigger an Oxidized reload, and Oxidized reads its node list only at startup, on SIGHUP and on
  `GET /reload.json` (its interval schedules backups, not inventory loads).
- **No `DefaultGroup`** parameter in `[OXIDIZED]`. A template or script sets the attribute on many nodes.
- **Group rule:** 1-127 characters from `A-Z a-z 0-9 . _ -`, not `.`, `..` or `.git` (any case, trailing dots ignored:
  Git refuses that path component, so in `single_repo` the node's backups would never be stored; ➕ added after the
  branch review, user decision). Missing or empty attribute clears the group. An all-digit group equal to the ID of an
  ungrouped node shares that node's path in `single_repo`; it stays a documented limit (user decision), because a ban
  would also refuse valid names such as `00123`.
  Oxidized also accepts `/` (directory hierarchy); that was ruled out. The 127 limit follows the 128-byte group buffers in
  `backups.cpp` and `H_OxidizedNodes`.
- **Invalid value:** at first registration, registration fails with `DEVICE_NOT_SUPPORTED`, so a typo never creates ungrouped
  history that is orphaned when the admin corrects it. At validation, `$oxidized.group` stays unchanged and validation still
  succeeds, so backups continue in the old group. Both cases write a level 4 debug log and a `PollOutputLevel::WARNING`
  poller message on the node; the check helper reports this itself, callers do not.
- **Group change** applies at the next configuration poll, with one reload request when model or group changed. NetXMS then
  lists only the new group's history; there is no migration.
- **Node identity** in Oxidized stays the NetXMS node ID only (`FindOxidizedNodeByName`). Matching by name and group would
  send a correct group move through the "not found in Oxidized" branch, which clears the registration.
- **Literal `default` is a real group** in Oxidized (stored as `default/<id>`; oxidized-web shows `default` only as a display
  label for ungrouped nodes). The three `strcmp(group, "default")` exclusions in `backups.cpp` are wrong and go.
- **Reload is asynchronous and coalesced.** Today `ReloadOxidizedNodeList()` runs on the poller thread and a failed
  `reload.json` is lost: the `$` attributes already hold the new values, so no later poll sees a difference (this already
  affects model changes). A serialized synchronous reload was rejected: with Oxidized hanging, N pollers would queue for
  N x 60 s (`CURLOPT_TIMEOUT`), and a template change on many nodes would cause one full reload per node.
- **Startup reload** runs from `pfServerStarted`, not from `OxidizedInitializeInterface`: device backup interfaces are
  initialized during passive bring-up, which also runs on an HA standby and before the WebAPI listens; module
  rules (`nxmodule.h`) forbid contacting external systems there.
- **Accepted windows** (no fix, recover by themselves):
  - With one git repository per group, Oxidized picks the repository from its loaded node, not from the request's group
    (`Git#yield_repo_and_path`). Until the reload succeeds, a new-group request reads the old repository and those OIDs are
    cached under the new group. After the reload such an OID gives `version not found`, which becomes an error, and the
    next list request refills the cache. A per-node "awaiting acknowledgement" state was rejected as not worth it.
  - `GetCachedNodeList` fetches outside its mutex, so a `nodes.json` response started before a reload can land after the
    cache invalidation and look fresh. Validation can then miss a just-registered node and unregister it; the next poll
    registers it again.
- **Out of scope:** documentation (netxms-doc backlog, `upstream-audit-2026-12-defects.md`); the
  `NObject::getCustomAttribute(name)` unlock-before-copy race (#4258); backup IDs being list indexes that shift when a new
  version arrives (#4259).

## Verification

The module has no automated tests and is not linked into `tests/suite`; adding test infrastructure was ruled out. Tasks 1-4
are gated by `make -j10 -C src/server/oxidized` in a configured tree with no new warnings. Behaviour is verified by hand in
Task 5.

## Implementation Steps

### Task 1: Node list cache returns the reference it took

Layers: server module (`api.cpp`).

`GetCachedNodeList` increments the reference of `s_cachedNodeList` under `s_cacheMutex` in its fresh and stale branches, but
returns the global again after unlocking. A concurrent refresh can replace it in between, and the caller gets a pointer
whose reference it does not own. Return a local copy of the pointer taken under the mutex. Own commit (found during the
#4201 review).

- [x] fresh and stale branches return the pointer referenced under the mutex
- [x] module builds without new warnings

### Task 2: Asynchronous coalesced reload with retry

Layers: server module (`devices.cpp`, `oxidized.cpp`).

State under one file-scoped mutex: "reload needed" and "worker active" (the worker is either running or scheduled). A
reload request sets "needed" and, if no worker is active, marks it active and starts it with `ThreadPoolExecute` on
`g_mainThreadPool`; it never waits for the HTTP request. The worker clears "needed" before each `reload.json` request and
repeats while "needed" was set again during the request, so a success acknowledges only changes published before it
started. On failure it sets "needed" again and reschedules itself once with `ThreadPoolScheduleRelative` after 60 seconds;
the worker stays active, so there is never more than one. When `IsShutdownInProgress()` (checked at worker entry and before
rescheduling), the worker clears "active" and stops: `OxidizedApiRequest` returns `nullptr` during shutdown, which must not
count as a failure. No lock is held across the HTTP request; `H_OxidizedNodes` (called back by Oxidized during the reload)
takes no reload lock. Cache invalidation after a successful reload moves into the worker.

Startup: `OxidizedInitializeInterface` sets a module-local "selected as provider" flag (core initializes providers in turn
and stops at the first one that succeeds). A new `pfServerStarted` handler, when the flag is set, only queues startup work on
`g_mainThreadPool` and returns. That work calls `WaitForServerStartupCompletion()` (`AF_SERVER_INITIALIZED` is set after
`pfServerStarted`, and in HA mode the WebAPI answers Oxidized's callback with 503 until then; waiting inside the hook itself
would deadlock), checks shutdown, logs `nodes.json` reachability (moved from `OxidizedInitializeInterface`, which now only sets
the flag and returns success) and requests one reload.
The existing callers (`OxidizedRegisterDevice`, `OxidizedValidateDeviceRegistration`, `OxidizedDeleteDevice`) now only
request a reload.

- [x] reload requests coalesced into one worker; pollers do not wait for Oxidized
- [x] failed reload retried every 60 s until success, never more than one pending; no retry during shutdown
- [x] one reload after server start on the active server when Oxidized is the selected provider, none on a standby
- [x] module builds without new warnings

### Task 3: Correct group handling on the backup read side

Layers: server module (`backups.cpp`).

- Remove the `"default"` exclusions in `BuildNodeFull`, `BuildNodePath` and `OxidizedGetBackupById`. An empty group still means
  a path without a group.
- Each `s_versionCache` entry also stores the group it was fetched for. `FetchAndCacheVersionList` saves it; `GetCachedVersion`
  takes the requested group and returns "not found" on a mismatch, which gives `EXTERNAL_API_ERROR` like a missing entry
  today. Erasing the cache on a group change was rejected: a list request for the old group can still be in progress.
- One filtered version sequence: only entries that are objects with a non-empty string `oid`. It is the cache content, the
  source of the IDs `OxidizedGetBackupList` exposes, and the source of the timestamp `OxidizedGetLatestBackup` reads, so
  `FetchAndCacheVersionList` returns that sequence instead of the raw JSON array; filtering only the cache would let a list
  index point at a different cached revision. oxidized-web 0.18.x turns the git output's `node not found` string into
  `["node not found"]` on `version.json` (current oxidized-web returns `[]`), which today becomes a backup dated 1970.
- Oxidized git output returns the exact bodies `node not found` (fetch with no stored config, e.g. a new node or a node just
  moved) and `version not found` (unknown OID); oxidized-web sends them as text content with no newline or wrapper.
  oxidized-web 0.18.x also returns HTTP 200 with `unable to find '<id>'` for a node not in the inventory (0.19 returns 404,
  already rejected by `OxidizedApiRequestText`). Today these are hashed and returned as successful backups. Compare size
  and bytes exactly (no trim, no `strlen`: content can be binary): `OxidizedGetLatestBackup` checks `node not found` and
  `unable to find '<node ID>'`, `OxidizedGetBackupById` checks `version not found`. On a match free the response, write a
  level 5 debug log and return `EXTERNAL_API_ERROR`.

- [x] no `"default"` special case left in the module
- [x] version cache lookups require the same group as the fetch that filled them
- [x] cache, list IDs and latest timestamp come from one sequence without entries lacking an OID
- [x] the three sentinel bodies return `EXTERNAL_API_ERROR` instead of backup data; longer content starting with them is kept
- [x] module builds without new warnings

### Task 4: Publish oxidized.group at registration and validation

Layers: server module (`devices.cpp`).

A static helper reads `oxidized.group` and returns valid group, none, or invalid, reporting an invalid value itself (see
Decisions). A shared publish step compares the resolved model and group with `$oxidized.model` / `$oxidized.group`, sets or
deletes each one that differs (`StateChange::IGNORE`, as for the model now), and requests one reload when anything changed.
It writes the group before the model: a non-empty `$oxidized.model` is what makes `H_OxidizedNodes` list the node, so a
reload running at the same time never sees a newly registered node without its group.

- `OxidizedRegisterDevice`: no model -> fails as now; invalid group -> `DEVICE_NOT_SUPPORTED`; otherwise publish. Its
  "model unchanged" early return and the new/updated log split are dead code (the only caller, the configuration poll in
  `node.cpp`, registers only when `$oxidized.model` is empty) and go.
- `OxidizedValidateDeviceRegistration`: after the "found in Oxidized" check, resolve the model (an empty result keeps the
  current one, as now); invalid group keeps `$oxidized.group`; then publish. The level 4 "updated model" debug line stays.
- Unregistration and "not found in Oxidized" keep deleting both `$` attributes.

- [x] `oxidized.group` reaches `$oxidized.group` at registration and at validation
- [x] one reload request per change of model, group or both; none for an unchanged poll
- [x] invalid value: registration refused, or old group kept at validation, with the warning in poll output
- [x] module builds without new warnings

### Task 5: Manual verification against Oxidized

Setup: local server with `Module=webapi` and `Module=oxidized`; an `oxidized/oxidized` container (record the image tag and
the oxidized and oxidized-web versions it contains) with git output and the HTTP source pointing at `/oxidized/nodes` (API
token as Bearer, `map.group: group`); one SSH-reachable test device. A small proxy between NetXMS and the Oxidized REST API
(a `uv run` script) counts `reload.json` requests, can fail them, and can replace a response body. Run the group cases in
both git modes (one repository per group, and `single_repo`). Over the WebAPI, read a stored backup with an index > 0:
`H_DeviceConfigBackupDetails` rejects 0.

- [x] ungrouped node end to end: `/oxidized/nodes` has no `group` key; latest backup, list and backup by ID work
- [x] group set on a registered node: next configuration poll sends one reload; list and fetch use the new group
- [x] group cleared: `$oxidized.group` deleted, one reload, backups read from the ungrouped path
- [x] group `default` is stored and fetched as `default/<id>`
- [x] model-only change: one reload, new model in `/oxidized/nodes`; model and group changed together: one reload;
      unresolved model with a group change: previous model kept, new group published; poll with no change: no reload
- [x] invalid value at first registration: module WARNING, then core's "Device does not support configuration backup",
      capability cleared; after correction the next poll registers the node
- [x] invalid value on a registered node (also together with a model change): WARNING, old group kept, model updated,
      backups still readable
- [x] sentinels through the proxy: `version not found` for a cached ID of the same group (request made, caller gets an
      error); `node not found` and `unable to find '<id>'` on fetch; a body that starts with a sentinel and has more bytes
      is returned unchanged; `["node not found"]` on `version.json` gives an empty list; an invalid row before two real
      revisions A, B: both timestamps right, and index 1 returns B
- [x] group A cached, moved to B, a positive A index opened before any list or latest refresh: error, and no
      `version/view.text` request reaches the proxy
- [x] reload fails while `nodes.json` stays reachable: retried every 60 s, succeeds after the proxy stops failing; a
      foreground change while a retry is scheduled does not start a second worker; a successful reload response held in the proxy after Oxidized read its inventory, a
      second change published, then the response released: exactly one follow-up reload, which carries the second change
- [x] last registered node unregistered while reload fails: the retry removes it from Oxidized
- [x] server restart with Oxidized down, then up: one startup reload attempt after startup completes, then retries until it
      succeeds; server start is not delayed by the reachability check
- [x] shutdown while a retry is scheduled: no further reload request, clean shutdown

Results (2026-12-09): `oxidized/oxidized:latest` with oxidized 0.38.1 and oxidized-web 0.19.0, two Alpine sshd
containers as `linuxgeneric` devices, scratch server on SQLite (WebAPI port 8010), proxy counting `reload.json`. All cases
above passed, group cases in both git modes. Test setup notes: the default `Hook::RegisterForConfigurationBackup`
(`return $node.isSNMP;`) was replaced with `return true;`; the latest backup was read with the console command
`backup show` (WebAPI rejects index 0). The 0.18.x bodies (`unable to find '<id>'`, `["node not found"]`) were injected by
the proxy, not produced by a real 0.18.x instance.

Observed startup timeline (scratch `netxmsd.log`): with Oxidized down, activation finished at 14:19:04.813, the first
reload attempt failed at .814, and retries every 60 s succeeded at 14:24:04.903 once Oxidized was up. With Oxidized up,
activation finished at 14:39:52.091, then the reachability probe (.095) and the reload (.110). With `nodes.json` held at
the proxy across a restart, the module's startup check did not delay startup: WebAPI login and an authenticated request
completed while it was held, and the probe and reload ran after release (14:45:54).

⚠️ Pre-existing, out of scope, filed as #4270: the same held-`nodes.json` run showed server activation taking 60 s.
`LoadObjects` (`core/objects.cpp`) calls `Node::updateConfigBackupStatus()` synchronously for every node registered for
backup, which reaches `OxidizedGetLastJobStatus` -> `GetCachedNodeList` -> `nodes.json`; a hanging Oxidized delays
activation by the curl timeout, and since a failed fetch caches nothing, likely once per registered node. Present since
the device backup interface rework (`21d4693d25`), not introduced by this plan.

⚠️ Not verified: no startup reload on an HA standby (no HA setup; by code reading, the reload is queued from
`pfServerStarted`, which only the active server calls).

## Post-Completion

- netxms-doc: Oxidized section of `admin/modules/ROOT/pages/objects/device-backup.adoc` (backlog item in
  `docs/backlog/upstream-audit-2026-12-defects.md` there).
- #4258 (`NObject::getCustomAttribute` race) and #4259 (backup IDs as shifting list indexes) are fixed separately.
- Close #4201 with the milestone of the release that ships the fix.

## Tandem

| Task | Writer | Reviewer |
|------|--------|----------|
| 1 | codex | claude |
| 2 | claude | codex |
| 3 | codex | claude |
| 4 | claude | codex |
| 5 | claude | codex |
