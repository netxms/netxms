# Energy KPI Setup and Troubleshooting

This skill sets up and repairs the configuration behind energy KPIs of a data centre facility: PUE, WUE, ERF, REF and LEEF as defined for reporting under the EU Energy Efficiency Directive. The KPI engine computes one record per facility-local day from ordinary DCIs. Which DCI feeds which figure is configuration, so most problems are configuration problems, and collected history can be computed again once the configuration is right.

The spatial model must exist before this skill is of use: a Facility object with PowerDomain, CoolingZone and Rack objects below it, and the meter nodes placed inside the facility. This skill does not create objects or DCIs. To create or change a DCI beyond what `bind-kpi-meters` does, load the `data-collection` skill.

## How a reading reaches a KPI

- A **slot** is a named input of the computation. A DCI feeds a slot when its system tag is the slot tag, optionally followed by a feed qualifier (`eed.eit/A`). One DCI feeds one slot.
- The DCI must be **bound** to the object it measures: a Facility, PowerDomain, CoolingZone or Rack. That object is the owner of the DCI when the owner is of one of these classes, otherwise the related object of the DCI. Membership of a meter node in a power domain or rack does not bind its DCIs.
- Each slot can be bound only at certain object classes, power domain types and generator source kinds. `get-kpi-configuration` lists them for every slot; do not rely on memory.
- The unit of the DCI tells what the series is. Energy and volume units without delta calculation are a cumulative counter, with simple delta an interval quantity; power and flow units are a rate that is integrated over time. Units are matched exactly and case-sensitively (`kWh`, not `kwh`).
- A site usually meters the same energy several times (UPS output, PDU, rack). Each slot has one **summing level** per facility. Bindings at that level are primary and are summed; bindings elsewhere are auxiliary and only cross-check. When bindings sit at several levels and no level is declared in the metering profile, the slot is ambiguous and its figure is missing.
- The **metering profile** states for each slot what to expect: `METERED` with the expected number of meters at the summing level, `PROXIED`, `ABSENT` (flow exists, not metered: figure is missing), or `NOT_APPLICABLE` (flow does not exist: exact zero). A slot without a record is `ABSENT`.
- A day that the inputs do not fully cover is reported as missing with a reason. Nothing is estimated.

## Tools

- `get-kpi-configuration` - readiness, stored configuration, slot rules, declaration keys. Start here.
- `find-kpi-meter-candidates` - meter DCIs in the facility with everything needed to decide their binding.
- `bind-kpi-meters` - set tag, feed qualifier, binding object, unit and retention time of many DCIs in one call, with the same checks the engine applies. `validateOnly` checks without changing anything.
- `set-kpi-metering-profile`, `set-kpi-declaration`, `add-kpi-proxy`, `supersede-kpi-proxy`, `end-kpi-proxy` - the non-metered part of the configuration.
- `set-kpi-computation-provider` - turns computation on.
- `compute-kpi-days`, `recompute-kpi-days` - daily records for past days.
- `get-kpi-gap-map` and `get-facility-kpi` - what the computation has and lacks, and the results.

## Setup procedure

Work through the steps in order. Do not skip ahead to enabling computation: days computed with a wrong configuration settle and then need recomputation.

### 1. Readiness

Call `get-kpi-configuration`. Stop and tell the user what to fix when:

- `timeZone` is null - the reporting day is undefined. The time zone is set in properties of the facility or of a container above it.
- `providers` is empty - no computation provider module is loaded on the server (`Module = kpidirect` in the server configuration file, then a server restart).
- `canManageKpi` is false - the user needs the object access right "Manage energy KPI" on the facility. It is not part of default administrator rights, and an access entry on the facility replaces inherited rights, so the other rights the user needs must be granted in the same entry.

### 2. Inventory

Call `find-kpi-meter-candidates`. On a large facility go hall by hall or domain by domain with `scope`, or by `quantity`. From the result build a binding plan and show it to the user as a table: meter, DCI, slot, feed qualifier, binding object.

Choosing the DCI of a meter:

- Prefer the cumulative energy counter (unit of energy, no delta calculation). Use a power reading only when the meter has no counter. Current, voltage, apparent and reactive power cannot be used.
- A meter has several counters (import, export, per tariff). Before tagging a counter, compare its growth over an hour with the average power of the same meter, using history tools of the `data-collection` skill. `lastValue` alone does not show which register it is.
- A meter that is missing from the result most likely has no unit on its DCIs. Inspect its node with the `data-collection` skill.

Choosing the binding object:

- Bind to what the meter really measures. `memberOf` of the owner object is the first hint; names of nodes and DCIs are the second.
- Total energy (`eed.edc`) at the Facility means "this meter sees every supply, generators included". A utility meter that does not see the generator is bound at a grid entry power domain, and the generator is metered at its own domain.
- IT energy (`eed.eit`) at a Rack needs a feed qualifier equal to the feed tag of one of the power domains the rack is under (`feedTags` of the rack). Rack level gives measurement basis 3, which the regulation requires; PDU or busway level gives 2, acceptable only where rack metering is not possible; UPS level and facility level are not conformant.
- A meter that feeds two slots (total and IT energy on a small site, total water and freshwater from one water meter) needs a second DCI reading the same register.
- Context slots (`contextSlots` of the configuration, for example `power.out` or `env.temp.outdoor`) feed no KPI component. Bind them only when the selected computation provider lists them in its own `contextSlots`; they have no metering profile entry. Temperature must be in °C and humidity in %.

### 3. Questions only the user can answer

Ask before binding, and do not guess:

- Where is total energy metered, and does that meter see the generators?
- Is there a generator, on-site renewable generation, waste heat reuse, heat pumps behind the facility meters?
- Which feed is a rack meter on, when neither names nor membership tell?
- **How many meters exist at the summing level of each metered slot.** This becomes `expectedBindings`. It must come from the user's knowledge of the site. Never copy it from the number of bindings found: the check exists to detect a meter that is missing.

### 4. Bind

1. Call `bind-kpi-meters` with `validateOnly` set and show what would be rejected and why.
2. Get the operator's sign-off for the whole batch.
3. Call `bind-kpi-meters` without `validateOnly`. Report every element that was not applied.

Rules:

- `bind-kpi-meters` never changes delta calculation or data type. When `seriesIssue` or a rejection names one of them (`RATE_WITH_DELTA`, `AVERAGE_DELTA_ON_QUANTITY`, `DELTA_DATA_TYPE`, `DELTA_NOT_ALL_STORED`), the usual fix is to remove delta calculation with the `data-collection` skill. This changes the meaning of values stored from then on: history before the change holds differences, history after it holds counter readings. Explain that and get the operator's sign-off first.
- When a unit is rejected as `UNKNOWN_UNIT` because of spelling, fix it with `unitName` only after confirming the magnitude: `mW` is not `MW`.
- Raise retention time of bound DCIs that carry the warning `RETENTION_SHORTER_THAN_REPORTING_YEAR`. The engine reads only raw samples, so a year can be recomputed only while they are kept; 800 days is a reasonable value. Tell the user that this takes storage.
- For a DCI controlled by a template, system tag, unit and retention time come from the template and only the binding object can be set. Ask the user to set tag and unit on the DCI of the template, then bind the instances.
- A DCI carries one system tag. `bind-kpi-meters` refuses a DCI whose tag belongs to another function of the server; such a meter needs a second DCI reading the same value.
- Use one form per slot at a site: either DCIs on meter nodes with related object, or DCIs on the spatial objects themselves.

### 5. Metering profile

Set a record for every slot with `set-kpi-metering-profile`, in one call.

- `METERED`: `expectedBindings` from the user, and the summing level when bindings exist at more than one level.
- `NOT_APPLICABLE` only when the user states that the flow does not exist at the site. It is refused for IT energy and total energy.
- `eed.reuse_upgrade` must be `NOT_APPLICABLE` on a site without heat pumps or boosters. Total energy used by PUE is total energy minus heat-upgrade energy, so PUE is undefined while that slot is `ABSENT`.
- `eed.edc_bg` and `eed.res_os` must be `NOT_APPLICABLE` on a site without back-up generators or without on-site renewable generation. Carbon emissions need both to tell grid energy from energy generated on site, so CUE is undefined with reason `MISSING_INPUT` while either slot is `ABSENT`, even when PUE is defined.
- Put the reason into `comments`.

### 6. Declarations and proxies

- Declarations are regulatory facts about the facility. Keys and formats come from `get-kpi-configuration`. Ask the user for each missing value; never invent one. "Entry into operation" keeps earlier days out of computation and reporting.
- Carbon usage effectiveness (CUE, the `carbon` part of `get-facility-kpi`) is not an EED indicator and needs emission factors as declarations: `gridEmissionFactor` and, for a facility with back-up generator energy, `generatorEmissionFactor` (per kWh of electrical output), both in gCO2eq/kWh, and `emissionFactorBasis` naming their source. A factor applies from its day until the next declaration, so a new annual grid factor is declared from January 1 of its year. The factors are the operator's figures (national inventory, supplier, generator data sheet): do not take them from a carbon intensity DCI or from general knowledge. Without a factor CUE is undefined with reason `FACTOR_NOT_DECLARED`. The gap map lists `gridEmissionFactor` or `generatorEmissionFactor` among missing declarations only when a day of its window has energy from that source and no factor in force, and `emissionFactorBasis` when a factor is applied in the window and no basis is declared; a facility without generator energy needs no generator factor.
- When the `carbon` part of `get-facility-kpi` has `negativeGridEnergy` set, generation on site and heat-upgrade energy exceeded total energy on at least one day. Grid energy of such a day is taken as zero, so exported energy gives no credit, but the cause is usually a meter on the wrong slot, a missing total-energy meter or a wrong proxy: check those with the user before reporting CUE.
- A proxy is a constant daily quantity for a flow no meter sees (`ADD`), or for a flow a meter sees that is not the data centre's (`DEDUCT`). Quantity and justification are the user's; record the justification in their words. Proxies are never edited or deleted, only superseded or ended.

