# nxdbmgr — NetXMS database manager

A database schema change is almost never a single-branch edit. NetXMS maintains several release branches, each with its own schema major version, and a change committed to one branch normally has to be replicated into every newer branch under a version guard — otherwise upgrades from the older branch either fail ("Unable to find upgrade procedure for version X.Y") or apply the change twice.

Before writing an upgrade procedure, confirm with the user which branches the change must land on. If they ask for master only, point out that stable branches will not get the change.

The `netxms-db-backport` skill, when installed, is the authoritative procedure; this file is the condensed version. Schema editing rules are in [sql/CLAUDE.md](../../../../sql/CLAUDE.md).

## `nxdbmgr check`

Stages in `check.cpp` run from the `s_checkStages[]` array. `IsCheckAborted()` is the single abort rule. It combines `IsCheckFailed()`, which compares libnxdb's failed query counter (`DBGetPerfCounters()`) with its value when the check transaction started, plus `s_uncountedFailure` for failures the counter does not see (`DBIsTableExist` returning failure, `DBGetTableList` returning `nullptr`, `CheckModuleSchemas()` returning false), and `IsCheckStopped()`: with `-E` (fail on fix mode) libnxdbmgr answers "No" to every confirmation without asking, and the check stops once `g_dbCheckErrors` is non-zero. Once it is true no later stage starts and the check transaction rolls back (a failed statement poisons a PostgreSQL transaction, and elsewhere a stage that lost a query works on incomplete data). Loops inside a stage test it too, and a stage whose later steps act on the result of an earlier query (`CheckDataTables` drops tables not in the target list) must return when it is set. Stages in the transaction must not issue DDL: on MySQL and Oracle DDL commits the open transaction implicitly (MySQL then stays in autocommit), so fixes made before it could no longer be rolled back. `CheckDataTables`, the only stage that creates and drops tables, is therefore not in `s_checkStages[]`; `CheckDatabase()` runs it after the transaction is committed or rolled back, each statement confirmed individually and effective immediately. `CheckSelect()` / `CheckQuery()` issue nothing once the check is aborted. Automatic reconnect is off for the check transaction, since a reconnect continues outside it without counting a failure. Stage status lines are not changed by an abort: the final result is what counts. `nxdbmgr check` exits with 1 when the check is aborted or errors are left unfixed (report-only findings included), so a script can run it with stdin closed (every prompt answered "Skip") and get the full report with a meaningful exit code. Most referential checks are entries of `s_orphanRelations[]` (stage group, plain-language description used in prompts, child table.column, parent source or subquery, fix: delete row / reset to zero / report only, whether zero means "not set"); the entries run under five operator-facing stages (membership parents before the node linkage check, object, data collection, event processing policy, report-only references) and every prompt carries the description first and the table.column in parentheses. To cover a new table add an entry there, in dependency order (parents before their dependents), and inject one defect for it into `tests/nxdbmgr-check/inject-defects.sql`. An "All" / "Skip" answer to `GetYesNoEx()` holds until the end of the stage, so a stage that asks more than one kind of question must keep them apart: run one pass per kind with `ResetBulkYesNo()` between the passes (`CheckNodes`, `CheckDataTables`), or, when each row is sorted into a kind by per-row queries, give each kind its own `BulkAnswer` and use the `GetYesNoEx(BulkAnswer&, ...)` overload (`CheckTemplateToTargetMapping`, `CheckAssetNodeLinks`). Hand-written stages cover polymorphic or coupled cases (class coverage, duplicate IDs/GUIDs, container cycles, template bindings, peer and path-check pairs, event codes, EPP last-entry guard).

## Testing `nxdbmgr check`

