# KPI Engine Design

**Scope:** the server-side KPI engine: energy and water KPIs of data centre facilities (PUE, WUE,
ERF, REF, LEEF) computed from ordinary DCIs, with per-value provenance, an energy attribute
ledger and immutable annual snapshots.

**State described:** `master` at commit `7ae4a5957a` (2026-12-25), database schema 71.57. The
engine exists on `master` only; it is not part of any release yet. Work that is not committed
is not described (§13 names what is in progress). Metering outage events (§6.7, schema 71.59) and
context series and model parameters (§4.10, §5.1, schema 72.1) were added later.

**Tracking:** epic #3624. Object classes #3625, #3628; time zone #3626, #3648; sample attributes
and method registry #3627; computed data origin #3629; catalog, bindings, profile, declarations,
proxies and gap map #3835; engine cycle, records and derivation #3902; ledger and snapshots
#4235; client, WebAPI and scripting access #4320; AI assistant skill #4334; metering outage events
#4360; additional provider inputs #4375.

**Related documents in the tree:**

- [`KPIDirect_Method_Specification.md`](KPIDirect_Method_Specification.md) — computation method
  of the open computation provider (per series, per component, measurement basis, diagnostics,
  test vectors). Authoritative for provider behaviour; this document describes the engine side
  of the provider interface. A summary for operators is in
  [`src/server/kpidirect/README.md`](../../src/server/kpidirect/README.md).
- `tests/test-kpidirect/` — reference implementation of the provider (`kpidirect_ref.py`), test
  vectors and their generator.
- [`src/server/webapi/openapi.yaml`](../../src/server/webapi/openapi.yaml) — WebAPI reference.
- [`src/server/aitools/skills/energy-kpi.md`](../../src/server/aitools/skills/energy-kpi.md) —
  AI assistant skill for setup of measurement.

---

## 1. Overview

The engine observes a facility through metered series bound to a spatial model, computes daily
component records through a pluggable computation provider, and derives KPIs for any window of
days from those records.

```
 DCIs with a slot tag            spatial model                 metering configuration
 (ordinary collected data)       Facility / PowerDomain /      profile, declarations,
        │                        CoolingZone / Rack            static proxies
        │                               │                             │
        └────────────► binding resolution ◄───────────────────────────┘
                              │
                              ▼
                 provider input for one facility-local day
                 (series with samples, effective profile, proxies)
                              │   input digest (SHA-256)
                              ▼
                    computation provider (module)
                              │
                              ▼
        daily component records (8 per day) + diagnostics  ──►  mirrored DCIs (origin "computed")
                              │
                              │        energy attribute ledger (PPA, guarantees of origin)
                              ▼                    │
                 window derivation under a regulatory definition set
                 (quantities, KPIs, rating classes)  ── derived on request, never stored
                              │
                              ▼
                 annual snapshot (immutable, versioned, self-contained JSON)
```

What is stored and what is derived:

| Stored | Derived on request |
|---|---|
| Daily raw components with quality, bounds, completeness, method and input digest | Regulatory quantities (EDC, ERES_TOT, ...) |
| Diagnostics of each daily computation | KPIs and rating classes |
| Metering profile, declarations, proxy declarations, ledger entries | Bindings, summing levels, effective profile |
| Annual snapshots | Gap map, ledger qualification |

The subsystem is called **KPI engine** in code and schema: `kpi_*` tables, `kpi_*.cpp` files,
`kpi.*` debug tags, `KPI` in command and function names. The slot tag vocabulary (`eed.*`,
`power.*`, `cooling.*`, `env.*`, `water.*`, `heat.*`) has no product prefix.

### 1.1 Principles

- **No parallel data path.** Inputs are ordinary DCIs. Outputs are mirrored to ordinary DCIs with
  a dedicated data origin, so dashboards, thresholds, NXSL and export see plain values.
- **Only raw components are stored.** A ratio is never stored: the mean of daily PUE is not the
  PUE of a month. Regulatory quantities and KPIs depend on a definition set and are composed at
  derivation.
- **Nothing is guessed.** An invalid binding, an ambiguous summing level, an incomplete day or an
  unknown unit gives a refusal with a reason, not an assumed value. The only substitute for a
  meter is a static proxy declared by the operator with a justification.
- **Providers are regulation-blind.** A provider gets a value snapshot of one day and returns
  physical components. Definition sets, ledger and declarations are not in its input.
- **Determinism is checked.** Each daily record carries a digest of the provider input. A
  different result from the same input and method version is reported and not stored.
- **Frozen vocabularies are compiled.** Slot catalog, components, quality classes, declaration
  keys and definition sets are tables in code, versioned with the server, not editable data.
- **Regulatory acts are append-only and attributed.** Declarations, proxies, ledger entries and
  snapshots are never updated in place; each records the user and time, and is audited.
- **Database neutrality.** Engine tables use the portable schema subset; there is no
  database-specific SQL in the engine.

---

## 2. Spatial model

### 2.1 Object classes

| Class | ID | Base | Table |
|---|---|---|---|
| `Facility` | `OBJECT_FACILITY` = 42 | `DataCollectionContainer` | `facilities` |
| `PowerDomain` | `OBJECT_POWERDOMAIN` = 43 | `DataCollectionContainer` | `power_domains` |
| `CoolingZone` | `OBJECT_COOLINGZONE` = 44 | `DataCollectionContainer` | `cooling_zones` |
| `Rack` | `OBJECT_RACK` = 32 | `DataCollectionTarget`, `ContainerBase` | `racks` (unchanged) |

`DataCollectionContainer` is `DataCollectionTarget` + `ContainerBase` + `AutoBindTarget` (the
`Collector` pattern): the three classes own DCIs, contain children and support container
auto-bind and template auto-apply (`Objects.Facilities.ContainerAutoBind`,
`Objects.Facilities.TemplateAutoApply`, and the same for `PowerDomains` and `CoolingZones`).
`Rack` is a data collection target without auto-bind.

**Facility** is the reporting boundary and owner of all KPI data.

| Attribute | Column | Meaning |
|---|---|---|
| settlement lag | `settlement_lag` | days after the end of a day when its records become settled; default 5 |
| provider | `provider_id` | ID of the computation provider; empty = engine disabled for the facility |

**PowerDomain** is a node of the electrical distribution hierarchy.

| Attribute | Column | Values |
|---|---|---|
| domain type | `domain_type` | 0 `GRID_ENTRY`, 1 `GENERATOR`, 2 `UPS`, 3 `PDU`, 4 `BUSWAY`, 5 `OTHER` |
| feed tag | `feed_tag` | free label of the feed, by convention `A` / `B`; up to 15 characters |
| rated power | `rated_power` | W; 0 = not declared. Plausibility limit only |
| source kind | `source_kind` | generators only: 0 `UNDECLARED`, 1 `NON_LOW_EMISSION`, 2 `RENEWABLE`, 3 `NUCLEAR` |

**CoolingZone** is a node of the thermal hierarchy: zone type (0 `PLANT`, 1 `ZONE`, 2 `OTHER`)
and rated capacity (W thermal, 0 = not declared).

**Rack** has no electrical or thermal attributes. Its feeds are its PowerDomain parents.

Enumerations are numeric on NXCP and symbolic in JSON (`"domainType": "UPS"`).

### 2.2 Containment

`IsValidParentClass()` in `objects.cpp`:

| Parent | Children relevant to the model |
|---|---|
| Service root, Container, Collector | Facility, Rack (and the classes they accepted before) |
| Facility | PowerDomain, CoolingZone, Rack, Room, Container, Node, Sensor, Chassis, Cluster |
| PowerDomain | PowerDomain, Rack, Node, Sensor, Chassis, Cluster |
| CoolingZone | CoolingZone, Rack, Node, Sensor, Chassis, Cluster |
| Template | Facility, PowerDomain, CoolingZone, Rack (DCI templates) |

Rules checked when an object is bound:

- A rack has at most one CoolingZone parent and at most one Room parent (`rack.cpp`).
- A power domain may not have a Facility parent and a PowerDomain parent, direct or through a
  chain of power domains, from a different facility (`power_domain.cpp`).

A rack is a shared leaf: it normally has one PowerDomain parent per feed and one CoolingZone
parent. Everything else that can be wrong with the model (a rack without a feed, an object in two
facilities) is reported by binding resolution or the gap map, not rejected at bind time.

Equipment and meters (UPS units, PDUs, chillers, meter gateways) are ordinary Node, Sensor or
Chassis objects placed under the domain or zone they belong to. **Membership carries no energy
flow semantics.** The engine never sums over children: flows come only from bindings (§4). A DCI
owned by a PowerDomain or CoolingZone needs an explicit source object; there is no fallback to a
member device.

### 2.3 Facility-local time

All days in the engine are calendar days of the facility, written `YYYYMMDD` internally and in
the database and `"YYYY-MM-DD"` on every client interface. The reporting year is the calendar
year in facility-local time.

