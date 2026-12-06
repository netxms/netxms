# devbackup: no false "registered" state for drivers without config backup support

## Overview

Forge private/netxms#7. `NxDevBackupRegisterDevice()` returns `SUCCESS` when the node's driver has no config backup
support, and does not set `$devbackup.registered`. The configuration poll takes `SUCCESS` as registered: it sets
`NC_REGISTERED_FOR_BACKUP` and prints "Successfully registered for device configuration backup". The scheduler skips
the node, because the marker is missing. The node shows as registered in the UI, but it is never backed up. With
the default hook (`return $node.isSNMP;`) this applies to each SNMP node whose driver has no backup support, on each
configuration poll.

A second hole is in scope too. When the driver of a registered node loses support,
`NxDevBackupValidateDeviceRegistration()` returns `DEVICE_NOT_REGISTERED`, and the core clears the flag. But
`$devbackup.registered` stays set, so the node fails validation on each poll and never goes back to the registration
path.

Branches: master, stable-7.0, stable-6.2. On master and 7.0 the native module is in the public tree
(`src/server/devbackup`). On 6.2 the module is in `private/netxms`, and the enum and the core are in public netxms.

## Decisions

- New status `DeviceBackupApiStatus::DEVICE_NOT_SUPPORTED`, at the end of the enum, with the message "Device does not
  support configuration backup". Its value is the next free value on each branch: 6 on master and 7.0, 5 on 6.2 (6.2
  has no `JOB_IN_PROGRESS`). Equal values on all branches with a reserved slot on 6.2 were rejected: the enum is not
  sent over the wire, and each module builds against its own branch.
- `GetDeviceBackupApiErrorMessage()` indexes `messages[]` without a bounds check. The table grows in the same commit
  as the enum. On 6.2 the public core ships before the private module or with it.
- Reusing `NOT_IMPLEMENTED` or `DEVICE_NOT_REGISTERED` was rejected, because the poller text would be wrong. A
  core-side check (`DevBackupIsDeviceRegistered()` after `SUCCESS`) was rejected too: the module would still report a
  false success, and the stale marker would stay.
- Validation, when the driver lost support: delete only `$devbackup.registered`. Keep `$devbackup.lastBackupTime`,
  `$devbackup.lastJob*` and the `device_configs` rows. The history stays readable through NXCP
  (`GetBackupList` / `GetLatestBackup` do not check the marker). If the node registers again, the stored
  `lastBackupTime` controls when the next backup is due. Oxidized and Unimus also clear their own markers in
  validation.
- Poller output:
  - Registration path, `DEVICE_NOT_SUPPORTED`: one NORMAL-level line, "Device does not support configuration backup".
    It prints on each poll, as the "blocked by hook script" line does. The wording does not blame the driver: on master
    the generic driver's support depends on NETCONF availability and the node's SSH/NETCONF flags.
  - Debug log: the module's existing "driver does not support config backup" line in `NxDevBackupRegisterDevice()`
    moves from level 5 to level 6, because it now fires on each poll for each such node. The core adds no debug line for
    this status.
  - Validation path: the existing FAILURE line "Cannot validate registration for device configuration backup (%s)"
    stays. It prints one time, because the marker is gone at the next poll.
  - Other failure statuses keep their current lines.
- The eligibility check runs on each poll. Thus a driver change (or NETCONF that becomes available on master)
  registers the node again, with no more work.
- Oxidized and Unimus do not change. No locking change is necessary: a running `RunBackupJob` can write
  `lastBackupTime`, `lastJob*` and a history row after validation, but it never writes the marker.
  `Node::updateConfigBackupStatus()` returns early when the marker is absent.
- Testing is manual on the local test server (user decision). No test covers backup registration today:
  `tests/test-server` links the core without the native provider.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude (done with the user before the run) | - |
| 2 | claude | codex |
| 3 | claude | codex |
| 4 | claude | codex |
| 5 | claude | codex |

## Implementation Steps

### Task 1: Public GitHub issue for the changelog

External: GitHub netxms/netxms. Before you post, search for an existing issue (keywords "config backup",
"registered for backup"). Use the 7.0.x milestone that the stable-7.0 fix ships in. Review the draft with webrev
before posting, and post only after the user approves. Do not quote private repository paths or the forge link in
the public text.

- [x] no existing issue covers this, or the existing issue is reused
- [x] issue filed with the milestone; its number is used in the commit subjects of tasks 2 to 4
- [x] forge private/netxms#7 has a comment that links the GitHub issue

➕ Filed as netxms/netxms#4237 with milestone 7.1.0 (user's choice; 7.0.6 was closed and no 7.0.7 milestone exists).

### Task 2: Fix on master

