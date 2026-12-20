# Data Collection Management

This skill provides comprehensive data collection management capabilities for NetXMS monitored infrastructure. Use this skill to:

- **Create new metrics**: Set up data collection items (DCIs) to monitor specific parameters on nodes, devices, and other objects
- **Edit existing metrics**: Modify any property of existing DCIs including name, description, origin, data type, polling, retention, thresholds, flags, and more
- **Inspect metric configuration**: Get full configuration details of individual metrics before making changes
- **Monitor current values**: Retrieve real-time metric values and status information
- **Analyze historical data**: Access time series data for trend analysis, anomaly detection, and performance monitoring
- **Manage thresholds**: Add, edit, view, and remove alerting thresholds on metrics; enumerate every threshold on an object at once with `get-object-thresholds` to see which events it can generate
- **Performance optimization**: Identify performance bottlenecks and capacity planning opportunities

## Key Capabilities

### Metric Creation
- Support for multiple data sources: agent, SNMP, script, SSH, push, web service, device driver, MQTT, Modbus, BACnet, and internal
- Flexible data types: integers, counters, floats, strings
- Transformation scripts for value processing
- Anomaly detection: values are compared with a baseline learned from history (per hour of day and day type) and checked for being out of expected range, sudden change, and level shift. Modes: `none`, `enabled`, `tuned` (enabled, with sensitivity and direction tuned by LLM). An anomaly produces an event only if the metric has a threshold with function `anomaly`. Detection reports nothing while the baseline is being learned (7 days of data by default). The baseline is learned from stored values and needs every collected value: `create-metric` and `edit-metric` refuse to enable detection for a metric that stores only changed values (`storeChangesOnly`) or does not store collected values, and to set `storeChangesOnly` for a metric with detection enabled.
- Anomaly detection settings (`anomalyDetectionSettings` of `create-metric` and `edit-metric`): `sensitivity` (allowed deviation from expected value in standard deviations, default 3.5; raise it when too many anomalies are reported), `direction` (`both`, `up`, `down`), `mode` (`auto`, `value`, `rate`), `minTrainingDays` (1 to 30), `hardBounds` (`min`, `max`), `detector` (`k`, `h` of level shift detection). `edit-metric` changes only the elements given; null resets an element to its default.
- `get-metric-details` reports state of anomaly detection in `anomalyDetectionState`: `learning` (baseline is not ready, values are checked only against hard bounds), `trainingIssues` (why the baseline cannot be learned or is less accurate: `storageDisabled`, `changesOnly`, `dataReadError`, `sparseSamples`, `shortRetention`, `insufficientHistory`; with the first two detection does not work until storage settings are changed, with the last one it does not work until `minTrainingDays` is lowered or retention time is increased), result of the last check (`type`, `score`, `expectedLow`, `expectedHigh`, `slot`), `baselineStart`, `tuning` (settings suggested by LLM, which override configured ones in `tuned` mode), and `model` (time of training, days of data used). Check it before concluding that a metric has no anomalies.
- Proxy polling via source node
- Custom SNMP port configuration
- Display flags: tooltip, overview, status calculation

### Data Origin Selection

When creating metrics, select the appropriate data origin based on what is available on the target node:

1. **Check node capabilities first**: Before creating a metric, determine what data sources are available on the node (NetXMS agent, SNMP, SSH, etc.)

2. **Automatic origin selection**: Unless the user explicitly requests a specific origin, automatically choose the best available option:
   - If the node has a NetXMS agent installed and running, prefer agent-based collection
   - If the node only supports SNMP (no agent), use SNMP origin with the appropriate OID
   - If neither agent nor SNMP is available but SSH is configured, consider script-based collection

3. **Use correct metric identifiers**:
   - For agent origin: use NetXMS agent metric names (e.g., `System.CPU.LoadAvg`, `System.Memory.Physical.Free`)
   - For SNMP origin: use appropriate SNMP OIDs (e.g., `.1.3.6.1.4.1.2021.10.1.3.1` for CPU load on net-snmp)
   - For script origin: use NXSL script names
   - For websvc origin: use `<definition name>:<path>` (e.g., `PrometheusNode:/data/result/0/value/1`), where the definition name refers to a configured web service definition and the path is a JSONPath or XPath expression into the response document. Load the `web-services` skill to list definitions, retrieve a live response document, and verify the path before creating the metric - it returns the exact metric name to use here.

4. **When in doubt, ask**: If you don't know how to collect the requested data with the available data sources, inform the user instead of creating a metric that won't work. Explain what data sources are available and ask for guidance.

### Metric Editing

The `edit-metric` tool supports modifying nearly all DCI properties. Always use `get-metric-details` first to see the current configuration before making changes. Only specified properties are changed; others remain unchanged.

Editable properties include:
- **Basic**: name, description, status, comments, tags
- **Collection**: origin, polling interval, retention time or retention policy, delta calculation, sample count
- **Display**: unit name, multiplier, anomaly detection mode and settings
- **Processing**: transformation script, data type
- **Network**: source node (proxy), SNMP port
- **Flags**: tooltip display, overview display, node status calculation, store changes only, hide on last values, cluster aggregation

### Thresholds and Alerting
- `get-thresholds` returns the thresholds configured on one specific metric, including the activation and deactivation event names
- `get-object-thresholds` returns every threshold across all metrics (items and tables) on an object in one call - use this when asked which events a node can generate via thresholds, or to audit alerting coverage, instead of calling `get-thresholds` for each metric
- `add-threshold` / `edit-threshold` / `delete-threshold` create, modify, and remove thresholds on a metric; `edit-threshold` changes only the properties you pass and preserves the threshold's ID and runtime state

### Real-time Monitoring
- Current metric values with timestamps
- Data collection status and error information
- Filtering capabilities for specific metrics

### Historical Analysis
- Time series data retrieval with flexible time ranges
- Support for trend analysis and anomaly detection
- Data aggregation and statistical analysis
- Performance baseline establishment

### Efficient Visualization
When the client supports visualizations and the user asks to **show**, **display**, or **plot** historical data for known DCI(s) without requesting analysis, calculations, or comparisons with other data:
- Do NOT call `get-historical-data` to fetch the data points
- Instead, use `get-metrics` to find the DCI ID, then return a `dci-chart` visualization block so the client fetches data directly from the server
- This is significantly more efficient because raw data points don't pass through the conversation
- Use `get-historical-data` only when you need to **analyze**, **calculate**, **compare**, or **process** the data before presenting it

Use this skill when you need to monitor system performance, track resource utilization, analyze trends, detect anomalies, or establish monitoring for new infrastructure components.
