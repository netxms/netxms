# Server-side masking of object tool password fields

## Overview

The audit log should not contain a value supplied in an object tool input field that the tool defines as a password. Today the server masks only the fields the client names in its request. Where the server has the tool ID it should use the tool definition instead and ignore the client's list. A password copied into another field is outside what this can detect.

In scope: WebAPI `POST /v1/object-tools/{id}/execute` (all tool types, synchronous and streaming) and NXCP `execTableTool`, plus two audit texts that contain expanded values regardless of any mask.

Target: master, then stable-7.0 and stable-6.2. No schema, protocol or configuration change.

## Context

Reproduced on a 7.1-376 server with temporary tools and dummy values:

- REST, no list sent: value in the audit record of server command, agent list and streaming start, and in the table title. iOS, Android and web-ui never send a list. nxmc does not use REST; over NXCP it sends the list for table tools.
- REST server command, **correct list sent**: the record contains the fully expanded command, so the value is logged anyway. A client-side fix alone would not have helped.
- Field sent as `PASSWORD` for a field defined as `password`, correct list sent: expansion works, title is masked, audit field list is not. `StringMap` ignores case, `BuildMaskedInputFields` goes through a `StringMap`, but `BuildAuditInputFieldsString` compares with case-sensitive `StringList::contains`.
- A client can put a text field in the list, and that value is then missing from the audit log.

From reading the code, not reproduced: everything below, and the agent action, SSH and server script records.

- NXCP `executeSshCommand` expands the text before the access check and puts the expanded text in the denial record. A user without rights also triggers any `%[script]` in it. The alarm object leaks on that path.
- `BuildMaskedInputFields` adds an entry for every masked name, including ones the request did not contain.
- `input_fields.input_type` is `char(1)`; readers decode it as a number in C++. There is no server-side constant for the password type (1).
- Agent action and server script records contain names taken from the expanded text. They are written only when an action or script of that name (ignoring case) exists and ran.

## Decisions

- **The definition decides, the client list is ignored** on the two paths in scope. This is not a union: a union would leave clients able to hide text fields from the audit log. No known client loses anything. A third-party REST client that masked a field the tool does not define as password will see it logged; the remedy is the field type.
- **Fail closed.** If the password fields cannot be loaded, the tool does not run (REST 500, NXCP `RCC_DB_FAILURE`). A tool without password fields is success with an empty list.
- **One matching rule.** Audit text is built from the masked copy of the field map, so audit and title cannot disagree and both follow the map's own key matching. Ruled out: `containsIgnoreCase`, a second rule that has to be kept equal to the map's (and on 6.2 Windows it is not, both use different CRT case functions).
- **Masked fields appear in the definition's spelling** (`password` when the request said `PASSWORD`). That is what overwriting a `StringMap` entry does; no extra code to keep the request's spelling.
- **REST server command logs the tool ID and the unexpanded template** next to the masked field list. The template is raw text and can include literals, such as `%[script(...)]` arguments, but no input field values. Ruled out: expanding a second time with masked values, because `%[script]` would run again and may give a different result. Also ruled out: dropping the command text, which loses information the record has today. The record changes for tools without password fields too; that keeps one format.
- **NXCP SSH denial logs the unexpanded text**, as `executeAction` does. It holds no input field values, and what was attempted matters in an audit log.
- **Type decoded in C++**, like the existing readers, not compared in SQL.
- **Accepted:** tool text and field types are loaded separately, so an edit between the two can combine revisions. An edit while the input dialog is open applies as it is at execution time.
- **Not handled:** field names over 127 characters (SQLite does not enforce the column width and nxmc has no limit, but NXCP advertises only the first 127), input types that become 1 only after narrowing, and a password that spells the name of an existing action or script.
- nxmc and `NXCSession.executeTableTool` keep sending the list: a newer console can be connected to an older server, and the table view uses the list to keep passwords out of saved view state.

## Out of scope