`tests/nxdbmgr-check/run.sh` (manual, not in the build) initializes a scratch database (SQLite by
default, `-d pgsql -U <dba user>` creates and drops a `nxdbmgr_check_<random>` database), applies
`baseline.sql`, injects `inject-defects.sql`, runs a `-E` check that must stop at the first error
with exit code 1, change nothing and leave the database unlocked (`assert-after-stop.sql`), runs a
forced check and verifies the output against
`expected-first-run.txt` / `unexpected-first-run.txt` and the database state through
`assert-after-first-run.sql`, then removes report-only defects with `cleanup-report-only.sql` and
requires a clean `-E` check plus `assert-after-cleanup.sql`. Finally it applies
`inject-bulk-answer.sql` and runs a check that is not forced, with answers fed on stdin, to verify that
"All" to one kind of prompt does not answer another kind (`assert-after-bulk-answer.sql`); a
fixture that adds prompts to that run must also add answers to the `run_interactive_check` call. Every new check needs an injected
defect, a fragment of its message, a state assertion, and a "must not be reported" fixture where a
false positive is plausible. Fixture rules forced by `ExecSQLBatch`: comments are `/* ... */` only
and may not contain `;` or `'`; one statement per `;`; an assertion is
`INSERT INTO nxdbmgr_check_assert (id) SELECT CASE WHEN (<condition>) THEN <unique id> ELSE 0 END FROM nxdbmgr_check_assert WHERE id=0`
(a false condition inserts the duplicate key 0 and fails the batch). Injected IDs use the 999xxx
range, baseline objects 990xxx.

## Schema versioning model

Schema version is `major.minor`, stored in the `metadata` table (`SchemaVersionMajor`, `SchemaVersionMinor`). The version the code expects is compiled in from `include/netxmsdb.h`. The values below and in the next paragraphs are an example from stable-7.0 (major 70, older major 62); read the real ones from the file on your branch:

```cpp
#define DB_LEGACY_SCHEMA_VERSION       700     // frozen pre-2.1 single-number version; never touch
#define DB_SCHEMA_VERSION_MAJOR        70      // this branch's current major
#define DB_SCHEMA_VERSION_MINOR        9       // this branch's chain tip
#define DB_SCHEMA_VERSION_V70_MINOR    DB_SCHEMA_VERSION_MINOR   // alias, CURRENT major only
```

Each major version has a chain file `upgrade_v<major>.cpp` holding `H_UpgradeFromV<n>` procedures (each moves `<major>.<n>` to the next version) and a descending `s_dbUpgradeMap[]` of `{ minor, nextMajor, nextMinor, proc }`.

For the branch's **own** major, the driver loop is bounded — `while ((major == 70) && (minor < DB_SCHEMA_VERSION_V70_MINOR))`. For every **older** major, the same file on this branch has an unbounded loop `while (major == 62)` plus a jump procedure at the top of the map whose entire body is `CHK_EXEC(SetMajorSchemaVersion(70, 0));`.

`SetMajorSchemaVersion(next, 0)` records where the old chain ended as `metadata` entry `SchemaVersionLevel.<oldMajor>`. That marker is how a database remembers which backported fixes it already received before it jumped to a newer major. `GetSchemaLevelForMajorVersion(M)` reads it; if it is absent but a marker for a *newer* major exists, it returns `INT_MAX` (database was initialized fresh on a newer version, so the change is already in the baseline schema), otherwise `-1`.

**Core invariant:** a change is keyed by `(originMajor, originLevel)` — the `major.minor` it got on the **oldest** branch that received it. Newer branches apply it under a guard on that key and set the key when done.

## Adding an upgrade procedure

### On the origin (oldest) branch — plain procedure

At the top of `upgrade_v<M>.cpp`, with `L = current tip + 1`:

```cpp
/**
 * Upgrade from 62.33 to 62.34
 */
static bool H_UpgradeFromV33()
{
   CHK_EXEC(SQLQuery(L"ALTER TABLE package_deployment_jobs ADD retry_count integer"));
   CHK_EXEC(SetMinorSchemaVersion(34));
   return true;
}
```

Add the map entry at the top (`{ 33, 62, 34, H_UpgradeFromV33 },`) and bump `DB_SCHEMA_VERSION_MINOR` in `include/netxmsdb.h`.

### On every newer branch — two edits

**(a) Replicate the origin chain extension.** In this branch's copy of `upgrade_v<originMajor>.cpp`: rename the jump procedure from `H_UpgradeFromV<L-1>` to `H_UpgradeFromV<L>`, insert the new step procedure with a body **identical** to the origin branch's, and make the top of the map read:

```cpp
   { 34, 70, 0,  H_UpgradeFromV34 },   // jump to next major, renamed
   { 33, 62, 34, H_UpgradeFromV33 },   // new step, body copied verbatim
```

No `netxmsdb.h` change for this — that file only ever describes the branch's own current major. Never add `V*_MINOR` constants for other majors.

**(b) Add a guarded procedure to this branch's own chain.** In `upgrade_v<ownMajor>.cpp`, with `K = own tip + 1`:

```cpp
/**
 * Upgrade from 70.8 to 70.9
 */
static bool H_UpgradeFromV8()
{
   if (GetSchemaLevelForMajorVersion(62) < 34)
   {
      CHK_EXEC(SQLQuery(L"ALTER TABLE package_deployment_jobs ADD retry_count integer"));
      CHK_EXEC(SetSchemaLevelForMajorVersion(62, 34));
   }
   CHK_EXEC(SetMinorSchemaVersion(9));
   return true;
}
```

`SetSchemaLevelForMajorVersion` goes **inside** the guard, `SetMinorSchemaVersion` **outside** (it must always run). Bump `DB_SCHEMA_VERSION_MINOR` on this branch.

This covers every upgrade path: a database below `62.34` gets the change while walking the old chain (the guard in (b) then sees the level and skips); a database already past the jump has no/low `SchemaVersionLevel.62` and gets it from the guarded procedure; a fresh install on a newer version resolves to `INT_MAX` and skips.

### Fresh-install baseline — on every branch that gets the change

Upgrade procedures only serve existing databases. Mirror the change into the matching `sql/` file:

| Change | File |
|---|---|
| Table / index / column | `sql/schema.in` |
| Config parameter | `sql/setup.in` (keep alphabetical order) |
| Event template | `sql/events.in` |
| Metadata entry | `sql/metadata.in` |
| Library script | `sql/scripts.in` |
| SNMP trap mapping | `sql/traps.in` |

### Retrofit — change already shipped unguarded on a newer branch

Common when a fix lands on master first and the backport decision comes later. Wrap the already-shipped procedure's body in the `GetSchemaLevelForMajorVersion` guard and add `SetSchemaLevelForMajorVersion` — editing in place is safe, since databases past that minor never re-run it. Then do step (a). Do **not** bump the minor: it was consumed when the procedure first shipped.

## Branch discovery

Never assume the branch layout or the version numbers. Stable branches are checked out as sibling worktrees:

```bash
git worktree list
for d in ../netxms-*; do printf "%-16s " $d; grep -h "define DB_SCHEMA_VERSION_MAJOR\|define DB_SCHEMA_VERSION_MINOR" $d/include/netxmsdb.h | tr -s ' ' | cut -d' ' -f3 | paste -sd. -; done
```

