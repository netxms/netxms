# Data driven network device driver (device profiles)

`profile.ndd` creates one network device driver for every *device profile*: a JSON
description of a vendor's product family. A profile tells the server how to recognise the
device, where to read model, serial number and firmware version, which interfaces are
physical ports, and which health metrics the device provides. Adding or changing a profile
needs no compilation: put the file into the profile directory and restart the server.

Everything that standard MIBs provide (interfaces, VLANs, FDB, LLDP/CDP neighbours, ENTITY-MIB
components) is handled by the generic driver code that a profile driver inherits. A profile
only describes what is specific to the device.

## Files

| Location | Content |
|----------|---------|
| `contrib/device-profiles/*.json` | Profiles shipped with NetXMS, installed to `<prefix>/share/netxms/device-profiles` |
| `contrib/device-profiles/include/*.json` | Shared fragments (metric and sensor definitions for standard MIBs) |
| `<prefix>/share/netxms/device-profiles/custom-*.json` | Site specific profiles; a profile from such file replaces shipped profile with the same name |

The Makefile of `contrib/device-profiles` installs every `*.json` file it finds, there is no
file list to update. Use one file per vendor or product family, named in lowercase after the
profile (`servertech-sentry4.json`). A file contains either one profile (the JSON object
described below) or `{ "profiles": [ {...}, {...} ] }`.

Environment variable `NETXMS_DEVICE_PROFILES` replaces the profile directory, so profiles can
be tested from the source tree without installing them.

A file or a profile that is not valid is skipped and reported in the server log with tag
`ndd.profile`, naming the file, the profile and the field:

```
Device profile ACME-SWITCH in file acme.json ignored (sensors[2]: unknown field "devide")
```

Unknown fields are errors everywhere. Every object may have a `"comment"` field (free text,
ignored), which is the only way to annotate a JSON file.

## Complete example

```json
{
  "name": "ACME-SWITCH",
  "vendor": "ACME Networks",
  "class": "switch",
  "description": "ACME S-series switches (ACME-SWITCH-MIB)",
  "include": ["std-entity-sensor"],
  "match": [
    { "sysObjectId": ["1.3.6.1.4.1.99999.1.3", "1.3.6.1.4.1.99999.1.5"] },
    { "sysObjectId": "1.3.6.1.4.1.8072.3.2.10", "sysDescr": "^ACME Switch OS" }
  ],
  "hardware": {
    "productName": [
      { "oid": "1.3.6.1.4.1.99999.2.1.1.0" },
      { "sysObjectIdMap": { "1.3.6.1.4.1.99999.1.3.1": "S-3100", "1.3.6.1.4.1.99999.1.5": "S-5000" } },
      { "sysDescr": "^ACME Switch OS \\S+ on (\\S+)" }
    ],
    "productVersion": { "oid": "1.3.6.1.4.1.99999.2.1.3.0" },
    "serialNumber": { "walk": "1.3.6.1.4.1.99999.2.2.1.4", "pick": "first-non-empty" }
  },
  "firmware": {
    "name": "ACME Switch OS",
    "version": { "oid": "1.3.6.1.4.1.99999.2.1.2.0", "regex": "(\\d+\\.\\d+(?:\\.\\d+)*)" }
  },
  "interfaces": {
    "physical": [
      { "ifType": [6, 117], "name": "^(?:ge|xe)-(\\d+)/(\\d+)$", "module": 1, "port": 2 }
    ],
    "ignore": [
      { "name": "^(cpu|stack-internal)" }
    ]
  },
  "metrics": [
    { "name": "Device.CPU.Usage", "oid": "1.3.6.1.4.1.99999.3.1.0" },
    { "name": "Device.Memory.Usage",
      "free": "1.3.6.1.4.1.99999.3.3.0", "total": "1.3.6.1.4.1.99999.3.2.0" },
    { "name": "Vendor.Acme.StackMembers", "description": "Number of stack members",
      "type": "uint", "oid": "1.3.6.1.4.1.99999.3.9.0" }
  ],
  "sensors": [
    { "class": "Temperature", "id": "board",
      "oid": "1.3.6.1.4.1.99999.4.1.1.3", "divide": 10, "skip": [-1, 32767],
      "description": { "oid": "1.3.6.1.4.1.99999.4.1.1.2" },
      "high": "1.3.6.1.4.1.99999.4.1.1.5" },
    { "class": "FanSpeed",
      "oid": "1.3.6.1.4.1.99999.4.2.1.3", "skip": [0],
      "description": { "value": "Fan {index}" } },
    { "class": "State", "id": "psu",
      "oid": "1.3.6.1.4.1.99999.4.3.1.2",
      "map": { "1": 0, "2": 1, "3": 2, "*": 3 },
      "description": { "oid": "1.3.6.1.4.1.99999.4.3.1.4", "format": "Power supply $0" } },
    { "class": "OpticalRxPower", "id": "sfp",
      "oid": "1.3.6.1.4.1.99999.5.1.1.7", "divide": 1000, "convert": "mw-to-dbm", "precision": 2,
      "where": [ { "oid": "1.3.6.1.4.1.99999.5.1.1.2", "values": [1] } ],
      "description": { "oid": "1.3.6.1.2.1.31.1.1.1.1" } }
  ]
}
```

