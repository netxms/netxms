# KPI engine increment 5: client, WebAPI and scripting access to KPI data (issue #4320)

## Overview

KPI data (engine state, daily records, derived windows, gap map, metering profile, declarations, proxies, ledger, annual
snapshots) is reachable today only through the `kpi ...` server console commands. Console use records user 0 in the
audit log and in `created_by` / `frozen_by`, and there is no per-facility access control: whoever has server console
access can change reported energy figures of every facility.

After this change every KPI read and mutation is available over NXCP (Java client and nxmc) and WebAPI, with object
access checks on the Facility and the real user recorded for every regulatory act. Reads are also available in NXSL
and as AI tools, and DCI charts show sample provenance.

Layers: server core (`src/server/core/kpi_*.cpp`, `nms_core.h`), libnxsrv (`server_console.h`), NXCP codes
(`nms_cscp.h`, `nxcp.cpp`, `NXCPCodes.java`), session handlers, WebAPI and OpenAPI, Java client
(`org.netxms.client.kpi`), nxmc, NXSL, aitools, tests. No schema change: the new access right lives in the existing
64-bit `acl.access_rights` column.

Branch: master only (the KPI engine exists only on master).

Design document: `private/greendc/doc/GreenDC_KPI_Engine_Design.md` §8.1 (surface) and §10 (increment 5).

## Decisions

- **Vertical slices.** Each slice delivers one data area on every interface (core, NXCP and Java, nxmc, WebAPI), one
  commit per slice. Order: foundation, read-only views, configuration, regulatory acts, scripting and charts.
- **JSON is the only representation.** Core has one serializer per KPI entity (`kpi_json.cpp`). WebAPI returns it as
  is; NXCP carries it in one JSON field (`NXCPMessage::setField(json_t*)` / `getFieldAsJson`, as network map
  elements do); the Java client maps it to typed classes with gson (already a dependency of netxms-client).
  Mutations accept the same JSON through `...FromJson` parsers in core. No native NXCP field layouts for KPI data.
- **Days on the wire** are facility-local `"YYYY-MM-DD"` strings, never timestamps. The gap map changes from integer
  days to this form (only the console reads it today).
- **One new object right `OBJECT_ACCESS_MANAGE_KPI`** (`_ULL(0x100000000)`, first free bit above 31). Reads need
  `OBJECT_ACCESS_READ` on the Facility; every KPI mutation (profile, declarations, proxies, ledger, compute,
  recompute, DCI resync, snapshot freeze) needs `MANAGE_KPI`. Console commands keep their current gate (server
  console access) and do not check object rights.
- **Console keeps its mutating commands, with the user attributed.** Mutating core functions take
  `const GenericClientSession*` instead of `ClientSession*`; `ServerConsole` gets
  `virtual GenericClientSession *getClientSession()` (default `nullptr`). Only the local console stays user 0.
- **NXSL is read-only.** Scripts run without a user identity; every regulatory act must have one.
- **Snapshot content is served byte-identical** to what was stored (format 2 JSON), never re-serialized.

## Slice 0: foundation

Core:

- New `kpi_json.cpp` with the serializers now file-local elsewhere: `WindowToJson`, `KpiValueToJson`,
  `RatingClassToJson`, `EitBasisToJson`, `DailyRecordsToJson` (`kpi_snapshot.cpp`), `RecordToJson`
  (`kpi_engine.cpp`), `MeteringProfileRecordToJson` (`kpi_profile.cpp`), `EngineStatusToJson` (`kpi_gapmap.cpp`;
  there are two `EitBasisToJson` today, the gap map one describes binding coverage and gets a distinct name). The
  already exported `ProxyDeclarationToJson`, `LedgerEntryToJson`, `LedgerContributionsToJson`,
  `ResolvedBindingToJson`, `RejectedBindingToJson`, `ComputationDiagnosticToJson` move there too. Snapshot content
  and the live window then share one document format.
- `ClientSession*` to `const GenericClientSession*` in `SetMeteringProfileRecord`, `DeleteMeteringProfileRecord`,
  `SetFacilityDeclaration`, `AddProxyDeclaration`, `SupersedeProxyDeclaration`, `EndProxyDeclaration`,
  `AddKpiLedgerEntry`, `SupersedeKpiLedgerEntry`, `RecomputeKpiDays`, `FreezeKpiSnapshot` and their audit helpers.
  Bodies use only `getUserId()`, `getWorkstation()`, `getId()`.
- `ServerConsole::getClientSession()` (libnxsrv, forward declaration of `GenericClientSession`):
  `ClientSessionConsole` returns its session; the WebAPI console command handler (`H_ServerConsoleExecute`) uses a
  `StringBufferConsole` subclass returning the request `Context` (which is a `GenericClientSession`); the WebSocket
  console (`ServerConsoleWebSocketSession`) owns a minimal `GenericClientSession` built from user ID, login name and
  client address. `kpi_console.cpp` passes `console->getClientSession()` to every mutating call.