A newer branch may already have reserved the next minor of an older chain (master's `upgrade_v62.cpp` can contain a 62.34 step before stable-6.2 has committed it). Before allocating a minor, check the top of that major's chain file on **every** newer branch and reuse the reserved number if it is the same change, or take the next free number above all copies.

One commit per branch. Branches are independent — never merge stable branches into each other or into master.

## Writing procedure bodies

- Wrap every statement in `CHK_EXEC(...)` — it creates a savepoint and rolls back to it on failure. The whole procedure runs inside a transaction managed by the driver.
- Use an existing helper rather than raw SQL where one exists. From `nxdbmgr_tools.h`: `CreateTable`, `CreateConfigParam`, `CreateEventTemplate`, `CreateLibraryScript`, `GenerateGUID`, `IsIndexExists`, `SQLQuery`, `SQLQueryFormatted`, `SQLSelect`. From libnxdb (`include/nxdbapi.h`), for portable column changes: `DBSetNotNullConstraint`, `DBRenameColumn`, `DBResizeColumn`, `DBDropColumn` — all take `g_dbHandle` as first argument. `CreateTable` understands the `$SQL:TEXT` / `$SQL:INT64` type placeholders that keep DDL portable across the supported databases.
- Bodies must be byte-identical across branches (except the trailing `SetMinorSchemaVersion` and the guard wrapper). Copy verbatim; do not "improve" one copy.
- Be defensive against pre-existing state — e.g. check `IsIndexExists` before `CREATE INDEX`. On PostgreSQL a failed statement poisons the entire upgrade transaction.
- A helper needed by procedures in more than one chain file goes into `../libnxdbmgr/upgrade.cpp` with `LIBNXDBMGR_EXPORTABLE` and a declaration in `src/server/include/nxdbmgr_tools.h`.
- Long data conversions that should not block the upgrade go through `RegisterOnlineUpgrade()` in `upgrade_online.cpp`; check `IsOnlineUpgradePending()` if a new step depends on one.
- OpenSSL is a common dependency and may be used directly in upgrade procedures (`d2i_*` / `i2d_*`, EVP, …). Include `<nxcrypto.h>` plus the specific `<openssl/...>` header; configure already puts `-lssl -lcrypto` into global `LIBS`, so no `Makefile.am` change is needed. Do not hand-roll DER/ASN.1 or crypto to avoid the dependency.

## Upgrade conventions

- **Backfill instead of DEFAULT.** Since columns have no `DEFAULT`, add a new column as nullable, `UPDATE` it to backfill, then apply `NOT NULL` via the upgrade helpers — don't rely on a default value.
- **Fail hard on a missing external prerequisite.** When a step depends on something outside the SQL (TimescaleDB extension/version, an OS feature, an optional runtime), log a clear error and `return false` *before* `SetMinorSchemaVersion(...)`. Never warn-and-continue: bumping the version while leaving CAGGs/hypertables/etc. uncreated leaves the database in an inconsistent state. The `MajorSchemaUpgrade_VNN` driver rolls back the transaction so re-runs work after the admin fixes the dependency.
- **Freeze helpers used by historical upgrades.** A historical upgrade must always emit the exact schema it emitted the day it was written. When refactoring a helper that older `upgrade_v*.cpp` procedures call (DDL emitters like `CreateIDataTable`/`CreateTDataTable`, metadata writers, anything schema-sensitive), fork a file-local `*_V<major>` copy preserving the old behavior and point the historical call sites at it. Precedent: `CreateTDataTable_preV281`.
- **Adding EPP rules needs no existence check.** Upgrades run from a known prior version, so a rule being added is guaranteed not to exist — just call `NextFreeEPPruleID()` and insert; don't `SELECT` by GUID first.
- **Fix unreleased upgrades in place.** When a bug is found in an upgrade procedure whose schema version has not shipped in a production release, edit the original `H_UpgradeFromVxx` (and its helpers) directly. Do not add a new upgrade step to convert data produced by the buggy version — only dev/tester databases ran it, and a conversion step is permanent chain surface area added just for them.
- **Empty-string filters on TEXT/CLOB columns must branch on `g_dbSyntax`.** Oracle maps `SQL_TEXT` to CLOB, which does not support `<>` comparison (`ORA-00932`), and stores empty strings as NULL — so use `WHERE col IS NOT NULL` for `DB_SYNTAX_ORACLE` and `WHERE col IS NOT NULL AND col<>''` for everything else (on other databases empty string is a real value, so the `<>''` filter must stay).

## Dropping old upgrade chains

Upgrade chains for very old versions are not kept forever; drop them with a stepping-stone release (first done in #3203 for pre-2.1 schemas, stepping stone NetXMS 6.1):

1. Pick the last release that ships the full old chain.
2. In `nxdbmgr upgrade`, add a pre-check that detects the old major schema version and stops with an error telling the user to install that release, run `nxdbmgr upgrade` there, and then continue. Name the stepping-stone version explicitly; "the previous release" stops being true with the next release.
3. Delete the `upgrade_v<N>.cpp` file, its entry in the dispatch table in `upgrade.cpp`, and helper files whose only callers were in it (removing `upgrade_v0.cpp` orphaned `reindex.cpp`).
4. Update `Makefile.am` (and `Makefile.w32`).

## Verification checklist

1. Every `SetMinorSchemaVersion(n)` argument matches its own procedure's target minor **in that file**. Copying a procedure from another branch and keeping the source branch's minor is the classic backport bug. Eyeball that each `Upgrade from X.Y to X.Z` comment matches `SetMinorSchemaVersion(Z)`.
2. The guard key is the **origin** branch's `(major, level)` everywhere, and identical on all branches.
3. On each newer branch, the jump procedure is renamed and the map's top two entries are correct.
4. `DB_SCHEMA_VERSION_MINOR` bumped by exactly one on every edited branch, and only for that branch's own major. A missed bump means the new procedure compiles but **silently never runs** (it is outside the loop bound), and `nxdbmgr upgrade` still reports success — while netxmsd, which requires the DB version to *exactly equal* the compiled-in version, refuses to start. Cross-check: `DB_SCHEMA_VERSION_MINOR` equals the highest `SetMinorSchemaVersion()` argument in the branch's own chain file.
5. `sql/*.in` baseline updated on every edited branch.
6. Build in each worktree: `make -C src/server/tools/nxdbmgr`.
7. If practical, test both paths against a scratch database: upgrade from a dump below the origin level (change applied once, via the plain procedure), and from one past the major jump (applied once, via the guard).
