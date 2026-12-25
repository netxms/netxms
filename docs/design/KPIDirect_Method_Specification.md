# KPIDirect Method Specification

**Scope:** the computation method of the open KPI computation provider `kpidirect`, method
version `1.0`: how the samples of one facility-local day become eight daily components.

**State described:** `master` at commit `7ae4a5957a` (2026-12-25). The module implements this
document without deviation.

**Related documents:**

- [`KPI_Engine_Design.md`](KPI_Engine_Design.md) — the engine around the provider: slots,
  binding resolution, metering profile, proxy declarations, daily records, settlement, input
  digest, window derivation. Section references written "engine design §n" point there.
- [`src/server/kpidirect/README.md`](../../src/server/kpidirect/README.md) — summary of the
  rules, for operators.
- `tests/test-kpidirect/` — reference implementation (`kpidirect_ref.py`), vector generator
  (`make_vectors.py`) and test vectors (`kpidirect_vectors.json`).

**The reference implementation is normative.** The C++ module is verified against the vectors
generated from `kpidirect_ref.py`, not against this text. If the module, the reference and this
document disagree, the disagreement is resolved in this document first and then in both
implementations. Section numbers 5 to 10 are referred to from the reference and must stay as
they are.

---

## 1. Summary

For one facility and one local calendar day, `kpidirect` turns the raw samples of the bound
meter series into eight daily energy and water components. It does arithmetic only: counter
differences, trapezoid integration, sums. It never estimates. A component whose inputs do not
fully cover the day is refused and recorded as `MISSING`, with diagnostics that say why.

The one substitute for a meter is an **operator-declared static proxy**: a constant daily
quantity entered with a justification, for a flow that is not metered or must be deducted from a
meter. A component that uses one is marked `PROXY`.

The method produces no uncertainty bounds, and it covers neither estimation under partial
metering nor regulatory composition (EDC, PUE and the other figures are derived by the engine
from the components).

The core is two files of pure functions, `integrate.cpp` (§6) and `compose.cpp` (§7), which
depend on `nxkpi.h` and libnetxms only, so they are built and tested without a server.

---

## 2. Decisions

All are adopted and implemented. The rationale is kept because each of them was a choice.

| # | Decision | Why |
|---|---|---|
| D-1 | An incomplete component is refused (`MISSING`). Static proxies are the only way an unmetered flow enters a value, and using one marks the component `PROXY`. | The open provider must never produce a number that looks measured and is not |
| D-2 | Day boundaries come from the time zone of the Facility object (inheritable). | One source of local time for the whole platform |
| P-1 | Completeness is the covered fraction of the day's duration, not a ratio of sample counts. | A count ratio says nothing about a counter that was read twice a day and is exact |
| P-2 | The bridgeable gap is `min(4 × nominal interval, 3600 s)`. | Four intervals tolerate ordinary collection jitter; the cap keeps slow series from bridging hours |
| P-3 | Required coverage θ = 1.0: every PRIMARY series must cover the whole day after bridging. | Anything less is an estimate of the uncovered time |
| P-4 | All parameters are compile-time constants and part of the method version. Changing one is a new version, not a setting. | A stored value must be reproducible from its method version alone |
| P-5 | The kind of a series (rate, counter, interval) is derived from its unit and delta calculation by binding resolution. Unknown units, apparent and reactive power are excluded with a reason. | The provider must not guess what a sample means |
| P-6 | A counter decrease, or an increment implying more than twice the rated power of the binding object, is a discontinuity: the interval is uncovered and never repaired. | Register widths are not known reliably enough to unwrap a rollover, and a replaced meter can start at any value |
| P-7 | Negative power, flow, register and interval values are invalid samples. | No slot carries a signed flow |
| P-8 | A DCI written by the engine (origin "computed") is never an input. | Prevents feedback through the mirrored component DCIs |
| P-9 | The provider output carries a diagnostics list, stored by the engine with the daily record. | "Why is PUE missing for Tuesday" must be answerable without the debug log |
| P-10 | When gross supply is not summed at Facility level, an unresolved generator or on-site renewable subset refuses it. An `ABSENT` freshwater slot does not refuse water input. | A supply point without a meter makes the total unknown; freshwater is a classification of water that is already counted |