### 7. Verify, then enable

1. Call `get-kpi-gap-map` for the last few days. Bindings and profile are evaluated without daily records, so this works before computation is on.
2. Continue only when every metered slot has as many primary bindings as expected and nothing is rejected except meters the user left out on purpose.
3. Select the provider with `set-kpi-computation-provider`. Records do not start with the day of selection: at the next hourly engine cycle they appear for the last completed facility-local days (`settlementLag` + 1 days, none before entry into operation), so tell the user to expect records for days before the provider was selected. Older days are computed only on request (step 4).
4. Offer to compute history with `compute-kpi-days`, for as far back as raw samples of the bound DCIs are kept. Then read the gap map again and explain days that are missing.

## Troubleshooting

Start from `get-kpi-gap-map`; use `find-kpi-meter-candidates` with `binding` `NOT_BOUND` to see every DCI that does not count.

| Finding | Fix |
|---|---|
| Tagged DCI not in the gap map | Tag feeds nothing (`IGNORED_TAG`), or DCI has no binding object and its node is outside the facility. Find it with `find-kpi-meter-candidates` |
| `UNBOUND`, `OUTSIDE_FACILITY` | Set the binding object to a Facility, PowerDomain, CoolingZone or Rack of this facility |
| `AMBIGUOUS_FACILITY` | Binding object is under more than one facility; the object tree must be corrected |
| `LEVEL_NOT_ALLOWED` | Bind at an object class and power domain type the slot allows |
| `SOURCE_KIND_MISMATCH` | Energy source of the generator power domain does not fit the slot; set it in properties of the domain |
| `QUALIFIER_REQUIRED`, `QUALIFIER_UNKNOWN_FEED` | Give a feed qualifier equal to a feed tag of a power domain above the rack. If the rack reports no feed tags, the power domain lacks one or the rack is not under it |
| `QUALIFIER_NOT_ALLOWED` | Remove the qualifier |
| `NO_UNIT`, `UNKNOWN_UNIT`, `UNIT_SLOT_MISMATCH` | Set the exact unit; a water slot takes volume or flow, an energy slot takes energy or power |
| `APPARENT_POWER`, `REACTIVE_POWER`, `NOT_A_FLOW_QUANTITY` | Use the active energy or active power DCI of the meter |
| `RATE_WITH_DELTA`, `AVERAGE_DELTA_ON_QUANTITY`, `DELTA_DATA_TYPE`, `DELTA_NOT_ALL_STORED` | Remove delta calculation (see binding rules) |
| `SLOT_RETIRED`, `SLOT_DEFERRED` | Tag is not computed. Renewable purchases belong in the energy attribute ledger, on-site generation in `eed.res_os` |
| Slot level ambiguous | Declare the summing level in the metering profile |
| Fewer primary bindings than expected | Find the missing meter; change `expectedBindings` only when the user confirms the real number of meters |
| Day missing: coverage, gap not bridged | Collection gaps; the day stays missing until data exists |
| Day missing: counter decrease | Meter was reset or replaced; that day stays missing, later days compute normally |
| `CONTEXT_INPUT_MISSING`, or slot with `requiredByProvider` and no bindings | Computation provider needs data of the context slot named in `inputName`. Bind a DCI to it |
| `MODEL_PARAMETER_MISSING`, or entry of `modelParameters` with `missing` | Computation provider needs model parameters that are not declared for the day. Tell the user; this skill cannot set them |
| Data point `E_DC` not satisfied although total energy is metered | `eed.reuse_upgrade` is still `ABSENT` |

After a fix, days inside the settlement lag are recomputed automatically at the next hourly cycle. Settled days need `recompute-kpi-days`.

## Rules for recomputation

- `recompute-kpi-days` replaces settled records. Get the operator's sign-off and use a reason given by the user.
- Recomputation uses the configuration as it is now. After meters were added (expected bindings raised), recomputing days from before the change fails with a binding count mismatch. Recompute only days the current configuration is true for.
- A reporting year with a frozen annual snapshot is not changed by recomputation of its days; the snapshot is then stale and must be frozen again from the management console.

## Limits to state plainly

- Expected bindings is a count. It does not prove that the right meters are bound: the same rack feed bound twice and another one missing still passes.
- "Satisfied" for a data point in the gap map means that it has a source, not that every meter delivered every day.
- Total energy built as a sum of sub-meters (no meter at the site input) misses loads none of them sees, so PUE comes out too low. Say so, and propose `ADD` proxies for known unmetered loads.
- The rating class shown is indicative. The class on the label is attributed by the European database from the reported quantities.
- The energy attribute ledger (power purchase agreements, guarantees of origin) and annual snapshots are maintained in the management console, not by this skill.
