# BACnet Support — Design

**Status:** Implemented (increments 1-5)
**Issue:** #4318
**Scope:** Reading data from BACnet devices as a data collection origin, device reachability and
inventory, discovery, collection through agent proxy and through gateway nodes. Feature parity with
the existing Modbus and EtherNet/IP support; device-initiated traffic (COV, alarms) and writes are
later work.

---

## 1. Summary of Resolved Decisions

| # | Decision | Resolution |
|---|----------|------------|
| 1 | Driver and scope | Feature parity with Modbus / EtherNet/IP: DCI origin, reachability, inventory, discovery. Read-only |
| 2 | Transports | BACnet/IP (UDP 47808) from the server, agent as proxy for remote subnets (same model as Modbus proxy). No MS/TP, no BACnet/SC, no BBMD foreign-device registration in the first version |
| 3 | Protocol implementation | In-house client-side library `src/bacnet/libnxbacnet` plus `nxbacnet` CLI, laid out like `src/ethernetip`. bacnet-stack rejected: process-wide datalink, socket and TSM state do not fit a multi-threaded server and agent |
| 4 | Object model | Node holds default BACnet device instance (Modbus unit ID analogue); DCI metric may override the instance; devices behind a BACnet router are Sensor objects with a gateway node (stage 2, manual creation) |
| 5 | Device binding | Directly addressed devices are bound by ReadProperty on the Device object with wildcard instance 4194303 (unicast reply), falling back to unicast Who-Is when the device rejects the wildcard; Who-Is/I-Am otherwise only for discovery and routed devices |
| 6 | DCI origin | `DS_BACNET` (18), metric `[device:]object-type:instance[.property][[index]]`, one ReadProperty per DCI, per-device serialization as for Modbus |
| 7 | Device texts | `object-name`, `location`, `description` of the Device object go to custom attributes, never to the node name |
| 8 | Sensor creation | Manual only. Automatic sensor creation does not exist anywhere in NetXMS (a sensor cannot be a child of a node) and is a separate feature |

Precedents this design follows:

- Modbus: node columns (`modbus_proxy`, `modbus_tcp_port`, `modbus_unit_id`), `NC_IS_MODBUS_TCP`,
  `NF_DISABLE_MODBUS_TCP`, `NSF_MODBUS_UNREACHABLE`, `EVENT_MODBUS_UNREACHABLE`/`OK`, status poll
  check in `Node::statusPoll`, `Node::getEffectiveModbusProxy`, `ParseModbusMetric` in
  `src/server/core/datacoll.cpp`, sensors with `modbus_unit_id` collecting through a gateway node,
  agent proxy metrics `Modbus.*` gated by `EnableModbusProxy`.
- EtherNet/IP: in-tree protocol library `src/ethernetip/libethernetip` and `nxethernetip` CLI.

---

## 2. Protocol Library — `src/bacnet/libnxbacnet`

The `nx` prefix avoids a clash with bacnet-stack's `libbacnet.so` that may be installed on a host.

### 2.1 Layers

**Codec.** BACnet tag encoding and decoding (application and context tags, opening/closing tags) for
all application data types: Null, Boolean, Unsigned, Signed, Real, Double, OctetString,
CharacterString (UTF-8, ISO 8859-1, UCS-2), BitString, Enumerated, Date, Time, ObjectIdentifier.
Constructed values decode into a list of values. All decoding goes through `ByteStream` with bounds
checks; no casts into the wire buffer.

**Framing.**

- BVLC: Original-Unicast-NPDU, Original-Broadcast-NPDU, Forwarded-NPDU (decode),
  BVLC-Result (decode). Responses to confirmed requests are not accepted from Forwarded-NPDU: only
  broadcasts are forwarded, and the original source address in the message is not verified.
- NPDU: version, control, DNET/DLEN/DADR for routed destinations, SNET/SLEN/SADR in responses,
  hop count.