- Catalog document `GetKpiCatalog() -> json`: slots with state and canonical unit, registered providers, definition
  sets, declaration keys.

Access right:

- `OBJECT_ACCESS_MANAGE_KPI` in `nxcldefs.h`; `UserAccessRights.java`; WebAPI right name mapping
  (`objects.cpp`, `"manageKpi"`); nxmc `AccessControl` property page, `AccessListLabelProvider` letter,
  `EffectiveRightsDialog`, ACL report (`AclReport.java`). The system user already gets all 64 bits.

Interfaces:

- NXCP `CMD_GET_KPI_CATALOG`; `NXCSession.getKpiCatalog()`.
- WebAPI `GET /v1/kpi/catalog`.
- nxmc: `OtherOptions` reads the tag list from the catalog instead of the hard-coded `TAGS` array; Facility
  property page offers a provider drop-down instead of free text.

Tests: test-server checks that console mutations through a `ServerConsole` with a session record that user (audit log,
`created_by`, `frozen_by`).

## Slice 1: read-only views

Core:

- `BuildGapMap(facility, from, to, userId)`: a binding whose owner object the user cannot read is reduced to its IDs.
  The console passes the console user (0 for the local console, which sees everything).
- All reads limited to `KPI_MAX_DAYS_PER_REQUEST`.

NXCP and Java (`org.netxms.client.kpi`):

| Command | `NXCSession` method | Returns |
|---|---|---|
| `CMD_GET_KPI_STATUS` | `getKpiStatus(facilityId)` | `KpiEngineStatus` (plus snapshot state per year) |
| `CMD_GET_KPI_DAILY_RECORDS` | `getKpiDailyRecords(facilityId, from, to, diagnostics)` | `List<KpiDailyRecord>` |
| `CMD_DERIVE_KPI_WINDOW` | `deriveKpiWindow(facilityId, from, to, definitionSet)` | `KpiWindow` |
| `CMD_GET_KPI_GAP_MAP` | `getKpiGapMap(facilityId, from, to)` | `KpiGapMap` |

WebAPI (400 if the object is not a Facility; OpenAPI schemas for each):

- `GET /v1/objects/:object-id/kpi`
- `GET /v1/objects/:object-id/kpi/records?from&to&diagnostics=`
- `GET /v1/objects/:object-id/kpi/window?from&to&definitionSet=`
- `GET /v1/objects/:object-id/kpi/gap-map?from&to`

nxmc (Facility objects only):

- **Energy KPIs** view: engine status line with a warning bar per skip reason; window selector (current reporting
  year, previous year, last 12 months, custom); tiles for PUE, WUE, ERF, REF, LEEF with value, bounds, rating class
  or undefined reason; component totals; EIT basis with non-conformance warning; ledger contributions.
- **Daily records** view: day x component table, cells coloured by quality, state column; diagnostics of the
  selected day.
- **Gap map** view: slots with profile state, bindings with sample presence, rejected bindings with reasons, proxies
  in force, missing declarations, data-point coverage; double click opens the DCI owner.

Tests: test-server serializer output on the `TestKpiEngine` fixture; gap map redaction for an unprivileged user.
Integration `KpiTest` creates a facility and exercises the four calls. WebAPI checked by hand on the dev server.

## Slice 2: configuration

Core:

- `...FromJson` parsers next to the serializers for metering profile record, declaration and proxy, with the
  validation the console parsers do today; the console parses its arguments into the same structures.
- Mutating functions gain `StringBuffer *errorText` with the specific reason (frozen declaration, overlapping proxy,
  slot not configurable); NXCP returns it in `VID_ERROR_TEXT`, WebAPI in the error body.

NXCP and Java:

- `CMD_GET_KPI_CONFIGURATION`: profile, declarations with history, proxies with history, effective clip day.
- `CMD_SET_KPI_PROFILE_RECORD`, `CMD_DELETE_KPI_PROFILE_RECORD`, `CMD_SET_KPI_DECLARATION`,
  `CMD_MODIFY_KPI_PROXY` (action add / supersede / end), `CMD_COMPUTE_KPI_DAYS`, `CMD_RECOMPUTE_KPI_DAYS`,
  `CMD_RESYNC_KPI_DCIS`.
- Recompute of a long range runs as a background task (existing background task API).

WebAPI:

- `GET /v1/objects/:object-id/kpi/metering-profile`, `PUT|DELETE .../kpi/metering-profile/:slot`
- `GET|POST .../kpi/declarations`
- `GET|POST .../kpi/proxies`, `POST .../kpi/proxies/:id/supersede`, `POST .../kpi/proxies/:id/end`
- `POST .../kpi/compute`, `POST .../kpi/recompute`, `POST .../kpi/resync`

