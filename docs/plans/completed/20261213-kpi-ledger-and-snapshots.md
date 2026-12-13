# KPI engine increment 4: energy attribute ledger, qualification, annual snapshots (issue #4235)

## Overview

After this change the server stores the contracted energy attributes of a facility (PPA, guarantees of origin, on-site adjustments) in an append-only ledger, qualifies them under the definition set, feeds the qualifying volumes into window derivation (REF and LEEF become correct for facilities with contracted supply), and freezes the annual result of a reporting year into an insert-only snapshot with a supersede chain.

Layers: server core (`src/server/core/kpi_*.cpp`, `nms_core.h`), database schema and upgrade, nxdbmgr `check`, events, server console, tests. No NXCP, Java client, nxmc, WebAPI or NXSL change (increment 5).

Branch: master only (KPI engine exists only on master; `git worktree list` shows no stable worktree with it). Schema 71.41 to 71.42.

## State of the code against the issue text

The issue says the interfaces of #3902 "already declare" the ledger types. In the tree only part of that exists:

| Named in the issue | In the tree |
|---|---|
| `LedgerTotals` | yes (`nms_core.h`), consumed by `ComposeEed2026()` |
| `KpiWindow::ledgerEntryIds` | yes, always empty |
| `DataPoint::ledgerKind` | yes, as text (`L"PPA"`, `L"GOO"`) |
| `LedgerEntry`, `LedgerQualification` | no |
| `RegulatoryDefinitionSet::qualify()` | no (not even a stub) |
| `FacilityDeclarations` type | no; there is `std::vector<FacilityDeclaration>` from `LoadFacilityDeclarations()` |

So these are new declarations in this change, not replacements of stubs. `DeriveKpiWindow()` passes `LedgerTotals()` (all zero) today; that line is what step 4 replaces.

## Decisions

Fixed by the issue or by existing code:

- **Naming and placement.** Tables `kpi_ledger_entries`, `kpi_annual_snapshots` in `sql/schema.in`; code in new files `kpi_ledger.cpp` (store, totals), `kpi_qualify.cpp` (rules of `EED-2026`, next to `kpi_compose.cpp`), `kpi_snapshot.cpp` (bundle, freeze, read); console in `kpi_console.cpp`; declarations in `nms_core.h` after `LedgerTotals`.
- **ID allocation** as `kpi_proxy_declarations`: `max(id)+1` under a file-level mutex, insert and `superseded_by` update in one transaction, the update guarded by `superseded_by=0`. No new `IDG_*` generator (the design document proposed one; the KPI code does not use them).
- **Enums in `char(1)`** store ASCII digits (`sql/CLAUDE.md`): kind `'0'` PPA, `'1'` guarantee of origin, `'2'` on-site adjustment; energy type `'0'` renewable, `'1'` nuclear.
- **Snapshot content is an opaque UTF-8 blob**: `char*` in memory, `DBGetFieldUTF8`, bind as `DB_CTYPE_UTF8_STRING`, written with `json_dumps(JSON_SORT_KEYS | JSON_COMPACT)` so the same inputs give the same text.
- **No new access right in this increment.** The functions take `ClientSession*` for audit only, as `AddProxyDeclaration()` does; the console passes `nullptr`. Rights are checked by the session and WebAPI handlers, which are increment 5. Open point 5 therefore does not block this change.
- **Scheduled task registration is at server start** (`RegisterSchedulerTaskHandler` + `AddUniqueRecurrentScheduledTask` in `main.cpp`, as `System.KPIEngineCycle`). The issue lists it under the upgrade step; the upgrade step needs no SQL for it.
- **nxdbmgr `export`, `migrate`** take every table of `schema.in` through the generated `tables.cpp`; nothing to add. "Excluded from cleanup" means: no entry in the log table lists of `nxdbmgr.cpp`, no housekeeper code, no `DELETE` in `Facility::deleteFromDatabase()`, and `OrphanFix::ReportOnly` in `check`.

Deviations from the signatures in the issue (each for a `CLAUDE.md` design rule):