---

## 3. Identity

| | |
|---|---|
| `id()` | `kpidirect` |
| `version()` | `1.0` — changes on any change of behaviour or of a §6.1 constant |
| `displayName()` | `Direct computation` |
| `isCommercial()` | `false` |
| `coverageLevel()` | `0` (no bounds are produced) |
| `inputMarginSeconds()` | `3600` |

The provider is selected with the provider ID `kpidirect` on the Facility. `compute()` always
returns `true`: the method has no reason outside its input to fail.

---

## 4. Input and output

The interface is `ComputationProvider` in `include/nxkpi.h` (engine design §5.1).

**Read from the input:**

- `dayStart`, `dayEnd` — UTC bounds of the day;
- `series` with role `PRIMARY`: of the binding `component`, `kind`, `unitFactor`,
  `nominalInterval`, `ratedPower` and `dciId`, and the samples over
  `[dayStart − margin, dayEnd + margin]`;
- `profile` — per component: state, expected number of bindings, summing class, and for
  `eed.eit` the measurement basis;
- `proxies` — per declaration: ID, component, kind, daily quantity.

Series with role `AUXILIARY` are not read at all: they are not integrated and give no
diagnostics. `facilityId` and `marginSeconds` are not used in arithmetic.

**Written to the output**, for all eight components: value in canonical units, quality,
completeness, and bounds only for a declared zero; the EIT measurement basis; diagnostics (§10.1),
series-level entries first in ascending DCI ID, then component-level entries in component order.
The method identity of each component is set by the engine.

---

## 5. Series classification

Classification is done by binding resolution in the engine (`ClassifySeries()` in
`kpi_binding.cpp`), once per series, so the gap map shows exclusions and every provider sees the
same interpretation. The method relies on its result:

| Quantity of the unit | Delta calculation | Kind |
|---|---|---|
| power, flow | original value | `RATE` |
| energy, volume | original value | `COUNTER` (cumulative register) |
| energy, volume | simple delta | `INTERVAL` (quantity since the previous sample) |

`unitFactor` converts a stored value to the canonical unit (kW, kWh, m³/h, m³). The unit table,
the exclusion reasons and their order are in engine design §4.5. `nominalInterval` is the
polling interval in seconds, or 0 for a series that has none (pushed by its source, or collected
on an advanced schedule).

The engine reads stored values, so the unit must describe the value after any transformation
script. The multiplier setting of a DCI is a display setting and plays no part.

The reference function `classify()` and the `classification` section of the vectors cover the
unit and delta rules. They do not cover the two restrictions on simple-delta series that the
engine adds (`DELTA_DATA_TYPE`, `DELTA_NOT_ALL_STORED`).

The preferred configuration for energy is a counter collected as the original value: counter
energy is exact across collection outages (§6.4), power integration is not.

---

## 6. Per-series daily integration

Notation: day `D = [S, E)`, `S = dayStart`, `E = dayEnd`, `L = E − S` (82 800, 86 400 or
90 000 s in practice). The input samples cover `[S − 3600, E + 3600]`. Values are multiplied by
`unitFactor` before the arithmetic below, so everything is in canonical units.

### 6.1 Constants (method version 1.0)

| Constant | Value | Meaning |
|---|---|---|
| `GAP_FACTOR` | 4 | Bridgeable gap in nominal intervals |
| `GAP_CAP` | 3600 s | Upper limit on the bridgeable gap (P-2) |
| `THETA` | 1.0 | Required coverage of a PRIMARY series (P-3) |
| `PLAUSIBILITY_FACTOR` | 2.0 | Maximum implied power relative to rated power (P-6) |
| `EPS` | 1e-9 | Tolerance on gap, coverage and plausibility comparisons |