On a device with two board temperature sensors and one SFP in port 12 this profile produces
the metrics `Device.CPU.Usage`, `Device.Memory.Usage`, `Vendor.Acme.StackMembers`,
`Sensor.Temperature(board.1)`, `Sensor.Limit.High(Temperature,board.1)`,
`Sensor.Temperature(board.2)`, ..., `Sensor.FanSpeed(1)`, ..., `Sensor.State(psu.1)`,
`Sensor.OpticalRxPower(sfp.12)`, plus everything `std-entity-sensor` finds.

Working profiles for real devices: `contrib/device-profiles/servertech-sentry4.json` (sensor
tables with descriptions in a separate table), `delta-ups.json` (standard fragment only),
`barracuda-esg.json` (shared SNMP object ID, table row selected by name), `cisco-asyncos.json`
(everything from system description).

## Top level fields

| Field | Required | Description |
|-------|----------|-------------|
| `name` | yes | Driver name: up to 32 characters, uppercase Latin letters, digits and hyphen. It is stored in the node record, so it must be unique among all profiles **and compiled drivers** and must never change. Convention: `VENDOR-FAMILY` |
| `vendor` | yes | Vendor name as shown to the user. Always used as node vendor |
| `class` | yes | One of `switch`, `router`, `firewall`, `wireless`, `ups`, `pdu`, `environment`, `printer`, `storage`, `server`, `optical`, `radio`, `voip`, `loadbalancer`, `power`, `camera`, `other`. Published as node custom attribute `device.class` |
| `description` | no | Free text |
| `match` | yes | Match block or array of match blocks |
| `include` | no | Array of shared fragment names (file name in `include` without `.json`) |
| `hardware` | no | Sources of `productName`, `productCode`, `productVersion`, `serialNumber` |
| `firmware` | no | Source of firmware version |
| `interfaces` | no | Rules for physical ports and ignored interfaces |
| `metrics` | no | Scalar metrics |
| `sensors` | no | Sensor tables |

## Matching and priority

A device is checked against a match block in two steps, exactly like compiled drivers:

1. **By SNMP object ID only, without any request to the device.** `sysObjectId` is an OID
   prefix or a list of prefixes (`"exact": true` requires equality instead). A block without
   `sysObjectId` is for devices that do not report `sysObjectID` at all or report `0.0`
   (`0.0.0`, `0.0.0.0...` included); it must have `sysDescr` or `probe`.
2. **Confirmation.** `sysDescr` (regular expression searched in system description) and
   `probe` must all be true. A probe is an OID that must exist (`"1.3.6.1.4.1.99999.1.1.0"`,
   read with GET, so give the full instance OID), `{ "oid": "...", "regex": "..." }` to also
   check the value, or `{ "subtree": "1.3.6.1.4.1.99999.7" }` when any object below the OID is
   enough (read with GETNEXT, optional `regex` is applied to the first value found).