- `SupersedeKpiLedgerEntry(uint32_t id, const LedgerEntry& entry, ClientSession *session, uint32_t *newId)` without the `Facility&` argument: the entry knows its facility, as in `SupersedeProxyDeclaration()`. The console command `kpi ledger supersede <id>` has no facility argument either.
- `LoadKpiLedgerEntries(facilityId, &entries)` (all entries, superseded included, for `kpi ledger list` and for the staleness check) in addition to `ReadKpiLedgerEntries()` (current entries overlapping a range).
- `qualify(const LedgerEntry&, int reportYear, const std::vector<FacilityDeclaration>&)`: the existing vector in place of a new `FacilityDeclarations` type. The function is pure (no database), so it is testable in `test-libnxcore`.
- `DataPoint` gets `int16_t ledgerQuantity` (the `RegQuantity` the data point reports, -1 for slot data points). `ledgerKind` text cannot tell `E_RES_PPA` from `E_NUC_PPA`, and the gap map has to say whether a qualifying entry is present for each.

## Open design points as settled

The proposals below were confirmed by the user on 2026-12-13 and are implemented as written. Point 1 was confirmed as proposed; the `_NC` rule and the matching rules were not checked against the text of the regulation by anyone in this change.

**1. Ledger columns and rules of `EED-2026`.**

```
kpi_ledger_entries
   id                  integer       not null
   facility_id         integer       not null
   kind                char(1)       not null   '0' PPA, '1' guarantee of origin, '2' on-site adjustment
   energy_type         char(1)       not null   '0' renewable, '1' nuclear
   quantity            SQL_DOUBLE    not null   kWh
   period_from         integer       not null   first facility-local day covered (YYYYMMDD)
   period_to           integer       not null   last day covered, inclusive
   asset_commissioned  integer       not null   commissioning day of production asset; 0 = not stated
   production_from     integer       not null   guarantee of origin: first day of production period; 0 = not stated
   production_to       integer       not null
   external_ref        varchar(127)  null       certificate or contract number
   justification       varchar(1023) not null
   created_by          integer       not null
   created_at          SQL_INT64     not null
   superseded_by       integer       not null   0 = current
   PRIMARY KEY(id)
```

No index (a facility has tens of entries per year; `kpi_proxy_declarations` has none). An entry is withdrawn by superseding it with quantity 0.

Rules, with reason codes (`LedgerReason`, numeric values stored in snapshots and never changed):

| Rule | Result |
|---|---|
| Period does not overlap the report year | not qualifying, `OUTSIDE_REPORT_YEAR` |
| Period partly in the report year | qualifies for `quantity × days in year / days of period`, `PERIOD_PARTLY_OUTSIDE` |
| PPA | `ERES_PPA` or `ENUC_PPA` |
| Guarantee of origin | `ERES_GOO` or `ENUC_GOO`, if temporal matching holds (below) |
| On-site adjustment | renewable into `ERES_OS`, nuclear into `ENUC_OS`; adds generation on site that slot `eed.res_os` does not see. Never `_NC`. Quantity is >= 0, so it cannot deduct |
| `asset_commissioned` not earlier than January 1 of `reportYear - ncMaxAssetAgeYears` | PPA or guarantee of origin also counts into the `_NC` quantity |
| `asset_commissioned` not stated | base quantity only, `ASSET_AGE_UNKNOWN` (informational) |

Temporal matching of a guarantee of origin by `goGranularity` in force on December 31 of the report year: the covered period and the production period must lie in the same unit of the granularity (`ANNUAL`: one calendar year; `MONTHLY`: one calendar month; `DAILY` and `HOURLY`: one day, since the ledger has day resolution and hourly matching is done by the operator before the entry is made). Otherwise not qualifying: `GRANULARITY_NOT_DECLARED`, `PRODUCTION_PERIOD_MISSING`, `PERIOD_EXCEEDS_GRANULARITY`, `PRODUCTION_PERIOD_MISMATCH`.

Not checked: that qualifying volume does not exceed consumption of the matching unit (REF is capped at 1 on the year; LEEF is not capped, `capLeef=false`), and double counting between a PPA and its own guarantees of origin (duplicate `external_ref`). I could not check the `_NC` definition and the matching rules against the text of the regulation and the rating scheme; the table above is derived from `ncMaxAssetAgeYears`, `goGranularity` and the composition formulas in the tree. **This is the point where a wrong guess costs most.**

