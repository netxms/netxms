# netxmsd High Availability — Design Specification

Status: phase 0 draft (issue [#3364](https://github.com/netxms/netxms/issues/3364))

Two netxmsd instances share one database; one is **active**, one is **standby**.
Roles are decided exclusively by a database lease. This document is the
normative specification for the fault model, the lease algorithm, the change
journal, and the subsystem lifecycle contract. The GitHub issue holds the
feature-level design; where they disagree, this document wins.

## 1. Safety invariant and fault model

### 1.1 Safety invariant

> **No node starts new role-sensitive work as active without holding a
> currently-valid lease for the current term, where validity is evaluated
> against database server time.**

*Role-sensitive work* is any action that only the active node may perform:
DB writes outside the HA subsystem itself, event processing, polling,
notifications, scheduled task execution, and any externally visible side
effect (mail, SNMP trap sending, agent commands).

A secondary liveness property:

> **If the current active is unable to act (crashed, paused, fenced, or cut
> off from the database), a healthy standby with database access promotes
> within bounded time.**

### 1.2 Covered faults

| Fault | Handled by |
|---|---|
| Active crash / kill -9 | Lease expiry → standby CAS takeover |
| Graceful shutdown / switchover | Lease release + handover notification |
| DB unreachable from active only | Active self-fences on refresh failure; standby promotes on expiry (peer channel state is irrelevant) |
| DB unreachable from standby only | No role change; standby cannot promote without DB |
| DB unreachable from both | Neither node acts; monitoring stops (DB HA is out of scope) |
| Peer channel partition, both nodes healthy | No role change; standby marks itself dirty, reconciles from journal |
| Process pause (SIGSTOP, VM freeze, GC-like stall) longer than lease validity | Monotonic watchdog fences on resume before any new work |
| Hung/slow lease refresh statement | Dedicated connection with bounded statement timeout; treated as refresh failure |
| Host clock skew / step / drift between nodes | Irrelevant: all lease expiry comparisons execute in SQL on the DB server clock; local clocks are used only for the monotonic watchdog (rate, not absolute time) |
| Simultaneous start of both nodes | Atomic CAS: exactly one term winner |
| Long-running transaction crossing a promotion | Journal replay at activation happens after writes quiesce; residual commit window documented below |
| Stale in-memory ID allocators on promoted standby | Mandatory allocator rebase during activation |

### 1.3 Explicitly uncovered faults (residual risk)

- **Residual commit window.** A statement already handed to the database
  server when the fence trips can still commit. The window is bounded by the
  maximum statement execution time. Closing it would require storage-level
  fencing tokens (a term check inside every write), which is explicitly out
  of scope. Consequence for parameters: lease validity must comfortably
  exceed typical statement runtimes, and bulk writers must use bounded
  batches. Every writer thread checks the fence flag before each statement
  or transaction, so at most one transaction per writer is in flight when
  the fence trips; the largest such transaction is a batched log write of
  `DBWriter.MaxRecordsPerTransaction` rows, which sizes the record ID gap
  applied at activation (section 7.2).
- **Byzantine behavior.** A node that lies about its identity or term is not
  defended against; both nodes are trusted code on trusted hosts. The peer
  channel is mutually authenticated only to keep third parties out.
- **Database corruption / rollback of committed data.** The DB is the
  arbiter and the source of truth; if it lies, HA lies with it.
- **More than two nodes.** The lease format is versioned so a quorum design
  can extend it later; this design assumes exactly two configured members.

## 2. Lease

### 2.1 Table

Single-row table; the row is created by the schema (never inserted at
runtime).

```sql
CREATE TABLE ha_lease
(
   lease_id integer not null,          -- always 1
   format_version integer not null,    -- 1
   term $SQL:INT64 not null,           -- monotonically increasing
   holder_guid varchar(36) null,       -- node GUID, null when never held
   holder_incarnation $SQL:INT64 not null, -- random 64-bit per process start
   holder_name varchar(63) null,       -- informational (hostname)
   holder_address varchar(255) null,   -- client-reachable address of the holder
   acquired_at $SQL:INT64 not null,    -- DB epoch seconds at acquisition
   expires_at $SQL:INT64 not null,     -- DB epoch seconds; 0 = released
   PRIMARY KEY(lease_id)
) TABLE_TYPE_DEFAULT;
```

Seed row: `term=0, holder_guid=NULL, holder_incarnation=0, acquired_at=0, expires_at=0`.

`holder_address` is written at acquisition from the `[CLUSTER] NodeAddress`
configuration option (default: local FQDN) and is purely informational for
the lease algorithm — standby nodes read it to tell redirected clients where
the active node is (section 5.5).

### 2.2 Identity

- **Node GUID**: generated once, persisted in the local data directory
  (`<datadir>/ha-node.guid`). Never stored in the shared DB config.
- **Process incarnation**: random 64-bit value generated at every process
  start. Distinguishes a restarted process from a paused-and-resumed one.
- **Cluster identity** (`g_serverId`) is unrelated to lease identity: it
  comes from shared DB metadata and is identical on both nodes by design.

On first successful start a node **binds itself to the cluster identity** by
persisting the database's server ID in `<datadir>/ha-cluster.id`; on every
subsequent start a mismatch aborts startup. Without this, a node
misconfigured to point at another cluster's database would join that
cluster's lease competition (the shared `CLUSTER` instance lock cannot tell
members of different clusters apart) — the lease would still guarantee a
single active per database, but the wrong box could win it while the node's
own cluster silently loses redundancy. Deliberate re-homing (database
migration or restore under a new server ID) is done by removing the binding
file.

### 2.3 Database time

Every expiry comparison and every timestamp written into `ha_lease` is
computed by the database server, inside the SQL statement. The client never
compares its own wall clock against a stored value. Per-syntax expression
for "epoch seconds now" (`DBNOW` below):

| Syntax | Expression |
|---|---|
| `DB_SYNTAX_PGSQL`, `DB_SYNTAX_TSDB` | `CAST(EXTRACT(EPOCH FROM now()) AS bigint)` |
| `DB_SYNTAX_MYSQL` | `UNIX_TIMESTAMP()` |
| `DB_SYNTAX_ORACLE` | `(CAST(SYS_EXTRACT_UTC(SYSTIMESTAMP) AS DATE) - DATE '1970-01-01') * 86400` |
| `DB_SYNTAX_MSSQL` | `DATEDIFF_BIG(SECOND, '1970-01-01', SYSUTCDATETIME())` |
| `DB_SYNTAX_DB2` | derived from `CURRENT TIMESTAMP - TIMESTAMP('1970-01-01')` (exact form fixed during 0.2) |
| `DB_SYNTAX_SQLITE` | **not supported** — cluster mode refuses to start on SQLite; an embedded per-process file cannot be a shared arbiter |

Timezone note: all expressions must be UTC-based or at least *consistent for
both nodes* — they hit the same DB server, so even a non-UTC server clock is
a valid arbiter as long as the same expression is used everywhere.

### 2.4 Operations

All lease statements run on a **dedicated DB connection** owned by the HA
manager thread, never through the shared connection pool (pool acquisition
can block indefinitely behind busy workers; a busy pool must not look like a
dead node). The connection sets a statement timeout of `LeaseStatementTimeout`
(default 5 s) where the backend supports it, and the HA manager additionally
enforces the timeout with the monotonic clock.

**Acquire / take over** (used at startup, on expiry, and after handover):

```sql
UPDATE ha_lease
   SET term=term+1, holder_guid=?, holder_incarnation=?, holder_name=?,
       acquired_at=DBNOW, expires_at=DBNOW+?
 WHERE lease_id=1 AND expires_at < DBNOW
```

One affected row = this node won the new term (read the term back with a
follow-up SELECT; safe because only the winner's `holder_guid` matches).
Zero rows = someone else holds a valid lease.

**Refresh** (every `LeaseRefreshInterval`, default 5 s):

```sql
UPDATE ha_lease
   SET expires_at=DBNOW+?
 WHERE lease_id=1 AND term=? AND holder_guid=? AND holder_incarnation=?
```

One affected row = still owner; the HA manager records the *local monotonic
time of the confirmation*. Zero rows = the term moved on → **fence
immediately** (another node holds a newer term; do not retry).
Statement error/timeout = refresh failure; retry until the watchdog deadline.

**Release / graceful handover**:

```sql
UPDATE ha_lease
   SET expires_at=0
 WHERE lease_id=1 AND term=? AND holder_guid=? AND holder_incarnation=?
```

Executed after the drain sequence (section 5.3). The peer's normal acquire
predicate (`expires_at < DBNOW`) then succeeds immediately; a handover
notification on the peer channel tells it to try *now* instead of at the
next poll tick.

**Standby poll** (every `LeaseRefreshInterval`):

```sql
SELECT term, holder_guid, holder_name, expires_at - DBNOW
  FROM ha_lease WHERE lease_id=1
```

The fourth column is the remaining validity *as computed by the DB*; the
standby never interprets `expires_at` against its own clock. Negative or
zero → attempt acquire. A valid lease whose `holder_incarnation` is this
process's own means an acquire UPDATE succeeded but its verification read
failed: the node adopts the lease (state ACTIVE, deadline derived from the
remaining validity the DB reports, promotion handler invoked) instead of
sitting on an unknowingly held lease until it expires.

### 2.5 Promotion rule

The standby attempts the acquire CAS when the DB reports the lease expired.
**The peer channel has no veto.** Channel state is used only to:

- promote *sooner* on an authenticated handover/DEMOTED notification;
- log a loud fencing anomaly (`SYS_HA_FENCING_ANOMALY`) if a peer still
  claims ACTIVE over a healthy channel while its lease is expired — that
  combination means self-fencing failed and must be investigated.

### 2.6 Self-fencing rule

The active node maintains `T_confirm` = monotonic timestamp of the last
*confirmed* refresh. It must stop role-sensitive work strictly before the DB
can consider the lease expired:

```
fence_deadline = T_confirm + LeaseValidity - FenceMargin
```

`FenceMargin` (default 3 s) covers the refresh statement round trip (the DB
stamped `expires_at` *before* the confirmation reached us), clock *rate*
skew over one validity window, and scheduling latency of the check itself.

Fencing triggers:

1. Refresh returns zero rows (term lost) → fence immediately.
2. `monotonic_now > fence_deadline` (refresh failing, hung, or the process
   was paused) → fence. This check runs on a **dedicated watchdog thread
   that never touches the database** — the HA manager thread itself can be
   stuck inside a hung lease statement, and any thread that talks to the DB
   can hang with it (validated by the stalled-connection harness scenario).
   It is additionally evaluated opportunistically by high-frequency
   role-sensitive dispatch points (DB writer dequeue, event queue dispatch),
   so a process resuming from a long pause fences before dispatching any
   queued work, even before the watchdog gets scheduled.

Fencing raises the global **fence flag** (a process-wide atomic, checked
lock-free). Semantics:

- Checked at *dispatch* boundaries: DB writer batch start and every record
  within a batch (generic, idata, raw data, event log, syslog, SNMP trap,
  Windows event and OpenTelemetry log writers; a batch interrupted by the
  fence is rolled back), event processing loop, poll manager cycle and
  poller task launch, housekeeper step, scheduler task launch, notification
  send, journal append. A set flag means the work item is not started.
- Already-running statements are not interrupted (residual window,
  section 1.3).
- After raising the flag the process completes fencing by an **orderly
  restart into standby** (section 5.4). The flag is terminal for the process
  incarnation: there is no unfencing.

### 2.7 Timing parameters

| Parameter | Default | Constraint |
|---|---|---|
| `LeaseRefreshInterval` (R) | 5 s | — |
| `LeaseValidity` (V) | 20 s | V ≥ 3R + max refresh statement time; V ≫ typical bulk statement runtime (residual window) |
| `FenceMargin` (M) | 3 s | M ≥ refresh round trip + watchdog scheduling latency; M < V − R |
| `LeaseStatementTimeout` | 5 s | ≤ R |

All configurable in the `[CLUSTER]` section; defaults are validated (and, if
needed, adjusted) by the phase 0 harness measurements.

### 2.8 Interaction with the legacy instance lock

For cluster members the lease supersedes `LockDatabase()`: both members
share the lock identity (cluster server ID) so a standby can pass the
single-instance check, while a *non-member* third instance is still
rejected. The `PeerNode` / `PeerNodeIsRunning()` stale-lock heuristic in
`main.cpp` is retired; the lease provides a strictly stronger version of the
same guarantee.

`UnlockDatabase` is a no-op for cluster members — only `nxdbmgr unlock`
clears the `CLUSTER` lock, and when it does it also offers to clear a held
(possibly stale) lease: holder fields nulled, `expires_at=0`, **term
preserved** (same state as a graceful release), so a starting node acquires
immediately instead of waiting out the validity window after whole-cluster
maintenance.

## 3. Change journal

Purpose: make the peer channel pure acceleration. Correctness of the
standby's warm state never depends on channel delivery, because every
mutation the standby must know about is durably journaled in the DB and
replayed at activation.

### 3.1 Tables

```sql
CREATE TABLE ha_change_journal
(
   seq $SQL:INT64 not null,         -- strictly increasing, allocated by active
   entity_type char(1) not null,    -- '0' = object, '1' = alarm
   change_type char(1) not null,    -- '0' = save/update, '1' = delete (tombstone)
   entity_id integer not null,      -- object id or alarm id
   entity_class integer not null,   -- object class for objects, 0 for alarms
   created_at $SQL:INT64 not null,  -- DB epoch seconds (informational)
   PRIMARY KEY(seq)
) TABLE_TYPE_DEFAULT;

CREATE TABLE ha_sync_state
(
   node_guid varchar(36) not null,
   applied_seq $SQL:INT64 not null, -- contiguous applied watermark
   updated_at $SQL:INT64 not null,
   PRIMARY KEY(node_guid)
) TABLE_TYPE_DEFAULT;
```

### 3.2 Writing (active node)

- `seq` is allocated from a process-wide atomic counter, seeded at
  activation from the journal head (part of the ID rebase). No DB-native
  auto-increment: keeps the DDL portable and the value known before commit.
  The head is the highest sequence number ever committed: the maximum of
  `max(seq)`, `max(applied_seq)` in `ha_sync_state` and the age-based
  truncation point (`HAJournalQueryHead`). Pruning routinely empties the
  table once the standby has caught up, and every pruned entry is at or
  below one of the other two values, so the sequence never restarts. At
  activation the counter is seeded to head + record ID gap (section 7.2), so
  entries the predecessor still commits inside the residual window cannot
  collide, and the new head is recorded as the activating node's
  `ha_sync_state` row: a freshly loaded standby therefore starts past the
  gap, a standby whose applier is already running skips a gap lying below
  that declared head at once (`HAJournalQueryPeerDeclaredHead`) instead of
  waiting out the 60 s grace, and the first entry the active writes after
  it is exactly head + 1.
- The journal row is written **in the same transaction** as the object save
  or delete, as the last statement before commit (`Syncer`, the single save
  and delete path). Appending last matters: the sequence number is
  allocated when the row is inserted, and the standby treats a sequence
  number that stays invisible for 60 s as a rolled back transaction, so the
  allocation must sit as close to the commit as possible. Deletions do not
  go through the save path, hence explicit tombstones.
- Alarm changes journal `entity_type='1'` on every alarm create / state
  change / terminate, alongside the alarm's own DB write (the alarm DB
  writer wraps both in one transaction). Alarms are deleted only together
  with their source object, and that deletion is covered by the object's own
  tombstone.
- Journal append checks the fence flag like any role-sensitive write, and a
  failed append fails the enclosing save transaction — an entity change
  never commits without its journal entry.
- **Not journaled**: `saveRuntimeData()` writes (object status/state written
  outside the modified-flag path). A standby's warm copy may carry stale
  runtime status for objects with no other changes; this self-heals after
  activation through normal polling and event processing, and the journal
  volume saved is substantial on large installs.
- Implementation: `hajournal.cpp`; append calls in `syncer.cpp` right before
  the commit of the object save and delete transactions and in the alarm DB
  writer thread.

### 3.3 Applying (standby node)

Channel messages carry the journal `seq` of the change they describe. The
standby tracks:

- **applied set** — sequence numbers applied in this session;
- **watermark** — the largest W such that all seq ≤ W are applied. Only the
  watermark is persisted (`ha_sync_state`, written by the standby — writing
  its own sync row is not role-sensitive work).

Because journal entries commit out of order (seq allocated before commit,
transactions overlap), the watermark advances only over a contiguous prefix.
Gaps are resolved by the next channel message or by replay.

Implementation (`hasync.cpp`, applied in batches per applier round):

- **Warm state** = the two journaled entity types, loaded during passive
  bring-up: the alarm list (`InitAlarmManager`) and the object model
  (`LoadObjects`). Everything else — users, alarm categories, geo areas,
  object categories, SSH keys — loads at activation and is therefore always
  fresh; only what the journal can keep current is loaded early. The applier
  starts from the journal head captured *before* the warm load began; entries
  committed during the load are re-applied (application is idempotent).
- **Object change** = replace the in-memory instance with a fresh
  `loadFromDatabase()`, batch-ordered by the same class order `LoadObjects()`
  uses. Relations are rebuilt the way startup builds them: the object's own
  load path establishes child-owned relations (interface→node, node→subnet,
  ...); parent-owned relations (container members, cluster members, template
  targets) are re-linked from their database tables so a brand-new object
  gets its parents even when the parent's journal entry landed in an earlier
  round; child-owned relations of unchanged children are grafted from the
  replaced instance's reference lists (a removed relation always journals
  both endpoints, so a stale graft is corrected when the owning side's entry
  applies). `postLoad()` and inherited-access-cache invalidation run after
  all links exist.