- APDU: Confirmed-Request, Unconfirmed-Request (Who-Is, I-Am), Simple-ACK, Complex-ACK, Error,
  Reject, Abort, Segment-ACK.

**Client — `BACnetClient`.**

- One UDP socket and one receiver thread per client instance.
- Invoke ID pool of 256 values per peer; a request waits on a condition until the matching response,
  timeout or retry limit (defaults: APDU timeout 3 s, 3 retries). Many pollers can use one socket
  concurrently.
- Segmented responses are reassembled (we advertise max APDU 1476 and segmented-receive support) and
  acknowledged with Segment-ACK. Reception is aborted if the next expected segment does not arrive
  within the request timeout or the complete response does not arrive within 10 timeouts.
- ReadProperty response for another object, property, or array index (late response to an old request
  with the same invoke ID) is discarded and the request is repeated.
- Address binding cache: (address the device is resolved through, device instance) → IP address, port,
  DNET, DADR, max APDU, segmentation support. Device instance alone is not a key: devices in separate
  internetworks can have the same one. Filled only by `resolveDevice` from I-Am that came from the
  address the Who-Is was sent to; unsolicited I-Am messages are ignored.
- ReadPropertyMultiple is not sized in advance: when the device answers with Abort (buffer-overflow,
  segmentation-not-supported, apdu-too-long) or Reject (buffer-overflow), the batch is split in
  half recursively down to single ReadProperty requests; when the device rejects the service
  (unrecognized-service, or Error of class services), the batch is read with ReadProperty.
- A stale binding (device answers unknown-object for its Device object, or stops answering after
  re-addressing) is dropped and resolved again on the next request.

### 2.2 Operations

| Operation | Notes |
|-----------|-------|
| `whoIs(lowLimit, highLimit, target)` | Target is a broadcast address, a unicast address, or a router address with DNET. Devices with the same instance at different addresses are all reported |
| `readProperty(device, object, property, index)` | Returns decoded value or BACnet error class/code |
| `readPropertyMultiple(device, requests)` | Result and value per request element; splitting and ReadProperty fallback as above |
| `readObjectList(device)` | Whole array; on Abort (segmentation not supported / buffer overflow) falls back to element-by-element reading (up to 100000 objects) |
| `identifyDevice(device)` | Device instance by wildcard read, unicast Who-Is if the wildcard is rejected |
| `readDeviceInfo(device)` | vendor-name, vendor-identifier, model-name, firmware-revision, application-software-version, serial-number, object-name, location, description, system-status, protocol version/revision, max APDU, segmentation |

### 2.3 I-Am delivery

Many devices answer Who-Is with a broadcast I-Am to port 47808 instead of a unicast reply to the
requester's port, so receiving I-Am requires a socket bound to 47808. That port may be taken by
another BACnet application on the host. Therefore:

- Directly addressed devices are bound without Who-Is: ReadProperty of `object-identifier` on Device
  object 4194303 (wildcard) sent to IP:port returns a unicast Complex-ACK containing the real device
  instance. Not every stack accepts the wildcard (bacpypes3 0.2.2 answers unknown-object), so on
  Error, Reject or Abort the client sends a unicast Who-Is to the same address and takes the I-Am
  coming from it. This works when the device answers Who-Is with a unicast I-Am (bacpypes3 does) or
  the client listens on 47808.
- The 47808 listener is optional, controlled by server configuration `BACnet.ListenPort` (default
  47808, 0 = any free port) and agent configuration `BACnetListenPort` (same default). If the port is
  busy, the client uses any free port and logs one warning; only broadcast I-Am from the local
  subnet is lost, startup is never blocked.

### 2.4 `nxbacnet` CLI

Diagnostic tool, the first thing testable against real devices. Subcommands: `whois`, `read`,
`readm`, `objects`, `info`. Supports a target router with DNET for routed devices.

---

## 3. Server

### 3.1 Node attributes