**2. Windows shorter than an entry: pro-rata by days.** Qualification is per report year. For a window, each entry contributes, for each report year the window touches, `qualifying volume of that year × days(entry ∩ year ∩ window) / days(entry ∩ year)`. A window equal to the calendar year gets exactly the yearly qualifying volume, so snapshot and `kpi derive` of the same year agree; a month gets its share, so REF and LEEF stay usable on dashboards. The alternative (ledger quantities undefined outside full years) makes REF and LEEF undefined for every window except the year.

**3. Reporting year is the facility-local calendar year.** No per-facility anchor, no column for it. `IsClassWindow()` and the clip day logic already assume calendar years.

**4. Correction after a freeze: gap map only, no event.** Snapshot status gets `stale: true` when, for that year, a daily record has `computed_at > frozen_at`, a ledger entry overlapping the year was created after `frozen_at` (a supersede creates one), or a declaration with `effective_from` not after December 31 was created after `frozen_at`. `RecomputeKpiDays()` does not write a day whose result did not change, so `computed_at` moves only on a real change. The automatic task never supersedes.

**5. Access right for supersede: decided in increment 5** (see Decisions). The design document names `SYSTEM_ACCESS_GDC_MANAGE`; the issue names MODIFY on the facility.

**6. New: time of the automatic freeze.** As specified, version 1 of year Y is frozen when December 31 settles, about `settlementLag` days into January. Guarantees of origin for Y are normally cancelled weeks or months later, so for a facility with such supply version 1 will lack them and every year will need a manual supersede. Options: keep as specified (the plan below does); or delay the automatic freeze by a per-facility or server-wide number of days. A delay is one config variable and one comparison in task 4; it does not touch the schema.

## Design

### Types (`nms_core.h`)

```cpp
enum class LedgerEntryKind : char { PPA = '0', GOO = '1', OS_ADJ = '2' };
enum class LedgerEnergyType : char { RENEWABLE = '0', NUCLEAR = '1' };

struct LedgerEntry            // kpi_ledger_entries
{
   uint32_t id;
   uint32_t facilityId;
   LedgerEntryKind kind;
   LedgerEnergyType energyType;
   double quantity;           // kWh
   int32_t periodFrom, periodTo;
   int32_t assetCommissioned; // 0 = not stated
   int32_t productionFrom, productionTo;
   wchar_t externalRef[128];
   wchar_t justification[1024];
   uint32_t createdBy;
   time_t createdAt;
   uint32_t supersededBy;
};

struct LedgerQualification
{
   int16_t quantity;          // RegQuantity fed by the entry (base quantity); -1 if entry does not qualify
   bool newCapacity;          // entry also feeds the _NC quantity
   double volume;             // qualifying volume in the report year, kWh
   LedgerReason reason;       // NONE if entry qualifies in full
};

struct LedgerContribution     // one per entry and report year touched by the window
{
   LedgerEntry entry;
   int32_t reportYear;
   LedgerQualification qualification;
   double windowVolume;       // part of qualification.volume that falls into the window
};
```

`KpiWindow` gets `std::vector<LedgerContribution> ledger` (every entry considered, also non-qualifying); `ledgerEntryIds` keeps the IDs with `windowVolume > 0`. `RegulatoryDefinitionSet` gets pure virtual `qualify()`.

### Derivation

`DeriveKpiWindow()` step 4: `ReadKpiLedgerEntries()` for the clipped window, `LoadFacilityDeclarations()`, then pure `SumLedgerEntries(entries, declarations, set, dayFrom, dayTo, &totals, &contributions)` in `kpi_ledger.cpp`. `DeriveKpiWindowFromRecords()` keeps its signature (it takes `LedgerTotals`), so the 40 existing unit test calls do not change. One set qualifies all years of the window, as one set composes the whole window today. `AddDaysToKpiDay()` / the static `DayNumber()` of `kpi_derive.cpp` give day counts; `DayNumber()` becomes non-static for `kpi_ledger.cpp`.