Conditions within a block are AND-ed, blocks are OR-ed.

Priority is computed, it cannot be set:

| Matched `sysObjectId` | Priority |
|-----------------------|----------|
| Prefix in vendor's own enterprise subtree | 100 + number of elements in the prefix (at most 20); `1.3.6.1.4.1.99999.1` has 8 elements and gives 108 |
| Same with `"exact": true` | one more |
| Shared object ID: NET-SNMP (`1.3.6.1.4.1.8072`), UCD-SNMP (`1.3.6.1.4.1.2021`), Microsoft (`1.3.6.1.4.1.311`), anything outside `1.3.6.1.4.1`, or no `sysObjectId` in the block | 252 |

Consequences:

* Compiled drivers have priority 127 or higher. A profile **never** takes a device away from a
  compiled vendor driver that confirms it. Do not write profiles for devices of vendors that
  already have a driver in `src/server/drivers` unless that driver is known to reject them.
* Among profiles the longest prefix wins, so a product line profile (`...99999.1.5`)
  overrides the vendor wide one (`...99999`).
* Devices with a malformed object ID (`0.10.43.6.1.4.1`, `1.2.826...`) are matched by listing
  that value in `sysObjectId`; it counts as shared.
* A block with a shared object ID must have `sysDescr` or `probe`, it is rejected otherwise.
  Priority 252 puts such profiles above the generic `NET-SNMP` driver (250), so the condition
  must be specific: `"sysDescr": "Linux"` would claim every Linux host.
* With equal priority, profiles in which every block has `sysDescr` or `probe` are tried
  first, then profiles are tried in order of names. Two profiles that claim the same prefix
  without any condition are reported at load: only the first one can ever be selected.
* The system description and every probe are requested once per device during one driver
  selection, no matter how many profiles are candidates.

## String value sources

Used in `hardware`, `firmware.version` and sensor descriptions. A source is always a JSON
object; a list of sources is tried in order until one gives a non-empty value.

| Source | Value |
|--------|-------|
| `{ "oid": "1.3...0" }` | Value of one object (full instance OID) |
| `{ "sysDescr": "regex" }` | System description, `regex` is applied to it |
| `{ "walk": "1.3...", "pick": "first-non-empty" }` | First non-empty value of a table column; `"pick": "index N"` takes the N-th row (from 1) |
| `{ "value": "text" }` | Fixed text |
| `{ "sysObjectIdMap": { "<oid prefix>": "text" } }` | Text for the longest prefix of device's SNMP object ID |

Modifiers for `oid`, `walk` (and `sysDescr`, which is its own `regex`), applied in this order:

1. Cleanup, always: control characters become spaces, surrounding white space and quotes are
   removed. An octet string that is mostly binary is converted to hexadecimal digits.
2. `regex`: PCRE, case sensitive (use `(?i)` otherwise), searched anywhere in the value. The
   source gives nothing if it does not match. The result is capture group 1 if the expression
   has one, the whole match otherwise.
3. `format`: text where `$0` ... `$9` are replaced by capture groups (`$0` is the whole match,
   or the whole value without `regex`).
4. `map`: `{ "1": "Model A", "2": "Model B", "*": "Other" }` replaces the result; a value that
   is not in the map and no `"*"` gives nothing.

Remember that a backslash is written twice in JSON: `"(\\d+)"`.

## Hardware information

`vendor` always comes from the profile. `productName` (127 characters), `productCode` (31),
`productVersion` (15, **hardware revision only**) and `serialNumber` (127) are read from their
sources. What a profile does not define, or the device does not answer, stays empty and the
server fills it from ENTITY-MIB (root chassis or stack) when the device supports it. So
define only what is better than ENTITY-MIB or missing there, and do not add
`{ "value": ... }` placeholders such as `"Unknown"`: they would hide ENTITY-MIB data. If the
device stops responding in the middle of a configuration poll, the values of the last
successful read are reported again, nothing is erased.

## Firmware