### 6.2 Common steps

1. **Order and duplicates.** Sort samples by ascending timestamp; the input arrives newest
   first. If two samples share a timestamp (not possible in collected data, where the timestamp
   is part of the key), keep one by a rule independent of input order: prefer `MEASURED` over
   other qualities, then the higher value. Report `DUPLICATE_TIMESTAMP`.
2. **Nominal interval Δn.** Use `nominalInterval` if it is > 0. Otherwise use the median of the
   spacings between consecutive stored timestamps, averaging the two middle values when their
   number is even. With fewer than two stored samples: `TOO_FEW_SAMPLES`, series refused.
3. **Gap limit:** `G = min(GAP_FACTOR × Δn, GAP_CAP)`. A spacing `Δt` is bridgeable if
   `Δt ≤ G + EPS`.
4. **Usable samples (RATE, COUNTER).** A sample is usable if its quality is `MEASURED` and its
   value is finite (else `NON_MEASURED_SAMPLE`), and its value is ≥ 0 (else `NEGATIVE_VALUE`).
   Unusable samples are removed, and their neighbours become consecutive. The resulting pair is
   then judged by the rules of its kind (§6.3, §6.4). Fewer than two usable samples:
   `TOO_FEW_SAMPLES`, series refused.
5. **Coverage.** Each consecutive pair `(a, b)` contributes only over its overlap with `D`,
   `[lo, hi] = [max(tₐ, S), min(t_b, E)]`; pairs with no overlap are skipped. `covered` is the
   sum of overlaps of accepted pairs. Time before the first or after the last usable sample is
   uncovered. `coverage = covered / L`. If coverage < 1 − EPS, report `UNCOVERED_TIME` with the
   uncovered seconds as detail.

A pair **straddles** a boundary if `tₐ < S < t_b` or `tₐ < E < t_b`, with strict inequalities. A
sample exactly at `S` or `E` does not create a straddling pair.

Samples of collected series carry no attributes today, so every one of them is `MEASURED`; the
quality filter in step 4 is there for a source that stores attributes.

### 6.3 RATE (power, flow)

For a pair with `Δt = t_b − tₐ`:

- not bridgeable: `GAP_NOT_BRIDGED`, overlap uncovered;
- otherwise interpolate linearly at `lo` and `hi`, and add `(v(lo) + v(hi)) / 2 × (hi − lo) / 3600`.

This is the trapezoid rule on the actual sample grid, cut at the day boundaries.

### 6.4 COUNTER (cumulative energy or volume)

For a pair with increment `Δv = v_b − vₐ` (canonical units), the checks apply in this order:

1. `Δv < 0`: `COUNTER_DECREASE`, overlap uncovered. This covers rollover, reset and meter
   replacement. The interval is never repaired.
2. Energy series with `ratedPower > 0`: if `Δv / (Δt / 3600) > PLAUSIBILITY_FACTOR × ratedPower / 1000 + EPS`
   (kW on both sides): `IMPLAUSIBLE_INCREMENT`, overlap uncovered. This catches a replacement
   meter that starts above the old reading. Water series are not checked.
3. The pair straddles a boundary and is not bridgeable: `UNRESOLVED_BOUNDARY`, overlap uncovered.
   The energy is known, but its split between the two days is not.
4. Otherwise add `Δv × (hi − lo) / Δt`: the full increment for a pair inside the day, a linear
   share for a pair across a boundary.

A pair entirely inside the day is accepted at any length, because the register kept counting
through the outage. This is the deliberate difference from RATE.

### 6.5 INTERVAL (simple-delta energy or volume)

Each sample `b` holds the quantity since the previous stored sample `a` of the same DCI. `a` is
the predecessor among *all* stored samples, whatever their quality, because the platform computes
the delta from the previous raw value. Samples that are not `MEASURED` or not finite are skipped
(`NON_MEASURED_SAMPLE`); at least one must remain, else `TOO_FEW_SAMPLES`. For each remaining `b`:

1. no predecessor in the input: skipped. If `S ≤ t_b < E + G`, report
   `INTERVAL_WITHOUT_START`, because the interval could reach into the day;
2. no overlap of `[tₐ, t_b]` with the day: skipped;
3. `v_b < 0`: `NEGATIVE_VALUE`, overlap uncovered;
4. `Δt` not bridgeable: `INTERVAL_AFTER_GAP`, overlap uncovered. After an outage it is not
   certain that the platform's delta still refers to the last stored value;
5. the plausibility check as in §6.4, using `v_b` as the increment;
6. otherwise add `v_b × (hi − lo) / Δt`.

### 6.6 Series result

The result is `(value, coverage, accepted)`. A series is accepted if it was not refused and
`coverage ≥ THETA − EPS`. If not accepted, report `INSUFFICIENT_COVERAGE` with the coverage as
detail. The value is never scaled for missing coverage.

---

## 7. Component composition

### 7.1 Slot to component

| Component | Slot | Subset of | `ABSENT` subset refuses parent |
|---|---|---|---|
| `EIT` | `eed.eit` | — | |
| `EDC_GROSS` | `eed.edc` | — | |
| `EDC_BG` | `eed.edc_bg` | `EDC_GROSS` | yes — a separate supply point |
| `RES_OS` | `eed.res_os` | `EDC_GROSS` | yes — a separate supply point |
| `HU` | `eed.reuse_upgrade` | — | |
| `WIN` | `eed.win` | — | |
| `WIN_FRE` | `eed.win_fre` | `WIN` | no — a classification of water that is metered under `eed.win` |
| `REUSE` | `eed.reuse` | — | |

Components are composed in this order; a subset is composed when its parent needs it, and once.

### 7.2 By profile state

A component without a profile entry is `ABSENT`.

| State | Result |
|---|---|
| unknown state; `NOT_APPLICABLE` on EIT or EDC_GROSS; `METERED` without an expected count (0 means unspecified) | `MISSING` (`PROFILE_INVALID`). The engine rejects these when the profile is set; the provider checks again |
| `NOT_APPLICABLE` | 0, `MEASURED`, bounded [0, 0], completeness 1. Each proxy on the slot: `PROXY_IGNORED_STATE` |
| `ABSENT` | `MISSING` (`SLOT_ABSENT`), completeness 0. Proxies ignored as above; a slot with proxies must be declared `PROXIED` |
| `LEVEL_AMBIGUOUS` | `MISSING` (`SLOT_LEVEL_AMBIGUOUS`), proxies ignored as above |
| `PROXIED` | Any DEDUCT proxy, whatever its quantity: `MISSING` (`DEDUCTION_WITHOUT_MEASUREMENT`). Else, no ADD proxy: `MISSING` (`NO_VALID_PROXY`). Else the sum of ADD proxies, `PROXY`, unbounded, completeness 1; `PROXY_USED` for each |
| `METERED` | §7.3 |

### 7.3 Metered component

1. **Count.** The number of PRIMARY series must equal the expected count of the profile. If not:
   `MISSING` (`BINDING_COUNT_MISMATCH`, detail = actual count), completeness = minimum coverage
   of the present series, or 0 if none. A meter that drops out of the bindings must not silently
   lower the total. This check comes first. An expected count of 0 never reaches it (§7.2), so a
   metered slot always needs at least one meter.
2. **Series.** Integrate each PRIMARY series (§6). If any is not accepted: `MISSING`
   (`INPUT_REFUSED`), completeness = minimum coverage.