### Snapshots

```
kpi_annual_snapshots
   id integer not null, facility_id integer not null, reporting_year integer not null,
   version integer not null, supersedes integer not null, set_id varchar(31) not null,
   set_version varchar(31) not null, frozen_at SQL_INT64 not null, frozen_by integer not null,
   reason varchar(1023) null, content SQL_TEXT not null,
   PRIMARY KEY(id), UNIQUE(facility_id,reporting_year,version)
```

`FreezeKpiSnapshot(facility, year, reason, session, &id)`:

1. Under the engine lock (`s_engineLock` of `kpi_engine.cpp` becomes visible to `kpi_snapshot.cpp`), so that a freeze never reads a year in the middle of `RecomputeKpiDays()`, and versions are allocated serially.
2. Clip day by the declaration in force on December 31: `-1` (design) or later than December 31 gives `RCC_INCOMPATIBLE_OPERATION`.
3. Precondition: every day from `max(January 1, clip day)` to December 31 has records in state `SETTLED` (`ReadKpiDayStates()`); otherwise `RCC_INCOMPATIBLE_OPERATION`, and `GetKpiSnapshotStatus()` reports the first unsettled day.
4. Existing versions of the year: none gives version 1, `supersedes` 0; otherwise version n+1, `supersedes` = ID of version n, and an empty reason gives `RCC_INVALID_ARGUMENT`.
5. Build content, insert, audit (`AUDIT_OBJECTS`, facility as object, old value = header of superseded snapshot, new value = header of the new one, not the content), post `SYS_KPI_SNAPSHOT_FROZEN` or `SYS_KPI_SNAPSHOT_SUPERSEDED`.

Content (`"format": 1`), self-contained: facility ID, name and time zone rule; report year, first and last day; definition set ID, version and parameters; the `KpiWindow` of the year (component totals, quantities, KPIs with bounds, classes, EIT basis and conformance); `days[]` with state, input digest, method registry ID and per-component quality, value, bounds, completeness; `methods[]` with ID, method ID, version, tier and coverage level of every registry row the days refer to (read from `kpi_methods`; there is no lookup by registry ID today, the snapshot code reads the rows directly); effective metering profile from `ResolveFacilityBindings()`; declarations in effect during the year; proxy declarations in force on any day of the year; `ledger[]` = the `LedgerContribution` list. Per-day values are included in addition to the items the issue lists: `Facility::deleteFromDatabase()` deletes daily records, and the snapshot is what remains.

The metering profile is not versioned, so the snapshot holds the profile at freeze time, not the profile during the year. The content says so (`"profileAsOf": <frozen_at>`).

Automatic freeze: `FreezeDueKpiSnapshots()` behind task `System.KPISnapshotFreeze`, hourly at minute 45 (the engine cycle runs at 15). For each facility: years whose December 31 is `SETTLED` and that have no snapshot; `FreezeKpiSnapshot()` with `nullptr` reason and session. A blocked year is logged at debug level 5 and tried again on the next run.

Declarations: `SetFacilityDeclaration()` returns `RCC_INCOMPATIBLE_OPERATION` instead of running its `UPDATE` branch when the row is in effect in a frozen year, that is when a snapshot of the facility exists for a year Y with `effective_from <= Y1231` and no later row of the key effective on or before `Y0101`. A new row with another day is still accepted.

### Gap map

`BuildGapMap()` gets `"ledger"` (contributions for the window of the map), `"snapshots"` (per report year touched: `status` `NONE` / `FROZEN` / `BLOCKED`, `version`, `frozenAt`, `stale`, `firstUnsettledDay`), and `DataPointsToJson()` sets `satisfied` for ledger data points from `ledgerQuantity`. Reason and status names are symbolic strings.

### Console

Seven functions in `kpi_console.cpp`, dispatched from `HandleKpiCommand()` under `LEDGER` and `SNAPSHOT` like `PROXY`: `ShowLedger`, `AddLedgerEntry`, `SupersedeLedgerEntry`, `ShowLedgerQualification`, `ShowSnapshots`, `ShowSnapshot`, `FreezeSnapshot`. `<attributes>` are `asset=<day>`, `production=<from-day>-<to-day>`, `ref=<text without spaces>`, parsed as `expected=` and `level=` of `profile set`. Help text in `HandleKpiCommand()` and in `console.cpp`.