The time zone is a property of any object, inheritable from containers above it
(`NetObj::getTimeZone()`, `getTimeZoneRule()`, `setTimeZone()`; issue #3648). The rule is a POSIX
TZ string evaluated by `TimeZoneRule` in libnetxms (`tzrule.cpp`, issue #3626), so day boundaries
are computed the same way on every platform without access to a time zone database.

- Bounds of a day are `localDayStart(day)` and `localDayStart(day + 1)`. A day is not always
  86 400 seconds, and providers use the actual length.
- A facility without an effective time zone rule is not computed (`TIME_ZONE_UNAVAILABLE`). There
  is no fallback to the server time zone in computation, because a silent fallback would shift
  every day boundary. (Helpers that only present days, `GetFacilityLocalDay()` and
  `GetFacilityLocalDayStart()`, do fall back to the server time zone.)
- The rule text is part of the input digest of every day (§6.3) and of annual snapshots.
  History of rule changes is not modelled.

---

## 3. Sample attributes and computed DCIs

### 3.1 Attributes

Provenance of one value, defined in `include/nxkpi.h` (no server dependencies, so providers and
their tests can use it without server headers):

```cpp
enum class SampleQuality : int16_t { MEASURED = 0, PROXY = 1, ESTIMATED = 2, INTERPOLATED = 3, MISSING = 4 };

struct SampleAttributes
{
   SampleQuality quality;
   bool bounded;          // false: [lower, upper] undefined
   double lower;
   double upper;
   double completeness;   // 0..1
   uint32_t methodId;     // kpi_methods.id; 0 = none
};
```

Numeric order of `SampleQuality` is the degradation order: the quality of a sum is the maximum.
Default attributes are `MEASURED`, no bounds, completeness 1, no method.

The same structure describes a DCI history sample and a daily component record.

### 3.2 Storage

```
dci_sample_attributes
   item_id           integer      not null
   sample_timestamp  SQL_INT64    not null   -- milliseconds, same as timestamp of idata record
   quality           integer      not null
   flags             integer      not null   -- bit 0: bounds are valid
   lower_bound       SQL_DOUBLE   not null   -- 0 if bounds are not valid
   upper_bound       SQL_DOUBLE   not null
   completeness      SQL_DOUBLE   not null
   method_id         integer      not null
   PRIMARY KEY(item_id, sample_timestamp)
```

One global table beside `idata`, which is not changed. A row exists only for a sample with
non-default attributes. A sample with quality `MISSING` has an attribute row and no value row, so
it is a gap for every reader that does not ask for attributes.

### 3.3 Data origin "computed"

`DS_COMPUTED` = 17 marks a DCI written by a server-side engine:

- it is never polled and has no polling interval for clients;
- delta calculation and transformation script are not applied;
- it is never a binding candidate (`COMPUTED_ORIGIN`), so engine output cannot be read back as
  input.

**Write path.** `DCItem::processNewValue(Timestamp, double, const SampleAttributes&)` is the only
way to write attributes and is accepted only for a `DS_COMPUTED` DCI. Past timestamps are always
allowed. The sample replaces a stored sample with the same timestamp and is in the database when
the call returns: it does not go through the background writer queue, so repeated writes of one
sample cannot be reordered. The underlying write functions are deliberately not exported from
the core.

**Read path.** `ReadAttributedSamples(dci, from, to, samples)` returns values merged with
attributes, newest first; samples without an attribute row get default attributes, `MISSING`
samples have value NaN. `ReadSampleAttributesAsJson()` returns only the samples with non-default
attributes, for clients (§10.6).

**Housekeeping.** The housekeeper deletes attribute rows with the retention time of the DCI (or
the cutoff of its storage class when history is removed with `drop_chunks`). Deleting a DCI,
clearing its data or deleting its owner deletes its attribute rows. nxdbmgr handles the table as
a data table in `export` and `migrate`; `check` removes rows of deleted DCIs and rows in the
future, and resets references to methods missing from the registry.

### 3.4 Method registry

```
kpi_methods
   id              integer       not null   -- allocated by the server
   method_id       varchar(63)   not null   -- e.g. "kpidirect"
   version         varchar(31)   not null
   engine          varchar(63)   not null   -- "kpi"
   display_name    varchar(255)  not null
   tier            char(1)       not null   -- '0' open, '1' commercial
   coverage_level  SQL_DOUBLE    not null   -- coverage level of bounds produced; 0 if none
   registered_at   SQL_INT64     not null
   PRIMARY KEY(id), UNIQUE(method_id, version)
```

Every `methodId` in an attribute row or a daily record refers to this table. Rows are created
when a provider registers (§5.2) and are never deleted, so a stored ID can always be resolved,
also after the provider module is gone.

---

## 4. Slots and bindings

### 4.1 Slot catalog

A slot is a named quantity a facility can meter. The catalog is a static table in
`kpi_catalog.cpp`; a tag is never renamed or reused.

Slots that are resolved (`FIRST_CLASS`), all with cardinality `SUMMING`:

| Tag | Quantity, unit | Bindable at | Qualifier required at | Subset of | Component |
|---|---|---|---|---|---|
| `eed.edc` | energy, kWh | Facility; PowerDomain `GRID_ENTRY` | – | – | `EDC_GROSS` |
| `eed.edc_bg` | energy, kWh | PowerDomain `GENERATOR` with source kind `NON_LOW_EMISSION` | – | `eed.edc` | `EDC_BG` |
| `eed.res_os` | energy, kWh | Facility; PowerDomain `GENERATOR` with source kind `RENEWABLE` | – | `eed.edc` | `RES_OS` |
| `eed.eit` | energy, kWh | Facility; PowerDomain (any type); Rack | Rack | – | `EIT` |
| `eed.win` | volume, m³ | Facility | – | – | `WIN` |
| `eed.win_fre` | volume, m³ | Facility | – | `eed.win` | `WIN_FRE` |
| `eed.reuse` | energy, kWh | Facility; CoolingZone | – | – | `REUSE` |
| `eed.reuse_upgrade` | energy, kWh | Facility; CoolingZone | – | – | `HU` |
| `cooling.energy` | energy, kWh | Facility; CoolingZone | – | – | none |

`cooling.energy` is resolved and shown in the gap map but feeds no component, so it does not
reach a provider.

Slots of tier `CONTEXT` feed no component either. They are supplied, as context series (§5.1), only
to a provider that declares them:

| Tag | Quantity, unit | Bindable at | Qualifier required at |
|---|---|---|---|
| `power.feed` | power, kW | PowerDomain; Rack | Rack |
| `power.out` | power, kW | PowerDomain | – |
| `env.temp.outdoor` | temperature, °C | Facility | – |
| `env.humidity.outdoor` | relative humidity, % | Facility | – |

They are bound and checked like other slots, but are not summed: they have no summing level, every
valid binding is `PRIMARY`, and they are not part of the metering profile. `power.feed` was
configurable in the profile in version 7.1; a stored record for it is ignored and can be deleted.

Other rows:

- `DEFERRED` — recognized vocabulary that feeds nothing: `eed.nuc_os`, `power.in`, `power.gen`,
  `cooling.power`, `cooling.load`, `cooling.temp.supply`, `cooling.temp.return`,
  `cooling.flow`, `env.temp.ambient`, `env.temp.supply`, `env.temp.return`,
  `env.temp.inlet`, `env.temp.outlet`, `env.humidity.ambient`,
  `water.flow`, `heat.export`. A DCI with a deferred `eed.` tag is a candidate and is rejected
  with `SLOT_DEFERRED`, because a meter tagged with a regulatory quantity is expected to count.
  DCIs with other deferred tags are not candidates.
- `RETIRED` — `eed.ren`. A DCI with it is rejected with `SLOT_RETIRED`.

The eight components (`EnergyComponent`, numeric values are stored and never change):

| Value | Component | Meaning |
|---|---|---|
| 0 | `EIT` | IT equipment energy |
| 1 | `EDC_GROSS` | gross energy supply of the data centre |
| 2 | `EDC_BG` | back-up generator energy, part of `EDC_GROSS` |
| 3 | `RES_OS` | renewable energy generated on site, part of `EDC_GROSS` |
| 4 | `HU` | energy for upgrade of reused heat |
| 5 | `WIN` | water input |
| 6 | `WIN_FRE` | freshwater input, part of `WIN` |
| 7 | `REUSE` | reused energy |

The catalog is served to clients (§10) together with registered providers, definition sets and
declaration keys, so no client hard-codes it.

### 4.2 Binding forms

A DCI (item, not table) whose system tag, up to an optional `/qualifier`, is a resolved catalog
tag is a **binding candidate**. Its **binding object** is:

1. the owner of the DCI, if the owner is a Facility, PowerDomain, CoolingZone or Rack (the DCI
   is configured on the spatial object, with a source object pointing at the meter); otherwise
2. the related object of the DCI, if it is of one of those classes (the DCI stays on the meter
   node and points at the spatial object); otherwise
3. none: the candidate is rejected with `UNBOUND`.

Both forms give the same result. Because a binding is configuration and not data, samples
collected before the spatial objects existed are used as soon as the binding becomes valid.

### 4.3 Feed qualifier

`tag/qualifier` names the feed a series belongs to (qualifier up to 15 characters).

| Binding object | Without qualifier | With qualifier |
|---|---|---|
| Rack | rejected for `eed.eit` and `power.feed` (`QUALIFIER_REQUIRED`) | must equal the feed tag of one of the rack's PowerDomain parents |
| PowerDomain | accepted | must equal the feed tag of the domain |
| Facility, CoolingZone | accepted | rejected (`QUALIFIER_NOT_ALLOWED`) |

A qualifier that matches no feed, or is too long, gives `QUALIFIER_UNKNOWN_FEED`.

### 4.4 Resolution

`ResolveFacilityBindings(facility, &bindingSet)` in `kpi_binding.cpp`:

1. Read the metering profile. If it cannot be read, resolution fails: without it summing levels
   and slot states would be inferred as if nothing was declared.
2. Collect the facility subtree (the object hierarchy is a DAG; each object is expanded once).
3. Enumerate every DCI with a system tag on every data collection target of the server, and
   evaluate each candidate (§4.5). This is a full pass, done once per facility per engine cycle
   and on request; there is no index of tagged DCIs.
4. Rejected candidates are kept with their reason if the owner of the DCI or its binding object
   is in the facility; candidates that have nothing to do with this facility are dropped.
5. For each slot with valid bindings determine the summing level and assign roles (§4.6).
6. Build the effective profile (§4.7).

The result (`BindingSet`) holds valid bindings ordered by slot in catalog order and DCI ID,
rejected candidates ordered by tag and DCI ID, one `SlotLevel` per slot with valid bindings, and
the effective profile. A valid binding is a `ResolvedBinding` (`nxkpi.h`), a plain value
snapshot:

| Field | Content |
|---|---|
| `slotTag`, `qualifier` | tag without qualifier, and the qualifier |
| `component` | component fed by the slot, −1 for slots that feed none |
| `role` | `PRIMARY` or `AUXILIARY` (§4.6) |
| `kind`, `unitFactor` | series classification (§4.5) |
| `nominalInterval` | effective polling interval in seconds; 0 for origins `DS_PUSH_AGENT` and `DS_OTLP` and for a DCI with advanced schedule |
| `ratedPower` | rated power of the binding object if it is a PowerDomain, else 0 |
| `measurementBasis` | `eed.eit` only: Rack 3, PowerDomain `PDU` or `BUSWAY` 2, PowerDomain `UPS` 1, anything else 0; −1 for other slots |
| `dciId`, `ownerId`, `bindingObjectId`, `bindingObjectClass` | identity |

### 4.5 Candidate checks

Checks run in this order and the first failure is the reason (`BindingReason`; numeric values
below):

| # | Reason | Condition |
|---|---|---|
| 10 | `UNBOUND` | no binding object |
| 11 | `OUTSIDE_FACILITY` | binding object is not in this facility |
| 12 | `AMBIGUOUS_FACILITY` | binding object has more than one Facility among its ancestors |
| 13 | `SLOT_RETIRED` | retired tag |
| 19 | `SLOT_DEFERRED` | deferred `eed.` tag |
| 14 | `LEVEL_NOT_ALLOWED` | slot is not bindable at the class of the binding object, or at its power domain type |
| 15 | `SOURCE_KIND_MISMATCH` | generator domain has a source kind the slot does not take (also when it is undeclared) |
| 16–18 | `QUALIFIER_REQUIRED`, `QUALIFIER_NOT_ALLOWED`, `QUALIFIER_UNKNOWN_FEED` | §4.3 |
| 1 | `COMPUTED_ORIGIN` | origin `DS_COMPUTED` |
| 2 | `NO_UNIT` | DCI has no unit name |
| 3 | `APPARENT_POWER` | `VA`, `kVA`, `MVA`: never converted to W |
| 4 | `REACTIVE_POWER` | `var`, `kvar` |
| 5 | `NOT_A_FLOW_QUANTITY` | `A`, `%` (except at a humidity slot) |
| 6 | `UNKNOWN_UNIT` | any other unit not in the table below |
| 7 | `UNIT_SLOT_MISMATCH` | known unit of a quantity the slot does not take |
| 8 | `RATE_WITH_DELTA` | power or flow with any delta calculation |
| 9 | `AVERAGE_DELTA_ON_QUANTITY` | energy or volume with average delta calculation |
| 20 | `DELTA_DATA_TYPE` | energy or volume with simple delta, and collected or transformed data type is not int32, int64 or float |
| 21 | `DELTA_NOT_ALL_STORED` | energy or volume with simple delta, and "store changes only" is set or sample save interval is above 1 |

The engine reads stored (processed) values, so what a sample means follows from the unit name
of the DCI and its delta calculation. The unit is matched exactly and case-sensitively after
trimming white space (`kwh` is unknown; `mW` and `MW` must not be confused); the multiplier
setting of the DCI is a display setting and is ignored.

| Unit | Quantity | Factor to canonical unit |
|---|---|---|
| `Wh`, `kWh`, `MWh`, `GWh` | energy | 0.001, 1, 1000, 10⁶ → kWh |
| `W`, `kW`, `MW` | power | 0.001, 1, 1000 → kW |
| `m3`, `m³`, `L`, `l` | volume | 1, 1, 0.001, 0.001 → m³ |
| `m3/h`, `m³/h`, `L/h`, `l/h`, `L/min`, `l/min`, `L/s`, `l/s` | flow | 1, 1, 0.001, 0.001, 0.06, 0.06, 3.6, 3.6 → m³/h |

A slot takes its own quantity; an energy slot also takes power and a volume slot also takes
flow, integrated over time by the provider. A temperature slot takes only `°C` and a humidity slot
only `%`, both without delta calculation; any other unit is `UNIT_SLOT_MISMATCH`. Their
`SeriesKind` is `RATE`, meaning a momentary value.

| Quantity of the unit | Delta calculation | `SeriesKind` |
|---|---|---|
| power, flow | original value | `RATE` |
| energy, volume | original value | `COUNTER` (cumulative register) |
| energy, volume | simple delta | `INTERVAL` (quantity since the previous sample) |

The two `INTERVAL` restrictions exist because a lost delta cannot be seen in stored data: after a
meter reset the delta of an unsigned type is a huge number and the delta of a counter type can be
dropped by the platform, and with "store changes only" a stored delta covers one polling interval
and not the time since the previous stored sample.

`ClassifySeries()` is exported and tested against the classification section of the provider
test vectors.

### 4.6 Summing level and roles

A real site meters the same energy at several levels at once (UPS outputs, board feeds, rack
PDUs). Summing every valid binding of a slot would count it more than once, so each slot has one
**summing level** per facility: an object class, plus a power domain type when the class is
PowerDomain.

1. If the metering profile declares a level, it is used.
2. If not, and all valid bindings of the slot sit at one level, that level is used.
3. If not, and bindings sit at several levels, the slot is **ambiguous**: no binding is
   `PRIMARY`.
4. Bindings at the summing level are `PRIMARY`, all others `AUXILIARY`. Both are passed to the
   provider; the open provider sums `PRIMARY` series only.

A subset slot (`eed.edc_bg`, `eed.res_os`, `eed.win_fre`) is resolved like any other slot for its
own component. Whether its component is also added to the parent component is decided by the
provider from the summing level of the parent (§5.4): a meter at Facility level is by definition
the total of all supplies. A utility meter that does not see generator output must therefore be
bound at a `GRID_ENTRY` domain, not at the Facility.

Conditions recorded per slot (`SlotLevel`) and shown as issues in the gap map:

| Issue | Condition | Effect |
|---|---|---|
| `LEVEL_AMBIGUOUS` | bindings at several levels, no level declared | effective state `LEVEL_AMBIGUOUS` |
| `PROFILE_CONTRADICTION` | slot is declared `NOT_APPLICABLE` and has valid bindings | the binding wins: effective state `METERED` |
| `BASIS_BELOW_MINIMUM` | summing level of `eed.eit` gives measurement basis below 2 | warning |
| `WATER_UNCLASSIFIED` | `eed.win` is bound, `eed.win_fre` is neither bound nor in the profile | warning |
| `NUCLEAR_GENERATION_UNMETERED` | `eed.edc` is summed below Facility level and the facility has a `GENERATOR` domain of source kind `NUCLEAR` | effective state of `eed.edc` is `ABSENT` |

No slot takes the energy of a nuclear generator, so gross supply summed at grid entries cannot be
complete in such a facility; metering `eed.edc` at Facility level resolves it.

### 4.7 Metering profile

The declared state of each slot of a facility:

```
kpi_metering_profiles
   facility_id          integer      not null
   slot_tag             varchar(63)  not null
   state                integer      not null   -- 0 METERED, 1 PROXIED, 2 ABSENT, 3 NOT_APPLICABLE
   expected_bindings    integer      not null   -- PRIMARY bindings expected at the summing level; 0 = unspecified
   summing_class        integer      not null   -- 0 = unspecified, else object class
   summing_domain_type  integer      not null   -- power domain type when summing_class is PowerDomain, else -1
   comments             varchar(255) null
   PRIMARY KEY(facility_id, slot_tag)
```

| State | Meaning | Component |
|---|---|---|
| `METERED` | the flow is metered by the bound series | computed from `PRIMARY` series |
| `PROXIED` | the flow exists and is represented by static proxies only | sum of proxies |
| `ABSENT` | the flow exists and is not metered | `MISSING` |
| `NOT_APPLICABLE` | the flow does not exist at this facility | exact zero |

`ABSENT` and `NOT_APPLICABLE` are different on purpose. Total energy consumption is
`EDC_GROSS − HU`, and most facilities have no heat upgrade equipment: if that were only
"absent", PUE would be undefined almost everywhere. The zero must be declared by a person.

A record is validated when it is set (`SetMeteringProfileRecord()`, audited):

- the slot is a first-class slot;
- `METERED` needs an expected number of bindings of at least 1 — a meter that drops out of the
  bindings must not silently lower the total;
- `NOT_APPLICABLE` is refused for `eed.eit` and `eed.edc`;
- a summing level must be one the slot can be bound at, with a power domain type only for
  PowerDomain.

The **effective profile** is what a provider receives (`MeteringProfileEntry`): one entry per
stored record with the state as declared or as overridden by §4.6, the summing level declared or
inferred from the single bound level, and for `eed.eit` the measurement basis of that level. The
engine adds a `LEVEL_AMBIGUOUS` entry for an ambiguous slot that has no stored record. A slot
without any entry is left to the provider; the open provider treats it as `ABSENT`.

`kpi_coverage_edges` (facility, DCI, covered object, coverage share) exists in the schema for
meter coverage topology and is not read or written by the engine.

### 4.8 Facility declarations

Effective-dated attributes of a facility that are not metered:

```
kpi_facility_declarations
   facility_id     integer       not null
   decl_key        varchar(31)   not null
   effective_from  integer       not null   -- YYYYMMDD, facility-local
   decl_value      varchar(255)  not null
   created_at      SQL_INT64     not null
   created_by      integer       not null
   PRIMARY KEY(facility_id, decl_key, effective_from)
```

| Key | Value |
|---|---|
| `reportedName`, `operatorName`, `dcType` | text |
| `locationNuts3` | NUTS level 3 code (format check only) |
| `entryIntoOperation` | `YYYY-MM`, `YYYY-MM-DD`, or `DESIGN:YYYY` |
| `certification` | `NONE`, `SELF:<scheme>`, `THIRD_PARTY:<scheme>` |
| `gridFlexibility`, `wasteHeatReuseReady`, `mixedUseBuilding` | `YES` / `NO` |
| `freshwaterBasis` | `NATIONAL` / `REGULATION` |
| `goGranularity` | `ANNUAL` / `MONTHLY` / `DAILY` / `HOURLY` |
| `gridEmissionFactor`, `generatorEmissionFactor` | emission factor in gCO2eq/kWh: number from 0 to 5000 written with digits and an optional decimal point, up to 6 digits after it |
| `emissionFactorBasis` | text: source and basis of the declared emission factors |

Keys, value formats and validators are a table in `kpi_declarations.cpp`. The value in force on a
day is the record with the greatest `effective_from` not after that day. Declarations are insert
only: a correction is a new record with a later day. A declaration made again for the same day
replaces the record, unless that record is in effect in a reporting year that has an annual
snapshot; then it is refused and the correction must be declared from another day.

These keys change engine behaviour:

- `entryIntoOperation` sets the **clip day**: the first day of the month for `YYYY-MM`, the day
  itself for `YYYY-MM-DD`. Days before it are not computed and are outside every window. A
  facility with `DESIGN:YYYY` in force is not computed and has no windows. Without the
  declaration there is no clipping.
- `goGranularity` is used by ledger qualification (§8.2).
- `gridEmissionFactor`, `generatorEmissionFactor` and `emissionFactorBasis` are the input of
  carbon derivation (§7.2). They are not expected from every facility
  (`IsFacilityDeclarationExpected()`): the gap map lists a factor only when a day of its window
  has energy from that source and no factor in force, and the basis only when a factor is applied
  in the window and no basis is in force on its last day (§9.2).

The others are recorded for reporting, copied into snapshots, and listed in the gap map when
missing.

### 4.9 Static proxies

A proxy is a constant daily quantity declared by the operator for a slot that feeds a component:
`ADD` for a flow the slot should contain but no meter sees, `DEDUCT` for a flow a meter sees but
the slot must exclude.

```
kpi_proxy_declarations
   id              integer        not null
   facility_id     integer        not null
   slot_tag        varchar(63)    not null
   kind            char(1)        not null   -- '0' add, '1' deduct
   daily_quantity  SQL_DOUBLE     not null   -- canonical unit of the slot per 24 hours, >= 0
   valid_from      integer        not null   -- first local day
   valid_to        integer        not null   -- last local day inclusive; 0 = open
   justification   varchar(1023)  not null
   created_by      integer        not null
   created_at      SQL_INT64      not null
   superseded_by   integer        not null   -- 0 = current
   PRIMARY KEY(id)
```

The table is append only; only `superseded_by` is ever updated. A declaration is corrected by
superseding it with a new one for the same slot and kind, and ended by superseding it with a
copy that has a last day. It is in force on a day if it is current and the day is within its
validity. Overlapping declarations on one slot are allowed. `DEDUCT` is accepted only for a slot
that is `METERED` in the profile, and justification is mandatory. An existing deduction can still
be ended, but not replaced or extended, when its slot is no longer metered.

Only declarations in force on the computed day are passed to the provider, and they are part of
the input digest: adding or superseding one recomputes the provisional days in its range, while
settled days change only through an explicit recomputation.

### 4.10 Model parameters

A computation provider can declare parameters it needs (§5.1), such as coefficients of a loss model
of a UPS. Their values are stored in sets; one set is one complete fit of the model, so a day cannot be
computed with a mix of old and new coefficients.

```
kpi_model_parameter_sets
   id              integer        not null
   facility_id     integer        not null
   provider_id     varchar(63)    not null   -- not tied to the version of the provider
   object_id       integer        not null   -- power domain within the facility; 0 = facility as a whole
   effective_from  integer        not null   -- first local day
   justification   varchar(1023)  not null
   created_by      integer        not null
   created_at      SQL_INT64      not null
   superseded_by   integer        not null   -- 0 = current
   PRIMARY KEY(id)

kpi_model_parameter_values
   set_id          integer        not null
   param_name      varchar(63)    not null
   param_value     SQL_DOUBLE     not null
   PRIMARY KEY(set_id, param_name)
```

`AddModelParameterSet()` and `SupersedeModelParameterSet()` (`kpi_parameters.cpp`) are the only
writers. Like proxies, sets are append only and only `superseded_by` is updated.

- For each object, the current set with the latest effective day not after the computed day is in force.
  Two current sets of one object cannot have the same effective day.
- A set without values ends the previous one from its effective day. It needs neither the provider nor
  the object to exist.
- A set of a power domain has all parameters of scope power domain. A set of the facility has all
  parameters of scope facility, and all or none of scope power domain. Values are finite numbers,
  kept with at least 15 significant digits.
- Superseding keeps provider and object; effective day and values can change.
- Justification is mandatory and every change is audited.
- Requests carry a set as the same document that is read back (§10.2); `values` is required, and only an
  empty object there ends a set. The configuration document marks the sets in force on the current local day
  with `inForce`; names of power domains the user cannot read are left out of it.

The provider gets all sets in force, without fallback from a power domain to the facility. Values the
provider does not declare (anymore), and sets of objects that are not power domains within the facility now,
are not passed. Parameters are part of the input digest, so a new set recomputes the provisional days it
covers, while settled days change only through an explicit recomputation.

---

## 5. Computation providers

### 5.1 Interface

Declared in `include/nxkpi.h`. The header includes libnetxms headers only; the input is a fully
materialized value snapshot.

```cpp
struct ComputationInput
{
   uint32_t facilityId;
   time_t dayStart;            // UTC bound of the facility-local day (inclusive)
   time_t dayEnd;              // UTC bound of the facility-local day (exclusive)
   int32_t marginSeconds;
   std::vector<ResolvedSeries> series;          // binding + samples over [dayStart - margin, dayEnd + margin]
   std::vector<MeteringProfileEntry> profile;   // effective profile, slots that feed a component
   std::vector<ProxyDeclaration> proxies;       // declarations in force on this day
   std::vector<ContextSeries> contextSeries;          // binding + power domain type + samples
   std::vector<ModelParameterSet> modelParameters;    // object ID (0 = facility) + values by name
};

struct ComputationOutput
{
   ComponentValue components[ENERGY_COMPONENT_COUNT];   // value + SampleAttributes; value NaN if MISSING
   EitBasis eitBasis;                                   // lowest basis used and energy share at basis 0..3
   std::vector<ComputationDiagnostic> diagnostics;
};

class ComputationProvider
{
public:
   virtual const wchar_t *id() const = 0;            // method ID
   virtual const wchar_t *version() const = 0;       // any behaviour change is a new version
   virtual const wchar_t *displayName() const = 0;
   virtual bool isCommercial() const = 0;
   virtual double coverageLevel() const { return 0.95; }    // 0 if no bounds are produced
   virtual int32_t inputMarginSeconds() const { return 3600; }
   virtual std::vector<const wchar_t*> contextSlots() const;                // empty by default
   virtual std::vector<ModelParameterDefinition> modelParameters() const;   // empty by default
   virtual bool compute(const ComputationInput& input, ComputationOutput *output) = 0;
};
```

Contract:

- The output is constructed with every component `MISSING`, so a component the provider leaves
  untouched is recorded as missing.
- A component the provider cannot produce from the input is **refused**: left `MISSING` with a
  diagnostic. A refusal is a result and is recorded.
- `compute()` returns `false` only when the day could not be computed for a reason outside the
  input (backend or license not available, resource failure). Nothing is recorded or settled for
  the day and it is computed again in the next cycle. The server is built without C++
  exceptions, so a provider cannot report failure by throwing.
- `compute()` must be deterministic: identical input and version give identical output. The
  result must not depend on the order of series, samples, profile entries or proxies.

**Additional inputs** are meant for estimation methods and are opt-in; `kpidirect` declares none.

- *Context series* belong to slots that feed no component (UPS load, outdoor temperature). A
  provider lists the slot tags in `contextSlots()` and gets every valid binding of these slots, with
  samples over the same range as component series. They are separate from component series, so a
  provider cannot sum them by mistake. "Context" and not "auxiliary", because `AUXILIARY` is the
  role of a component meter outside the summing level (§4.6).
- *Model parameters* are numbers. A provider declares name, unit, description and scope (facility
  or power domain) of each in `modelParameters()`. A set holds the values of one object that are in
  force on the day, all from one record. The provider gets all sets and decides itself how facility
  values apply to a domain without its own set. The name identifies the meaning: a parameter with
  another meaning or unit needs another name.

Storage and validity of sets is described in §4.10.

Diagnostics (`ComputationDiagnostic`: component or −1, DCI ID, code, affected interval, detail, name of
missing input) use stable codes: 1–12 are series level (`DUPLICATE_TIMESTAMP`, `TOO_FEW_SAMPLES`,
`NON_MEASURED_SAMPLE`, `NEGATIVE_VALUE`, `GAP_NOT_BRIDGED`, `COUNTER_DECREASE`,
`IMPLAUSIBLE_INCREMENT`, `UNRESOLVED_BOUNDARY`, `INTERVAL_WITHOUT_START`, `INTERVAL_AFTER_GAP`,
`UNCOVERED_TIME`, `INSUFFICIENT_COVERAGE`), 101–113 are component level (`PROFILE_INVALID`,
`SLOT_ABSENT`, `SLOT_LEVEL_AMBIGUOUS`, `BINDING_COUNT_MISMATCH`, `INPUT_REFUSED`,
`SUBSET_UNRESOLVED`, `NEGATIVE_RESULT`, `NO_VALID_PROXY`, `DEDUCTION_WITHOUT_MEASUREMENT`,
`PROXY_IGNORED_STATE`, `PROXY_USED`, `CONTEXT_INPUT_MISSING`, `MODEL_PARAMETER_MISSING`). They are
generic so that any provider can report through them. The last two are for additional inputs and name the
context slot or the parameter; `kpidirect` does not use them.

### 5.2 Registration and selection

```cpp
bool RegisterComputationProvider(const shared_ptr<ComputationProvider>& provider);
shared_ptr<ComputationProvider> FindComputationProvider(const wchar_t *id, uint32_t *methodId = nullptr);
```

A module calls `RegisterComputationProvider()` from its initialization. It records the method in
`kpi_methods` (engine `"kpi"`, tier from `isCommercial()`, coverage level from `coverageLevel()`)
and stores the provider under its ID; a second registration under the same ID is rejected. So is a
provider with invalid declarations: a context slot that is not of tier `CONTEXT`, a
parameter name that is empty, longer than 63 characters or has characters other than ASCII letters,
digits, `_`, `-` and `.`, or anything declared twice. Declarations are part of the provider entry in
the KPI catalog (`contextSlots`, `modelParameters`).

A facility selects its provider by ID. An empty ID disables the engine for the facility. A
provider that is not registered makes the facility skipped (`PROVIDER_NOT_REGISTERED`); there is
no fallback to another provider, because the method identity would then depend on which modules
are loaded.

### 5.3 What the engine does with the output

Applied to every provider alike (`kpi_engine.cpp`):

- `methodId` of every component is set to the registry ID of the provider, whatever the provider
  wrote.
- A component with a value that is not a finite number is recorded as `MISSING`; bounds that are
  not finite are dropped; a completeness that is not finite becomes 0.
- **EIT basis.** The reported lowest basis may not exceed the highest basis among the `eed.eit`
  inputs (0 when the only input is a proxy), unless the quality of `EIT` is `ESTIMATED`; shares
  must sum to 1 within 10⁻⁶ when `EIT` is not zero. A basis that fails is recorded as unknown
  (−1) with a warning in the server log.
- **Subsets.** `EDC_BG ≤ EDC_GROSS`, `RES_OS ≤ EDC_GROSS` and `WIN_FRE ≤ WIN` are checked on the
  values where both sides are present. A violation is logged and posted as
  `SYS_KPI_SUBSET_VIOLATION`; values are stored as returned and never clamped.

### 5.4 Provider `kpidirect`

The open provider is the server module `src/server/kpidirect` (`kpidirect.nxm`), method ID
`kpidirect`, version `1.0`, input margin 3600 s, no bounds (coverage level 0). It does arithmetic
only and never estimates:

- counter differences for `COUNTER`, trapezoid integration for `RATE`, sums for `INTERVAL`, over
  the actual length of the day, bridging gaps up to `min(4 × nominal interval, 3600 s)`;
- every `PRIMARY` series must cover the whole day and their number must equal the expected count
  of the profile, otherwise the component is `MISSING`;
- `EDC_BG` and `RES_OS` are added to `EDC_GROSS`, and `WIN_FRE` to `WIN`, unless the parent slot
  is summed at Facility level; an unresolved generator or on-site renewable subset refuses
  `EDC_GROSS`, an `ABSENT` freshwater slot does not refuse `WIN`;
- proxies are applied pro rata to the day length and mark the component `PROXY`;
- `NOT_APPLICABLE` gives 0 with quality `MEASURED`, bounds [0, 0] and completeness 1.

The full rules, constants and diagnostics are in the method specification
(`KPIDirect_Method_Specification.md`). The two source files of the method
(`integrate.cpp`, `compose.cpp`) depend on libnetxms only, so the unit test builds them without
the server and checks them against the reference implementation's vectors.

A commercial estimation provider registers through the same interface from a private module; it
is not part of this tree.

---

## 6. Daily computation

### 6.1 Records

```
kpi_daily_records
   facility_id     integer      not null
   record_day      integer      not null   -- YYYYMMDD, facility-local
   component       integer      not null   -- EnergyComponent
   value           SQL_DOUBLE   null       -- null if and only if quality is MISSING
   quality         integer      not null
   lower_bound     SQL_DOUBLE   null       -- null if value has no bounds
   upper_bound     SQL_DOUBLE   null
   completeness    SQL_DOUBLE   not null
   method_id       integer      not null   -- kpi_methods.id
   state           char(1)      not null   -- '0' provisional, '1' settled
   basis           integer      null       -- EIT rows only: lowest measurement basis, -1 if unknown
   basis_shares    varchar(63)  null       -- EIT rows only: "s0;s1;s2;s3"
   input_digest    varchar(64)  not null
   computed_at     SQL_INT64    not null
   PRIMARY KEY(facility_id, record_day, component)

kpi_daily_diagnostics
   facility_id, record_day, seq            -- seq: order as returned by the provider
   component       integer      not null   -- -1 for series-level entries
   dci_id          integer      not null   -- 0 for component-level entries
   code            integer      not null
   time_from, time_to  SQL_INT64 not null  -- 0 if not applicable
   detail          SQL_DOUBLE   null
   PRIMARY KEY(facility_id, record_day, seq)
```

A computed day always has eight records, one per component, also when every component is
missing, so the day is accounted for. Records and diagnostics of a day are replaced together in
one transaction. They have no retention and are deleted only with the facility.

### 6.2 Cycle

The scheduled task `System.KPIEngineCycle` runs hourly (`15 * * * *`) and calls
`RunKpiEngineCycle()`. Facilities are processed one by one; a cycle does nothing if another
cycle is still running. For each facility:

1. Take the computation lock of the facility without waiting. If a computation on request holds
   it, the facility is skipped in this cycle.
2. Check the facility. It is skipped, with the reason available in its status, when no provider
   is selected (`ENGINE_DISABLED`), the provider is not registered
   (`PROVIDER_NOT_REGISTERED`), there is no time zone rule (`TIME_ZONE_UNAVAILABLE`), it is in
   design (`FACILITY_IN_DESIGN`), or declarations or the metering profile cannot be read from
   the database (`DATABASE_FAILURE`). A read failure is never taken as "nothing declared": days
   could otherwise be computed as missing or without clipping, and settled that way.
3. Resolve bindings once, keep bindings and profile entries of slots that feed a component, and
   find or create the mirrored DCIs (§6.6).
4. Select days (`PlanKpiEngineDays()`), oldest first. The last computable day is the day before
   the facility-local day of `now − margin`, because samples after the end of a day are needed
   to resolve its boundary. The first day is the earliest day with records or, for a facility
   without records, `settlement lag` days before the last computable day; not earlier than the
   clip day. Settled days are left out. At most 31 days are processed per cycle.
5. Process each day (§6.3). If a day fails (database failure, or the provider returns `false`)
   the rest is left for the next cycle. The loop also stops on server shutdown.

### 6.3 Processing of one day

1. Assemble the input: for every binding, and for every binding of a context slot the provider
   declares, the samples over `[dayStart − margin, dayEnd + margin]` read with attributes, the
   effective profile, and the proxies and sets of model parameters in force.
2. Calculate the **input digest**: SHA-256 over a canonical serialization of the input and the
   time zone rule text (`kpi_digest.cpp`). The serialization is versioned, uses fixed-width
   little-endian integers, IEEE 754 bit patterns with one canonical NaN, and length-prefixed
   UTF-8, and sorts series by DCI ID, samples by time, profile entries by tag and proxies by ID,
   so the digest does not depend on input order. It covers all binding fields, all samples with
   their attributes, all profile fields and all proxies. A change of binding, unit, summing
   level, profile state, proxy, time zone or any sample therefore changes the digest.
   The first byte is the format: `0x01`, or `0x02` for input with context series or model
   parameters, which follow the elements of format `0x01`. Input without them keeps format `0x01`,
   so digests stored earlier stay valid. Digests of both formats are pinned by a unit test
   (`test-libnxcore`): they must not change between server versions.
3. If the stored records of the day have the same digest and method registry ID, the day is up
   to date: the provider is not called, and the day is settled if its settlement point is
   reached.
4. Otherwise call the provider, apply the checks of §5.3, write records and diagnostics, and
   write the mirrored samples.

**Settlement.** The settlement point of a day is `dayEnd + settlement lag × 86 400 s`. Until
then the day is provisional and is recomputed in every cycle in which its input has changed,
which absorbs late data. At the settlement point the day becomes settled; a day first computed
after its settlement point is settled at once. The cycle never touches a settled day.

### 6.4 Computation on request

| Function | Days processed | Records written |
|---|---|---|
| `ComputeKpiDays()` | computable days of the range that have no records | new days only; existing records are never touched |
| `RecomputeKpiDays()` | every computable day of the range, provisional and settled | days whose result differs; days keep their state |

Both leave out days before the clip day and days that are not computable yet, accept at most
3660 days per request, stop at the first day that fails, and return `RCC_INTERNAL_ERROR` if the
provider could not compute a day (days before it are kept).

Recomputation needs a reason and is audited (`AUDIT_OBJECTS`, object = facility) with the old
and new values of every changed component and the digests of the day. It is also where
determinism is checked: if a day with the same digest and method version gives a different
result, the stored records are kept and `SYS_KPI_NONDETERMINISTIC_METHOD` is posted. Values are
compared as they read back from the database, with a tolerance of 10⁻⁶ + 10⁻⁹·|x|.

For clients, a range of up to 31 days is processed synchronously and a longer one as a
background task; background tasks for one facility run one after another (§10).

### 6.5 Locking

Computation is exclusive per facility (`Facility::lockKpiComputation()`, RAII
`KpiComputationLock`). The cycle does not wait for the lock. Compute, recompute, DCI resync and
snapshot freeze wait up to 5 seconds and then fail with `RCC_OPERATION_IN_PROGRESS`. Other
facilities are not affected. A long computation stops between days on server shutdown
(`RCC_OPERATION_CANCELLED`); days processed before that are kept.

A second lock, `g_kpiSnapshotLock`, is held while a snapshot is frozen and while a declaration is
checked against existing snapshots and stored, so a declaration cannot be replaced between its
check and the insert of a snapshot built from it. It is taken after the computation lock.

### 6.6 Mirrored DCIs

On each facility with the engine enabled there is one DCI per component with origin "computed",
found by system tag and created when missing; an existing one is never changed:

| Name | System tag | Unit |
|---|---|---|
| `KPI.Component.EIT` … `KPI.Component.REUSE` | `kpi.component.eit` … `kpi.component.reuse` | kWh (m³ for `WIN`, `WIN_FRE`) |

They are created with data type float and a retention time of 3660 days, which the operator can
change like on any DCI. Each written day gives one sample per component at the **start** of the
facility-local day, with the attributes of the record. A missing component has no sample (and a
sample of a day whose component became missing is removed).

Daily records are the authoritative store. The DCIs are a view of them for charts, thresholds
and dashboards, and `ResyncKpiDcis()` rebuilds them from records. Regulatory quantities and KPIs
are not mirrored: they depend on a definition set and would have to be rewritten in history when
it changes.

### 6.7 Metering outage events

A component is **in outage** when it is `MISSING` on the last recorded day of the facility and that
day has no `SLOT_ABSENT` diagnostic for it. Configuration faults (wrong number of meters, ambiguous
summing level) lose the day like a dead meter and count as well; slots that are not declared do not.

| Change on the last recorded day | Event |
|---|---|
| component gets into outage | `SYS_KPI_COMPONENT_MISSING`: day, component, `reason` (code of the component diagnostic, `UNSPECIFIED` if the provider gave none), number of refused DCIs, readable details with those DCIs |
| component is not in outage anymore | `SYS_KPI_COMPONENT_RESTORED`: day, component, number of lost days with the first and the last of them |

There is one event per outage, not per lost day. Lost days stay in the records and in the gap map
after the outage is over. The default event processing policy generates an alarm per facility and
component and terminates it.

The state is not stored separately: it is read from records and diagnostics of the last recorded day
before days are processed, and compared after a write (`CheckOutages()`).

- The **cycle** compares after every written day that is not older than the last recorded one, so
  an outage that began and ended while the server was down is reported.
- **Compute and recompute requests** compare once, after the whole range, so computation of history
  does not report every outage of the past.
- Late data or recomputation that gives the last recorded day a value ends the outage. Changes of
  older days post nothing.

The verdict is that of the daily computation, so the event comes when the day is computed, about an
hour after its end, and a collection gap that costs no value posts nothing. Names of refused DCIs
and their owners are part of the event and are visible to every user with access to events of the
facility, also when the user has no access to the owner object.

---

## 7. Window derivation

`DeriveKpiWindow(facility, dayFrom, dayTo, set, &window)` (`kpi_derive.cpp`) reads stored records
and the ledger. It never calls a provider and stores nothing.

1. **Clip.** Days before entry of the facility into operation, by the declaration in force on
   the last day of the window, are outside the window (`GetKpiWindowStart()`). There is no
   window if the facility is in design on the last day or enters operation after it. Derivation,
   ledger qualification, the gap map and snapshots all use this start, so they count the same
   volumes.
2. **Component totals** (`ComponentTotal`), per component: the sum over days with a value; the
   worst quality among them; completeness as the mean over all days of the window with a day
   without a value counted as 0; the number of days in the window and of days without a value
   (no record, or `MISSING`). Bounds are the linear sum of daily bounds — bounds of all days are
   taken as fully correlated — and the total has no bounds if any day has none. The sum is
   isolated in `AggregateBounds()`.
3. **EIT basis**: the lowest daily basis, and shares weighted by daily EIT.
4. **Definition set**: the one given, or `DefaultDefinitionSet(year of the last day)`. One set
   applies to the whole window, and its ID and version are part of the result.
5. **Ledger totals** for the window (§8.3).
6. **Composition** by the set (§7.1) with interval arithmetic: sum, difference
   `[l₁ − u₂, u₁ − l₂]`, quotient over the four corner ratios. Ledger volumes are exact. A
   result has bounds only if all its operands have.
7. **Flags**: `nonConformantBasis` when the lowest EIT basis is below the minimum of the set
   (KPIs are still derived); `negativeOnSiteRenewable` when on-site adjustments deduct more than
   the on-site renewable generation of the window.
8. **Rating class**, only for a window that is a calendar year or exactly the 12 months ending
   on its last day (`classApplicable`): class of the value, classes of its lower and upper bound,
   and the distance from the value to the nearest threshold. Without bounds all three classes
   are the same.

A quantity or KPI that cannot be given has a reason instead of a value (`Undefined`):

| Reason | Meaning |
|---|---|
| `MISSING_INPUT` | a required component has no value on at least one day of the window |
| `ZERO_DENOMINATOR` | the denominator is zero or its interval contains zero |
| `NOT_IN_SET` | the definition set does not define the quantity |
| `FACTOR_NOT_DECLARED` | carbon derivation only (§7.2): a day of the window has energy from a source with no emission factor in force |

Numerator and denominator are totals over the whole window, so one missing day in a component
makes every KPI that needs it undefined for that window.

### 7.1 Definition sets

A regulatory definition set holds the formulas, parameters, ledger qualification rules, rating
scale and list of reportable data points in force for a reporting period
(`RegulatoryDefinitionSet` in `nms_core.h`). Sets are compiled into the server
(`kpi_defsets.cpp`). Any change to a formula or parameter is a new version of the set, in a
release. At startup each compiled set is recorded in `kpi_definition_sets` (ID, version, display
name, parameters as JSON), whose rows are never updated or deleted, so results stay attributable
to the version they were derived with.

One set exists, and it is the default for every year: **`EED-2026` version `2`** — Delegated
Regulation (EU) 2024/1364 with the data centre rating scheme (act C(2026) 3472).

| Parameter | Value |
|---|---|
| `minimumEitBasis` | 2 |
| `wueUnitScale` | 1000 (m³/kWh to L/kWh) |
| `classRoundingDecimals` | −1 (values are compared with thresholds unrounded) |
| `capLeef` | false |
| `ncMaxAssetAgeYears` | 10 |

Composition (`ComposeEed2026()` in `kpi_compose.cpp`):

```
EDC      = EDC_GROSS − HU
ERES_OS  = RES_OS + on-site adjustments of renewable energy (ledger)
ERES_TOT = ERES_OS + ERES_PPA + ERES_GOO
ENUC_OS  = on-site adjustments of nuclear energy (ledger)
ELE_TOT  = ERES_TOT + ENUC_OS + ENUC_PPA + ENUC_GOO

PUE  = EDC / EIT
WUE  = WIN_FRE / EIT × wueUnitScale
ERF  = REUSE / EDC
REF  = min(ERES_TOT / EDC, 1)
LEEF = ELE_TOT / EDC
```

WUE is computed from freshwater input only, because Annex III point (b) of the amended
regulation defines it so (WUE = WIN-FRE ⁄ EIT). Total water input `WIN` is a stored component
and a reportable data point, but it enters no KPI. LEEF is the Low-Emission Energy Factor added
by the act as Annex III point (e): the part of `EDC` covered by low-emission energy, which is
renewable and nuclear energy together (`ELE_TOT`, Annex II point (v)). It is the counterpart of
REF with nuclear energy added to the numerator, and it has no rating class.

Regulatory quantities (`RegQuantity`): `EDC`, `EIT`, `WIN`, `WIN_FRE`, `REUSE`, `ERES_OS`,
`ERES_PPA`, `ERES_GOO`, `ERES_TOT`, `ENUC_OS`, `ENUC_PPA`, `ENUC_GOO`, `ELE_TOT`, and the
new-capacity parts `ERES_PPA_NC`, `ERES_GOO_NC`, `ENUC_PPA_NC`, `ENUC_GOO_NC`.

Rating scale, thresholds as inclusive upper limits of classes A to F, G above the last:

| KPI | A | B | C | D | E | F |
|---|---|---|---|---|---|---|
| PUE | 1.15 | 1.25 | 1.35 | 1.5 | 1.7 | 1.9 |
| WUE | 0.1 | 0.2 | 0.4 | 0.6 | 0.8 | 1.0 |

The class is indicative: the class of record is the one attributed by the European database.

Reportable data points of the set, with the source that satisfies each of them in the gap map:
`E_DC` (`eed.edc`, with `eed.reuse_upgrade` deducted, so both slots need a source), `E_IT`,
`E_DC_BG`, `W_IN`, `W_IN_FRE`, `E_REUSE`, `E_RES_OS` (their slots), and from the ledger
`E_RES_PPA`, `E_RES_GOO`, `E_NUC_OS` (on-site adjustments), `E_NUC_PPA`, `E_NUC_GOO`, each PPA
and GOO point also as `_NC`.

There is no per-facility override of the default set. Derivation and ledger qualification take
an optional set ID; a snapshot is always frozen under the default set of its year.

### 7.2 Carbon usage effectiveness

Carbon usage effectiveness (CUE, ISO/IEC 30134-8) is not an indicator of the regulation, so it
is not part of a regulatory definition set. It is a separate derivation over the same daily
records and the same clipped window (`DeriveCarbonWindow()` in `kpi_compose.cpp`, called by
`DeriveKpiWindow()`), with its own method ID and version: **`CUE-LB` version `2`**,
location-based, with emission factors declared for the facility. The method is recorded in
`kpi_definition_sets` like a definition set, and a change to the formula is a new version.
Version `1` (release 7.1.0) took negative daily grid energy as it was; version `2` takes it as
zero.

```
E_GRID(day) = max(EDC_GROSS − EDC_BG − RES_OS − HU, 0)
CO2_DC      = Σ over days (E_GRID × gridEmissionFactor + EDC_BG × generatorEmissionFactor) / 1000
CUE         = CO2_DC / EIT                                              [kgCO2eq/kWh]
```

- **Factors** are facility declarations in gCO2eq/kWh (§4.8). The factor applied to a day is the
  one in force on that day, so a window with a change of factor inside is weighted by the energy
  of each day. The generator factor is per kWh of electrical output, because that is what
  `EDC_BG` meters; efficiency of the generator is part of the declared number.
- **Basis** of the factors (direct or lifecycle, production or consumption based, source and
  year) is the operator's choice and is recorded as text in `emissionFactorBasis`; the engine
  does not interpret it. Grid carbon intensity collected by the `entsoe` subagent is not an
  input of this method.
- **Energy generated on site from renewable sources** (`RES_OS`) carries zero emissions. Any
  part of `EDC_GROSS` that is neither `EDC_BG` nor `RES_OS` is taken as grid energy.
- **Reused energy** gives no credit. Energy for upgrade of reused heat (`HU`) is outside the
  boundary, as it is in `EDC`, so with the grid as the only source CUE is the grid factor (in
  kgCO2eq/kWh) multiplied by PUE.
- **Export** gives no credit. A day on which `EDC_BG + RES_OS + HU` exceeds `EDC_GROSS` (energy
  exported to the grid, or a metering fault) has no grid energy; each bound is cut at zero the
  same way.
- **Bounds**: factors are taken as exact, and bounds of daily records are propagated by interval
  arithmetic with bounds of all days taken as fully correlated. Grid energy is a difference of
  components that can share meters, so its bounds are wider than the meters alone would give.

The result (`CarbonWindow`) has grid and generator energy, emissions of each and in total, CUE,
the factors applied with the days they were applied to, the basis text in force on the last day,
and the flag `negativeGridEnergy`, set when on at least one day generation on site and heat
upgrade exceed gross energy supply by more than 1 Wh. It also records, for the gap map, whether
some day has energy from a source and no factor in force (`gridFactorMissing`,
`generatorFactorMissing`); these are set whatever other days of the window are missing, and are
not part of the window document.

A value is `MISSING_INPUT` for a window with a day that has no value in a component it needs,
and emissions are `FACTOR_NOT_DECLARED` when a day has energy from a source and no factor in
force for it; missing input takes precedence. A facility with no generator energy does not need
a generator factor. CUE is `ZERO_DENOMINATOR` or `MISSING_INPUT` by `EIT`, as PUE is.

---

## 8. Energy attribute ledger

### 8.1 Entries

Contracted energy attributes are not metered, so the operator enters them:

```
kpi_ledger_entries
   id                  integer        not null
   facility_id         integer        not null
   kind                char(1)        not null   -- '0' PPA, '1' guarantee of origin, '2' on-site adjustment
   energy_type         char(1)        not null   -- '0' renewable, '1' nuclear
   quantity            SQL_DOUBLE     not null   -- kWh
   period_from         integer        not null   -- first facility-local day covered
   period_to           integer        not null   -- last day covered, inclusive
   asset_commissioned  integer        not null   -- commissioning or last substantial refurbishment; 0 = not stated
   production_from     integer        not null   -- guarantee of origin: production period; 0 = not stated
   production_to       integer        not null
   same_zone           char(1)        not null   -- '1': production in the bidding zone or Member State of the facility
   external_ref        varchar(127)   null       -- certificate or contract number
   justification       varchar(1023)  not null
   created_by          integer        not null
   created_at          SQL_INT64      not null
   superseded_by       integer        not null   -- 0 = current
   PRIMARY KEY(id)
```

The table is append only; only `superseded_by` is ever updated. An entry is corrected by
superseding it and withdrawn by superseding it with quantity 0. Entries are kept after the
facility is deleted. Additions and supersessions are audited.

Validation of an entry: quantity is a finite number, negative only for an on-site adjustment of
renewable energy; the covered period is valid; a commissioning day is not given for an on-site
adjustment; a production period and the same-zone statement are given only for a guarantee of
origin; justification is mandatory.

An on-site adjustment adds generation on site that no slot sees or, when negative, deducts
metered generation whose guarantees of origin the facility does not own and cancel.

Ledger entries never reach a provider, `idata` or daily records.

### 8.2 Qualification

Qualification is a function of the definition set, per entry and reporting year, and is never
stored outside snapshots. `EED-2026` (`QualifyEed2026()` in `kpi_qualify.cpp`, Annex III
point (2) of the act):

- An entry whose covered period does not overlap the year does not qualify
  (`OUTSIDE_REPORT_YEAR`).
- An entry counts for the part of its covered period inside the year, pro rata by days
  (`PERIOD_PARTLY_OUTSIDE` when part is outside).
- It feeds `ERES_PPA` / `ENUC_PPA`, `ERES_GOO` / `ENUC_GOO`, or (adjustment) `ERES_OS` /
  `ENUC_OS`, by kind and energy type.
- A PPA or guarantee of origin also feeds the stricter `_NC` quantity if its production asset
  was commissioned or substantially refurbished on or after January 1 of the year
  `ncMaxAssetAgeYears` before the reporting year (`ASSET_AGE_UNKNOWN`, `ASSET_TOO_OLD`
  otherwise).
- A guarantee of origin feeds `_NC` only if, in addition, its production is stated to be in the
  bidding zone or Member State of the facility (`ZONE_NOT_MATCHED`) and its covered period and
  production period lie in the same unit of the `goGranularity` declaration in force on
  December 31 of the year — calendar year, month, or day (`GRANULARITY_NOT_DECLARED`,
  `PRODUCTION_PERIOD_MISSING`, `PERIOD_EXCEEDS_GRANULARITY`, `PRODUCTION_PERIOD_MISMATCH`). The
  ledger has day resolution, so hourly matching is expected to be done before the entry is made.
- An adjustment never feeds an `_NC` quantity.

Requirements that only the operator can know — certificates purchased and cancelled, production
in an interconnected bidding zone, no counting for another data centre — are confirmed by making
the entry and are not checked. Numeric values of the reasons (`LedgerReason`) are stored in
snapshots and never change.

### 8.3 Volume of a window

`SumLedgerEntries()` qualifies each current entry for every reporting year that both the window
and the covered period of the entry touch. Of the volume qualifying in a year, the window gets
the share of the days of the entry in that year that lie in the window. A window equal to a
calendar year so gets exactly the volume qualifying in that year, and a month or a rolling
window gets its share by days, which keeps REF and LEEF defined for them.

The window result lists one contribution per entry and year (also for entries that do not
qualify) and the IDs of the entries with volume in the window.

---

## 9. Annual snapshots and gap map

### 9.1 Snapshots

```
kpi_annual_snapshots
   id              integer        not null
   facility_id     integer        not null
   reporting_year  integer        not null   -- facility-local calendar year
   version         integer        not null   -- 1..n per facility and year
   supersedes      integer        not null   -- ID of previous version; 0 for version 1
   set_id          varchar(31)    not null
   set_version     varchar(31)    not null
   frozen_at       SQL_INT64      not null
   frozen_by       integer        not null   -- 0 if frozen automatically
   reason          varchar(1023)  null       -- mandatory for version 2 and later
   content         SQL_TEXT       not null   -- JSON document
   PRIMARY KEY(id), UNIQUE(facility_id, reporting_year, version)
```

`FreezeKpiSnapshot()` freezes a year when every day from January 1, or from entry of the
facility into operation, to December 31 is settled. Rows are insert only: the server has no
update or delete for the table, and snapshots are kept after the facility is deleted. Freezing a
year that already has a snapshot stores the next version, which supersedes the latest one and
needs a reason.

`content` (`"format": 4`, compact JSON with sorted keys) can be read without any other record:

| Key | Content |
|---|---|
| `reportingYear`, `server` | year; server version and build tag |
| `facility` | ID, name, time zone name and rule text, provider ID |
| `definitionSet` | ID, version, parameters |
| `window` | the derived window of the year in the same format as a live window (§10.2): component totals, quantities, KPIs, EIT basis, flags, rating classes, and the ledger contributions with their qualification |
| `days` | every day: state, digest, each component with value, quality, bounds, completeness and method, and stored diagnostics |
| `methods` | method registry rows referred to by the days |
| `profile`, `profileAsOf` | effective metering profile and the time it was read |
| `bindings` | valid bindings, rejected candidates and summing levels |
| `declarations` | every declaration record in effect on any day of the year |
| `proxyDeclarations` | proxy declarations valid on any day of the year, superseded ones included with `supersededBy` and `createdAt` |
| `modelParameterSets` | sets of model parameters (§4.10) effective before the end of the year, for all providers, superseded and replaced ones included |

Time zone, provider, profile and bindings have no history, so those at the moment of freeze are
recorded; the digest of each day covers what the day was actually computed from. Superseded
proxies and sets of model parameters are included because settled days are not computed again and may have been computed with
a record that was superseded later. Daily values are included because daily records are deleted
with the facility and the snapshot is what remains.

The scheduled task `System.KPISnapshotFreeze` (hourly, `45 * * * *`) freezes version 1 of every
year that has a settled December 31 and no snapshot. It never supersedes. A year that cannot be
frozen yet is tried again in the next run.

Events `SYS_KPI_SNAPSHOT_FROZEN` and `SYS_KPI_SNAPSHOT_SUPERSEDED` are posted with the facility
as source, and every freeze is audited.

**State of a year** (`GetKpiSnapshotStatus()`): `NONE` (no snapshot, can be frozen), `BLOCKED`
(no snapshot, with the first day that is not settled) or `FROZEN`. A frozen year is **stale**
when something it was built from changed after the freeze: a daily record of the year was
recomputed with another result, a ledger entry covering the year was added (also by
superseding), or a declaration effective in the year was made. Staleness is reported, not
prevented; the remedy is a new version.

### 9.2 Gap map

`BuildGapMap(facility, from, to, userId)` (`kpi_gapmap.cpp`) answers "what is missing for this
facility to report" in one JSON document:

- state of the engine, and for each day of the window its state, the quality of each component
  and the stored diagnostics;
- reportable data points of the default definition set, each with its source and whether it is
  satisfied. A slot is a source when it is metered and has primary bindings, is proxied and has
  a proxy in force in the window, or is declared not applicable; a ledger data point is
  satisfied when a qualifying entry contributes volume to the window;
- for each first-class slot: stored profile record, effective entry, summing level and whether
  it is declared, issues (§4.6), valid bindings with sample presence, rejected candidates with
  reasons, and proxies in force with their effect;
- for each context slot that some DCI is tagged with or that the provider of the facility declares
  (`requiredByProvider`): valid bindings and rejected candidates;
- model parameters declared by the provider of the facility, with values in force on the last day of the
  window for each object; `missing` if there are none;
- achieved EIT measurement basis over the window, estimated from stored samples;
- ledger entries covering days of the window in operation, with their qualification;
- state of the annual snapshot of each reporting year the window touches;
- declarations missing on the last day of the window, and emission factors that carbon
  derivation of the window needs (§4.8, §7.2).

Sample presence of a binding is the number of stored values against the number expected from the
nominal collection interval (no expectation for event-driven series), plus counts by quality
from sample attributes. A power series whose latest value exceeds the rated power of its domain
by more than 20 % gets the warning `RATED_POWER_EXCEEDED`.

Bindings on objects the requesting user cannot read are reduced to IDs.

---

## 10. Access

### 10.1 Rights and attribution

- Reading KPI data needs `OBJECT_ACCESS_READ` on the Facility.
- Every change of KPI data — metering profile, declarations, proxies, ledger, compute,
  recompute, DCI resync, snapshot freeze — needs `OBJECT_ACCESS_MANAGE_KPI` (`0x100000000`,
  `manageKpi` in JSON) on the Facility. The right is not part of any default access list and
  must be granted.
- Provider and settlement lag are properties of the Facility object and need
  `OBJECT_ACCESS_MODIFY`, as do the tag, related object and unit of a DCI on the object that
  owns it. A binding is ordinary DCI configuration.
- Functions that change something take the session (`GenericClientSession`) and record its user
  in `created_by` / `frozen_by` and in the audit log (`AUDIT_OBJECTS`, object = facility). A
  null session means the system or the local server console (user 0).

### 10.2 One representation

Each KPI entity has one JSON serializer in the core (`kpi_json.cpp`), and the documents served to
clients are built in `kpi_api.cpp`. The WebAPI returns these documents as they are, NXCP carries
them in one JSON field, the Java client maps them to classes with gson, NXSL returns them as
JSON objects, and AI tools return them as text. Changes accept the same JSON through
`...FromJson()` functions in the core. There are no NXCP field layouts for KPI data.

Conventions: days are `"YYYY-MM-DD"`, times are ISO 8601, enumerations are symbolic names, an
undefined value carries its reason. A snapshot is served exactly as it was stored.

A window document has `dayFrom`, `dayTo`, `setId`, `setVersion`, `components`, `quantities`,
`kpis`, `eitBasis`, `nonConformantBasis`, `negativeOnSiteRenewable`, `classApplicable`,
`pueClass`, `wueClass`, `ledger`, `ledgerEntryIds` and `carbon` (§7.2: `methodId`,
`methodVersion`, `cue`, `emissions`, `gridEmissions`, `generatorEmissions`, `gridEnergy`,
`generatorEnergy`, `gridFactors`, `generatorFactors`, `factorBasis`, `negativeGridEnergy`).
Default window of a read request: last day = yesterday in facility-local time, first day =
January 1 of that year. Compute and recompute have no defaults, because they change stored
records.

A failed change returns an RCC and, in addition, a reason text for the operator.

### 10.3 NXCP

All KPI commands are dispatched to `ClientSession::processKpiRequest()` in `kpi_session.cpp`.
A request carries the facility in `VID_OBJECT_ID` and its parameters as a JSON document in
`VID_JSON_DOCUMENT`; the response carries the result document in the same field and, when a
request is rejected, the reason in `VID_ERROR_TEXT`. There are no KPI-specific fields. The
catalog request has no object and no access check. Content of a snapshot follows the response
of `CMD_GET_KPI_SNAPSHOT` as a file transfer, exactly as stored.

| Command | Code | Purpose |
|---|---|---|
| `CMD_GET_KPI_CATALOG` | 0x0256 | slots, providers, definition sets, declaration keys |
| `CMD_GET_KPI_STATUS` | 0x0257 | engine state and snapshot state per year |
| `CMD_GET_KPI_DAILY_RECORDS` | 0x0258 | daily records, with or without diagnostics |
| `CMD_DERIVE_KPI_WINDOW` | 0x0259 | derived window |
| `CMD_GET_KPI_GAP_MAP` | 0x025A | gap map |
| `CMD_GET_KPI_CONFIGURATION` | 0x025B | profile, declarations, proxies and sets of model parameters with history, clip day |
| `CMD_SET_KPI_PROFILE_RECORD`, `CMD_DELETE_KPI_PROFILE_RECORD` | 0x025C, 0x025D | metering profile |
| `CMD_SET_KPI_DECLARATION` | 0x025E | facility declaration |
| `CMD_MODIFY_KPI_PROXY` | 0x025F | add, supersede or end a proxy |
| `CMD_COMPUTE_KPI_DAYS`, `CMD_RECOMPUTE_KPI_DAYS` | 0x0260, 0x0261 | computation on request |
| `CMD_RESYNC_KPI_DCIS` | 0x0262 | rebuild mirrored DCIs |
| `CMD_GET_KPI_LEDGER`, `CMD_ADD_KPI_LEDGER_ENTRY`, `CMD_SUPERSEDE_KPI_LEDGER_ENTRY`, `CMD_GET_KPI_LEDGER_QUALIFICATION` | 0x0263–0x0266 | ledger |
| `CMD_GET_KPI_SNAPSHOTS`, `CMD_GET_KPI_SNAPSHOT`, `CMD_FREEZE_KPI_SNAPSHOT` | 0x0267–0x0269 | snapshots |
| `CMD_GET_DCI_SAMPLE_ATTRIBUTES` | 0x026A | sample attributes of DCI history (§10.6) |
| `CMD_MODIFY_KPI_MODEL_PARAMETERS` | 0x026B | add or supersede a set of model parameters |

### 10.4 WebAPI

Handlers are in `src/server/webapi/kpi.cpp`; every path is described in `openapi.yaml` under the
tag "Energy KPI". Paths below are relative to `/v1/objects/{object-id}/kpi`.

| Method and path | Purpose |
|---|---|
| `GET /v1/kpi/catalog` | catalog (no object) |
| `GET` (the prefix itself) | engine status and snapshot state per year |
| `GET /records` | daily records (`from`, `to`, `diagnostics`) |
| `GET /window` | derived window (`from`, `to`, `definitionSet`) |
| `GET /gap-map` | gap map (`from`, `to`) |
| `GET /metering-profile`, `PUT` and `DELETE /metering-profile/{slot}` | metering profile |
| `GET` and `POST /declarations` | declarations with history; declare a value |
| `GET` and `POST /proxies`, `POST /proxies/{id}/supersede`, `POST /proxies/{id}/end` | proxies |
| `GET` and `POST /model-parameter-sets`, `POST /model-parameter-sets/{id}/supersede` | model parameters |
| `POST /compute`, `POST /recompute`, `POST /resync` | computation on request, DCI resync |
| `GET` and `POST /ledger`, `POST /ledger/{id}/supersede`, `GET /ledger/qualification` | ledger |
| `GET` and `POST /snapshots`, `GET /snapshots/{id}` | snapshot list, freeze, content as stored |

Compute and recompute answer 200, or 202 with a task ID when they run as a background task.
`RCC_INCOMPATIBLE_OPERATION` and `RCC_OPERATION_IN_PROGRESS` (facility cannot be processed, or
is being computed) map to 409, `RCC_INVALID_ARGUMENT` to 400, missing right to 403. Class
attributes of the three object classes are the property groups `facility`, `powerDomain` and
`coolingZone` of the generic object resource.

### 10.5 Other interfaces

- **Java client**: one `NXCSession` method per command (`getKpiCatalog()`, `getKpiStatus()`,
  `deriveKpiWindow()`, `getKpiGapMap()`, `freezeKpiSnapshot()` and so on) and document classes
  in `org.netxms.client.kpi`. A rejected request is a `KpiRequestException` with the reason
  given by the server.
- **Management console (nxmc)**, package `modules/kpi`: object views Energy KPIs, KPI Daily
  Records, KPI Gap Map, Energy Attribute Ledger (with qualification), KPI Proxies, KPI Model
  Parameters and Annual Snapshots (with comparison of a frozen window against current data); facility property pages
  Metering Profile and Declarations, which send each change at once; context menu actions to
  compute missing days, recompute days and resync DCIs. The provider selector of a facility and
  the "interpretation" selector of a DCI take their lists from the catalog.
- **NXSL** is read-only, because a script has no user identity and every regulatory act must
  have one. Class `Facility`: attributes `providerId`, `settlementLag`, `isEngineEnabled`,
  `kpiStatus` (status document); methods `deriveKpi(from, to, [definitionSet])` (window
  document) and `kpiRecords(from, to)` (daily records with diagnostics), days as
  `"YYYY-MM-DD"`. `PowerDomain` and `CoolingZone` expose their class attributes, and the
  container classes have methods to create objects of the model.
- **AI tools** (`src/server/aitools/kpi.cpp`): `get-facility-kpi` and `get-kpi-gap-map` for
  reading, and the skill `energy-kpi` for setup of measurement on an existing spatial model:
  `get-kpi-configuration`, `find-kpi-meter-candidates`, `bind-kpi-meters`,
  `set-kpi-metering-profile`, `set-kpi-declaration`, `add-kpi-proxy`, `supersede-kpi-proxy`,
  `end-kpi-proxy`, `set-kpi-computation-provider`, `compute-kpi-days`, `recompute-kpi-days`.
  Changes are recorded with the user of the chat and workstation "AI assistant". There are no
  tools for the ledger or for snapshots, and none that changes model parameters (their sets are part
  of `get-kpi-configuration`). Candidate search and bulk binding are core functions
  (`GetKpiMeterCandidatesDocument()`, `BindKpiMetersFromJson()`): every DCI is checked by the
  rules of §4.5 against the values it is about to get and is changed only if the resulting
  binding is valid; delta calculation and data type are never changed, and a system tag that is
  not a catalog tag is neither replaced nor removed.
- **Server console**: `kpi status`, `cycle`, `bindings`, `gapmap`, `profile [set|clear]`,
  `declare`, `declarations`, `proxy list|add|supersede|end`, `parameters list|add|supersede|end`, `records`, `diagnostics`,
  `compute`, `recompute`, `derive`, `ledger list|add|supersede|qualify`,
  `snapshot list|show|freeze`, `resync-dci`. Days are written `YYYYMMDD` here. Changing commands
  do not check object rights (the gate is access to the server console) and record the user of
  the console session.

### 10.6 Sample attributes for clients

History requests and their layout are not changed. Attributes of the samples that have
non-default ones are fetched separately for a DCI and time range
(`ReadSampleAttributesAsJson()`, at most 100 000 samples): on NXCP with
`CMD_GET_DCI_SAMPLE_ATTRIBUTES` (`NXCSession.getDciSampleAttributes()`), which needs read access
to the object or delegated access to the DCI; on the WebAPI with `attributes=true` on the DCI
history resource, which adds `sampleAttributes` to the response. It works for any DCI with
attributes, not only the mirrored ones. The history graph of the management console paints
quality and bounds of such samples on line charts.

---

## 11. Schema, events, tasks

**Tables**

| Table | Rows | After facility is deleted |
|---|---|---|
| `facilities`, `power_domains`, `cooling_zones` | class attributes | deleted with the object |
| `dci_sample_attributes` | attributes of DCI samples | follows the DCI |
| `kpi_methods` | method registry | never deleted |
| `kpi_definition_sets` | definition set registry | never deleted |
| `kpi_metering_profiles` | metering profile | deleted |
| `kpi_coverage_edges` | not used | deleted |
| `kpi_daily_records`, `kpi_daily_diagnostics` | daily records | deleted |
| `kpi_facility_declarations` | declarations (insert only) | kept |
| `kpi_proxy_declarations` | proxies (append only) | kept |
| `kpi_model_parameter_sets`, `kpi_model_parameter_values` | model parameters (append only) | kept |
| `kpi_ledger_entries` | ledger (append only) | kept |
| `kpi_annual_snapshots` | snapshots (insert only) | kept |

IDs of proxies, sets of model parameters, ledger entries and snapshots are allocated as `max(id) + 1` under a lock; there
is no ID generator for them. Small enumerations in `char(1)` columns are stored as digits.

nxdbmgr `check` deletes metering profile, coverage edge, daily record and diagnostic rows of
deleted facilities, and values of model parameters without a set; for the kept tables it only reports
rows of deleted facilities and never removes them.

**Events**

| Event | Code | Posted when |
|---|---|---|
| `SYS_KPI_NONDETERMINISTIC_METHOD` | 196 | recomputation from the same input by the same method version gave another result |
| `SYS_KPI_SUBSET_VIOLATION` | 197 | a subset component exceeds its parent |
| `SYS_KPI_SNAPSHOT_FROZEN` | 200 | version 1 of an annual snapshot was frozen |
| `SYS_KPI_SNAPSHOT_SUPERSEDED` | 201 | a later version of an annual snapshot was frozen |
| `SYS_KPI_COMPONENT_MISSING` | 205 | a component of a declared slot has no value on the last recorded day (§6.7) |
| `SYS_KPI_COMPONENT_RESTORED` | 206 | that component is not missing anymore |

**Scheduled tasks**: `System.KPIEngineCycle` (`15 * * * *`), `System.KPISnapshotFreeze`
(`45 * * * *`).

**Configuration parameters**: only the auto-bind and template auto-apply switches of the three
classes (§2.1). The engine has no tunable parameters: thresholds are constants of a method
version or a definition set version.

**Debug tags**: `kpi.engine`, `kpi.binding`, `kpi.profile`, `kpi.derive`, `kpi.ledger`,
`kpi.snapshot`, `kpi.gapmap`, `kpi.session`, `kpi.direct`.

---

## 12. Source map

| File | Content |
|---|---|
| `include/nxkpi.h` | sample attributes, components, bindings, provider interface (libnetxms only) |
| `src/server/include/nms_core.h` | all other engine types and exported functions |
| `core/facility.cpp`, `power_domain.cpp`, `cooling_zone.cpp`, `rack.cpp` | object classes |
| `core/kpi_catalog.cpp` | slot catalog and catalog document |
| `core/kpi_binding.cpp` | series classification, binding resolution, meter candidates and bulk binding |
| `core/kpi_profile.cpp` | metering profile |
| `core/kpi_declarations.cpp` | facility declarations, clip day, proxy declarations |
| `core/kpi_parameters.cpp` | sets of model parameters |
| `core/kpi_methods.cpp` | method registry and provider registration |
| `core/kpi_engine.cpp` | cycle, day processing, settlement, compute and recompute, mirrored DCIs, status |
| `core/kpi_digest.cpp` | input digest |
| `core/kpi_records.cpp` | daily records and diagnostics |
| `core/kpi_derive.cpp` | day arithmetic, window derivation, rating class |
| `core/kpi_defsets.cpp`, `kpi_compose.cpp`, `kpi_qualify.cpp` | definition set `EED-2026`: registry, composition, ledger qualification; carbon method `CUE-LB` |
| `core/kpi_ledger.cpp` | energy attribute ledger |
| `core/kpi_snapshot.cpp` | annual snapshots |
| `core/kpi_gapmap.cpp` | gap map |
| `core/kpi_json.cpp`, `kpi_api.cpp` | JSON documents and client-facing functions |
| `core/kpi_session.cpp`, `kpi_console.cpp` | NXCP handlers, server console commands |
| `core/dci_data_query.cpp`, `dbwrite.cpp`, `dcitem.cpp`, `hk.cpp` | sample attribute read, write and cleanup |
| `src/server/kpidirect/` | open computation provider |
| `src/server/webapi/kpi.cpp`, `src/server/aitools/kpi.cpp` | WebAPI handlers, AI tools |

(`core/` is `src/server/core/`.)

**Tests**: `tests/test-kpidirect` (provider against 33 reference vectors, each in three input
orderings), `tests/test-libnxcore/kpi_*.cpp` (catalog, classification, day planning, derivation,
ledger), `tests/test-server/kpi_*.cpp` (bindings, declarations, records, engine, gap map, ledger,
snapshots, client documents, against a database), `tests/integration/.../KpiTest.java` (Java
client against a running server).

---

## 13. Not implemented and known limitations

**Not implemented**

- **Carbon derivation other than `CUE-LB`** (§7.2): market-based CUE (supplier factors, PPA and
  guarantees of origin from the ledger), CUE weighted by hourly grid intensity (daily records
  carry no hourly grid energy), emission factors taken from the `entsoe` subagent, a factor per
  generator PowerDomain, and uncertainty of emission factors.
- **External lifecycle of a snapshot** (submitted, completed, labelled with the classes
  attributed by the European database). There is no table for it.
- **Estimation provider.** Only the provider interface exists in this tree. Quality classes
  `ESTIMATED` and `INTERPOLATED`, bounds, and coverage levels are carried everywhere but no
  shipped provider produces them.
- **AI tool for model parameters**: AI tools can read sets of model parameters but not add or supersede them.
- **Coverage topology**: `kpi_coverage_edges` is not used, and bindings carry no feed lineage.
- **Slots of cardinality `SINGLE`**: the catalog has none.
- **Per-facility choice of definition set**, and freezing a snapshot under a non-default set.
- **Evidence documents** of ledger entries: only a reference text is stored.
- **Early warning of a metering outage**: events (§6.7) follow the daily result. There is no event
  while the day is still running, and none for days that are not computed at all (provider not
  registered, no time zone). An outage alarm stays open if the engine is disabled for the facility
  while the outage lasts.
- **Slots for fuel or cogeneration inputs**, and a metered slot for nuclear generation on site.
- **Import of historical data** into DCI history.
- **Sample attributes in NXSL**: scripts see plain values only.
- **Candidate search and bulk binding outside AI tools**: the two core functions have no NXCP
  command and no WebAPI resource, and the complete configuration document (with clip day) is
  served over NXCP only.
- **KPI resources in WebAPI tests**: the integration test covers the Java client.

**Known limitations**

- Bounds of a window are a linear sum of daily bounds, which keeps the relative width of daily
  bounds over a year. With the top PUE classes 0.10 wide, a provider with ±5 % daily bounds
  gives an annual class range of several classes. The fix belongs in `AggregateBounds()`.
- Numerator and denominator of a KPI are summed independently; one missing day makes the KPI
  undefined for the window rather than computed over the common days.
- There is no plausibility check on results (for example PUE below 1).
- Roles follow class and domain type only: two nested power domains of the same type that both
  carry `eed.eit` bindings are both summed.
- In the gap map a metered slot counts as a source when it has at least one primary binding,
  whatever the expected number is.
- Qualifying ledger volume is not limited by consumption of the matching unit, and double
  counting between a PPA and its own guarantees of origin is not checked.
- Staleness of a snapshot compares times in whole seconds, and does not see a ledger entry that
  was superseded by one whose covered period no longer overlaps the year.
- The automatic freeze does not wait for cancellation of guarantees of origin, which usually
  comes weeks after the year ends; the first snapshot of a year may need to be superseded.
- Quality of a declared zero (`NOT_APPLICABLE`) is `MEASURED`, for lack of a better class.
- The WUE formula is used with litres per kWh (`wueUnitScale` 1000).