3. **Subsets** (`EDC_GROSS`, `WIN` only), applied when the summing class of the parent is not
   Facility. A facility-level meter is by definition the total of all supplies. For each subset
   in table order (`EDC_BG`, `RES_OS`; `WIN_FRE`), compose the subset component by the same rules:
   - `MISSING`, and either its state is not `ABSENT` or the table says `ABSENT` refuses the
     parent: the parent is `MISSING` (`SUBSET_UNRESOLVED`, detail = subset component);
   - `MISSING` and `ABSENT` where the table says it does not refuse: skipped;
   - otherwise its value is added, including any proxies on the subset slot, and a `PROXY`
     subset makes the parent `PROXY`.
4. **Value**, in this order: `Σ series (ascending DCI ID) + Σ subset values (table order) + Σ ADD
   (ascending proxy ID)`, then `− Σ DEDUCT (ascending proxy ID)`. Each proxy is prorated by `L / 86400`.
5. `value < 0`: `MISSING` (`NEGATIVE_RESULT`, detail = the value); other diagnostics of the
   component are dropped. A deduction larger than the measured flow is a declaration error.
6. Quality: `PROXY` if a proxy on this slot or a `PROXY` subset contributed, else `MEASURED`.
   Unbounded. Completeness: the minimum coverage of the contributing series and subsets, which
   is 1 under θ = 1. `PROXY_USED` for each proxy applied.

The consequence of P-10 is intended. A site that has a generator or on-site PV but no meter
for it gets no EDC, because the utility meter alone undercounts total supply. A site without them
must say so by declaring the slot `NOT_APPLICABLE` (vectors V21, V26). The rule does not apply
when the gross supply is metered at Facility level (V22).

In the slot catalog `eed.win` and `eed.win_fre` bind at the Facility only, so a metered `WIN` is
always summed at Facility level and step 3 never adds `WIN_FRE` to it: total water and freshwater
are metered separately.

### 7.4 EIT measurement basis

`b` is the basis of the `eed.eit` summing level: rack 3, PDU or busway 2, UPS 1, other 0. Additive
proxy energy has basis 0. Deductions adjust the metered flow and keep its basis.

```
value > 0:  share[b] += (Σ series − Σ DEDUCT) / value;  share[0] += Σ ADD / value
value = 0:  share = [0, 0, 0, 0]
lowest = (Σ ADD > 0) ? 0 : b
PROXIED EIT:  lowest = 0, share = [1, 0, 0, 0]
MISSING EIT:  lowest = −1, share = [0, 0, 0, 0]
```

A site that proxies part of its IT load reports a non-conformant basis for the share it proxied.
That is intended.

---

## 8. Static proxies

### 8.1 Semantics

A proxy states that a flow has a constant daily quantity which the operator vouches for. It is
meant for loads that will never be metered and are small or stable. There are two kinds:

- **ADD** is a flow the slot should contain but no meter sees: two racks on an unmetered board, or
  water known only from bills.
- **DEDUCT** is a flow a meter sees but the slot must exclude, such as an office floor on the site
  meter.

The quantity is given per 24 h in canonical units and applied pro rata to the actual day length.
A proxy never fills a meter outage.

### 8.2 Declarations in force

Proxy declarations belong to the metering configuration of the facility, not to `kpidirect`:
storage, validation, supersession and management are described in engine design §4.9. The engine
passes only the declarations in force on the computed day, and any provider receives the same
list. They are part of the input digest of the day, so declaring or superseding one recomputes
the provisional days in its range.

---

## 9. Time

Day bounds are computed by the engine from the time zone rule of the Facility (engine design
§2.3). `kpidirect` uses `E − S` and never assumes 86 400 seconds: proxies are prorated by it and
coverage is measured against it (vectors V12, V13, V17).

---

## 10. Diagnostics, logging, determinism

### 10.1 Codes

Numeric values are stored with daily records and never change (`ComputationDiagnosticCode` in
`nxkpi.h`).

**Series level** (component −1, DCI ID set):