Server: provider API header (`src/server/include/device-backup.h`), core (`src/server/core/devbackup.cpp`,
`Node::configurationPoll` backup section in `src/server/core/node.cpp`), native module
(`src/server/devbackup/devices.cpp`).

The validation branch clears `NC_REGISTERED_FOR_BACKUP` for `DEVICE_NOT_SUPPORTED` as well as for
`DEVICE_NOT_REGISTERED`. The registration branch already clears the flag on any failure. Only its message changes
for the new status. Provider and API errors keep their existing paths.

Gate: the server builds (`make -j`), then the diff review and the manual cases below pass.

Diff review: the explicit enum value and its `messages[]` slot agree. On each branch, the registration branch of
`Node::configurationPoll` still prints "Registration for device configuration backup failed (%s)" for every status
except `DEVICE_NOT_SUPPORTED`. No fixture reaches that branch (Oxidized returns `EXTERNAL_API_ERROR` there).

Fixture. Use two SNMP nodes whose driver has no backup support (for example, nodes on the generic driver without
NETCONF), with the default hook. Poll both with the unfixed build: the bug sets `NC_REGISTERED_FOR_BACKUP`. Stop the
server cleanly and check that the bit is stored. Then, offline in the database, for node B only:

- set the custom attributes `$devbackup.registered=true`, `$devbackup.lastBackupTime` = current time, and
  `$devbackup.lastJobStatus` / `$devbackup.lastJobMessage`;
- insert one `device_configs` row with a unique ID, and `backup_time` and `last_check_time` set to the current time.
  The housekeeper deletes rows by `last_check_time`, and the module's ID counter reads `MAX(id)` only at startup.

Node A stays in the state that an upgrade gives (flag set, no marker). Start the fixed build, and start the
configuration polls by hand before an automatic poll runs:

- Node A, first poll: exactly one NORMAL line "Device does not support configuration backup", no "Successfully
  registered", the flag is clear, and there is no marker. This case tests the flag clear on the registration path.
- Node B, first poll: the complete FAILURE line "Cannot validate registration for device configuration backup (Device
  does not support configuration backup)" (it tests the `messages[]` slot), the marker is deleted, and the flag is
  clear. The row with the noted ID is still there (database or NXCP: the console backup tab is hidden when the flag is
  clear). `$devbackup.lastBackupTime` is still nonzero: a scheduler job before the poll can overwrite its value and
  `lastJob*`, which is correct behavior.
- Node B, second poll: the same NORMAL line as node A, and the flag stays clear.
- Where a device with backup support is available, it registers and is backed up as before. On master, a generic
  SNMP node with working NETCONF registers. When NETCONF is disabled, the next poll removes the registration as for
  node B. When NETCONF is enabled again, both indicators are set again.

- [x] `DEVICE_NOT_SUPPORTED` and its message added
- [x] registration returns it for an unsupported driver (module debug line at level 6); validation deletes the marker and returns it
- [x] configuration poll clears the flag on it in validation and prints the dedicated line in registration
- [x] server builds; manual cases pass
- [x] one commit, subject referencing the GitHub issue

➕ Test setup: scratch build of this worktree on SQLite, `Module=devbackup`; an snmpsim device (sysObjectID `.1.3.6.1.4.1.99999.1.1`, generic driver, no NETCONF) on the LAN address, port 1161 (the server rejects a loopback primary IP for an ordinary node). The upgrade state was seeded offline by setting the `NC_REGISTERED_FOR_BACKUP` bit in `nodes.capabilities` with the server stopped, instead of a poll by an unfixed build: the stored state is the same.
➕ Results: node A state (flag set, no marker): one poll printed only "Device does not support configuration backup" and cleared the flag. Node B state (flag, marker, `lastBackupTime`, `lastJob*`, `device_configs` row 5000, all seeded offline): poll 1 printed "Cannot validate registration for device configuration backup (Device does not support configuration backup)" and cleared the flag; after a stop the database had no marker, but kept `lastBackupTime`, `lastJob*` and row 5000 (also listed through NXCP). Poll 2 printed the NORMAL line. Debug: devbackup level 4 "registration removed" on validation, level 6 on registration.
➕ The validation debug line in the module moved from level 5 to level 4, as the "device registered" line: it reports a state change that occurs one time.
⚠️ Not verified: the case with a device that has backup support (and the NETCONF case on master). The lab has no such device. The registration success path is not changed by this task.

### Task 3: Backport to stable-7.0

Server, same files as task 2. Work in the existing checkout `~/Development/netxms/netxms-7.0` (stable-7.0 is checked
out there; a worktree on the branch cannot be created). Commit there. The enum value is 6 (7.0 has
`JOB_IN_PROGRESS = 5`). `isConfigBackupSupported()` takes no argument on this branch. The poller messages use the
`sendPollerMsg(_T("...\r\n"))` style: the new registration line has no `POLLER_ERROR` prefix, and the validation line
keeps its `POLLER_ERROR` prefix.