`firmware.version` is a list of sources; use `regex` to cut the version out of a longer
string. `firmware.name` is the product name of the firmware (`"RouterOS"`) and is omitted
when there is none - never `"Firmware"` or `"Software"`. `firmware.platform` is optional
and must be an ID from the registry in `src/server/libnxsrv/firmware.cpp` with version scheme
`INTDOT` or `EXACT`. Without `firmware`, or when the sources give nothing, the generic
implementation reports `entPhysicalSoftwareRev` / `entPhysicalFirmwareRev` of the root entity.
Operating system and firmware versions never go to `productVersion`.

## Interfaces

The interface list is built by the generic code (ifTable / ifXTable). The server marks
physical ports itself when ENTITY-MIB has port entities mapped to interfaces. Rules are for
devices without that:

* `physical`: an interface that matches a rule (and is not yet marked) becomes a physical
  port. `ifType` is a list of IANA interface types, `name` a regular expression tried on
  interface name, then on interface description; both conditions must hold when both are
  given. `chassis`, `module`, `pic`, `port` are capture group numbers in `name` that provide
  the location. Without `port` the port number is the position of the interface among those
  matched by the rule. The first matching rule wins.
* `ignore`: interfaces matching a rule (`ifType`, `name`) are removed from the list.

## Metrics

Metric names come from a fixed vocabulary, so that one template per device class works for
all vendors. A name outside the vocabulary is a load error, except names starting with
`Vendor.` (see below).

### Scalar metrics

| Name | Unit | Type |
|------|------|------|
| `Device.CPU.Usage` | % | float |
| `Device.Memory.Usage` | % | float |
| `Device.Memory.Used` | bytes | uint64 |
| `Device.Memory.Total` | bytes | uint64 |
| `Device.Temperature` | degrees C | float |
| `Device.Power` | W (power drawn by the device or delivered through it) | float |
| `Device.Sessions` | active sessions (firewalls, load balancers, VPN) | uint64 |
| `Wireless.Clients` | connected wireless clients | uint |
| `Printer.PageCount` | pages | uint64 |
| `UPS.Battery.Charge` | % | float |
| `UPS.Battery.RuntimeRemaining` | **seconds** | uint |
| `UPS.Battery.Temperature` | degrees C | float |
| `UPS.Battery.Voltage` | V | float |
| `UPS.Input.Voltage` | V | float |
| `UPS.Input.Frequency` | Hz | float |
| `UPS.Output.Voltage` | V | float |
| `UPS.Output.Frequency` | Hz | float |
| `UPS.Output.Current` | A | float |
| `UPS.Output.Power` | W | float |
| `UPS.Output.Load` | % | float |
| `UPS.OnBattery` | 0 = on utility power, 1 = on battery | int |

A scalar metric definition has `name` and exactly one way to get the value:

* `"oid"`: one object (full instance OID), read with one GET.
* `"walk"` + `"aggregate"` (`avg`, `max`, `min`, `sum`): all rows of a table column, for
  example average load of all CPU cores. This walks the column on every poll, so use it for
  small tables only.
* Two of `"used"`, `"free"`, `"total"` (only for `Device.Memory.*`): the metric is computed
  from them, as percentage for `Device.Memory.Usage`. Each is an OID or
  `{ "oid": "...", "multiply": 1024 }` to bring it to bytes; `"units"` is an optional OID of
  an object with allocation unit size that multiplies all of them. All objects are read with
  one GET.

`"row": { "oid": "<column>", "value": "text" }` (or `"regex"`) can be added to `oid` and to
memory definitions: the OIDs are then table columns, and the row is the first one where the
given column has the given value (found once per configuration poll).

Numeric transformation (also used by sensors), applied in this order:

| Field | Meaning |
|-------|---------|
| `map` | `{ "raw": number, "*": default }`: the raw value as text (not case sensitive) is replaced by the number and nothing else is applied. Without `"*"` an unlisted value means "no value" |
| `skip` | List of raw integer values that mean "not present" (`-1`, `0`, `2147483647`, ...) |
| `range` | `[min, max]` of the raw value, anything outside means "not present" |
| `multiply`, `divide`, `offset` | `raw * multiply / divide + offset`; tenths of a unit need `"divide": 10`, "idle %" becomes usage with `"multiply": -1, "offset": 100` |
| `convert` | `f-to-c`, `k-to-c`, `mw-to-dbm` (a value of 0 mW or less means "not present"), `dbm-to-mw`, applied after scaling |
| `precision` | Decimal places of the result (default: up to 3, trailing zeroes removed) |