- **Built-in roots** (referenced through global pointers) refresh in place:
  common properties reload, custom attributes reconcile through the
  setter/deleter API (propagates inheritable changes to children), ACL
  rebuild + subtree cache invalidation, member list diff against
  `container_members`. Runs after the swap pass so new members resolve.
- **Object tombstone** = detach from the object graph and drop from indexes,
  with none of `deleteObject()`'s side effects — those already happened on
  the active, and every object they mutated arrives through its own journal
  entry. The exception is the object's alarms, which the active deletes in
  the same transaction (depending on `Alarms.DeleteAlarmsOfDeletedObject`)
  without journal entries of their own: the tombstone re-synchronizes every
  in-memory alarm of the object from the database
  (`SyncObjectAlarmsFromDatabase`), dropping deleted ones.
- **Alarm entry** = reload the alarm row (`SyncAlarmFromDatabase`); a missing
  or terminated row removes the alarm from the in-memory list.
- **Dirty state**: an apply failure, a journal truncation past the node's
  watermark, or an entry for a module-provided object class (not supported by
  live sync) marks the warm state inconsistent (`nxadm ha status` /
  `/v1/ha/status` show it). A dirty standby refuses to activate from its warm
  state: the activation path exits with `NETXMSD_EXIT_RESTART_STANDBY` and
  the fresh process rebuilds from the database — failover degrades to the
  cost of a full load instead of running on a corrupted model.