| # | Code | Interval | Detail |
|---|---|---|---|
| 1 | `DUPLICATE_TIMESTAMP` | the timestamp | — |
| 2 | `TOO_FEW_SAMPLES` | — | — |
| 3 | `NON_MEASURED_SAMPLE` | the timestamp | — |
| 4 | `NEGATIVE_VALUE` | the timestamp, or the overlap for `INTERVAL` | the value |
| 5 | `GAP_NOT_BRIDGED` | the overlap | — |
| 6 | `COUNTER_DECREASE` | the overlap | the increment |
| 7 | `IMPLAUSIBLE_INCREMENT` | the overlap | implied power, kW |
| 8 | `UNRESOLVED_BOUNDARY` | the overlap | — |
| 9 | `INTERVAL_WITHOUT_START` | the timestamp | — |
| 10 | `INTERVAL_AFTER_GAP` | the overlap | — |
| 11 | `UNCOVERED_TIME` | — | uncovered seconds |
| 12 | `INSUFFICIENT_COVERAGE` | — | coverage |

**Component level** (component set, DCI ID 0, no interval):

| # | Code | Detail |
|---|---|---|
| 101 | `PROFILE_INVALID` | — |
| 102 | `SLOT_ABSENT` | — |
| 103 | `SLOT_LEVEL_AMBIGUOUS` | — |
| 104 | `BINDING_COUNT_MISMATCH` | actual number of PRIMARY series |
| 105 | `INPUT_REFUSED` | — |
| 106 | `SUBSET_UNRESOLVED` | subset component |
| 107 | `NEGATIVE_RESULT` | the value |
| 108 | `NO_VALID_PROXY` | — |
| 109 | `DEDUCTION_WITHOUT_MEASUREMENT` | — |
| 110 | `PROXY_IGNORED_STATE` | proxy ID |
| 111 | `PROXY_USED` | proxy ID |

A series-level entry is reported once, whatever the number of components. The exclusion reasons
of §5 belong to binding resolution and never appear in provider output.

### 10.2 Logging

Debug tag `kpi.direct`:

- level 4: one line per refused component, with its reason;
- level 6: per series, the kind, Δn, G, coverage and value;
- level 7: each rejected interval.

### 10.3 Determinism

The engine treats a different value from an identical input digest and method version as a
defect (`SYS_KPI_NONDETERMINISTIC_METHOD`). Therefore:

- series in ascending DCI ID, samples in ascending time, proxies in ascending ID, and the sum in
  the order of §7.3 step 4;
- plain `double` arithmetic in that order, with no `-ffast-math` and no reassociation;
- no clock, random or global state is read;
- the result must not depend on the order of `series`, samples or `proxies` in the input.

The C++ module and the reference agree on every vector within a relative tolerance of 1e-9, or an
absolute tolerance of 1e-12 near zero. That tolerance covers differences in operation order
between Python and C++, not run-to-run variation: the module must be bit-for-bit repeatable on
one platform.

---

## 11. Module structure and tests

```
src/server/kpidirect/
   kpidirect.h       identity, constants, declarations (libnetxms only)
   main.cpp          module entry, provider class, registration
   integrate.cpp     §6, pure functions
   compose.cpp       §7 and §8.1, pure functions
   README.md         summary of the rules
tests/test-kpidirect/
   kpidirect_ref.py         reference implementation (normative)
   make_vectors.py          generates the vectors from the reference
   kpidirect_vectors.json   vectors; installed to share/netxms/kpidirect-test
   test-kpidirect.cpp       runs integrate.cpp and compose.cpp against the vectors
```

`test-kpidirect` lists `integrate.cpp` and `compose.cpp` directly in its sources, so it runs
without a server. It is part of the test suite.

`kpidirect_vectors.json` has two sections:

- `vectors`: complete provider inputs with expected outputs. Each is run three times — as
  listed; with series, samples and proxies reversed; with samples newest first, as the server
  supplies them. All three must agree with the expected output within the tolerance of §10.3 and
  with each other exactly. Compared per component: quality; value and completeness; `bounded` and
  the bounds; the EIT basis; and the multiset of `(component, dciId, code)` over all diagnostics.
  `from`, `to` and `detail` of diagnostics are not compared.