A raw value given by the device as text is parsed as a number from its beginning, so
`"23.5 C"` works. Integer typed metrics are rounded.

The same name may be defined several times, for different models of one family: the
definitions are tried in order of appearance (own definitions first, then included fragments
in order of `include`) and the first that answers is used from then on.

### Metrics outside the vocabulary

`{ "name": "Vendor.Acme.StackMembers", "description": "...", "type": "uint", "oid": "..." }`.
The name must start with `Vendor.`, `description` is mandatory, `type` is one of `int`, `uint`,
`int64`, `uint64`, `float` (default), `string`, `counter32`, `counter64`. Generic templates do
not know these metrics; they are for vendor specific templates. Prefer the vocabulary.

### Sensors

A sensor table definition produces one metric per table row.

| Class | Metric | Unit |
|-------|--------|------|
| `Temperature` | `Sensor.Temperature(id)` | degrees C |
| `Humidity` | `Sensor.Humidity(id)` | % |
| `Voltage` | `Sensor.Voltage(id)` | V |
| `Current` | `Sensor.Current(id)` | A |
| `Power` | `Sensor.Power(id)` | W |
| `FanSpeed` | `Sensor.FanSpeed(id)` | RPM |
| `Frequency` | `Sensor.Frequency(id)` | Hz |
| `Load` | `Sensor.Load(id)` | % |
| `Charge` | `Sensor.Charge(id)` | % (battery charge, toner or other supply level) |
| `Runtime` | `Sensor.Runtime(id)` | seconds |
| `OpticalRxPower` | `Sensor.OpticalRxPower(id)` | dBm |
| `OpticalTxPower` | `Sensor.OpticalTxPower(id)` | dBm |
| `Signal` | `Sensor.Signal(id)` | dBm |
| `Count` | `Sensor.Count(id)` | number of something |
| `State` | `Sensor.State(id)` | 0 = ok, 1 = warning, 2 = critical, 3 = unknown |

| Field | Required | Description |
|-------|----------|-------------|
| `class` | yes | Sensor class from the table above |
| `oid` | yes | Value column **without** row index (`...4.1.1.3`, not `...4.1.1.3.1`) |
| `id` | when a profile (with its fragments) has several tables of one class | Short prefix of the instance: lowercase letters, digits, hyphen, up to 16 characters, not starting with a digit |
| `description` | no | `{ "oid": "<column>" }` (row with the same index, `regex` / `format` / `map` allowed), or `{ "value": "Fan {index}" }`; a list is tried in order. `"indexLength": N` uses only the first N elements of the row index to find the description row (sensor table indexed by unit and sensor, name table indexed by unit) |
| `index` | no | Regular expression on the row index in text form (`^1\\.`), rows that do not match are skipped |
| `where` | no | List of filters on other columns of the same row: `{ "oid": "<column>", "values": [8, "ok"] }` or `{ "oid": "<column>", "regex": "..." }`, `"not": true` inverts, `"indexLength"` as above. A row must pass all filters |
| transformation | no | `map`, `skip`, `range`, `multiply`, `divide`, `offset`, `convert`, `precision` as above. `map` is mandatory for class `State` |
| `high`, `low` | no | Limits: a number, a column OID, or `{ "oid": "<column>", "divide": 10 }` when the limit column is scaled differently from the value (otherwise the scale and conversion of the value are applied) |
| `percentOf` | no | Column with the maximum; the sensor value becomes `value * 100 / maximum` (supply levels) |
| `entitySensorScale`, `entitySensorPrecision` | no | Columns with scale and precision in ENTITY-SENSOR-MIB encoding, applied to each row |