### 3.4 Replay

`SELECT seq, entity_type, change_type, entity_id, entity_class FROM
ha_change_journal WHERE seq > ? ORDER BY seq` — executed:

- at **activation** (mandatory reconcile step). Safe and complete because
  the old active's writes have quiesced: it is dead, fenced, or has drained
  (graceful path). In-flight transactions that still commit inside the
  residual window after replay are lost with the window — same guarantee.
- after a **channel reconnect**, to fill the gap accumulated while dirty.

Replay applies each entry the same way a live channel message would:
reload entity from DB / apply tombstone. At activation the live applier is
stopped first (`HAChannelFinalizeSync`), then the tail above the watermark is
replayed synchronously; sequence gaps are rolled-back transactions at that
point (the journal is quiesced) and are skipped without the 60 s grace.

### 3.5 Peer channel (implementation)

`hachannel.cpp`. TLS over TCP; NXCP message framing with a private command
namespace (0x1001+, never visible outside the cluster interconnect, so not
part of the client-facing NXCP command space or its Java mirror).

- **Roles**: both nodes listen on `[CLUSTER] ChannelPort` (default 4704);
  only a **standby** dials `PeerAddress`:`PeerPort` (`PeerPort` defaults to
  `ChannelPort`; distinct values support NAT and single-host testing). The
  active never dials. A HELLO carrying the node's own GUID is rejected
  ("connected to self" — misconfigured PeerAddress).
