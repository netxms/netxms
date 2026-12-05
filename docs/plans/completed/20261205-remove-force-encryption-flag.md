# Remove node flag "Force encryption" (issue #4227)

## Overview

The "Force encryption" check box on the node Agent property page sets `NF_FORCE_ENCRYPTION` (0x00400000). The server stores and exports the flag, but no code reads it when it connects to the agent. `git log -S` shows no reader since at least 2014. The check box has no effect.

Decision: remove the flag. Do not implement it. Encryption of agent communication is a must, with no setting: Task 2 makes it unconditional on both sides and removes the server policy `Agent.DefaultEncryptionPolicy` and the agent parameter `RequireEncryption`.
- Agent TLS mode "Required" is the supported per-node transport setting. It refuses connections that do not go through a TLS tunnel. It has a known gap, private/netxms#113 (the configuration poll), which is out of scope here.

Scope: master only, two commits:
1. `removed node flag "Force encryption" that had no effect on agent connections (issue #4227)`
2. `agent communication is always encrypted; server configuration parameter Agent.DefaultEncryptionPolicy and agent parameter RequireEncryption removed (issue #4230)`. File a new public GitHub issue for it first: it is a behavior change of its own and needs its own changelog line.

Both issues need the master milestone.

## Decisions and ruled-out options

- **Make the flag work (ruled out).** It would set the connection policy to Required for each node. The policy must then be set again before each handshake (`connectToAgent` reuses the connection object), and the relay's first pass needs a policy of its own. TLS mode "Required" is the supported per-node transport setting.
- **Reserve the bit. Do not clear it in the DB.** A stale bit is harmless, because nothing reads it, and a schema bump only for a cosmetic cleanup is not worth it. Without a cleanup the bit must not be used again casually, so it is kept as `NF_RESERVED_1` with the comment "was NF_FORCE_ENCRYPTION, kept to avoid reusing same bit" (same wording as `TCF_RESERVED_1`). Whoever uses the bit again clears the stored values in that change. This differs from the `NF_PING_PRIMARY_IP` retirement (upgrade 71.4→71.5), which cleared its bit.
- **No reserved constant in Java.** The public `AbstractNode.NF_FORCE_ENCRYPTION` is removed, as `NF_PING_PRIMARY_IP` was. `getFlags()` is a plain int, and nothing decodes flags by enumerating constants.
- **Stale bit stays visible as a number.** It shows in NXSL `$node.flags` (also from nxshell, which runs NXSL on the server), in Java `AbstractNode.getFlags()`, in raw NXCP flags and in the nxapisrv `flags` integer. Nothing maps it to a name. This is acceptable.

## Not touched

- NXMC PO catalogs: their "Force encryption" entries become obsolete at the next catalog refresh.
- `upgrade_v30.cpp`: the old flag move to 0x00400000 stays as it is.
- (Task 1 only) The local `forceEncryption` in `AgentConnection::connect` (libnxsrv): it handles encryption that the agent requests, and is not related. Task 2 removes it with the policy.