The instance is the row index in dotted form, prefixed with `id` and a dot when `id` is set:
`Sensor.Temperature(board.1)`, `Sensor.Current(line.1.1.3)`, `Sensor.FanSpeed(2)`. The
description shown to the user is `<class label>: <description>`, for example
`Temperature: Inlet`, with the instance in place of a missing description.

Limits appear as `Sensor.Limit.High(<class>,<instance>)` and `Sensor.Limit.Low(<class>,<instance>)`,
for example `Sensor.Limit.High(Temperature,board.1)`.

At configuration poll the driver walks every sensor table and tests every scalar, and reports
only metrics that this device really has: rows that pass `index` and `where`, whose value is
numeric and not in `skip` / outside `range`. Reading a metric is one GET request. A metric
that was listed and whose object disappeared returns "no such instance"; a value that
cannot be converted is a collection error; an unanswered request is a communication error.

### Shared fragments

A fragment has `metrics` and `sensors` (and `description`). Its definitions are appended to the
profile's own, which take precedence for scalar metrics.

| Fragment | Provides |
|----------|----------|
| `std-entity-sensor` | ENTITY-SENSOR-MIB: `Sensor.Temperature/Voltage/Current/Power/Frequency/Humidity/FanSpeed(entity.N)` for operational sensors |
| `std-host-resources` | HOST-RESOURCES-MIB: `Device.CPU.Usage` (average of hrProcessorLoad), `Device.Memory.*` (hrStorageRam) |
| `std-ucd-snmp` | UCD-SNMP-MIB of NET-SNMP agents: `Device.CPU.Usage` (100 - ssCpuIdle), `Device.Memory.*` (memTotalReal, memAvailReal) |
| `std-lm-sensors` | LM-SENSORS-MIB: `Sensor.Temperature/FanSpeed/Voltage(lm.N)` |
| `std-ups` | UPS-MIB (RFC 1628): all `UPS.*` metrics, `Sensor.State(battery.0)`, per line `Sensor.Voltage/Current/Power/Frequency(in.N)`, `Sensor.Voltage/Current/Power/Load(out.N)` |
| `std-printer` | Printer-MIB: `Printer.PageCount`, `Sensor.Charge(supply.N.M)` for marker supplies |

Including a fragment costs nothing on devices that do not implement the MIB (a few requests
at configuration poll). Include `std-entity-sensor` in every profile of a device that might
have ENTITY-SENSOR-MIB.

## Using metrics in templates

Metrics are collected with origin "Network device driver" (`origin` 10). The metrics of a
device are listed in the DCI editor of a node, and in internal table **`Driver.Metrics`**
(columns `NAME` - instance column, `DESCRIPTION`, `TYPE`), which makes instance discovery
possible in templates. A DCI prototype for all temperature sensors of any profile:

```json
{
  "name": "{instance}",
  "description": "{instance-name}",
  "origin": 10,
  "dataType": 5,
  "instanceDiscoveryMethod": 8,
  "instanceDiscoveryData": "Driver.Metrics:DESCRIPTION",
  "instanceFilter": "return $1 like \"Sensor.Temperature(*\";",
  "unitName": "°C"
}
```

`instanceDiscoveryMethod` 8 is "internal table" (the WebAPI uses names instead of numbers:
`"origin": "driver"`, `"instanceDiscoveryMethod": "internalTable"`, `"dataType": "float"`). The instance key (`{instance}`, `$1` in the
filter) is the `NAME` column, that is the complete metric name; the instance name
(`{instance-name}`, `$2` in the filter) is the column given after the colon, here
`Temperature: Inlet`. A filter may return `[true, $1, substr($2, 14)]`-style arrays to change
the name, as with any instance discovery. Limits of a sensor can be read in a threshold
script from the metric name: `Sensor.Temperature(X)` has `Sensor.Limit.High(Temperature,X)`.

The table reflects the last configuration poll: new sensors appear after the next
configuration poll followed by an instance discovery poll.

Templates and dashboards can be bound automatically by device class: the driver sets custom
attribute `device.class` on the node, so an auto-bind filter is
`return $node.customAttributes["device.class"] == "ups";`. The driver name is available as
`$node.driver`.

## Testing a profile

`nddload` loads a driver module outside of the server.