- **Authentication**: mutual HMAC-SHA256 challenge-response inside TLS,
  keyed with a cluster secret auto-generated into DB metadata
  (`HAClusterSecret`) on first start — access to the shared database is the
  cluster's actual trust anchor, so the secret derives from it. A node that
  loses the concurrent-bootstrap race fails one handshake and re-reads.
  HELLO also carries the server ID; a different cluster's node is rejected.
  Each AUTH signature covers the signer's TLS role (client/server), the TLS
  session's exported keying material (RFC 5705) and both challenges, so a
  node's own signature cannot be reflected back to it and a signature cannot
  be relayed into another TLS session. Certificates are not verified; the
  session binding is what defeats a man-in-the-middle. Until AUTH verifies,
  only HELLO and AUTH are accepted (anything else closes the session), the
  peer's announced name/address is not used, and a session that does not
  authenticate within 10 s is closed and loses the inbound slot. HELLO
  carries a channel protocol version; a mismatch is rejected. TLS 1.2 is
  the minimum protocol version.
- **Messages**: HELLO / AUTH / KEEPALIVE (5 s) / CHANGE_NOTIFY (coalesced
  journal-head hint, at most 1/s) / WATERMARK (standby ack; the active
  exposes it for the switchover wait) / DEMOTED (handover). KEEPALIVE and
  WATERMARK carry the sender's state flags (`VID_FLAGS`, 0x0001 = warm
  state inconsistent), which the switchover readiness check uses.
- **Handover acceleration**: DEMOTED is sent just before the lease release;
  the standby's lease manager wakes and polls at 250 ms for a short window
  (`HALeaseManager::wakeup()`), giving sub-second release-to-acquire
  (measured 254 ms) instead of waiting out a refresh interval. A crashed
  active gets no acceleration - promotion waits for lease expiry, keeping
  the lease authoritative (measured: channel closure detected instantly,
  promotion still at V + R).
- **Applier** (standby): notification hints and a periodic timer trigger
  incremental catch-up via `HAJournalReplay` (committed rows only, so a
  pre-commit hint is harmless). The watermark advances over a contiguous
  prefix; a missing sequence number (transaction still in flight or rolled
  back) blocks advancement for a 60 s grace, then is treated as rolled
  back. Residual: a transaction that commits its journal row *later* than
  the grace window can be skipped by the live applier; it is still covered
  at activation (replay runs against a quiesced journal) unless the
  watermark had already been persisted past it — same class of residual
  window as section 1.3, revisit if real workloads show >60 s save
  transactions.

### 3.6 Pruning

Housekeeper on the active node deletes `ha_change_journal WHERE seq <=
min(applied_seq of all rows in ha_sync_state whose node is a current cluster
member)`. Fallback when the peer has been absent longer than
`JournalRetentionTime` (default 24 h): prune by `created_at` age and mark the
journal **truncated** (a flag row / metadata entry); a standby whose
watermark predates the truncation point must discard its warm state and
rebuild by restarting into a fresh standby.

### 3.7 Data collection feed (phase 4)

The active node replicates every processed DCI value to the standby over the
peer channel (`HA_CMD_DCI_DATA`, batched up to 1000 values per message,
flushed by the sender thread once per second). Each entry carries the owner
and DCI IDs, the timestamp, the raw and transformed value strings, and flags
(stored-in-history, anomaly-detected). The hook is in
`DCItem::processNewValue`, so the feed sees exactly the values the DB writer
absorbs.

The feed is **fire-and-forget** and entirely outside the correctness
machinery: no sequence numbers, no acks, no journal interaction. Any form of
backpressure (no authenticated peer, pending-batch queue full) drops values
with a counter. Correctness never depends on it — the background cache
loader at activation covers whatever the feed did not.

The standby applies each entry to its warm DCI instances
(`DCItem::feedValueFromPeer`, memory only — no transformation, thresholds,
events, or storage):

- **Raw value** (every entry): refreshes the previous raw value / timestamp
  and the anomaly flag. Without the feed these are as stale as the standby's
  start, because they load from the lazily-written `raw_dci_values` table
  and nothing re-reads it at activation — the first post-failover delta of a
  delta-calculation DCI would be computed against a base as old as the
  standby's uptime. With the feed the staleness bound is one flush interval,
  better than a plain restart.
- **Cache value** (entries flagged stored-in-history): inserted at the cache
  head, growing the cache towards its required size (the standby does not
  service the cache loader queue); once full the cache is marked loaded, so
  `reloadCache()` at activation returns without touching the database.
  Feeding only *stored* values keeps the standby cache restart-equivalent:
  identical to what a reload from the history table would produce (values
  skipped by sample-save-interval, store-changes-only, or no-retention never
  reach the history table either).

Values are discarded on the standby when no matching DCI exists (feed racing
object sync or a delete) or when the timestamp is not newer than the cache
head. Object sync's fresh-instance swap discards fed caches for objects
whose configuration changes; the feed re-warms them going forward (accepted
trade-off). Table DCIs are not fed (single last value, no multi-sample
cache).