Follow-ups in other repos (filed 2026-12-05, not part of this commit):
- web-ui: remove the check box and the PATCH key (`docs/backlog/agent-force-encryption-checkbox-removed-on-server.md` in web-ui).
- netxms-doc `main`: remove the property row and the "Force encryption" clause in `agents/configuration.adoc`, and mark the bit as reserved in the data dictionary and the NXSL node class (the #4227 entry in `docs/backlog/upstream-audit-2026-12-defects.md`).

## Tandem

| Task | Writer | Reviewer |
|------|--------|----------|
| 1 | codex | claude |
| 2 | claude | codex |

## Implementation Steps

### Task 1: Remove the flag from server, WebAPI, client library and UI

Layers: shared header, server core, WebAPI (handler comment and OpenAPI spec), Java client library, NXMC UI.

- WebAPI: drop `forceEncryption` from the agent part of the node document and from the agent PATCH. After this change, a PATCH that still sends the key returns HTTP 200 and leaves the node flags unchanged: the agent PATCH has no unknown-key validation, and the node reads only named fields. The object is still marked modified, and the request is audited as a success. The key is ignored, not rejected, for compatibility with existing callers (web-ui), even though the agent schema has `additionalProperties: false`. Nothing validates against the spec at runtime. Remove the field from the OpenAPI schema and from the PATCH description. The `H_ObjectAgentUpdate` comment must say "tunnel-only flag".
- NXMC Agent page: remove the check box. Apply must keep the two-argument `setObjectFlags(value, mask)` call with only `NF_AGENT_OVER_TUNNEL_ONLY` in the mask. The one-argument form writes all 32 flags and would reset other node flags.

- [x] `NF_FORCE_ENCRYPTION` is replaced by the reserved entry in `nxcldefs.h`, and the Java constant is deleted
- [x] server no longer reads or writes `forceEncryption` in node JSON. The OpenAPI spec and the handler comment are updated
- [x] the Agent property page has no check box and no layout gap. Saving the page changes only the tunnel-only bit
- [x] in product source (`include`, `src`), `NF_FORCE_ENCRYPTION` is found only in the reserved-entry comment, and `forceEncryption` only as the libnxsrv negotiation variable. `"forceEncryption"` (quoted JSON key) is not found in the server sources
- [x] server builds. This worktree has no generated build files: run `./init-source-tree`, then configure (macOS recipe in memory `reference_scratch_build_macos`), then `make -j10`. netxms-base and netxms-client install, and nxmc packages (`-Pdesktop -Pstandalone`)

## Verification by hand

On a local server with a node:
- The Agent page opens without a gap where the check box was. Read `$node.flags` before and after (nxshell: select the node, then `= $node.flags`; standalone nxscript has no node context). After you change "tunnel only" and save, `before XOR after` must equal 0x01000000.
- `GET /v1/objects/{id}` has no `forceEncryption` in the agent section.
- `PATCH /v1/objects/{id}/agent` with `{"forceEncryption": true}`, then with `false`: each returns HTTP 200, and the raw flags stay at their first value. For a node that has a stale 0x00400000 bit, the bit stays set.

### Task 2: Always encrypt agent communication

Layers: libnxsrv (AgentConnection and the command-line tool frame), server core, notification driver `nxagent`, agent core, NXMC agent config editor, DB schema (`sql/setup.in` and an nxdbmgr upgrade step on master).

- Server side: `AgentConnection::connect` always sets up NXCP encryption, also inside a TLS tunnel and on both passes through a relay agent. If encryption cannot be set up, the connection fails. Remove the policy concept and everything that serves it: the `ENCRYPTION_*` policy constants, the per-connection policy and its setter, `SetAgentDEP` and the code in server startup that reads the parameter, and the explicit policy call in the `nxagent` notification driver. The agent's `ERR_ENCRYPTION_REQUIRED` retry path is not needed any more.
- Callers without a key: `AgentConnection::connect` loses the default `nullptr` for the server key, so the compiler finds every caller. A missing key or a crypto initialization failure fails the connection (fail closed). Callers to check: the six nxtool programs (nxget, nxupload, nxdownload, nxaction, nxap, nxwsget) and the `nxagent` notification driver, which already load or generate a key; `PeerNodeIsRunning` in server startup, which loads only the key file and runs before crypto initialization during DB-lock recovery (a certificate-based installation may have no key file). The peer probe must keep working, so it initializes crypto when necessary and generates a temporary key when the file is missing. Without the probe, only the client-port TCP check would decide if the peer holds a live lock. Also `nddload`, which generates a key but never calls `InitCryptoLib`.
- Command-line tools (the six above): the `-e` option is still accepted, for compatibility with scripts, but does nothing. No policy remains. The usage text says that it is deprecated and ignored.
- Agent: a session that is not encrypted gets `ERR_ENCRYPTION_REQUIRED` for all commands that the current `AF_REQUIRE_ENCRYPTION` checks protect, in every build, OpenWRT included. Keep the existing failure behavior of the fast paths (access denied or drop). Keep the `ERR_ENCRYPTION_REQUIRED` reply for older clients. Remove the flag, the `RequireEncryption` parameter and its sample block in `contrib/nxagentd.conf-dist`. The config parser ignores unknown keys, so old config files with the parameter still load. Remove `RequireEncryption` from the parameter list of the NXMC agent config editor.
- Server: keep the propagation of `ERR_TLS_REQUIRED`, which `connectToAgent` needs for its TLS retry.
- The guarantee is the same as `RequireEncryption = yes` gives today: the session must set up encryption before the protected commands run. Refusing plain frames after the key setup is a separate hardening, private/netxms#114. That change is not part of this plan.
- Not affected (no management session): agent config download and registration (separate connections), the signed UDP zone heartbeat between agents, ExternalSubagent named pipes, and the user support app connector on loopback.
- DB: delete `Agent.DefaultEncryptionPolicy` from `config` and `config_values` in `setup.in` and in an upgrade step (the next minor version in `upgrade_v71.cpp`, with the version bump in `netxmsdb.h`).
- Compatibility: a new server works with an older agent with `RequireEncryption = no` when key exchange and ciphers are compatible. A released 7.0 server with policy Allowed retries on `ERR_ENCRYPTION_REQUIRED`, with Preferred or Required it encrypts first, and with Disabled it cannot use a new agent.
- Release wording: "NXCP management sessions to the agent require encryption." The server refuses an agent session when encryption cannot be set up (no key, no common cipher, an agent built without encryption). Through a relay agent, both the relay and the target must encrypt.

- [x] public GitHub issue filed (#4230). Its number is in the commit subject and in this plan
- [x] libnxsrv and the server always encrypt agent sessions. The policy constants, setter, `SetAgentDEP`, startup code and the driver call are gone
- [x] `connect` has no default key. Every caller passes a usable key, or the connection fails. The DB-lock peer probe and `nddload` initialize crypto and have a key
- [x] the nxtool frame has no policy logic. `-e` is accepted and ignored, and the usage text says so
- [x] the agent always requires encryption. `AF_REQUIRE_ENCRYPTION` and `RequireEncryption` are gone, also from the NXMC config editor list
- [x] `setup.in` has no `Agent.DefaultEncryptionPolicy`. The upgrade step deletes it from `config` and `config_values`, and `nxdbmgr upgrade` on a copy of a 71.x SQLite DB shows that
- [x] server, agent and NXMC build

Verification by hand (local server and agent):
- An agent connects directly, through a TLS tunnel and through a relay agent, and each session is encrypted (debug tag `agent.conn` shows the session key setup).
- An old agent config with `RequireEncryption = no` loads without error, and the session is still encrypted.
- `nxget` without `-e`, and with `-e 0` or `-e 3`, works against the agent, and the session is encrypted.
- The DB-lock peer probe connects to a running peer's agent when the key file is missing.
- ➕ No common cipher between server and agent (set `EnabledCiphers` on the agent to a cipher mask that the server does not enable): the connection fails before authentication, and nothing falls back to a plain session.

Results (2026-12-05, scratch build of this branch, agents on 127.0.0.1):
- nxget direct, with `-e 0` and `-e 3`, through a relay agent, and through a TLS tunnel (`-A`): works. Each agent session starts with `CMD_REQUEST_SESSION_KEY`, the relay target on its own second pass too.
- Agent config with `RequireEncryption = no` loads. The parameter shows only in the config dump.
- Agent with `EnabledCiphers = 0`: `907 No acceptable ciphers`, directly and as a relay target. The agent sees only the key request, so the connection fails before authentication.
- 7.0 nxget `-e 0` against the new agent: `906 Encryption required`. 7.0 nxget `-e 1`: works. New nxget against a 7.0 agent with `RequireEncryption = no`: works, with the session key set up.
- Scratch server: the configuration poll of the management node sets up the session key before `CMD_SET_SERVER_CAPABILITIES`.
- `nxdbmgr upgrade` 71.28 to 71.29 on a copy of a 71.28 SQLite DB (policy set to 0) removes the 1 `config` row and 4 `config_values` rows. `nxdbmgr init` creates neither.
- ➕ `InitCryptoLib(Server.AllowedCiphers)` moved out of `InitCryptography` to one call before the DB lock loop, so the peer probe has crypto and the library is initialized only once (on OpenSSL < 1.1 a second call would replace the mutex array of the registered locking callback). Certificate and persistent key setup stay in `InitCryptography`.
- DB-lock peer probe (Codex's harness `/private/tmp/netxms-t2-peer-review.py`: isolated SQLite DB, `PeerNode` set, lock held by the peer, no server key file, fallback client port bound but not listening): the agent sees the session key exchange and `Process.Count(netxmsd)`, and the server keeps the lock.
- ➕ revmux round 1: `setupEncryption` waited for `CMD_SESSION_KEY` for the whole command timeout, so the immediate `ERR_TLS_REQUIRED` rejection of a `RequireTLS` agent arrived only after the timeout (before this change only servers with policy Preferred or Required had this delay). It now waits in slices of at most 200 ms within one deadline and checks for the `CMD_REQUEST_COMPLETED` rejection after each one. With `nxget -w 30`, the rejection arrives after 1.28 s (client start and key generation included; the agent rejects at accept), and a normal key exchange still works.
- ⚠️ Not verified at runtime: a reverse TLS tunnel opened by the server (the server kept its first legacy session in the test; the TLS tunnel path was checked with `nxget -A`).

Follow-up in netxms-doc `main`, when this lands: remove `Agent.DefaultEncryptionPolicy` (server configuration reference and the encryption policy table in `agents/configuration.adoc`), `RequireEncryption` (agent parameter reference), and mark the `-e` option of the command-line tools as deprecated and ignored. Add this to the #4227 entry in the doc backlog.