- `classification`: unit, delta calculation, slot and origin, with the expected kind, factor or
  exclusion. It tests binding resolution (`ClassifySeries()`), not the provider, and is run by
  the server core tests.

To change the method: change the reference, regenerate the vectors with `make_vectors.py`
(`python3 -I make_vectors.py <directory of kpidirect_ref.py>`, which writes the JSON to the
current directory and prints the table of Appendix A), update this document, then the module,
and raise the method version. The vectors are committed together with the reference.

---

## 12. Open points

1. **Quality of a declared zero.** `MEASURED`, for lack of a better class. It affects only how a
   `NOT_APPLICABLE` slot weighs in the quality of a window.
2. **θ = 1 in practice.** On power-only sites, a collection outage longer than one hour loses the
   day; on counter-metered sites this almost never happens. To be revisited with data from real
   sites. Any change is a new method version.
3. **Plausibility without rated power.** Racks and the Facility carry no rated power, so a meter
   replaced at a higher reading on a rack-level series goes undetected. A later rule could compare
   against the recent median of the series itself.
4. **Proxies on EIT.** They lower the basis (§7.4). If a definition set later treats any basis-0
   share as non-conformant, a small proxied IT load costs the whole PUE its conformance. That may
   be right, but it should be a conscious decision.
5. **P-10 strictness.** An undeclared generator slot refuses EDC. This is the honest outcome, but
   it makes "declare every slot" mandatory in practice when a facility is set up.

---

## Appendix A — Test vectors

Generated by `make_vectors.py`. Days: 2026-10-21 (24 h), 2026-03-29 (23 h) and 2026-10-25 (25 h)
in Europe/Riga (`EET-2EEST,M3.5.0/3,M10.5.0/4`); samples extend one hour beyond each boundary.
Unless stated otherwise, each vector has one PRIMARY `eed.eit` series at PDU level (basis 2) with
expected count 1, and other slots not declared, i.e. `ABSENT`. Only the components under test are
shown; the JSON has all eight with full diagnostics. "Series:" lists the series-level codes
besides `UNCOVERED_TIME` and `INSUFFICIENT_COVERAGE`.

