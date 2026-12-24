# ENTSO-E Transparency Platform subagent

Ingests electricity-grid data from the [ENTSO-E Transparency Platform](https://transparency.entsoe.eu)
and exposes it as NetXMS metrics. Its primary output is **average, production-based
carbon intensity (gCO₂/kWh) per bidding zone** — the signal for carbon-aware
scheduling — alongside the raw generation mix, forecasts and cross-border flows.

Design document: [`docs/design/ENTSOE_Integration_Design.md`](../../../../docs/design/ENTSOE_Integration_Design.md).
Tracked by issue #3397.

## Prerequisites

- An ENTSO-E API token. Register at the Transparency Platform and request web-API
  access (email `transparency@entsoe.eu`), then create a security token in your
  account settings.

## Configuration

```ini
[ENTSOE]
Token           = your-security-token
Zones           = LV, EE, LT          ; names resolved against the built-in catalog
PollInterval    = 900                 ; seconds (actuals refresh ~hourly)
Lookback        = 10800               ; seconds; window for the latest complete interval
RequestTimeout  = 30                  ; seconds per HTTP request
EmissionFactors = /etc/netxms/entsoe-factors.conf   ; optional override
DefaultFactor   = 500                 ; gCO2/kWh for an unmapped production type
ZoneCatalog     = /etc/netxms/entsoe-zones.csv      ; optional override/extension
```

Zones named in `Zones=` are resolved against the built-in catalog (EIC code and
neighbour list). To add a zone the catalog does not know, or to override a
border, add an explicit block:

```ini
[ENTSOE/Zone/XX]
EIC    = 10Y....
Border = YY:10Y....                   ; name:EIC, repeatable; NAME alone looks up the catalog
```

## Metrics

| Metric | Type | Description |
|--------|------|-------------|
| `ENTSOE.CarbonIntensity(zone)` | float | Average production-based carbon intensity (gCO₂/kWh) |
| `ENTSOE.RenewableShare(zone)` | float | Renewable share of generation (%) |
| `ENTSOE.LowCarbonShare(zone)` | float | Renewable + nuclear share (%) |
| `ENTSOE.TotalGeneration(zone)` | float | Total generation excluding storage (MW) |
| `ENTSOE.Generation(zone, psrType)` | float | Generation for one production type, e.g. `B16` (MW) |
| `ENTSOE.NetImport(zone)` | float | Net cross-border import (MW, import positive) |
| `ENTSOE.DataAge(zone)` | int64 | Seconds since the start of the served generation interval (freshness/health) |
| `ENTSOE.FlowDataAge(zone)` | int64 | Seconds since the start of the oldest cross-border flow interval used |
| `ENTSOE.ForecastAge(zone)` | int64 | Seconds since the forecast was retrieved |

Tables: `ENTSOE.Generation(zone)` (per-type breakdown), `ENTSOE.CrossBorderFlows(zone)`,
`ENTSOE.Forecast(zone)` (wind/solar/load forward curve).
Lists: `ENTSOE.Zones`, `ENTSOE.GenerationTypes(zone)` (for instance discovery).

A metric for a configured zone that has no data yet returns an error (not `0`).
Carbon intensity and shares also return an error when total generation of the
zone is zero.

## Data freshness

Generation values are taken from the latest interval for which every production
type of the zone has published data, and `ENTSOE.DataAge` is the age of that
interval. It includes the publication delay of the zone (from under an hour to
a few hours, depending on the zone), so a threshold on it has to be above the
normal delay.

Generation, cross-border flows and forecast are updated independently. When one
of them cannot be read, its previous values stay in place and the corresponding
age metric grows:

- `ENTSOE.NetImport` is the sum over all borders, so flows are updated only when
  the requests for all borders were completed. A border direction for which the
  platform has no data counts as no flow.
- The forecast is updated only when both the wind/solar and the load forecast
  requests were completed.

A security token rejected by the platform and exceeding of the request limit are
reported as warnings in the agent log.

## Emission factors

Carbon intensity is computed from an emission-factor table. Compiled-in defaults
are IPCC AR5 lifecycle medians (gCO₂eq/kWh). Override with `EmissionFactors=`,
one entry per line:

```
# code = gCO2eq/kWh, category    (category: renewable | nuclear | fossil | storage | other)
B04 = 490, fossil
B16 = 45, renewable
B14 = 12, nuclear
```

`storage` production types (by default `B10` pumped storage and `B25` energy
storage) are excluded from the carbon-intensity and share denominators.

## Zone catalog

The built-in catalog (`catalog_data.h`) is generated from ENTSO-E's published
area/EIC registry by `tools/generate_catalog.py`. Do not edit the header: change
the data in the generator after a bidding-zone topology change and regenerate it:

```
python3 tools/generate_catalog.py > catalog_data.h
```

An external `ZoneCatalog=` file (CSV: `NAME,EIC,neighbour1,neighbour2,...`)
overrides or extends the built-in catalog without recompiling.

## Assumptions and limitations

- **Average, not marginal** carbon intensity.
- **Production-based, not consumption-based**: for an import-heavy zone the
  actual consumed mix differs from the zone's own generation. Cross-border flow
  data is collected (`ENTSOE.NetImport` / `ENTSOE.CrossBorderFlows`) to enable a
  consumption-based figure in the future.