Enabled by default; `EnableDataCollectionFeed = no` in `[CLUSTER]` turns it
off for installs that want a lean interconnect. `nxadm ha status` ("Data
feed" line) and `GET /v1/ha/status` (`dataCollectionFeed` object) expose
sent/dropped (active side) and applied/discarded (standby side) counters.

## 4. ID allocator rebase

All in-memory ID allocators are seeded from DB maxima once and incremented
in process memory; a long-running standby holds stale values. Activation
therefore re-runs every allocator seed query **before** phase 2 startup
(after winning the lease, before any subsystem can allocate).

The definitive inventory is produced by the step 0.5 audit (section 7.2).
Known members: all `IDG_*` groups in `id.cpp` (`InitIdTable`), the event ID
counter (`LoadLastEventId`), and the journal `seq` counter (section 3.2).

### 4.1 Reload of other passive-phase state

The change journal covers objects and alarms only. Everything else loaded
during passive bring-up is stale by however long the node stood by, so
activation reloads it from the database before the ID rebase: metadata cache
(`MetaDataPreLoad`), configuration cache (`ConfigReload`), script library
(`LoadScripts`), NXSL persistent storage (`LoadPersistentStorage`) and the
well-known port list (`LoadWellKnownPortList`). Reloading from the database
also picks up changes made outside the server (`nxdbmgr set`, direct SQL).

Configuration variables whose value differs from the cache are applied
through the regular change handlers (`ConfigApplyChanges`) after
`ActivateServer()` completes, since the handlers depend on subsystems
started there. The result is the same as a server that has been running
since the standby process started and had its configuration changed live.
Variables that require server restart are not applied (their values were
consumed at process start); activation logs a warning listing the changed
ones. A setting that requires server restart therefore needs both cluster
nodes restarted.

Threshold runtime state is also written outside the change journal: a DCI
threshold state transition updates `thresholds.current_state` synchronously
before its event is posted, and a table DCI threshold rewrites its
`dct_threshold_instances` rows in one transaction before its events are
posted. Last checked value and last event reach the database with object
saves. After the journal replay, activation reloads all of it
(`ReloadThresholdStates`: one query per table), giving the same threshold state
as a server restart — no duplicate activation or missed deactivation events
after takeover. Counts of consecutive matches and non-matches are kept only in
memory (a saved count could be older than the state), so counting starts from
zero, both after a failover and after a server restart. This can delay activation or
deactivation of a threshold by at most the configured sample count less one,
and cannot cause an early one. Only the last event severity/time/message
still goes through the lazy writer, so the repeat interval of an active
threshold may restart after a failover.

Anomaly detection is handled the same way. Model training updates
`items.anomaly_profile`, `anomaly_profile_timestamp` and
`anomaly_baseline_start` directly, and the drift detector writes its sums to
`raw_dci_values.anomaly_state` when an hourly bucket closes; none of this
passes through the change journal. Activation reloads profiles, baseline start
times and detector states in one query (`ReloadAnomalyProfiles`). Residuals
accumulated within the current hour are not persisted, so a failover can delay
a drift anomaly by at most one hour and cannot cause a false one.

Values read while standing by go to the database directly
(`MetaDataReadStrFromDatabase`): the journal truncation point and the
cluster secret. Modules that cache configuration in their own initialization
code are not covered.

## 5. Subsystem lifecycle contract

### 5.1 States and transitions

A process is in one of: **PASSIVE** (standby), **ACTIVE**, or standalone
(cluster mode off — passive bring-up and activation run back-to-back,
preserving today's behavior exactly). Transitions:

- PASSIVE → ACTIVE: once, via activation (section 5.2). One-way.
- ACTIVE → (anything): never in-process. Demotion, fencing, and dirty-state
  recovery all end the process incarnation (section 5.4).

Because activation happens at most once per incarnation, subsystems need an
`initPassive()` / `activate()` pair but **no deactivate / re-activate**
support.

### 5.2 Contract

`initPassive()`:

- may load state from DB and build in-memory structures;
- must NOT spawn threads that write to the DB, emit events, or produce any
  external side effect;
- whitelisted passive threads: HA manager (lease + watchdog), peer channel,
  local admin interface (nxadm), passive listeners with the restricted-role
  handler, debug console, log writer, watchdog.

`activate()`:

- called exactly once, on the HA manager thread, in defined order, only
  after: lease won → ID rebase → journal replay → alarm flush-back;
- starts the subsystem's worker threads and enables full request handling;
- must be idempotent-safe against a crash *during* activation: a crash
  mid-activation simply loses the incarnation; the peer (or this node,
  restarted) takes over from the DB state.

Module API: the existing `NXMODULE` hooks already split along this line and
no new entry points are added. `pfInitialize`, `pfLoadObjects`,
`pfLinkObjects` and `pfPostObjectLoad` run during passive bring-up on every
node and are bound by the `initPassive()` rules above; `pfServerStarted` is
the module's `activate()` and runs only on the active node after it has won
the lease. The contract is documented on the structure in `nxmodule.h`; all
in-tree modules start their listeners and senders from `pfServerStarted`.
Inventory of core subsystems and their required split: section 7.1.

### 5.3 Graceful switchover sequence (active side)

`nxadm ha switchover` is refused unless an authenticated peer is connected
and has reported consistent warm state (otherwise the switchover would turn
into an outage lasting a full restart). A plain server stop still releases
the lease without that check.

1. Stop intake: scheduler, pollers, receivers stop accepting/launching work.
2. Drain: event queue, DB writer queues, journal appends; flush modified
   objects.
3. Wait for the peer's watermark to reach the journal head (bounded wait,
   default 30 s; on timeout proceed anyway — the peer will replay).
   Implemented in `HAShutdownController` after the drains, before the lease
   release; skipped when no peer channel is connected.
4. Release the lease (section 2.4) and send the handover notification.
5. Restart into standby.

### 5.4 Demotion = restart

Any path that ends the ACTIVE role (fence, graceful switchover, operator
demote) terminates the process with a distinct exit code
(`NETXMSD_EXIT_RESTART_STANDBY`) and relies on the service manager
(systemd `Restart=`, Windows service recovery) to start it again; it comes
up in PASSIVE. Rationale: in-place teardown of a running server is
equivalent to the shutdown path anyway; one bulletproof code path beats a
half-stopped state machine. The installer/service templates must configure
automatic restart for cluster deployments.

Deployment requirements:

- **systemd**: the stock unit (`contrib/startup/systemd/netxms-server.service`)
  sets `Restart=always` with `RestartSec=5`, which covers exit code 94.
  Custom units must at minimum set `RestartForceExitStatus=94` (and must not
  list 94 in `SuccessExitStatus`). `RestartSec` of a few seconds prevents a
  tight restart loop on a node that keeps fencing (e.g. persistent DB
  connectivity flap).
- **Windows**: service recovery options must be set to "Restart the Service"
  for first/second/subsequent failures (the installer configures this for
  cluster deployments).

### 5.5 Standby-role listeners (redirection)

A standby node answers instead of timing out. Listeners started during
passive bring-up, each with a per-request role gate (`cluster mode && !(g_flags
& AF_SERVER_INITIALIZED)`):

- **Client listener** (port 4701): started before parking (the
  `WaitForServerStartupCompletion` barrier is skipped in cluster mode).
  `ClientSession::processRequest` serves protocol negotiation
  (`CMD_GET_SERVER_INFO`, `CMD_REQUEST_ENCRYPTION`) normally and answers
  everything else — including login — with `RCC_SERVER_IS_STANDBY` plus
  `VID_ACTIVE_SERVER_ADDRESS` (the lease's `holder_address`). The Java client
  library follows the redirect transparently: on `RCC_SERVER_IS_STANDBY`
  during login, `NXCSession` restarts the connection against the advertised
  address (same port), re-runs protocol negotiation and encryption setup, and
  retries the login — capped at two hops with a self-address guard, so a
  vacant lease or a stale holder address fails cleanly instead of looping.
  Every `NXCSession` consumer (management console, web service
  proxy, MCP server, reporting server) inherits the behavior; the console's
  connection-loss reconnect path re-logins through the same code, so a
  session broken by failover also follows the new active node (subject to
  the re-issued authentication token being accepted there — if not, the
  user is returned to the login dialog).
- **Web API listener**: the HTTP daemon starts during passive bring-up
  (`StartWebAPIListener`); the recurrent login-cleanup task stays
  activation-time. The router answers 503 for every route not explicitly
  marked `availableOnStandby()`. Marked routes: `/` (version info) and
  `GET /v1/ha/status` (unauthenticated health endpoint reporting
  `clusterMode`, `role`, `ready`, `term`, `activeNode`, `activeNodeAddress`,
  `leaseRemainingValidity`) — intended for load-balancer health checks.
  The same rule applies to a standalone server until its initialization is
  completed (server modules started).
- **Local admin interface** (nxadm, loopback-only): available on standby
  *without authentication* — the user database loads at activation, so
  authentication is impossible on a standby node, and HA operations
  (`ha status`) must be reachable. Trust model matches the existing
  unauthenticated `CMD_SET_DB_PASSWORD` handling on the same interface;
  normal `Server.Security.RestrictLocalConsoleAccess` rules resume once the
  node activates. Because nobody is authenticated, the standby accepts only
  commands that affect its own process: `ha`, `debug`, `down`, `exit` and
  `help`. Other console commands are rejected and script execution returns
  `RCC_SERVER_IS_STANDBY` — they can read or change shared state (objects,
  configuration, database) that only the lease holder may act on.
- **Agent tunnels**: listener stays activation-only. Agents maintain
  independent tunnels to every configured server and retry failed ones every
  `TunnelKeepaliveInterval` (30 s default); connection-refused on the standby
  *is* the redirect mechanism. Tunnel setup also hard-depends on loaded
  objects (certificate-to-node mapping), so a standby cannot serve it
  anyway.
- **Mobile device listener**: activation-only (same reasoning, negligible
  reconnect cost).

### 5.6 Role-change hooks (virtual IP)

`[CLUSTER] OnPromoteCommand` and `OnDemoteCommand` run an external command
at role transitions, primarily for managing a floating virtual IP (or a
load-balancer/DNS update) for traffic that cannot follow the NXCP redirect:
syslog, SNMP trap, and OTLP *senders* target a fixed address and have no
redirect mechanism — a VIP is the only way to keep them working across
failover. Clients, agents, and the web API work without one.

Semantics:

- **OnPromoteCommand** runs in the activation thread after the journal is
  initialized, immediately before `ActivateServer()` — the VIP comes up
  just before the node starts serving as active. Activation is not delayed
  by a slow script: the command keeps running in the background, and the
  demote hook waits up to 10 seconds for it to finish, so a quick demotion
  cannot run the demote hook before the promote hook completes.
- **OnDemoteCommand** runs on *every* path out of the ACTIVE role, at most
  once per process incarnation (`RunDemoteHook`): on fencing (before the
  process exits), at the start of a graceful switchover (before the drains,
  so new client traffic stops arriving at the demoting node), and from
  `HAShutdownController` on a plain clean shutdown of the active node —
  without this last call a normal service stop would leave the VIP assigned
  to a stopped server. It also runs when `ActivateServer()` fails after the
  promote hook ran; that path additionally raises the fence flag and hands
  the lease over before the process exits. The hook is given up to 10
  seconds to complete and is terminated after that.
- Hooks configured on a node that never held the active role never run.
  A standby node's clean shutdown runs no hooks.

The commands run as the netxmsd process user; VIP manipulation typically
needs elevated rights (e.g. `sudo ip addr add`, with a matching sudoers
entry, or a helper with CAP_NET_ADMIN). Scripts must be idempotent — the
demote hook can run when the promote hook's changes were already reverted
(node fenced before the VIP moved) and must not fail in that case.

### 5.7 Object model representation (cluster object)

The management node concept (`CheckForMgmtNode`, `g_dwMgmtNode`) identifies
"this server's own host node" by matching local interface addresses, so in
cluster mode it degrades into "whichever host is currently active": the
`NC_IS_LOCAL_MGMT` flag flips between the two host nodes on every failover
(journaled — the standby stays consistent). That per-host semantics is kept
unchanged; the cluster itself is represented one level above:

- **Auto-created cluster object.** On the active node,
  `HAUpdateServerClusterObject()` maintains a `Cluster` object for the HA
  pair, identified by the `HAClusterObjectId` metadata entry (so the
  operator can rename it freely). Created under the infrastructure service
  root on first activation; both hosts' node objects are registered as
  members. The peer's identity (node name + `NodeAddress`) travels in the
  channel HELLO; the peer's host node is found by address or created via the
  normal new-node path. Runs at activation, from the poll manager's 10-minute
  check, and immediately when a peer HELLO arrives on a running active. A
  node the operator placed into a different cluster object is left alone.
- **Stable event source.** Server-generated events (housekeeper, DB writer
  overflow, event storms, license problems, notification channel state, LDAP
  sync errors, auto-bind events, `SYS_HA_NODE_ACTIVATED`, ...) are sourced
  from `GetServerEventSourceId()`: the cluster object in cluster mode, the
  management node otherwise. One object, one alarm/event stream, regardless
  of which member is active; standalone installs see no behavior change.
  Events that describe the state of the active host itself rather than the
  service (`SYS_NETWORK_CONN_LOST` / `SYS_NETWORK_CONN_RESTORED` from the
  beacon poller) pass `clusterLevel = false` and stay on the management
  node, where node-level event correlation picks them up.
  Functional uses of the management node (default proxy selection, syslog
  loopback binding, NXSL `GetServerNode()`) keep the per-host semantics.
- **Redundancy loss is alarmable through standard means**: the standby's
  host is a regular agent-monitored member node; member down → cluster
  status degraded.
- **VIP as cluster resource (operator-configured).** Adding the virtual IP
  as a resource on the auto-created cluster object makes NetXMS track its
  owner through normal cluster status polls and emit
  `EVENT_CLUSTER_RESOURCE_MOVED` on failover — a queryable audit trail.
  Nothing is auto-configured; the VIP itself is managed by the role-change
  hooks (section 5.6).
- **`Server.HA.*` internal metrics** (management node, cluster mode only):
  `PeerChannelConnected`, `PeerWatermarkLag` (journal head minus peer
  watermark), `LeaseTerm`, `DataFeed.ValuesSent` / `ValuesDropped` /
  `ValuesApplied` / `ValuesDiscarded`. These make peer/channel health
  thresholdable — previously "standby is dead" was invisible to data
  collection. `Internal` DCIs always describe the polling server, so on the
  management node they describe the current active — the intended service
  view.

## 6. Validation plan (phase 0 acceptance)

Executed by the `tests/ha/` harness against two `ha-node-sim` instances
(real `halease.cpp` code + monotonic watchdog + fence flag + heartbeat stub +
continuous role-stamped writes into a scratch table) and PostgreSQL, with
each sim's DB traffic routed through a harness-controlled TCP proxy (pause =
partition, stall = hung query).

| # | Scenario | Pass criterion |
|---|---|---|
| 1 | kill -9 of active | standby promotes ≤ V + R + acquire time; new term |
| 2 | graceful handover | promotion without waiting for expiry; no write gap beyond drain |
| 3 | DB cut from active only, channel healthy | active fences ≤ fence_deadline; standby promotes; **channel does not delay promotion** |
| 4 | DB cut from standby only | no role change |
| 5 | channel cut, both healthy | no role change; standby marks dirty |
| 6 | SIGSTOP active > V, resume | zero role-stamped writes with the old term after the new term's first write |
| 7 | hung lease refresh (proxy stall) | treated as refresh failure; fences by deadline |
| 8 | simultaneous start ×100 | exactly one winner per term, every time |
| 9 | long transaction crossing promotion | any old-term commit lands within the documented residual window; detectable in scratch table |
| 10 | ID collision probe | allocator without rebase collides (demonstrates hazard); with rebase never |

Invariant checks run on the scratch table after every scenario: for each
term exactly one writer GUID+incarnation; term sequence strictly increasing;
no old-term write after the fence point except within the measured residual
window (which is recorded and reported).

Measured outputs feeding back into section 2.7: detection latency, promotion
latency, refresh round-trip distribution, observed residual window.

### 6.1 Measured results (2026-07-03, all 10 scenarios pass)

Environment: two sims + PostgreSQL 16 on one host, harness TCP proxies,
R = 1 s, V = 5 s, M = 3 s scaled to 1 s. Latencies match theory exactly:

| Scenario | Measured | Theory |
|---|---|---|
| Crash promotion (kill -9) | 6.0 s | V + R |
| Graceful handover (release, no channel notification yet) | 1.0 s | ≤ R |
| Self-fence on DB partition | 4.0 s | V − M |
| Self-fence on stalled connection (watchdog) | 4.0 s | V − M |
| SIGSTOP > V: peer promotion | 6–7 s into pause | V + R |
| SIGSTOP > V: stale writes after resume | 0 | 0 |
| Start race (10 rounds) | 1 winner/round, term +1/round | — |
| ID allocator without rebase | 5/5 collisions | hazard confirmed |
| ID allocator with rebase | 0 collisions | — |

Extrapolated to production defaults (R = 5 s, V = 20 s, M = 3 s): crash
failover ≈ 25 s, self-fence ≈ 17 s, graceful handover ≈ 5 s (near-instant
once the phase 2 channel handover notification exists). Two design changes
came out of validation: the fence-deadline watchdog must be a dedicated
non-DB thread (section 2.6), and activation-time allocator rebase is
demonstrably load-bearing, not defensive (section 4).

## 7. Audits (step 0.5, audited 2026-07-03)

### 7.1 Subsystem lifecycle inventory

Every call in `Initialize()` (main.cpp), classified for the phase-1 startup
split. "Passive-safe" = runs unchanged in phase 1. "Split" = the load part is
passive, the listed workers/writes move to `activate()`. "Activate-only" =
the whole call moves to phase 2.

**Passive-safe (read-only loads, no worker threads):**
`InitIdTable`, `LoadScripts`, `LoadMIBTree`, `PersistentStorageInit`,
`InitCryptography`, `InitCertificates`, `LoadTwoFactorAuthenticationMethods`,
`LoadAuthenticationTokens`, `InitEventSubsystem` (structures only — the
processor threads are `StartEventProcessor`), `LoadAlarmCategories`,
`InitIncidentManager`, `LoadGeoAreas`, `LoadNetworkDeviceDrivers`,
`ObjectsInit`, `LoadObjectCategories`, `LoadSshKeys`, `LoadActions`,
`LoadNotificationChannelDrivers`, `InitMappingTables`,
`InitUserAgentNotifications`, `LoadPhysicalLinks`,
`LoadPerfDataStorageDrivers`, `LoadWebServiceDefinitions`,
`LoadAssetManagementSchema`, `LoadObjectQueries`,
`LoadTopologyExcludedSubnets`, `LoadTrapMappings`, `InitWebAPI` (config/route
build only), `InitClientListeners` (pool + session manager; socket opens
separately), `InitMobileDeviceListeners` (pool only), `ValidateScripts`.
Caveats: `InitAuditLog` is passive except an optional external-syslog
announce (`AuditLog.External.Server`); `LoadNetXMSModules` calls module
init code that may itself misbehave — the
`NXMODULE` contract extension (section 5.2) is the fix.

**Whitelisted passive threads:** log writer, `WatchdogInit`,
`LocalAdminListenerThread` (TCP 21784 loopback), HA manager + HA watchdog,
peer channel, restricted-role client/tunnel/WebAPI listeners.

**Needs initPassive/activate split:**

| Function | Passive part | Activate part |
|---|---|---|
| `InitAlarmManager` (alarm.cpp:3020) — **split done** (`ActivateAlarmManager`) | load alarm list, seed `s_stateChangeLogRecordId` | `AlarmDbWriterThread`, `WatchdogThread` (expires alarms → events), `RootCauseUpdateThread`; re-seeds `s_stateChangeLogRecordId` |
| `LoadObjects` (objects.cpp:1422) — **split done** (`ActivateObjectStore`) | object load, module load hooks | `CacheLoadingThread`, `ApplyTemplateThread`, conditional fix-up writes (custom-attribute prune, asset/link repair, comment-macro expansion) — all mutate objects |
| `InitUsers` / `LoadUsers` — **resolved: stays activation-time.** User changes are not journaled, so a passive load would go stale by failover time; the tables are small enough that a fresh load at activation is the correct trade (same reasoning keeps alarm categories, geo areas, object categories and SSH keys at activation). | — | — |
| `LoadNotificationChannels` | channel configuration load, seed `s_notificationId` | per-channel worker threads (send externally!) + driver health check thread |
| `LoadEventForwarders` | forwarder configuration load | per-forwarder worker threads + health check thread |
| `InitAIAssistant` | function/component registration | `AI-TASKS` pool + `AITaskSchedulerThread` |
| `StartWebAPI` | listener (restricted-role handler) | full route handling + `AddUniqueRecurrentScheduledTask` write |

**Activate-only (active-node behavior; every one either writes the DB,
opens a contended ingest port, or reaches out to the network):**

| Function | Why |
|---|---|
| `StartDBWriter` | all deferred-write threads (generic, raw-data, N × idata) |
| `StartEventProcessor` | event log INSERTs, EPP execution, actions/notifications |
| `InitDataCollector` | polling engine: `ItemPoller`, `CacheLoader`, DATACOLL/THREVT pools, threshold-repeat rescheduling |
| `StartHouseKeeper` | destructive retention DELETEs (~53 write sites) |
| `StartV5DataMigration` | one-time destructive migration; single-node only |
| `CheckForMgmtNode` | can create the management node (object + DCI tables + `EVENT_NODE_ADDED`), flips `setLocalMgmtFlag` on existing nodes |
| `ImportLocalConfiguration` | inserts/updates events, templates, rules from share/templates |
| `InitializeTaskScheduler` + `AddUniqueRecurrentScheduledTask` calls | executes scheduled jobs; the Add calls INSERT system tasks |
| `StartSnmpTrapReceiver` / `StartSNMPAgent` / `StartSyslogServer` / `StartWindowsEventProcessing` / `StartOtelLogProcessing` | ingest listeners (UDP 162/161/514) + log writer threads |
| `StartPackageDeploymentManager` | **re-queues PENDING deployment jobs at startup** and pushes packages to agents — must never run passive |
| `ExecuteStartupScripts` | arbitrary NXSL with full server access |
| `CheckNodeCountRestrictions` | can unmanage nodes (persists) + reschedules hourly |
| `CALL_ALL_MODULES(pfServerStarted)` | module-defined active behavior |
| direct threads: `Syncer`, `PollManager`, `DiscoveredAddressPoller`, `BeaconPoller`, `ISCListener`, `ReportingServerConnector`, `LDAPSyncThread`, `ServerStatCollector` | pollers/writers/outbound connectors |

Resolved placement for the opportunistic fence-deadline checks (open
question 4): DB writer dequeue loops (dbwrite.cpp), event processor loop
(evproc.cpp), `ItemPoller`/DATACOLL dispatch, scheduler task launch
(schedule.cpp), notification channel worker send, alarm DB writer dequeue.

### 7.2 ID allocator inventory (activation rebase list)

Two families, both seeded from DB maxima exactly once at startup and
incremented in memory. The `FirstFree*`/`Last*` config high-water marks some
of them persist are **write-back only** — they never re-read the DB, so a
long-running standby is stale regardless; every entry below must be
re-seeded during activation (design section 4).

**A. `s_freeIdTable[]` (id.cpp, ~40 `IDG_*` groups via `CreateUniqueId`):**
objects, events, DCIs, SNMP traps, actions, thresholds, users, groups,
alarms, alarm notes, packages, object tools, scripts, agent configs, graphs,
business service tickets/checks/records, mapping tables, summary tables,
alarm categories, UA messages, rack elements, physical links, web service
definitions, object categories, geo areas, SSH keys, object queries,
maintenance journal, auth tokens, package deployment jobs, incidents (+
comments, activity), storage-class migration tasks, trusted devices,
connection history, AI saved prompts. Rebase = re-run `InitIdTable()`
(hybrid config/max entries: FirstFreeObjectId, FirstFreeDCIId,
FirstFreeAlarmId, FirstFreeDeploymentJobId — max() wins, safe).

**B. Standalone log/record counters (each with its own seed site):**

| Counter | File | Seeds from |
|---|---|---|
| `s_eventId` | events.cpp (`LoadLastEventId`) | event_log.event_id / LastEventId |
| `s_trapId` | snmptrapd.cpp (`LoadTrapId`) | snmp_trap_log.trap_id |
| `s_msgId` | syslogd.cpp | syslog.msg_id |
| `s_eventId` | winevent.cpp | win_event_log.id |
| `s_recordId` | otellog.cpp | otel_log.id |
| `s_recordId` | audit.cpp | audit_log.record_id |
| `s_logRecordId` | actions.cpp | server_action_execution_log.id |
| `s_notificationId` | notification_channel.cpp | notification_log.id |
| `s_assetChangeLogId` | asset_management.cpp | asset_change_log.record_id |
| `s_logRecordId` | cert.cpp (`InitCertificates`) | certificate_action_log.record_id |
| `s_stateChangeLogRecordId` | alarm.cpp (`LoadAlarms`) | alarm_state_changes.record_id |
| `s_taskId` | schedule.cpp (`InitializeTaskScheduler`) | scheduled_tasks.id |
| `s_logRecordId` | ai_tasks.cpp | ai_task_execution_log.record_id |
| journal `seq` | halease/journal (section 3.2) | ha_change_journal.seq |

**Defect found by the audit:** AI task IDs (`s_taskId`, ai_tasks.cpp) are
seeded purely from the `AITask.LastTaskId` config value with **no max()
backstop** — stale even across a plain crash, not just HA. Phase 1 adds the
max() backstop when implementing the rebase.

Immune (query max() on demand, no in-memory counter): config repository IDs
(market.cpp), agent config sequence numbers (session.cpp), log-view record
bounds (loghandle.cpp). Ephemeral runtime counters (tunnel IDs, agent
connection IDs) reset per process by design.

Implementation shape (as built): `InitIdTable()` is idempotent
(`max(current, database maximum)` per group, re-reads the last event ID) and
is simply re-run by the activation thread; the certificate action log
counter, the only standalone counter seeded during passive bring-up, has an
explicit reseed call next to it. Every other standalone counter is seeded by
its subsystem's start function inside `ActivateServer()`, so it is seeded
for the first time at activation. Consequence for maintenance: a `Start*` /
`Load*` function that seeds a counter must not be moved into passive
bring-up without adding a reseed to the activation thread.

Record ID gap: counters for tables written by lazy or batched writers
(event log, audit log, syslog, SNMP trap log, Windows event log,
OpenTelemetry log, notification log, alarm state changes, alarms, the
change journal sequence, and the IDG groups for append-only logs) start at
database maximum + `HAGetRecordIdGap()`, twice
`DBWriter.MaxRecordsPerTransaction`, which covers one in-flight transaction
per writer of the predecessor (section 1.3).

## 8. Open questions

1. DB2 epoch-seconds expression — finalize during 0.2 (or drop DB2 from
   supported cluster syntaxes if testing is impractical).
2. MSSQL: `DATEDIFF_BIG` requires SQL Server 2016+; confirm this is within
   the supported floor, otherwise fall back to a 2038-limited `DATEDIFF`
   with a documented cap.
3. Whether journal writes for object saves can always share the save
   transaction on every syntax (autocommit paths in `Syncer`), or whether a
   write-journal-first ordering is needed as fallback.
4. ~~Exact placement of opportunistic fence-deadline checks (section 2.6)~~
   — resolved by the 7.1 audit: DB writer dequeue, event processor loop,
   poller dispatch, scheduler task launch, notification send, alarm writer
   dequeue.