```bash
# Validate all profile files, no device needed. Exit code 1 if there is any error.
nddload -C /opt/netxms/lib/netxms/ndd/profile.ndd

# Same for profiles in the source tree, without installing them
NETXMS_DEVICE_PROFILES=contrib/device-profiles nddload -C /opt/netxms/lib/netxms/ndd/profile.ndd

# Select a driver for a device the way the server does it and show what it provides
nddload -S -m -i /opt/netxms/lib/netxms/ndd/profile.ndd 10.99.8.70

# Same as JSON document for scripts: candidates, selected driver, custom attributes,
# hardware, firmware, interfaces with physical port flag, metrics with current values
nddload -S -j /opt/netxms/lib/netxms/ndd/profile.ndd 10.99.8.70
```

`-S` ranks all profiles of the module by priority and reports every candidate that was
asked to confirm the device. `-n NAME` forces one profile instead. `-D 6` prints debug output
of the driver to standard error, `-c` sets the community, `-v` the SNMP version.

`nddload` sees only the drivers of the module it loads: a compiled driver with a higher
priority may still win on the server. Check with the full replay rig or on a server
(`show ndd` on the server console lists loaded drivers, the configuration poll output names the
selected one).

To test against a recorded SNMP walk, serve the recording with the replay rig
(`tests/tools/device-replay`, see its README): `replay.py responder-start` publishes every
recording on its own address in `10.99.0.0/16`, `replay.py --names NAME map` shows it.

Expected results for a correct profile:

* `nddload -C` reports no errors.
* The profile is the selected driver for all its recordings and is **not** a supported
  candidate for recordings of other products of the same vendor.
* Model and firmware version are filled and contain no leftovers ("Version", quotes, units).
* Every metric has a plausible value: no temperature of 3276.7 or -273, no voltage of 2300.
* No metric is in error state.

## Common mistakes

1. **OID with or without instance.** `oid` in metrics, probes and value sources is the full
   instance (`...1.5.0`); `oid` in sensors, `walk`, `where`, `description`, `high` / `low` and
   `row` is a table column without index. A scalar without `.0` silently never answers.
2. **Scale.** Tenths, hundredths and milli-units are everywhere; check the value against the
   recording and common sense, and read `UNITS` in the MIB. `UPS.Battery.RuntimeRemaining` is
   in seconds, memory is in bytes, optical power in dBm, temperature in Celsius.
3. **Sentinel values.** Devices report missing sensors as `-1`, `0`, `-273`, `32767`,
   `65535`, `2147483647`, `-410`... Put them into `skip` or use `range`, otherwise a dead
   sensor becomes a metric with an alarming value.
4. **Too broad match.** A vendor wide prefix without conditions claims every product of the
   vendor, including future ones with different MIBs. Prefer product line prefixes, and never
   match NET-SNMP devices by a generic `sysDescr` such as `Linux`.
5. **Placeholders in hardware information.** `{ "value": "Unknown" }` or a model that is
   really the vendor name hides better ENTITY-MIB data. Leave the field out.
6. **Firmware in `productVersion`.** It is hardware revision only (15 characters). Software
   versions go to `firmware.version`.
7. **Regular expression escaping.** JSON needs `\\d`, `\\.`, `\\s`. An unescaped dot in a
   `sysDescr` condition is harmless, an unescaped backslash is a JSON syntax error that makes
   the whole file unusable.
8. **Missing `id`.** Two sensor tables of the same class need different `id`s, also when
   one of them comes from a fragment. Changing an `id` later renames the metrics and breaks
   collected history, so choose a meaningful one (`inlet`, `psu`, `sfp`) at once.
9. **Raw state values.** `Sensor.State` must be mapped to 0 / 1 / 2 / 3 with `map`; check the
   enumeration in the MIB, 1 is not always "ok". Map "not installed" to 3 or drop such rows
   with `where`, not to 2.
10. **Changing `name`.** The driver name is stored with every node. Renaming a profile, or
    reusing the name of a compiled driver (`show ndd`), leaves nodes without their driver
    until the next configuration poll or hides one of the two drivers.