nxmc:

- Facility property page **Metering profile**: catalog slots with state, summing-level editor, inline validation.
- Facility property page **Declarations**: in-force value per key; history dialog with effective-dated entries, frozen
  ones locked.
- **Static proxies** view: table with history; add, supersede and end dialogs; justification mandatory.
- Facility actions **Recompute** (range and reason), **Compute missing days**, **Resync KPI DCIs**, enabled only with
  `MANAGE_KPI`.

Tests: test-server KPI suites set up through the `FromJson` parsers. Integration tests round-trip each mutation and
check the audit log user; a user without `MANAGE_KPI` gets `RCC_ACCESS_DENIED`.

## Slice 3: ledger and snapshots

Core:

- `LedgerEntryFromJson`.
- Qualification moves from `ShowLedgerQualification` in `kpi_console.cpp` to
  `QualifyKpiLedger(facility, year, set) -> json`, used by console, NXCP and WebAPI.
- Snapshot list includes per-year state (none, frozen, blocked) with the blocking reason.

NXCP and Java:

- `CMD_GET_KPI_LEDGER` (year range; current entries plus superseded history), `CMD_ADD_KPI_LEDGER_ENTRY`,
  `CMD_SUPERSEDE_KPI_LEDGER_ENTRY`, `CMD_GET_KPI_LEDGER_QUALIFICATION` (year, definition set).
- `CMD_GET_KPI_SNAPSHOTS` (headers and per-year state), `CMD_GET_KPI_SNAPSHOT` (content through the file transfer
  path, as server file download), `CMD_FREEZE_KPI_SNAPSHOT` (year, reason; a frozen year gets a new version that
  supersedes the previous one).

WebAPI:

- `GET|POST /v1/objects/:object-id/kpi/ledger`, `POST .../kpi/ledger/:id/supersede`
- `GET .../kpi/ledger/qualification?year&definitionSet`
- `GET .../kpi/snapshots`, `GET .../kpi/snapshots/:id` (`application/json`, stored bytes), `POST .../kpi/snapshots`

nxmc:

- **Energy attribute ledger** view: entries grouped by reporting year with supersede history; add and supersede
  dialog (instrument, volume, period, certificate reference, source); qualification panel for the selected year.
- **Annual snapshots** view: years with state, versions, frozen-by user name and reason; freeze and re-freeze with a
  confirmation that the act is permanent; open (rendered with the Energy KPIs tiles), save raw JSON, compare with the
  live window field by field.

Tests: test-server checks snapshot download is byte-identical to stored content and qualification is the same from
console and API. Integration tests cover add, supersede, freeze, re-freeze and user attribution.

## Slice 4: scripting, charts, AI

Provenance in charts (generic, any DCI with sample attributes):

- `CMD_GET_DCI_SAMPLE_ATTRIBUTES` (DCI, time range) returns only samples with non-default attributes (quality other
  than MEASURED, bounds, method), from `ReadAttributedSamples`. `CMD_GET_DCI_DATA` and its layout are unchanged.
- WebAPI history endpoint gets `?attributes=true` with the same sparse list.
- nxmc line charts: background bands for ESTIMATED, PROXY and MISSING periods with a legend entry; uncertainty band
  where samples are bounded. Not requested for DCIs without attributes.

NXSL (read-only, on the `Facility` class in `nxsl_classes.cpp`):

- `kpiStatus` attribute: object with the `KpiEngineStatus` fields.
- `deriveKpi(from, to[, definitionSet])`: `JsonObject`, same document as the WebAPI window.
- `kpiRecords(from, to)`: `JsonArray`.

AI tools (read-only, `src/server/aitools`):

- `get-facility-kpi`: status and window, default current reporting year.
- `get-kpi-gap-map`: gap map with access-filtered bindings.
- Both check `OBJECT_ACCESS_READ`, are annotated read-only and cap the window at one year (#3896).

Tests: test-server NXSL tests for the three members; integration test for sample attributes on a mirrored KPI DCI.

## Not planned

KPI events and alarms (for example "day settled with MISSING data"), dashboard elements, scheduled report templates.
Each can be built later on the same JSON documents.

## Checks per slice

- test-server on SQLite (full suite), C++14 build (`nx_cv_cxx17=no`) for the touched files.
- `mvn install` of netxms-base and netxms-client, nxmc desktop and web profiles compile.
- Integration tests against a local server (`-Dagent.port=4700`).
- WebAPI routes by hand against the dev server; OpenAPI validates.
- `NXCPMessageCodeName()` and `NXCPCodes.java` updated for every new code.