| Item | Value |
|------|-------|
| DB columns (`nodes`) | `bacnet_port` (default 47808), `bacnet_device_instance` (4194303 = not detected yet); `bacnet_proxy` is added with the agent proxy (increment 3) |
| Capability | `NC_IS_BACNET` |
| Node flag | `NF_DISABLE_BACNET` |
| State flag | `NSF_BACNET_UNREACHABLE` |
| Events | `SYS_BACNET_UNREACHABLE`, `SYS_BACNET_OK` |
| Proxy selection (increment 3) | `Node::getEffectiveBACnetProxy(ProxySelection)` — node proxy, then zone proxy, primary/backup, as for Modbus |

Device instance is detected by configuration poll and is not set by user; it is shown read-only in
the console and in WebAPI (`bacnet.deviceInstance`, absent while not detected).

Proxy data collection configuration sent to proxy agents gets a BACnet section (increment 3), so
agent cache mode (offline collection) works as for Modbus.

### 3.2 Data collection origin `DS_BACNET` (18)

Metric syntax:

```
[device:]object-type:instance[.property][[index]]
```

- `object-type`: abbreviation (`AI`, `AO`, `AV`, `BI`, `BO`, `BV`, `MSI`, `MSO`, `MSV`, `ACC`, `LO`,
  `DEV`, ...), standard name (`analog-input`), or number for proprietary types.
- `property`: standard name (`present-value`, `status-flags`, `units`, `reliability`,
  `out-of-service`, `object-name`, ...) or number; default `present-value`.
- `device:` names another device than the node's own. Its address is resolved by Who-Is for that
  instance sent through the node as a BACnet router (global broadcast network) and cached; the
  binding is dropped when a request to it times out.

Examples: `AI:3`, `AV:12.units`, `1201:BI:7.status-flags`, `DEV:1201.object-list[0]`.

Value conversion to DCI text:

| BACnet type | DCI value |
|-------------|-----------|
| Real, Double | decimal |
| Unsigned, Signed, Enumerated | integer |
| Boolean | `0` / `1` |
| BitString | integer, first bit = bit 0 (mask tests on `status-flags`) |
| CharacterString | text |
| Date, Time | ISO 8601 |
| ObjectIdentifier | `type:instance` |
| Null | `DCE_NO_SUCH_INSTANCE` (empty priority-array slot) |

Error mapping: error class/code `unknown-object` / `unknown-property` → `DCE_NOT_SUPPORTED`;
Reject, Abort and response whose service data cannot be decoded → `DCE_NOT_SUPPORTED`; timeout →
`DCE_COMM_ERROR`. Error class and code are written by name in level 6 debug output (tag `bacnet`).

One ReadProperty per DCI. Requests to one device are serialized by the existing per-device
mechanism used for Modbus in `dctarget.cpp` (MS/TP devices behind routers are slow token-passing
buses). Batching DCIs into ReadPropertyMultiple would need scheduler changes and is out of scope.

DCIs with `DS_BACNET` are skipped while the node is `NSF_BACNET_UNREACHABLE`, as for Modbus.

### 3.3 Configuration poll

Unless `NF_DISABLE_BACNET` is set or the port is in the port stop list: device identification
(wildcard ReadProperty of the Device object `object-identifier`, unicast Who-Is fallback). Nodes not
yet known as BACnet devices are probed with a single attempt and a 2 second timeout, so a silent
node adds at most that to its configuration poll; known BACnet devices get the full retry count.
On success:

- set `NC_IS_BACNET`, store device instance;
- `readDeviceInfo`: vendor-name, model-name, application-software-version, serial-number → node
  vendor, product name, product version, serial number, only when the node has neither agent nor
  SNMP (those sources are more detailed and would alternate with BACnet values); firmware-revision
  → main firmware when no other identity protocol reported it; object-name, location, description
  → custom attributes `bacnet.objectName`, `bacnet.location`, `bacnet.description`.

### 3.4 Status poll

