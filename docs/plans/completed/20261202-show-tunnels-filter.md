# Filter for server console `show tunnels`

## Overview

`show tunnels` prints every bound and unbound agent tunnel. On a server with many agents the output is
unusable for finding one tunnel. Add an optional state selector and a free-text filter:

```
show tunnels [bound|unbound|all] [<filter>]
```

Text filtering uses the same tokenizing and matching rules as the NXMC Tunnel Manager filter box
(`TokenizedFilter`); the searched field list is the console's own (see Matching).

## Decisions

- **State selector**: decided on the raw input before tokenizing. The first space/tab-delimited
  word is consumed as a selector only if it contains no `"` and equals `bound` / `unbound` / `all`
  case-insensitively; the remainder goes to the tokenizer. Otherwise both tables are shown and the
  whole input is filter text. So `"bound"`, `b"ou"nd` and `"" bound` are text searches. `all`
  shows both tables like no selector does; it is kept (user request) as the explicit way to search
  for a word that is also a selector, e.g. `all bound`. Unknown words are never errors.
- **Tokenizer**: a local static function in `tunnel.cpp` mirroring
  `nxmc/.../base/helpers/TokenizedFilter.java`: space and tab separate tokens, `"..."` groups a
  phrase into the surrounding token, an unmatched `"` stays literal, `'` is an ordinary character,
  empty tokens are dropped.
  `ExtractWord` + `ParseCommandLine` were ruled out: `ParseCommandLine` strips single quotes
  (`D'Angelo` becomes `DAngelo`) and splits only on spaces while `ExtractWord` also skips tabs, so
  `bound<TAB>core` would leave a tab-prefixed token.
- **Matching**: every token must be a case-insensitive substring (`_tcsistr`) of at least one field
  (AND across tokens, OR across fields), same as `TokenizedFilter`. Empty token list matches all.
  Fields: tunnel ID, peer IP, system name, hostname, platform, agent version, agent build tag,
  system info; hardware ID as flat hex (as `AgentTunnel::toJson` formats it) only when
  `!getHardwareId().isNull()` — a missing hardware ID is stored as all zeroes and would make `0`
  match everything; node ID only when non-zero (unbound tunnels always have node ID 0); node name
  via `FindObjectById(id, OBJECT_NODE)` when that node still exists (a missing node drops only the
  name, the ID stays searchable).
  Differences from NXMC, intentional: adds hostname, build tag and node ID (all shown in the console
  table); drops the "bound"/"unbound" state word (the selector replaces it) and channel count.
  Formatted values (hardware ID, IP) go into local buffers that outlive the match, not into
  pointers to `String` temporaries.
- **Locking**: `s_tunnelListLock` is a plain mutex that tunnel registration also takes. Under it,
  match and format the header and row strings into a local `StringList`; after unlocking, write each
  with its own `ConsoleWrite`, so a slow console session does not stall tunnel registration. No tunnel
  reference may escape the lock: `~AgentTunnel` decrements its socket poller's usage count, and
  `CloseAgentTunnels` frees the pollers once the registries are empty (revmux round 1). One write per
  line, not one aggregate write: each `ConsoleWrite` is one NXCP message, nxadm rejects messages over
  4 MiB, and `ConsolePrintf` truncates at 16383 characters.
- **Output**: a table that is not selected is skipped entirely, header included. Row format is
  unchanged, so plain `show tunnels` output is identical to today. No match-count footer. The help
  line overflows the syntax column; wrap it like the existing `debug` entry.
- **Ruled out**:
  - a shared C++ `TokenizedFilter` in libnetxms: one caller, YAGNI.
  - a setup-complete acquire/release flag before reading agent-supplied fields: they are written
    once by `AgentTunnel::setup()` and already read unsynchronized by `fillMessage`, `toJson` and the
    current `show tunnels`. A fix, if ever wanted, belongs in `AgentTunnel` for every reader, not in
    this command.
  - taking the node's properties lock for its name: unlocked `getName()` on the fixed-size
    `m_name` array is the server-wide convention (`show objects` matches on it the same way).

## Implementation Steps

### Task 1: Selector and text filter for `show tunnels`

Server only (`src/server/core/console.cpp`, `src/server/core/tunnel.cpp`). No client library, UI,
NXSL, WebAPI or schema impact. `ShowAgentTunnels` gains the raw argument string (rest of the line
after `tunnels`) and does all parsing itself; the help line documents the new syntax.

- [x] public GH issue filed: #4153 (milestone 7.1.0); commit subject ends with `(issue #4153)`
- [x] selector, tokenizer and `MatchTunnel` implemented in `tunnel.cpp` per the decisions above
- [x] matching and formatting under `s_tunnelListLock`, console writes after unlock
- [x] console dispatch passes the argument string; forward declaration and help text updated
- [x] both changed files compile (`-fsyntax-only` with the main tree's flags; the worktree has no configured build); no new warnings compared to master
- ➕ revmux round 1: the original snapshot design kept tunnel references past the lock, a shutdown use-after-free of the socket poller; replaced with format-under-lock (see Locking). This also dropped the `SharedObjectArray<AgentTunnel>` instantiation warning and the container dispute with it
- [x] tokenizer verified: scratchpad harness compiling the real `TokenizeTunnelFilter` body against libnetxms, 14 cases pass (empty, whitespace only, tabs, quoted phrase, apostrophe, unmatched quote, `ab"cd`, `b"ou"nd`, `"" bound`, `"bound"x`, `""`)
- [x] selector and `MatchTunnel` exercised by Codex with stub tunnel fixtures during review
- ⚠️ live verification table below NOT run: the only local server is the user's running master instance, and a second instance needs its own DB, license and ports, all outside the worktree. Left for the user's review

There is no unit-test hook for console commands; verify by hand with `nxadm -c "<command>"`
(bash/zsh quoting) against the local test server, with at least one bound and one unbound tunnel
connected:

| Command | Expected |
|---|---|
| `show tunnels` | both tables, output identical to before |
| `show tunnels all` | same as plain `show tunnels` |
| `show tunnels bound` / `unbound` | only that table, header included |
| `show tunnels UNBOUND` | same as `unbound` |
| `show tunnels all bound` | both tables, only rows with "bound" in a field (usually none) |
| `show tunnels "bound"` / `b"ou"nd` / `"" bound` | text search, both tables, same as `all bound` |
| `show tunnels bound "core edge"` | bound only, phrase matched as one token |
| `nxadm -c $'show tunnels bound\tlinux'` | bound only, `linux` matched (no tab in the token) |
| `nxadm -c "show tunnels D'Angelo"` (any text with `'`) | apostrophe kept in the token |
| `show tunnels "linux` | token is literally `"linux`; no match, no error |
| `show tunnels LINUX` | same rows as `linux` |
| `show tunnels <part of node name>` | matching bound tunnel |
| `show tunnels <platform> <version>` with a tunnel matching only one of them | that tunnel excluded (AND, not OR) |
| `show tunnels unbound <node ID of a bound tunnel>` | no unbound tunnel listed unless its own fields contain that number |
| unbound tunnel from an agent without hardware ID, `show tunnels unbound 000000` | not matched via the hardware ID |
| `show tunnels nosuchthing` | empty tables, no error |

## Post-Completion

- If the administrator guide in the separate netxms-doc repository lists server console commands,
  update the `show tunnels` entry there.

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| 1 | claude | codex |