## Verification

1. `make -j$(nproc)` with `--with-sqlite --with-server --with-agent --with-tests --enable-debug`; no new warnings in `kpi_*.cpp`.
2. `./tests/suite/netxms-test-suite`: new `test-libnxcore` and `test-server` cases pass, existing KPI cases unchanged (see memory note on the ASan build and running `test-server` under a pty).
3. `tests/nxdbmgr-check/run.sh` passes with the two new report-only defects.
4. Upgrade path: database at 71.41 upgraded by `nxdbmgr upgrade`, then `nxdbmgr check` clean; fresh `nxdbmgr init` gives the same two tables (compare column lists).
5. Console walk-through on a facility with a settled year: `kpi ledger add`, `supersede`, `qualify`, `kpi derive` (REF changes), `kpi snapshot freeze`, `show`, second `freeze` without reason refused, with reason gives version 2, `kpi gapmap` shows ledger and snapshot status.
6. `msgfmt` is not involved (no client strings).

Not covered locally: PostgreSQL, MySQL, Oracle, MSSQL for the `UNIQUE` constraint and the `SQL_TEXT` content (Oracle CLOB); `test-server -d` can run on an external database (issue #3902 commit `732e033880`).

## Implementation Steps

### Pre-flight (gate, no commit)

- [x] user confirms or changes proposals 1 to 4 and 6; the result replaces the "Proposals" section of this plan
- [x] event codes 200 and 201 are still free in `include/nxevent.h`; schema is still at 71.41

### Task 1: Schema, upgrade, events, nxdbmgr check

Touches: `sql/schema.in`, `sql/events.in`, `include/nxevent.h`, `include/netxmsdb.h`, `src/server/tools/nxdbmgr/upgrade_v71.cpp`, `check.cpp`, `tests/nxdbmgr-check/*`.

- [x] two tables in `schema.in` after `kpi_definition_sets`, no `DEFAULT`, `TABLE_TYPE`, not hypertables
- [x] `EVENT_KPI_SNAPSHOT_FROZEN` (200), `EVENT_KPI_SNAPSHOT_SUPERSEDED` (201); templates in `events.in` with named parameters (`facility`, `year`, `version`, `snapshotId`; plus `supersededSnapshotId`, `reason`), severity normal, flag log
- [x] `H_UpgradeFromV41`: `CreateTable` × 2 (`$SQL:INT64`, `$SQL:TEXT`), `CreateEventTemplate` × 2, `SetMinorSchemaVersion(42)`; map entry; minor bump
- [x] two `OrphanStage::ReportOnly` entries after the proxy declarations entry; one injected defect each (999xxx IDs), expected message fragments, assertion that the rows are retained, removal in `cleanup-report-only.sql`

### Task 2: Ledger store and qualification

Touches: `nms_core.h`, new `kpi_ledger.cpp`, new `kpi_qualify.cpp`, `kpi_defsets.cpp`, `kpi_derive.cpp`, `Makefile.am` and `Makefile.w32` of `src/server/core`, `tests/test-libnxcore/kpi_derive.cpp` (or new `kpi_ledger.cpp` there), new `tests/test-server/kpi_ledger.cpp`.

- [x] types, `AddKpiLedgerEntry`, `SupersedeKpiLedgerEntry`, `LoadKpiLedgerEntries`, `ReadKpiLedgerEntries`, validation (finite quantity >= 0, valid days, `period_to >= period_from`, production period only for guarantees of origin, non-empty justification, lengths), audit with JSON old and new values; all exported
- [x] `Eed2026DefinitionSet::qualify()` calling `QualifyEed2026()` in `kpi_qualify.cpp`; `LedgerReasonName()`
- [x] `SumLedgerEntries()`; `DeriveKpiWindow()` step 4; comment "ledger is not implemented yet" removed; `DataPoint::ledgerQuantity`
- [x] unit tests: each kind and type; entry spanning the year boundary; asset on both sides of `ncMaxAssetAgeYears` and not stated; each `goGranularity` value, matching and not; totals and REF / LEEF with and without entries on synthetic records; REF capped at 1; superseded entry excluded; window of one month gets the pro-rata share; window over two years
- [x] integration tests: add, supersede (old entry not current, second supersede of the same entry refused), read across a year boundary, invalid content refused

### Task 3: Snapshots

Touches: `nms_core.h`, new `kpi_snapshot.cpp`, `kpi_engine.cpp` (lock visibility), `kpi_declarations.cpp`, `main.cpp`, build files, new `tests/test-server/kpi_snapshot.cpp`, `test-server.cpp`.

- [x] `KpiSnapshotInfo`, `FreezeKpiSnapshot`, `ReadKpiSnapshots`, `ReadKpiSnapshotContent`, `GetKpiSnapshotStatus` (status, first unsettled day, stale); content builder
- [x] `FreezeDueKpiSnapshots()`, handler and task registration in `main.cpp`
- [x] same-day replacement of a declaration in effect in a frozen year refused
- [x] no `DELETE` or `UPDATE` statement for `kpi_annual_snapshots` anywhere; none for `kpi_ledger_entries` except `superseded_by`
- [x] integration tests (year of settled records written with `WriteKpiDailyRecords()`): freeze refused while a day is provisional and while a day has no records; facility in design refused; automatic freeze gives version 1 once and nothing on the second run; supersede without reason refused; supersede gives version 2 with `supersedes` set and one `SYS_KPI_SNAPSHOT_SUPERSEDED` in `event_log` (query as in the nondeterministic method test); content of version 1 byte-equal after `RecomputeKpiDays()` and after a ledger supersede, and status then stale; declaration row not replaced; snapshots and ledger entries still present after `deleteObject()` of the facility

### Task 4: Gap map and console

Touches: `kpi_gapmap.cpp`, `kpi_console.cpp`, `console.cpp` (help), `tests/test-server/kpi_gapmap.cpp`.

- [x] gap map additions; test of `ledger`, `snapshots` and ledger data points
- [x] seven console functions, dispatch, both help texts

### Task 5: Documents

- [x] `docs/design/GreenDC_KPI_Engine_Design.md` §6.6 and §9: `kpi_*` names, ledger section with the settled rules, snapshot content as built
- [x] ChangeLog entry if the KPI engine has one for increments 2 and 3 (it has none, so none was added)
- [x] this plan moved to `docs/plans/completed/`

One commit per task is possible (each builds and passes tests on its own; task 1 alone leaves two unused tables), or one commit for tasks 1 to 4. Commit subjects end with `(issue #4235)`.

## As built

Differences from the plan above:

- `ReadKpiSnapshot(id, &info, &content)` returns header and content together; there is no separate `ReadKpiSnapshotContent()`.
- `kpi ledger qualify <facility> <year> [<set-id>]` shows all current entries covering the year with totals, not one entry.
- An adjustment (`OS_ADJ`) with a commissioning day of an asset is refused, in addition to the validation listed in task 2.
- Stale state compares times in seconds with `>`, so a change made within the second of the freeze is not seen. The integration test waits for the next second.
- A facility that enters operation during the reporting year gets the share of a ledger entry by days in operation (the annual window is clipped), not the whole entry.
- Not tested: content of a snapshot after `RecomputeKpiDays()` (needs a computation provider in the snapshot test); only the ledger and declaration paths to the stale state are tested.

Verified on SQLite: `test-libnxcore` and `test-server` pass, `tests/nxdbmgr-check/run.sh` passes, upgrade from 71.41 gives the same two tables and event templates as a fresh `init`, console walk-through on a throwaway server. Not run: PostgreSQL, MySQL, Oracle, MSSQL.

## Post-Completion

- Increment 5 decides the access right for freeze and supersede and adds NXCP, WebAPI, NXSL and nxmc surfaces over the functions exported here.
- Market-based CUE (#4234) reads `ReadKpiLedgerEntries()` and the qualification results.