ReadProperty of `system-status` on the Device object, with the required-polls hysteresis used by the
Modbus check, posting `SYS_BACNET_UNREACHABLE` / `SYS_BACNET_OK`. Any response, including Error,
Reject, Abort or a response whose service data cannot be decoded, counts as reachable. The value is
exposed as internal metric `BACnet.SystemStatus` (no value while the check is skipped because of
`NF_DISABLE_BACNET`); `non-operational` does not count as unreachable. A reachable BACnet device keeps the node out of
"unreachable" state (like SNMP; there is no TCP port to ping).

### 3.5 Discovery

- Range scan (`BACnetClient::scanRange`): unicast Who-Is to every address of a block, I-Am responses
  collected for 3 seconds; responses from outside the range are ignored. Works for any range, not
  only subnets, and does not need broadcast; devices answering with broadcast I-Am are found on the
  local subnet when the listener is active.
- Active discovery: BACnet range scan of every block when `NetworkDiscovery.ActiveDiscovery.EnableBACnetProbing`
  is set (default off), directly or through the range/zone proxy agent (`BACnet.Devices(from,to,port,wait)`).
  Skipped when UDP 47808 is in the zone port stop list. Responding addresses become discovery candidates.
- Reachability check of discovery candidates: when ICMP, agent, SNMP and SSH all fail, a single-attempt
  BACnet identification (2 s, directly or through zone proxy) makes the address reachable, so BACnet
  devices that do not answer ping are created. Disabled by `NetworkDiscovery.DisableProtocolProbe.BACnet`.
- Interactive network scan: probe `NSCAN_PROBE_BACNET` / result `NSCAN_HAS_BACNET`; I-Am confirms the
  protocol, so there is no phase 2 verification for BACnet.
- The discovery filter object does not get `isBACnet` (it has no Modbus or EtherNet/IP attributes
  either); BACnet is detected by the first configuration poll of the new node.

### 3.6 Sensors through a gateway (stage 2)

- `sensors.bacnet_device_instance` (schema 71.54, 4194303 = not set), set by the user when the
  sensor is created (console dialog, WebAPI `bacnet.deviceInstance`, NXSL `createSensor` fifth
  argument) and changeable later; null in WebAPI removes it.
- Sensor created manually beside the gateway node. To find instances behind a router the operator
  runs `nxbacnet -n 65535 whois <router>` (Who-Is to all networks behind that address).