Gate: the server builds. Do the diff review and the manual cases of task 2 (without the NETCONF case: on 7.0 the
generic driver has no backup support).

- [x] cherry-pick of the task 2 commit adapted to the branch
- [x] server builds; manual cases pass

➕ Commit 53f00e7ab4 on stable-7.0 in `~/Development/netxms/netxms-7.0`, after a fast-forward of the local branch to `origin/stable-7.0` (it was 9 commits behind). Conflict only in `Node::configurationPoll` registration branch: resolved in the 7.0 style (`\r\n`, no `POLLER_ERROR` on the new line; the validation line keeps it).
➕ Built in a detached scratch worktree of 53f00e7ab4 on SQLite (the checkout's own build tree is PostgreSQL with private extensions and was not touched). Same fixture and cases as task 2, node 229: case A one NORMAL line and flag cleared; case B poll 1 full FAILURE line with "(Device does not support configuration backup)", flag cleared, marker deleted, `lastBackupTime` / `lastJob*` / row 5000 kept (database after stop); poll 2 NORMAL line.

### Task 4: Backport to stable-6.2, public core

Server, public netxms on stable-6.2, in the existing checkout `~/Development/netxms/netxms-6.2`: `device-backup.h`,
`core/devbackup.cpp`, `core/node.cpp`. The enum value is
`DEVICE_NOT_SUPPORTED = 5`, and the message table gets one entry. The poller message style is the same as in task 3.
This commit is first, so that each core can index each status the module returns.

Gate: the public core builds and installs. The public `SUBDIRS` do not include the private module, so this task
does not compile it. The installed old module keeps working, because the core handles a status that no provider returns
yet.

- [x] enum value, message and configuration poll handling on stable-6.2; diff review of task 2 passes
- [x] public core builds and installs

➕ Commit 21ceee2a02 on stable-6.2 in `~/Development/netxms/netxms-6.2`, after a fast-forward of the local branch to `origin/stable-6.2` (it was 5 commits behind). `DEVICE_NOT_SUPPORTED = 5` is the sixth `messages[]` entry. Poller lines in the 6.2 style, as in task 3.
➕ Built in a detached scratch worktree of 21ceee2a02 on SQLite. The unchanged private module (private/netxms 00eb89f, detached worktree inside the scratch tree) was built with its own Makefile against this core and loaded (EE license installed, devbackup schema applied from `devbackup_dbinit_sqlite.sql`). Compatibility: a configuration poll of the snmpsim node (230) with the old module printed "Successfully registered for device configuration backup" and set the flag (the bug, reproduced on 6.2); no crash. That node is the natural upgrade-state fixture for task 5.

### Task 5: Backport to stable-6.2, private module

Server, `~/Development/netxms/netxms-6.2/private/netxms` (stable-6.2): `src/server/devbackup/devices.cpp`. Registration
and validation change as in task 2, including the debug level. `isConfigBackupSupported()` takes no argument. The
commit goes into the nested `private/netxms` repository. Its subject names the GitHub issue as `netxms/netxms#NNNN`, so
that a bare number is not read as a forge issue, and the message names forge private/netxms#7.

Gate: the module builds and installs with its own Makefile against the core of task 4
(`make -C private/netxms/src/server/devbackup PREFIX=<prefix> install`; it takes the compiler and flags from
`<prefix>/bin/nxdevcfg`). Then do the manual cases of task 2 (without the NETCONF case). The module loads only with an
EE license and a matching `DevbackupSchemaVersion` on the test server.

- [x] registration and validation return `DEVICE_NOT_SUPPORTED`; validation deletes the marker
- [x] module builds and installs; manual cases pass
- [ ] forge private/netxms#7 closed after all three branches have the fix

➕ Commit bb12dbd on stable-6.2 in `~/Development/netxms/netxms-6.2/private/netxms` (local branch was even with origin). Subject names `netxms/netxms#4237`, body names forge private/netxms#7 and the dependency on the public core commit.
➕ Built with the module's own Makefile in the scratch tree (detached private worktree moved to bb12dbd) against the core of task 4. Node 230 left by the old module in the upgrade state (flag set, no marker): one poll printed only "Device does not support configuration backup" and cleared the flag. Case B (offline seed as in task 2): poll 1 full FAILURE line with "(Device does not support configuration backup)", flag cleared; database after stop: no marker, `lastBackupTime` / `lastJob*` / row 5000 kept; poll 2 NORMAL line.
⚠️ Closing forge private/netxms#7 (and the GitHub issue) waits for the user: nothing is pushed yet, and closing is an outward action.