| ID | Case | Expected |
|---|---|---|
| V01 | Power, constant 100 kW, 5 min polling | EIT MEASURED 2400 kWh |
| V02 | Power, linear ramp 100→340 kW, 15 min polling | EIT MEASURED 5280 kWh |
| V03 | Power, gap of exactly 4 intervals (20 min = G) | EIT MEASURED 2400 kWh (bridged) |
| V04 | Power, gap of 25 min (5 intervals) | EIT MISSING — INPUT_REFUSED (completeness 0.982639); series: GAP_NOT_BRIDGED |
| V05 | Power, 1 h polling, one sample missing → 2 h gap | EIT MISSING — INPUT_REFUSED (completeness 0.916667); series: GAP_NOT_BRIDGED |
| V06 | Energy counter, 15 min, samples 8 min before / 7 min after midnight | EIT MEASURED 2400 kWh |
| V07 | Energy counter with 6 h interior gap | EIT MEASURED 2400 kWh |
| V08 | Energy counter, 90 min gap straddling midnight | EIT MISSING — INPUT_REFUSED (completeness 0.968750); series: UNRESOLVED_BOUNDARY |
| V09 | Energy counter decreases at noon (meter replaced) | EIT MISSING — INPUT_REFUSED (completeness 0.989583); series: COUNTER_DECREASE |
| V10 | Energy counter +1000 kWh in 15 min, rated power 150 kW | EIT MISSING — INPUT_REFUSED (completeness 0.989583); series: IMPLAUSIBLE_INCREMENT |
| V11 | Interval energy (simple delta), 25 kWh per 15 min, samples 8 min before / 7 min after midnight | EIT MEASURED 2400 kWh |
| V12 | DST start day (23 h), constant 100 kW | EIT MEASURED 2300 kWh |
| V13 | DST end day (25 h), constant 100 kW | EIT MEASURED 2500 kWh |
| V14 | A/B PDU feed counters 60 kW each (PRIMARY) + UPS 125 kW (AUXILIARY), expected 2 | EIT MEASURED 2880 kWh |
| V15 | Profile expects 3 PRIMARY series, 2 present | EIT MISSING — BINDING_COUNT_MISMATCH |
| V16 | `eed.edc` at GRID_ENTRY counter 150 kW, DEDUCT proxy 48 kWh/day; generator and on-site RES NOT_APPLICABLE | EDC_GROSS PROXY 3552 kWh |
| V17 | `eed.win` PROXIED, ADD proxy 1.2 m³/day, 23 h day | WIN PROXY 1.15 m³ |
| V18 | `eed.reuse_upgrade` NOT_APPLICABLE | HU MEASURED 0 kWh, bounded [0, 0] |
| V19 | EIT counter 100 kW at PDU + ADD proxy 120 kWh/day | EIT PROXY 2520 kWh; basis lowest 0, share [0.047619, 0, 0.952381, 0] |
| V20 | Power 100 kW with one sample of −0.5 kW | EIT MEASURED 2400 kWh; series: NEGATIVE_VALUE |
| V21 | `eed.edc` at GRID_ENTRY 150 kW + `eed.edc_bg` generator 20 kW; on-site RES NOT_APPLICABLE | EDC_GROSS MEASURED 4080 kWh; EDC_BG MEASURED 480 kWh |
| V22 | `eed.edc` at FACILITY 170 kW (sees generator) + `eed.edc_bg` 20 kW; on-site RES ABSENT | EDC_GROSS MEASURED 4080 kWh; EDC_BG MEASURED 480 kWh |
| V23 | UPS output in kVA, excluded by binding resolution; profile expects 1 series | EIT MISSING — BINDING_COUNT_MISMATCH |
| V24 | `eed.win` volume counter in litres, 50 L/h | WIN MEASURED 1.2 m³ |
| V25 | `eed.edc` at GRID_ENTRY + `eed.edc_bg` expects 2 meters, 1 present | EDC_GROSS MISSING — SUBSET_UNRESOLVED; EDC_BG MISSING — BINDING_COUNT_MISMATCH |
| V26 | `eed.edc` at GRID_ENTRY, `eed.edc_bg` ABSENT (generator exists, unmetered) | EDC_GROSS MISSING — SUBSET_UNRESOLVED; EDC_BG MISSING — SLOT_ABSENT |
| V27 | `eed.edc` at GRID_ENTRY 150 kW, `eed.res_os` PROXIED 50 kWh/day, no generator | EDC_GROSS PROXY 3650 kWh; RES_OS PROXY 50 kWh |
| V28 | `eed.win` metered at FACILITY, `eed.win_fre` ABSENT (unclassified water) | WIN MEASURED 1.2 m³; WIN_FRE MISSING — SLOT_ABSENT |
| V29 | Energy counter with two readings at one timestamp, newest-first input | EIT MEASURED 2400 kWh; series: DUPLICATE_TIMESTAMP |
| V30 | `eed.win` PROXIED with only a DEDUCT proxy of 0 | WIN MISSING — DEDUCTION_WITHOUT_MEASUREMENT |
| V31 | Power series in W (80 000 W), 15 min polling, newest-first input | EIT MEASURED 1920 kWh |
| V32 | `eed.eit` declared NOT_APPLICABLE | EIT MISSING — PROFILE_INVALID |
| V33 | `eed.eit` METERED with expected count 0 (unspecified), one series present | EIT MISSING — PROFILE_INVALID |

The classification section has 20 entries covering every row of §5 and the unit and delta
exclusions of engine design §4.5. They include `kwh` (unknown unit, because matching is
case-sensitive), `' kWh '` (accepted after trimming), and a series of origin "computed".