- Server side of NXCP action, server command, script and SSH execution: the server gets text, not a tool ID. See `docs/backlog/nxcp-object-tools-executed-by-text.md`. Their client-list masking must keep working. `executeAction` and `executeSshCommand` mask their own map and pass no list, and the expansion in the script and server command handlers has its own loop; none of these loops is converted here.
- nxapisrv: it executes tools over those NXCP paths, with a list from its own client.
- Other findings in the same handlers are tracked separately; do not fix them here even where the same function is edited.
- Records already in audit logs.
- `docs/` is public: commit messages stay neutral and refer only to public issues (#4100, #4101, #4102, #4097).

## Testing

- Unit: `test-libnxcore` on master and stable-7.0, through `BuildAuditInputFieldsString`; `BuildMaskedInputFields` stays file-local. stable-6.2 has no such binary.
- Integration: `ObjectToolsTest` against a running server with a local agent. Audit writes are queued, so the test polls until timeout, reissuing the log query each time, for a record that contains a value unique to that attempt (put in the text field). The tool ID alone is not enough: attempts share it, and IDs are reused after deletion and restart.
- REST has no harness in the tree; it is verified by hand with the cases listed in task 2, on a scratch server, before and after the change.
- Regular order (code, then tests).

## Implementation Steps

### Task 1: One matching rule for masked fields

Layers: server core.

`BuildMaskedInputFields` overwrites only fields present in the request. `BuildAuditInputFieldsString` builds its text from that copy. This affects REST, table tools, and the field list of NXCP library script and server command. Before the change only the case check fails; the others are regression guards.

- [x] a masked name matches its field when the two are equal under `StringMap`, and the definition's spelling is shown
- [x] a masked name absent from the request does not appear in the audit text
- [x] without masked names the audit text is unchanged (order, quoting, escaping)
- [x] new `test-libnxcore` unit covers the above; called from the test runner, added to both `Makefile.am` and `Makefile.w32`
- [x] `make -j$(nproc) && tests/test-libnxcore/test-libnxcore` passes (tree configured `--with-tests`)

### Task 2: Password fields come from the tool definition

Layers: server core, WebAPI, NXCP handler, API reference, integration test.

Core gets a function that returns the names of a tool's password fields, exported for the WebAPI module next to `GetObjectToolType`. Both callers use it after the tool ACL and object access checks and before anything starts: in REST before the alarm lookup, in NXCP before `ExecuteTableTool`, which also does the disabled check. Which error wins when several apply does not matter. The `maskedFields` parameters downstream stay; only their source changes. Every caller obtains the list the same way, whatever the tool type.

The REST server command record changes in this task too. Otherwise the task could not pass its own checks.

- [x] REST: request `maskedFields` parsing removed; in `openapi.yaml` the property is deprecated and described as ignored since the version this ships in
- [x] REST server command record has tool ID, template and masked fields, and no expanded value
- [x] NXCP `execTableTool`: masked field list of the request no longer read
- [x] load failure: tool does not run, no streaming session is registered, nothing leaks
- [x] `src/server/CLAUDE.md`, object tool input fields: source of the mask
- [x] `ObjectToolsTest`: agent list tool with a password and a text field, both in the title, run with no list, with the text field listed, and with the password field in upper case; the complete audit message and the title have no password value, the text value is logged. The agent list name comes from the password field, so a mask applied to the wrong map fails the tool
- [x] `mvn -f tests/integration/pom.xml test -Dtest=ObjectToolsTest` passes

REST cases by hand (audit record for each; the process, script or agent must still get the real value):
- server command, server script, agent list, SSH, streaming: list absent; list naming the text field; password field in upper case
- streaming cases use a tool with the generates output flag, expect 202 and attach the WebSocket; otherwise the request may run synchronously
- agent action: same, with an action defined for the test in the agent config (the built-in ones have side effects)
- server command with a `%[script]` macro: the script runs once (guard for the decision above, passes today)
- tool without password fields: values logged as before
- `input_fields` renamed in the scratch database after the same tools have run successfully: REST 500 (sync, table tool, streaming with no token returned), NXCP table tool `RCC_DB_FAILURE`; nothing executed, no success record

### Task 3: NXCP SSH denial without expanded values

Layers: NXCP handler.

In `executeSshCommand` expansion moves into the authorized branch, the denial record gets the unexpanded text, and the alarm is released on every path (checked in review, not observable by hand).

- [x] the denial record has the request text as sent and no input field value
- [x] a denied request runs no macro script
- [x] a permitted request behaves and is logged as before

By hand over NXCP, command with `%(in:password)` and a `%[script]` whose run is visible from outside:
- denied: user with READ and alarm access but no CONTROL, with and without an alarm. Without alarm access the request ends at the earlier alarm check and never reaches this code
- permitted control: same command, with and without an alarm, client list sent; record compared before and after. Send it with a direct client call or a tool without output, not every console view sends the list
- the other three text paths (action, server command, library script) with a client list: records compared before and after

➕ Done on master with a scratch server. SSH was tested with a stub `SSH.Command` agent action, because the SSH subagent refuses loopback addresses: this covers the server side, not a real SSH session. The same 47 REST cases failed 46 times before the change. NXCP records for action, server command, script and permitted SSH are identical before and after.

### Task 4: Console SSH and local command output views get the masked field list

Layers: UI (nxmc, desktop and web).

`ObjectToolExecutor` creates the single-node SSH and local command output views without the list. The SSH view therefore sends none, and NXCP SSH has no tool ID for the server to use instead. Both views also fail when their state is saved (issue #4097).

- [x] single-node SSH tool with output sends the masked field list
- [x] state of both views is saved and restored, without password values
- [x] desktop and web consoles build (`mvn -f src/client/nxmc/java/pom.xml clean package -Pdesktop -Pstandalone` and `-Pweb`)

By hand: SSH tool with a password field and output, single node, audit record has the value masked; pin the view, restart the console.

➕ Checked by the user in the desktop console against a real SSH host and an unfixed 7.1 server: the old console logged the value in the command and in the field list, the fixed one logged `******` in both.

➕ Saving and restoring the state of both views across a console restart was confirmed by the user on the desktop console.

### Task 5: Backport to stable-7.0 and stable-6.2

Commits of tasks 1 to 4 are applied to each branch and verified there. `execTableTool` and the SSH denial are half of the change, so the NXCP checks run on both branches, not only the REST cases.

- stable-7.0: same structure as master (one streaming struct, READ check for table tools).
- stable-6.2: by hand. No `test-libnxcore`, so the unit test part of task 1 is left out, and `src/server/CLAUDE.md` there has no object tool paragraph to change. `ObjectToolsTest` is the same file on all branches. Four streaming structs carry their own unused `maskedFields`, removed with their assignments. The handler still serves the internal `wakeup` tool and requires CONTROL for table tools; `execTableTool` has no READ check on the node and no disabled check. These differences stay as they are.

- [x] both branches: console builds
- [x] stable-7.0: builds; unit test, `ObjectToolsTest`, REST cases and NXCP cases of task 3 pass
- [x] stable-6.2: builds; `ObjectToolsTest`, REST cases and NXCP cases of task 3 pass
- [x] `openapi.yaml` on each branch names the version in which the property became ignored
- [x] any case that could not be run is listed in this plan with the reason

➕ Verified on both branches with a scratch server each: `ObjectToolsTest` 5 of 5, REST 47 of 47, NXCP records identical to master, table tool `RCC_DB_FAILURE`; unit test on stable-7.0 (stable-6.2 has none). There was no unfixed build of the stable branches to compare with, the failing side was shown on master only. Not run, on any branch: the console on the stable branches, and the SSH denial against a real host (the subagent refuses loopback, a stub action was used).

## Post-Completion

- Changelog entry (separate repository) tells administrators to change passwords that were used in object tools run through the WebAPI, since they remain in existing audit logs and in external syslog if audit is forwarded there. It should not say that only the WebAPI was affected.
- The tracking ticket says that iOS needs no client change for this, and that Android and web-ui were affected as well.