- The gateway node is either the BACnet router of the device's network or the device itself; it
  does not have to be a BACnet device of its own (gateway's `NC_IS_BACNET` is not required).
- `BACnetClient::locateDevice(address, addressInstance, device)`: device with the instance of the
  device at the address is that address; any other device is resolved by Who-Is for that instance
  sent to the address with destination network 65535, and the binding (DNET/DADR) is cached and
  dropped when a request to the device times out. Used by property references and by
  `readDeviceInfo(address, addressInstance, instance)`.
- Sensor metrics and status poll references without device prefix get the sensor's instance as
  prefix (`AI:1` → `3001:AI:1`) and are read by the gateway node, directly or through its effective
  proxy, so the agent proxy needs nothing new for metrics. `BACnet.DeviceInfo` on the agent takes
  an optional fourth argument, the target device behind the address.
- Configuration poll reads device information through the gateway: sets `SC_IS_BACNET`, fills
  vendor, model and serial number, and the `bacnet.objectName` / `location` / `description`
  custom attributes; removing the instance clears the capability.
- Status poll reads `DEV:<instance>.system-status`; no response sets `SSF_BACNET_UNREACHABLE`
  and posts `SYS_BACNET_UNREACHABLE` on the sensor, `SYS_BACNET_OK` on recovery. The check is skipped
  when the gateway node has `NF_DISABLE_BACNET` set. BACnet DCIs of
  the sensor are skipped by the sensor's own state, not the gateway's, and are serialized per
  sensor (each sensor is a separate device).
- Not supported, as for Modbus sensors: agent cache mode for sensor DCIs (sensors do not take
  part in proxy data collection configuration).

### 3.7 Object browser (stage 3)

- Library: `BACnetClient::readDeviceObjects(address, addressInstance, instance, objects)` locates the
  device (§3.6), reads `object-list`, then `object-name`, `description`, `units` and `present-value`
  of 16 objects per ReadPropertyMultiple. Shared by server, agent and `nxbacnet objects`; units are
  shown by name (`BACnetEngineeringUnitsName`, table of the standard units).
- Agent: table `BACnet.Objects(ip, port, device[, target])`, columns `OBJECT` (reference such as
  `AI:3`, instance column), `NAME`, `DESCRIPTION`, `UNITS` (-1 if none), `VALUE`.
- NXCP command `CMD_BACNET_GET_DEVICE_OBJECTS` (0x0255) for a node or a sensor (sensor's device is
  read through its gateway node, directly or through the gateway's effective BACnet proxy). Requires
  `OBJECT_ACCESS_READ_AGENT` (as live SM-CLP reads); `RCC_INCOMPATIBLE_OPERATION` for objects that
  are not BACnet devices, `RCC_COMM_FAILURE` when the device cannot be read, including when the node
  (gateway node for a sensor) has `NF_DISABLE_BACNET` set or its BACnet port is in the port stop
  list. Response: element
  list at `VID_ELEMENT_LIST_BASE` with stride 10 (type, instance, reference, type name, name,
  description, units, units name, present value, suggested data type). Java client
  `NXCSession.getBACnetDeviceObjects()` waits up to 120 s for large devices behind slow networks.
- WebAPI `GET /v1/objects/{id}/data-collection/available-metrics/bacnet` returns the same list as
  `objects` (units and type/units names null when absent, data type as name); 400 for objects that are
  not BACnet devices, 502 when the device cannot be read, 403 without `readAgentData`.
- Node/sensor resolution and the failure log are in core `ReadBACnetDeviceObjects()`, shared by NXCP
  and WebAPI. The suggested DCI data type comes from the server (`GetBACnetObjectDataType()`): real
  for analog objects, unsigned for binary, multi-state, accumulator and positive integer objects,
  signed for integer value objects, string otherwise.
- Console: "Select" button of the DCI metric field for BACnet origin opens a filterable list of
  device objects; selecting an object fills the metric (object reference), description (object
  name), and the data type suggested by the server.
- The device is read again on every open; nothing is cached on the server.
- Reading through an agent proxy uses a separate agent connection with 110 second command timeout,
  because the agent reads the whole device within one `BACnet.Objects` request (the console waits for
  120 seconds).
- Through the agent proxy the table request is subject to the agent connection's command timeout,
  so very large devices on slow networks may need the direct path.

---

## 4. Agent

- `EnableBACnetProxy` configuration parameter (as `EnableModbusProxy`), `BACnetListenPort` (default
  47808, fallback to any free port).
- Requests use 1 s timeout and 2 retries, so that a request with all retries completes within the
  server's default agent command timeout (4 s).
- Metrics on the agent's own `BACnetClient`:
  - `BACnet.Property(ip, port, device, reference)` – reference in the DCI metric syntax; resolution of
    routed devices and value conversion are shared with the server (`BACnetClient::readPropertyReference`)
  - `BACnet.DeviceInstance(ip, port[, timeout])` – identification; timeout given = single attempt (probe)
  - list `BACnet.DeviceInfo(ip, port, device[, target])` – `name=value` elements; target is a device behind the address (sensor)
  - list `BACnet.Devices(from, to[, port[, wait]])` – range scan, elements `ip,port,instance,network,mac,vendorId`
  - table `BACnet.Objects(ip, port, device[, target])` – device objects for the object browser (§3.7)
- BACnet origin in agent local data collection (cache mode): server rewrites proxied DCIs to
  `BACnet.Property(...)` metrics, as it does for Modbus.
- Server: `nodes.bacnet_proxy` (schema 71.52), node proxy then zone proxy, primary/backup; proxy
  failures feed network path evidence and root cause correlation of `SYS_BACNET_UNREACHABLE`.

---

## 5. Other Surfaces

- **NXSL:** Node `isBACnet`, `bacnetPort`, `bacnetDeviceInstance` (null while not detected),
  `bacnetProxyId` (increment 3), method `enableBACnet(enabled)`; constants `DataSource::BACNET`,
  `NodeCapability::BACnet`, `NodeState::BACnetUnreachable`; Sensor `bacnetDeviceInstance` (null while
  not set), `isBACnet`, constant `SensorState::BACnetUnreachable`, `createSensor` fifth argument.
- **WebAPI:** `bacnet` group in node and sensor documents, same shape as `modbus`; object browser
  endpoint `available-metrics/bacnet` (§3.7).
- **Origin name tables:** AI tools (`aitools/datacoll.cpp`, `aitools/objects.cpp`,
  `aitools/operational.cpp`), InfluxDB and ClickHouse drivers, OTLP metric export, object timeline,
  `nxdbmgr check`.
- **Java client:** `DataOrigin.BACNET`; `AbstractNode` / `Sensor` fields;
  `NXCObjectCreationData` / `NXCObjectModificationData`; `NetworkScanResult`; new VIDs in
  `NXCPCodes.java`.
- **Console (SWT and RWT):** DCI editor origin; "BACnet" node property page (port, read-only device
  instance, proxy from increment 3); disable flag on the Polling page with the other protocols and in
  the create-node dialog with the port; expected capability; capability and BACnet status in object
  overview; sensor wizard device instance field;
  capability in object overview; scan probe checkbox; object browser dialog (metric "Select" button) in
  the DCI editor.

---

## 6. Increments

| # | Content |
|---|---------|
| 1 | `libnxbacnet` + `nxbacnet` CLI; codec unit tests in `tests/suite` |
| 2 | Server, direct BACnet/IP: DB upgrade, node attributes/flags/events, configuration and status poll, `DS_BACNET`, NXSL, WebAPI, origin tables, Java client, console pages and DCI editor |
| 3 | Agent proxy and discovery: `EnableBACnetProxy`, proxy metrics, proxy DC configuration and cache mode, `BACnet.ListenPort` listener, discovery/scan probe, `BACnet.Devices` |
| 4 | Sensors through a gateway (manual creation) |
| 5 | Object browser |

---

## 7. Error Handling

- Every received PDU is bounds-checked; malformed responses are dropped and logged, never trusted.
- Reject/Abort with "segmentation not supported" or "buffer overflow" on whole-array reads triggers
  element-by-element fallback.
- Stale bindings are dropped and re-resolved (§2.1).
- A busy 47808 port disables broadcast discovery with one warning; never fatal.

---

## 8. Testing

No BACnet devices in the lab; simulators outside the tree:

- **bacpypes3**: several simulated devices and a router to a virtual network (routed DNET/DADR,
  sensor path).
- **bacnet-stack `bacserv`**, built as a scratch test binary only: second, independent
  implementation.

Coverage:

- Unit: codec round-trips for all application types; captured byte sequences of real
  ReadPropertyMultiple ACKs including segmented ones.
- `nxbacnet` against both simulators.
- Dev server: configuration poll, DCIs, unreachable/OK cycle when the simulator stops.
- Agent proxy through a local agent.
- One Java integration test for DCI collection, run when a simulator is present, skipped otherwise.
- Before release: at least one real controller (Siemens, Johnson Controls, Honeywell or Distech),
  since segmentation and character set handling vary between vendors.

---

## 9. Out of Scope (later work)

- COV subscriptions (SubscribeCOV, unconfirmed COV notifications) — fits the same socket and
  dispatcher.
- Alarm and event notifications mapped to NetXMS events.
- WriteProperty (object tools, NXSL).
- BBMD foreign-device registration.
- BACnet/SC; MS/TP on agent serial ports.
- Table DCIs (for example all objects of one type).
- Automatic sensor creation (separate NetXMS feature).
- Batching DCIs into ReadPropertyMultiple.
