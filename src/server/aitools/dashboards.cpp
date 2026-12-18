/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: dashboards.cpp
**
** AI assistant skill for building and editing dashboards (issue #3344).
**
**/

#include "aitools.h"
#include <nms_users.h>
#include <vector>

/**
 * Field of an element configuration schema
 */
struct ElementFieldSchema
{
   const char *key;
   const char *description;
   bool required;
};

/**
 * Descriptor for a supported dashboard element type
 */
struct ElementTypeDescriptor
{
   const char *name;          // kebab-case type name used by the assistant
   int typeCode;              // internal element type code (see DashboardElement type constants)
   const char *category;      // "reference", "chart", "scripted", "monitor", or "static"
   const char *description;   // one-line description
   std::vector<ElementFieldSchema> fields;
   const char *example;       // filled JSON configuration example
   bool noTitle;              // true if element has no title bar (common title fields do not apply)
};

/**
 * Element type codes (mirror of org.netxms.client.dashboards.DashboardElement constants)
 */
#define DCE_LABEL                0
#define DCE_LINE_CHART           1
#define DCE_BAR_CHART            2
#define DCE_PIE_CHART            3
#define DCE_STATUS_INDICATOR     6
#define DCE_EMBEDDED_DASHBOARD   7
#define DCE_NETWORK_MAP          8
#define DCE_GEO_MAP              10
#define DCE_ALARM_VIEWER         11
#define DCE_AVAILABILITY_CHART   12
#define DCE_DIAL_CHART           13
#define DCE_WEB_PAGE             14
#define DCE_SEPARATOR            18
#define DCE_TUBE_CHART           4
#define DCE_STATUS_CHART         5
#define DCE_TABLE_BAR_CHART      15
#define DCE_TABLE_PIE_CHART      16
#define DCE_TABLE_TUBE_CHART     17
#define DCE_TABLE_VALUE          19
#define DCE_STATUS_MAP           20
#define DCE_DCI_SUMMARY_TABLE    21
#define DCE_SYSLOG_MONITOR       22
#define DCE_SNMP_TRAP_MONITOR    23
#define DCE_EVENT_MONITOR        24
#define DCE_SERVICE_COMPONENTS   25
#define DCE_RACK_DIAGRAM         26
#define DCE_OBJECT_TOOLS         27
#define DCE_OBJECT_QUERY         28
#define DCE_PORT_VIEW            29
#define DCE_SCRIPTED_BAR_CHART   30
#define DCE_SCRIPTED_PIE_CHART   31
#define DCE_FILE_MONITOR         32
#define DCE_SCRIPTED_GAUGE       33
#define DCE_AI_OBSERVATION_MONITOR 34
#define DCE_SCRIPTED_STATUS_INDICATOR 35

/**
 * Get table of supported element type descriptors (curated set for v1, see issue #3344)
 */
static const std::vector<ElementTypeDescriptor>& GetElementTypeDescriptors()
{
   static const std::vector<ElementTypeDescriptor> descriptors =
   {
      // Reference elements (configuration is mostly an object or URL reference)
      {
         "network-map", DCE_NETWORK_MAP, "reference",
         "Display an existing network map object",
         {
            { "objectId", "ID of network map object to display", true },
            { "zoomLevel", "initial zoom level in percent (default 100)", false }
         },
         "{\"objectId\":342,\"zoomLevel\":100}"
      },
      {
         "rack-diagram", DCE_RACK_DIAGRAM, "reference",
         "Display a rack and its installed equipment",
         {
            { "objectId", "ID of rack object to display", true }
         },
         "{\"objectId\":118}"
      },
      {
         "object-query", DCE_OBJECT_QUERY, "reference",
         "Table of objects selected by an NXSL object query, with one row per object and configurable columns",
         {
            { "query", "NXSL object query: boolean expression evaluated for each object, with object attributes available directly "
                       "(for example: type == NODE and status >= 2 and status <= 4) and the object itself as $object; values computed for each object "
                       "are declared before the expression with \"with name = { code }, ...\" and can be shown as columns", true },
            { "rootObjectId", "ID of root object: only objects below it are queried (default 0 = all objects)", false },
            { "properties", "array of columns in display order, each {name, displayName?, type?}: name is an object attribute (for example name, ipAddress, status) "
                            "or a variable declared with \"with\"; type is used for sorting: 0=string, 1=integer, 2=float (default 0). "
                            "When omitted, the variables declared with \"with\" are shown", false },
            { "orderingProperties", "array of column names to sort rows by; a \"-\" prefix sorts in descending order (for example [\"-status\", \"name\"])", false },
            { "recordLimit", "maximum number of rows (default 0 = no limit)", false },
            { "refreshRate", "refresh interval in seconds (default 60)", false }
         },
         "{\"title\":\"Nodes with problems\",\"query\":\"type == NODE and status >= 2 and status <= 4\",\"properties\":[{\"name\":\"name\",\"displayName\":\"Node\"},{\"name\":\"status\",\"displayName\":\"Status\",\"type\":1}],\"orderingProperties\":[\"-status\",\"name\"]}"
      },
      {
         "object-tools", DCE_OBJECT_TOOLS, "reference",
         "Grid of buttons, each running an object tool (for example ping or agent restart) on a given object",
         {
            { "tools", "array of buttons in display order, each {toolId, objectId, name, color?}: toolId is ID of object tool (from list-object-tools); "
                       "objectId is ID of the node the tool runs on (for a container, subnet, cluster, or service root the tool runs on all nodes below it); "
                       "name is button text; color is button background color as integer 0xBBGGRR - blue in the high byte, red in the low byte "
                       "(for example 255 = red, 32768 = dark green, 16711680 = blue; default 0 = theme color)", true },
            { "numColumns", "number of button columns (default 1)", false }
         },
         "{\"title\":\"Actions\",\"tools\":[{\"toolId\":1,\"objectId\":342,\"name\":\"Restart agent\"},{\"toolId\":2,\"objectId\":342,\"name\":\"Ping\"}],\"numColumns\":2}"
      },
      {
         "port-view", DCE_PORT_VIEW, "reference",
         "Front panel view of switch ports showing status of each port, for one switch or all switches below an object",
         {
            { "rootObjectId", "ID of a node with bridge (switch) capability, or of a container, rack, or other object whose switches "
                              "(nodes with bridge capability anywhere below it) are shown sorted by name; nodes without bridge capability are not shown", true },
            { "portScale", "size of port images in percent, 25 to 400 (default 100)", false }
         },
         "{\"title\":\"Access switches\",\"rootObjectId\":120}"
      },
      {
         "geo-map", DCE_GEO_MAP, "reference",
         "Geographic map showing objects with location at a given coordinate/zoom",
         {
            { "rootObjectId", "ID of object whose children are shown on the map (0 for all)", false },
            { "latitude", "map center latitude", false },
            { "longitude", "map center longitude", false },
            { "zoom", "map zoom level (default 14)", false }
         },
         "{\"rootObjectId\":0,\"latitude\":47.3769,\"longitude\":8.5417,\"zoom\":12}"
      },
      {
         "status-map", DCE_STATUS_MAP, "reference",
         "Status map showing colored tiles for all child objects of a container (content follows the container; use status-indicator for a fixed list of selected objects)",
         {
            { "objectId", "ID of container/parent object", true },
            { "severityFilter", "bitmask of alarm severities to include (default 0xFF = all)", false },
            { "groupObjects", "group objects by parent (default false)", false }
         },
         "{\"objectId\":15,\"severityFilter\":255,\"groupObjects\":false}"
      },
      {
         "status-indicator", DCE_STATUS_INDICATOR, "reference",
         "Grid of status indicators (colored shapes with optional labels) for an explicitly selected list of objects, DCIs, or script results",
         {
            { "elements", "array of indicators in display order, each {type, label?, drillDownObjectId?, ...}. "
                          "type is a number: 0=object, 1=DCI, 2=DCI template, 3=script. "
                          "Object indicator (type 0) shows status of the object given by objectId; default label is object name. "
                          "DCI indicator (type 1) shows severity of active threshold of the DCI given by objectId (DCI owner) and dciId; default label is DCI description. "
                          "DCI template indicator (type 2) finds DCI on dashboard context object using templateConfig {dciName, dciDescription, dciTag, regexMatch, multiMatch}. "
                          "Script indicator (type 3) shows status returned by the element script for the key given by tag; default label is the tag. "
                          "drillDownObjectId is the ID of a dashboard or network map to open on click", true },
            { "numColumns", "number of columns in the indicator grid (default 1)", false },
            { "shape", "indicator shape: 0=circle, 1=rectangle, 2=rounded rectangle (default 0)", false },
            { "labelType", "label placement: 0=none, 1=inside the shape, 2=outside, next to the shape (default 0, which leaves indicators unnamed)", false },
            { "fullColorRange", "true to use a separate color for each status, false to show normal status as green and any other as red (default false)", false },
            { "script", "NXSL script for indicators of type 3; must return a hash map with indicator tags as keys and status codes as values "
                        "(0=normal, 1=warning, 2=minor, 3=major, 4=critical, 5=unknown). Indicators with tags missing from the map are hidden", false },
            { "scriptContextObjectId", "ID of the object the script is executed on (default 0 = the dashboard itself)", false }
         },
         "{\"title\":\"Uplinks\",\"elements\":[{\"type\":0,\"objectId\":120},{\"type\":0,\"objectId\":121,\"label\":\"Backup\"},{\"type\":1,\"objectId\":342,\"dciId\":1001,\"label\":\"CPU\"}],\"numColumns\":3,\"shape\":2,\"labelType\":1,\"fullColorRange\":true}"
      },
      {
         "alarm-viewer", DCE_ALARM_VIEWER, "reference",
         "List of active alarms for an object subtree",
         {
            { "objectId", "ID of root object for alarm scope", true },
            { "severityFilter", "bitmask of alarm severities to include (default 0xFF = all)", false },
            { "stateFilter", "bitmask of alarm states to include (default 0xFF = all)", false }
         },
         "{\"objectId\":15,\"severityFilter\":255,\"stateFilter\":255}"
      },
      {
         "service-components", DCE_SERVICE_COMPONENTS, "reference",
         "Topology view of components of a business service or container",
         {
            { "objectId", "ID of object whose components are shown", true }
         },
         "{\"objectId\":215}"
      },
      {
         "web-page", DCE_WEB_PAGE, "reference",
         "Embed an arbitrary web page",
         {
            { "url", "URL of the page to embed", true },
            { "expandMacros", "expand object macros (e.g. %I object ID, %n object name) in URL using dashboard context object; "
                              "%~ prefix URL-encodes macro value (e.g. %~n), %% is literal percent sign (default false)", false }
         },
         "{\"url\":\"https://grafana.example.com/d/abc\"}"
      },
      {
         "embedded-dashboard", DCE_EMBEDDED_DASHBOARD, "reference",
         "Embed one or more other dashboards, optionally rotating between them",
         {
            { "dashboardObjects", "array of dashboard object IDs to embed", true },
            { "displayInterval", "rotation interval in seconds when multiple dashboards are given (default 60)", false }
         },
         "{\"dashboardObjects\":[401,402],\"displayInterval\":30}"
      },

      // DCI-driven elements
      {
         "line-chart", DCE_LINE_CHART, "chart",
         "Time-series line chart of one or more DCIs",
         {
            { "title", "chart title", false },
            { "dciList", "array of DCI references, each {nodeId, dciId, name?, color?}", true },
            { "timeRange", "number of time units to display (default 1)", false },
            { "timeUnits", "time unit: 0=minutes, 1=hours, 2=days (default 1)", false },
            { "showLegend", "show legend (default true)", false },
            { "stacked", "stack series (default false)", false },
            { "autoScale", "auto-scale Y axis (default true)", false },
            { "area", "render as area chart (default false)", false }
         },
         "{\"title\":\"CPU and memory\",\"dciList\":[{\"nodeId\":342,\"dciId\":1001,\"name\":\"CPU usage\"},{\"nodeId\":342,\"dciId\":1002,\"name\":\"Memory usage\"}],\"timeRange\":6,\"timeUnits\":1,\"showLegend\":true}"
      },
      {
         "bar-chart", DCE_BAR_CHART, "chart",
         "Bar chart comparing current values of several DCIs",
         {
            { "title", "chart title", false },
            { "dciList", "array of DCI references, each {nodeId, dciId, name?, color?}", true },
            { "showLegend", "show legend (default true)", false },
            { "transposed", "draw horizontal bars (default false)", false }
         },
         "{\"title\":\"Interface traffic\",\"dciList\":[{\"nodeId\":342,\"dciId\":2001,\"name\":\"In\"},{\"nodeId\":342,\"dciId\":2002,\"name\":\"Out\"}]}"
      },
      {
         "pie-chart", DCE_PIE_CHART, "chart",
         "Pie chart of current values of several DCIs",
         {
            { "title", "chart title", false },
            { "dciList", "array of DCI references, each {nodeId, dciId, name?, color?}", true },
            { "showLegend", "show legend (default true)", false },
            { "showTotal", "show total value (default false)", false }
         },
         "{\"title\":\"Disk usage\",\"dciList\":[{\"nodeId\":342,\"dciId\":3001,\"name\":\"Used\"},{\"nodeId\":342,\"dciId\":3002,\"name\":\"Free\"}]}"
      },
      {
         "dial-chart", DCE_DIAL_CHART, "chart",
         "Gauge/dial showing the current value of one or more DCIs that share the same scale and zones",
         {
            { "title", "gauge title", false },
            { "dciList", "array of one or more DCI references {nodeId, dciId, name?}; the scale (minValue/maxValue) and zones apply to all of them. Combine every DCI that shares the same scale into ONE dial-chart element instead of one element each - this is keyed on the numeric scale, NOT on what the metric measures, so e.g. CPU usage %, memory %, and disk usage % (all 0-100) belong in a single dial-chart element", true },
            { "minValue", "scale minimum, shared by all gauges (default 0)", false },
            { "maxValue", "scale maximum, shared by all gauges (default 100)", false },
            { "gaugeType", "0=dial, 1=bar, 2=text, 3=circular (default 0)", false }
         },
         "{\"title\":\"CPU usage\",\"dciList\":[{\"nodeId\":342,\"dciId\":1001,\"name\":\"node1\"},{\"nodeId\":343,\"dciId\":1001,\"name\":\"node2\"}],\"minValue\":0,\"maxValue\":100}"
      },
      {
         "availability-chart", DCE_AVAILABILITY_CHART, "chart",
         "Availability pie chart for a business service",
         {
            { "objectId", "ID of business service object", true },
            { "period", "period: 0=today, 2=this week, 4=this month, 6=this year, 8=custom (default 0)", false },
            { "numberOfDays", "number of days when using a custom day-based period", false }
         },
         "{\"objectId\":215,\"period\":4}"
      },
      {
         "status-chart", DCE_STATUS_CHART, "chart",
         "Bar chart of the number of nodes, mobile devices, sensors, and access points below an object in each status (normal, warning, minor, major, critical, unknown)",
         {
            { "rootObject", "ID of object whose descendants are counted (for example a container or a zone)", true },
            { "showLegend", "show legend (default true)", false },
            { "transposed", "draw horizontal bars (default true)", false },
            { "translucent", "draw translucent bars (default false)", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false }
         },
         "{\"title\":\"Server status\",\"rootObject\":15}"
      },
      {
         "table-bar-chart", DCE_TABLE_BAR_CHART, "chart",
         "Bar chart of current values of one column of a table DCI, with one bar for each table row (for example used space of each file system)",
         {
            { "nodeId", "ID of object owning the table DCI", true },
            { "dciId", "ID of the table DCI", true },
            { "instanceColumn", "name of the table column whose values label the bars (usually the instance column, for example file system name)", true },
            { "dataColumn", "name of the numeric table column shown by the bars", true },
            { "ignoreZeroValues", "skip rows whose value is 0 (default false)", false },
            { "sortOnDataColumn", "sort bars by value (default false, table order)", false },
            { "sortDescending", "sort in descending order when sortOnDataColumn is true (default false)", false },
            { "showLegend", "show legend (default true)", false },
            { "legendPosition", "legend position: 1=left, 2=right, 4=top, 8=bottom (default 2)", false },
            { "translucent", "draw translucent bars (default false)", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false },
            { "drillDownObjectId", "ID of dashboard or network map to open on click", false },
            { "transposed", "draw horizontal bars (default false)", false },
            { "autoScale", "scale value axis automatically (default true)", false },
            { "minYScaleValue", "value axis minimum when autoScale is false (default 0)", false },
            { "maxYScaleValue", "value axis maximum when autoScale is false (default 100)", false },
            { "yAxisLabel", "label of value axis", false }
         },
         "{\"title\":\"File system usage\",\"nodeId\":342,\"dciId\":4001,\"instanceColumn\":\"MOUNTPOINT\",\"dataColumn\":\"PCT_USED\",\"sortOnDataColumn\":true,\"sortDescending\":true}"
      },
      {
         "table-pie-chart", DCE_TABLE_PIE_CHART, "chart",
         "Pie chart of current values of one column of a table DCI, with one slice for each table row",
         {
            { "nodeId", "ID of object owning the table DCI", true },
            { "dciId", "ID of the table DCI", true },
            { "instanceColumn", "name of the table column whose values label the pie slices (usually the instance column, for example file system name)", true },
            { "dataColumn", "name of the numeric table column shown by the pie slices", true },
            { "ignoreZeroValues", "skip rows whose value is 0 (default false)", false },
            { "sortOnDataColumn", "sort slices by value (default false, table order)", false },
            { "sortDescending", "sort in descending order when sortOnDataColumn is true (default false)", false },
            { "showLegend", "show legend (default true)", false },
            { "legendPosition", "legend position: 1=left, 2=right, 4=top, 8=bottom (default 2)", false },
            { "translucent", "draw translucent slices (default false)", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false },
            { "drillDownObjectId", "ID of dashboard or network map to open on click", false }
         },
         "{\"title\":\"Used space\",\"nodeId\":342,\"dciId\":4001,\"instanceColumn\":\"MOUNTPOINT\",\"dataColumn\":\"USED\"}"
      },
      {
         "table-value", DCE_TABLE_VALUE, "chart",
         "Show the last value of a table DCI as a grid",
         {
            { "objectId", "ID of object owning the table DCI, or 4294967295 to show a table DCI of dashboard context object", true },
            { "dciId", "ID of the table DCI; required unless objectId is dashboard context object, must be omitted for context object", false },
            { "templateConfig", "selection of the table DCI on dashboard context object: {dciName, dciDescription, dciTag, regexMatch}; "
                                "the first table DCI whose name, description, or tag matches the corresponding non-empty pattern is shown. "
                                "Patterns are substrings, or regular expressions when regexMatch is true. Required when objectId is dashboard context object. "
                                "Example: {\"objectId\":4294967295,\"templateConfig\":{\"dciName\":\"FileSystem.Volumes\"}}", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false }
         },
         "{\"objectId\":342,\"dciId\":4001}"
      },
      {
         "dci-summary-table", DCE_DCI_SUMMARY_TABLE, "chart",
         "Render a configured DCI summary table for an object subtree",
         {
            { "baseObjectId", "ID of base object for the summary", true },
            { "tableId", "ID of the DCI summary table definition", true }
         },
         "{\"baseObjectId\":15,\"tableId\":3}"
      },

      // Scripted elements
      {
         "scripted-bar-chart", DCE_SCRIPTED_BAR_CHART, "scripted",
         "Bar chart of values calculated by an NXSL script",
         {
            { "script", "NXSL script returning the values: a hash map with labels as keys and numbers as values, or an array of hash maps {name, value, color?} (keeps order; color as \"#RRGGBB\"). The script runs on the server each refresh, with the object given by objectId available as $object", true },
            { "objectId", "ID of object available to the script as $object (default 0 = the dashboard itself; 4294967295 = dashboard context object)", false },
            { "showLegend", "show legend (default true)", false },
            { "legendPosition", "legend position: 1=left, 2=right, 4=top, 8=bottom (default 8)", false },
            { "transposed", "draw horizontal bars (default false)", false },
            { "translucent", "draw translucent bars (default false)", false },
            { "autoScale", "scale value axis automatically (default true)", false },
            { "minYScaleValue", "value axis minimum when autoScale is false (default 0)", false },
            { "maxYScaleValue", "value axis maximum when autoScale is false (default 100)", false },
            { "yAxisLabel", "label of value axis", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false }
         },
         "{\"title\":\"Nodes by platform\",\"script\":\"counts = {}; for(n : GetAllNodes()) { p = n.platformName; if (counts[p] == null) counts[p] = 0; counts[p]++; } return counts;\"}"
      },
      {
         "scripted-pie-chart", DCE_SCRIPTED_PIE_CHART, "scripted",
         "Pie chart of values calculated by an NXSL script",
         {
            { "script", "NXSL script returning the values: a hash map with labels as keys and numbers as values, or an array of hash maps {name, value, color?} (keeps order; color as \"#RRGGBB\"). The script runs on the server each refresh, with the object given by objectId available as $object", true },
            { "objectId", "ID of object available to the script as $object (default 0 = the dashboard itself; 4294967295 = dashboard context object)", false },
            { "showLegend", "show legend (default true)", false },
            { "legendPosition", "legend position: 1=left, 2=right, 4=top, 8=bottom (default 8)", false },
            { "doughnutRendering", "draw as doughnut (default true)", false },
            { "showTotal", "show total value in the center (default false)", false },
            { "showValuesInLabels", "show values in slice labels (default false)", false },
            { "translucent", "draw translucent slices (default false)", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false }
         },
         "{\"title\":\"Interfaces\",\"script\":\"up = 0; down = 0; for(i : $object.interfaces) { if (i.operState == 1) up++; else down++; } return [ { \\\"name\\\": \\\"Up\\\", \\\"value\\\": up, \\\"color\\\": \\\"#00C000\\\" }, { \\\"name\\\": \\\"Down\\\", \\\"value\\\": down, \\\"color\\\": \\\"#C00000\\\" } ];\",\"objectId\":342}"
      },
      {
         "scripted-gauge", DCE_SCRIPTED_GAUGE, "scripted",
         "Gauges showing values calculated by an NXSL script, one gauge for each value",
         {
            { "script", "NXSL script returning the values: a hash map with labels as keys and numbers as values, or an array of hash maps {name, value, color?} (keeps order; color as \"#RRGGBB\"). The script runs on the server each refresh, with the object given by objectId available as $object", true },
            { "objectId", "ID of object available to the script as $object (default 0 = the dashboard itself; 4294967295 = dashboard context object)", false },
            { "gaugeType", "0=dial, 1=bar, 2=text, 3=circular (default 0)", false },
            { "minValue", "scale minimum (default 0)", false },
            { "maxValue", "scale maximum (default 100)", false },
            { "leftRedZone", "values from minValue to leftRedZone are red (default 0 = no zone)", false },
            { "leftYellowZone", "values from leftRedZone to leftYellowZone are yellow (default 0 = no zone)", false },
            { "rightYellowZone", "values from rightYellowZone to rightRedZone are yellow (default 70)", false },
            { "rightRedZone", "values from rightRedZone to maxValue are red (default 90)", false },
            { "vertical", "arrange gauges vertically (default false)", false },
            { "refreshRate", "refresh interval in seconds (default 30)", false }
         },
         "{\"title\":\"Load\",\"script\":\"return { \\\"CPU\\\": GetDCIValueByName($object, \\\"System.CPU.Usage\\\") };\",\"objectId\":342,\"gaugeType\":3}"
      },
      {
         "scripted-status-indicator", DCE_SCRIPTED_STATUS_INDICATOR, "scripted",
         "Grid of status indicators whose labels and statuses are calculated by an NXSL script",
         {
            { "script", "NXSL script returning the indicators: a hash map with labels as keys and status codes as values "
                        "(0=normal, 1=warning, 2=minor, 3=major, 4=critical, 5=unknown), or an array of hash maps {name, status, drillDownObjectId?} "
                        "(keeps order; drillDownObjectId is ID of dashboard or network map to open on click). The script runs on the server every 30 seconds, "
                        "with the object given by objectId available as $object", true },
            { "objectId", "ID of object available to the script as $object (default 0 = the dashboard itself; 4294967295 = dashboard context object)", false },
            { "numColumns", "number of columns in the indicator grid (default 1)", false },
            { "shape", "indicator shape: 0=circle, 1=rectangle, 2=rounded rectangle (default 0)", false },
            { "labelType", "label placement: 0=none, 1=inside the shape, 2=outside, next to the shape (default 0, which leaves indicators unnamed)", false },
            { "fullColorRange", "true to use a separate color for each status, false to show normal status as green and any other as red (default false)", false }
         },
         "{\"title\":\"Services\",\"script\":\"return { \\\"Web\\\": FindObject(\\\"web1\\\").status, \\\"Database\\\": FindObject(\\\"db1\\\").status };\",\"numColumns\":2,\"shape\":2,\"labelType\":1}"
      },

      // Live monitors
      {
         "event-monitor", DCE_EVENT_MONITOR, "monitor",
         "Live list of events, starting with recent events loaded from the event log",
         {
            { "objectId", "ID of root object: only events from this object and objects below it are shown (default 0 = all objects)", false },
            { "eventCodes", "string with comma-separated codes of events to show, for example \"4,17\" (default empty = all events)", false },
            { "filter", "text filter: only events whose message, event name, or source object name contains every given word are shown "
                        "(case-insensitive; text in double quotes is matched as one phrase)", false },
            { "maxEvents", "number of past events loaded from the event log when the element opens, 0 to 1000 (default 100; 0 = only new events)", false },
            { "timeRangeMinutes", "how far back past events are loaded, in minutes, 0 to 10080 (default 60; 0 = no limit)", false }
         },
         "{\"title\":\"Interface events\",\"objectId\":15,\"eventCodes\":\"4,5\"}"
      },
      {
         "syslog-monitor", DCE_SYSLOG_MONITOR, "monitor",
         "Live list of syslog messages received after the element opens",
         {
            { "objectId", "ID of root object: only messages from this object and objects below it are shown (default 0 = all objects)", false }
         },
         "{\"title\":\"Syslog\",\"objectId\":15}"
      },
      {
         "snmp-trap-monitor", DCE_SNMP_TRAP_MONITOR, "monitor",
         "Live list of SNMP traps received after the element opens",
         {
            { "objectId", "ID of root object: only traps from this object and objects below it are shown (default 0 = all objects)", false }
         },
         "{\"title\":\"SNMP traps\",\"objectId\":15}"
      },
      {
         "file-monitor", DCE_FILE_MONITOR, "monitor",
         "Live tail of a text file on a node with NetXMS agent, like \"tail -f\"",
         {
            { "objectId", "ID of the node the file is read from (agent must allow access to the file)", true },
            { "fileName", "full path of the file on the node", true },
            { "filter", "regular expression: only lines matching it are shown (default: all lines)", false },
            { "historyLimit", "maximum number of lines kept in the element (default 1000)", false }
         },
         "{\"title\":\"Agent log\",\"objectId\":342,\"fileName\":\"/var/log/nxagentd\",\"filter\":\"error|warning\"}"
      },
      {
         "ai-observation-monitor", DCE_AI_OBSERVATION_MONITOR, "monitor",
         "List of observations recorded by AI operators about objects",
         {
            { "objectId", "ID of root object: only observations about this object and objects below it are shown (default 0 = all objects)", false },
            { "instanceId", "ID of AI operator instance whose observations are shown (default 0 = all instances)", false },
            { "newOnly", "show only new observations (default true)", false },
            { "maxRecords", "number of observations shown, 1 to 500 (default 50)", false },
            { "refreshInterval", "refresh interval in seconds, 5 to 3600 (default 60)", false }
         },
         "{\"title\":\"AI observations\",\"objectId\":15}"
      },

      // Static elements
      {
         "label", DCE_LABEL, "static",
         "Static text label, useful as a section heading. For a label the common title fields ARE the rendered text and its styling: \"title\" is the text, and titleForeground/titleBackground/titleFontSize/titleFontName control its appearance",
         {
            { "title", "label text", true }
         },
         "{\"title\":\"Production servers\",\"titleBackground\":\"#336699\",\"titleForeground\":\"#ffffff\"}"
      },
      {
         "separator", DCE_SEPARATOR, "static",
         "Horizontal separator line",
         {
         },
         "{}",
         true   // separator has no title bar
      }
   };
   return descriptors;
}

/**
 * Find element type descriptor by name (case-insensitive). Returns nullptr if not found.
 */
static const ElementTypeDescriptor *FindElementTypeDescriptor(const char *name)
{
   if (name == nullptr)
      return nullptr;
   for(const ElementTypeDescriptor& d : GetElementTypeDescriptors())
   {
      if (!stricmp(d.name, name))
         return &d;
   }
   return nullptr;
}

/**
 * Find element type descriptor by type code. Returns nullptr if not found.
 */
static const ElementTypeDescriptor *FindElementTypeDescriptorByCode(int typeCode)
{
   for(const ElementTypeDescriptor& d : GetElementTypeDescriptors())
   {
      if (d.typeCode == typeCode)
         return &d;
   }
   return nullptr;
}

/**
 * Get type the management console displays elements of given type as. Deprecated types that cannot be created anymore are displayed
 * as another type with the same configuration; for other types the type itself is returned.
 */
static int GetDisplayedElementType(int typeCode)
{
   switch(typeCode)
   {
      case DCE_TUBE_CHART:
         return DCE_BAR_CHART;
      case DCE_TABLE_TUBE_CHART:
         return DCE_TABLE_BAR_CHART;
      default:
         return typeCode;
   }
}

/**
 * Get name of any dashboard element type, including types without descriptor (those cannot be added by the assistant).
 * Returns nullptr if type code is unknown.
 */
static const char *GetElementTypeName(int typeCode)
{
   const ElementTypeDescriptor *d = FindElementTypeDescriptorByCode(typeCode);
   if (d != nullptr)
      return d->name;

   switch(typeCode)
   {
      case DCE_TUBE_CHART:
         return "tube-chart";
      case DCE_TABLE_TUBE_CHART:
         return "table-tube-chart";
      default:
         return nullptr;
   }
}

/**
 * Convert wide string to UTF-8 std::string
 */
static std::string ToUtf8(const wchar_t *s)
{
   char buffer[1024];
   size_t len = wchar_to_utf8(s, -1, buffer, sizeof(buffer) - 1);
   buffer[(len < sizeof(buffer)) ? len : sizeof(buffer) - 1] = 0;
   return std::string(buffer);
}

/**
 * Common title fields shared by every element that has a title bar (i.e. all element types
 * except the separator). The title text is also exposed per-type where it has a specific
 * meaning (e.g. "chart title", or the required label text); for elements that do not declare
 * their own title field a generic optional "title" is added by AppendCommonTitleFields().
 */
static const ElementFieldSchema s_commonTitleStyleFields[] =
{
   { "titleForeground", "title text color as a CSS color string (e.g. \"#ffffff\", \"rgb(255,255,255)\", or a name like \"white\"); optional, defaults to the theme color", false },
   { "titleBackground", "title background color as a CSS color string (e.g. \"#336699\", \"rgb(51,102,153)\", or a name like \"navy\"); optional, defaults to the theme color", false },
   { "titleFontSize", "title font size adjustment from the standard size in points (positive = larger, negative = smaller; default 0)", false },
   { "titleFontName", "title font family name (e.g. \"Arial\"); optional, defaults to the standard font", false }
};

/**
 * Append a single field schema entry to a JSON array
 */
static void AppendFieldSchema(json_t *fields, const ElementFieldSchema& f)
{
   json_t *field = json_object();
   json_object_set_new(field, "key", json_string(f.key));
   json_object_set_new(field, "description", json_string(f.description));
   json_object_set_new(field, "required", json_boolean(f.required));
   json_array_append_new(fields, field);
}

/**
 * Append the common title fields (a generic "title" if the type does not declare its own, plus
 * the title styling fields) to a field schema array, unless the element has no title bar.
 */
static void AppendCommonTitleFields(json_t *fields, const ElementTypeDescriptor& d, bool hasOwnTitle)
{
   if (d.noTitle)
      return;
   if (!hasOwnTitle)
      AppendFieldSchema(fields, { "title", "optional title shown as a header above the element", false });
   for(const ElementFieldSchema& f : s_commonTitleStyleFields)
      AppendFieldSchema(fields, f);
}

/**
 * Build descriptor JSON for a single element type
 */
static json_t *ElementTypeToJson(const ElementTypeDescriptor& d, bool full)
{
   json_t *root = json_object();
   json_object_set_new(root, "type", json_string(d.name));
   json_object_set_new(root, "category", json_string(d.category));
   json_object_set_new(root, "description", json_string(d.description));
   if (full)
   {
      json_t *fields = json_array();
      bool hasOwnTitle = false;
      for(const ElementFieldSchema& f : d.fields)
      {
         AppendFieldSchema(fields, f);
         if (!strcmp(f.key, "title"))
            hasOwnTitle = true;
      }
      AppendCommonTitleFields(fields, d, hasOwnTitle);
      json_object_set_new(root, "fields", fields);

      json_error_t error;
      json_t *example = json_loads(d.example, 0, &error);
      json_object_set_new(root, "configExample", (example != nullptr) ? example : json_object());
   }
   return root;
}

/**
 * Extract a configuration object from arguments. The assistant may pass the configuration either as a JSON
 * object or as a JSON-encoded string. Returns a new (owned) JSON object, or nullptr if absent/invalid.
 */
static json_t *ExtractConfigObject(json_t *arguments, const char *key)
{
   json_t *config = json_object_get(arguments, key);
   if (config == nullptr)
      return nullptr;
   if (json_is_string(config))
   {
      json_error_t error;
      json_t *parsed = json_loads(json_string_value(config), 0, &error);
      if (json_is_object(parsed))
         return parsed;
      json_decref(parsed);
      return nullptr;
   }
   if (json_is_object(config))
      return json_deep_copy(config);
   return nullptr;
}

/**
 * Check that all required fields of a type are present and meaningful in the configuration.
 * Returns empty string on success or an error message.
 */
static std::string ValidateRequiredFields(const ElementTypeDescriptor& d, json_t *config)
{
   for(const ElementFieldSchema& f : d.fields)
   {
      if (!f.required)
         continue;

      json_t *value = json_object_get(config, f.key);
      bool missing;
      if (value == nullptr)
         missing = true;
      else if (json_is_array(value))
         missing = (json_array_size(value) == 0);
      else if (json_is_string(value))
         missing = (json_string_value(value)[0] == 0);
      else if (json_is_integer(value))
         missing = (json_integer_value(value) == 0);
      else
         missing = false;

      if (missing)
         return std::string("Missing required configuration field \"") + f.key + "\" for element type \"" + d.name + "\"";
   }
   return std::string();
}

/**
 * Check that table value element selects its DCI either by ID or, on dashboard context object, by name, description, or tag.
 * Returns empty string on success or an error message.
 */
static std::string ValidateTableValueDciSelection(json_t *config)
{
   if (json_object_get_uint32(config, "objectId") != BUILTIN_OID_CONTEXT_OBJECT)
   {
      if (json_object_get_uint32(config, "dciId") == 0)
         return "Missing required configuration field \"dciId\" for element type \"table-value\"";
      return std::string();
   }

   if (json_object_get_uint32(config, "dciId") != 0)
      return "Field \"dciId\" must be omitted when objectId is dashboard context object (select the table DCI with templateConfig)";

   // Management console uses top-level patterns (older configuration format) when templateConfig is absent
   json_t *templateConfig = json_object_get(config, "templateConfig");
   if ((templateConfig != nullptr) && !json_is_object(templateConfig))
      return "Field \"templateConfig\" must be a JSON object";
   json_t *patterns = (templateConfig != nullptr) ? templateConfig : config;
   static const char *patternKeys[] = { "dciName", "dciDescription", "dciTag" };
   for(const char *key : patternKeys)
   {
      const char *pattern = json_object_get_string_utf8(patterns, key, nullptr);
      if ((pattern != nullptr) && (*pattern != 0))
         return std::string();
   }
   return "Table value element on dashboard context object requires templateConfig with non-empty dciName, dciDescription, or dciTag";
}

/**
 * Check that DCI referenced by element configuration (owner in nodeId or objectId, DCI in dciId) is a table DCI and that columns
 * named by given configuration fields exist in its last value (columns are not checked while DCI has no value). Missing object or DCI
 * is reported by reference validation. Returns empty string on success or an error message.
 */
static std::string ValidateTableDci(json_t *config, uint32_t userId, std::initializer_list<const char*> columnKeys)
{
   uint32_t ownerId = json_object_get_uint32(config, "nodeId");
   if (ownerId == 0)
      ownerId = json_object_get_uint32(config, "objectId");
   shared_ptr<NetObj> owner = FindObjectById(ownerId);
   if ((owner == nullptr) || !owner->isDataCollectionTarget())
      return std::string();

   uint32_t dciId = json_object_get_uint32(config, "dciId");
   shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*owner).getDCObjectById(dciId, userId);
   if (dci == nullptr)
      return std::string();

   char dciBuffer[64];
   snprintf(dciBuffer, sizeof(dciBuffer), "%u", dciId);
   if (dci->getType() != DCO_TYPE_TABLE)
      return std::string("DCI [") + dciBuffer + "] on object \"" + ToUtf8(owner->getName()) + "\" is not a table DCI";

   shared_ptr<Table> value = static_cast<DCTable&>(*dci).getLastValue();
   if (value == nullptr)
      return std::string();

   for(const char *key : columnKeys)
   {
      const char *column = json_object_get_string_utf8(config, key, "");
      if (value->getColumnIndex(String(column, "utf-8")) == -1)
      {
         std::string error = std::string("Column \"") + column + "\" (" + key + ") does not exist in table DCI [" + dciBuffer + "]; available columns:";
         for(int i = 0; i < value->getNumColumns(); i++)
         {
            error.append((i == 0) ? " " : ", ");
            error.append(ToUtf8(value->getColumnName(i)));
         }
         return error;
      }
   }
   return std::string();
}

/**
 * Check that NXSL source in given configuration field (if present and not empty) can be compiled.
 * Returns empty string on success or an error message starting with given description of the source.
 */
static std::string ValidateScriptSyntax(json_t *config, const char *key, const char *description)
{
   json_t *source = json_object_get(config, key);
   if (source == nullptr)
      return std::string();
   if (!json_is_string(source))
      return std::string("Field \"") + key + "\" must be a string with NXSL source code";

   NXSL_ServerEnv env;
   NXSL_CompilationDiagnostic diag;
   NXSL_Program *program = NXSLCompile(json_string_value(source), &env, &diag);
   if (program == nullptr)
      return std::string(description) + " cannot be compiled: " + ToUtf8(diag.errorText);
   delete program;
   return std::string();
}

/**
 * Check query and column definitions of object query element. Returns empty string on success or an error message.
 */
static std::string ValidateObjectQuery(json_t *config)
{
   std::string error = ValidateScriptSyntax(config, "query", "Object query");
   if (!error.empty())
      return error;

   json_t *properties = json_object_get(config, "properties");
   if (properties != nullptr)
   {
      if (!json_is_array(properties))
         return "Field \"properties\" must be an array of {name, displayName?, type?} objects";
      size_t i;
      json_t *p;
      json_array_foreach(properties, i, p)
      {
         const char *name = json_object_get_string_utf8(p, "name", nullptr);
         if (!json_is_object(p) || (name == nullptr) || (*name == 0))
            return "Each entry of \"properties\" must be an object with non-empty \"name\"";
         json_t *displayName = json_object_get(p, "displayName");
         if ((displayName != nullptr) && !json_is_string(displayName))
            return "Field \"displayName\" of column \"" + std::string(name) + "\" must be a string";
         json_t *type = json_object_get(p, "type");
         if ((type != nullptr) && (!json_is_integer(type) || (json_integer_value(type) < 0) || (json_integer_value(type) > 2)))
            return "Field \"type\" of column \"" + std::string(name) + "\" must be 0 (string), 1 (integer), or 2 (float)";
      }
   }

   json_t *ordering = json_object_get(config, "orderingProperties");
   if (ordering != nullptr)
   {
      bool valid = json_is_array(ordering);
      size_t i;
      json_t *p;
      json_array_foreach(ordering, i, p)
      {
         if (!json_is_string(p) || (json_string_value(p)[0] == 0))
            valid = false;
      }
      if (!valid)
         return "Field \"orderingProperties\" must be an array of column names (for example [\"-status\", \"name\"])";
   }
   return std::string();
}

/**
 * Check buttons of object tools element: each button needs text, an object, and an existing object tool available to the user.
 * Object references are checked by reference validation. Returns empty string on success or an error message.
 */
static std::string ValidateObjectToolButtons(json_t *config, uint32_t userId)
{
   json_t *tools = json_object_get(config, "tools");
   if (!json_is_array(tools))
      return "Field \"tools\" must be an array of {toolId, objectId, name, color?} objects";

   bool fullAccess = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_MANAGE_TOOLS) != 0;
   size_t i;
   json_t *button;
   json_array_foreach(tools, i, button)
   {
      char index[32];
      snprintf(index, sizeof(index), "%u", static_cast<unsigned int>(i + 1));
      if (!json_is_object(button))
         return std::string("Button ") + index + " must be an object {toolId, objectId, name, color?}";

      const char *name = json_object_get_string_utf8(button, "name", nullptr);
      if ((name == nullptr) || (*name == 0))
         return std::string("Button ") + index + " has no text (field \"name\")";
      if (json_object_get_uint32(button, "objectId") == 0)
         return std::string("Button \"") + name + "\" has no object (field \"objectId\")";
      json_t *color = json_object_get(button, "color");
      if ((color != nullptr) && (!json_is_integer(color) || (json_integer_value(color) < 0) || (json_integer_value(color) > 0xFFFFFF)))
         return std::string("Color of button \"") + name + "\" must be an integer from 0 to 16777215 (0xBBGGRR)";

      uint32_t toolId = json_object_get_uint32(button, "toolId");
      json_t *tool = (toolId != 0) ? GetObjectToolIntoJSON(toolId, userId, fullAccess) : nullptr;
      if (tool == nullptr)
         return std::string("Object tool for button \"") + name + "\" does not exist (use list-object-tools to find tool ID)";
      bool accessDenied = json_is_null(tool);
      bool disabled = json_object_get_boolean(json_object_get(tool, "flags"), "disabled", false);
      json_decref(tool);
      if (accessDenied)
         return std::string("Access denied to object tool for button \"") + name + "\"";
      if (disabled)
         return std::string("Object tool for button \"") + name + "\" is disabled";
   }
   return std::string();
}

/**
 * Check port scale of port view element (management console accepts port scale from 25% to 400%).
 * Returns empty string on success or an error message.
 */
static std::string ValidatePortScale(json_t *config)
{
   json_t *portScale = json_object_get(config, "portScale");
   if ((portScale != nullptr) && (!json_is_integer(portScale) || (json_integer_value(portScale) < 25) || (json_integer_value(portScale) > 400)))
      return "Field \"portScale\" must be an integer from 25 to 400";
   return std::string();
}

/**
 * Check event code list of event monitor element: string with comma-separated codes of existing events.
 * Returns empty string on success or an error message.
 */
static std::string ValidateEventCodes(json_t *config)
{
   json_t *eventCodes = json_object_get(config, "eventCodes");
   if (eventCodes == nullptr)
      return std::string();
   if (!json_is_string(eventCodes))
      return "Field \"eventCodes\" must be a string with comma-separated event codes (for example \"4,17\")";

   const char *p = json_string_value(eventCodes);
   while(*p != 0)
   {
      while(isspace(static_cast<unsigned char>(*p)))
         p++;
      char *end;
      unsigned long code = strtoul(p, &end, 10);
      if (end == p)
         return std::string("Field \"eventCodes\" must be a string with comma-separated event codes (invalid value \"") + json_string_value(eventCodes) + "\")";
      p = end;
      while(isspace(static_cast<unsigned char>(*p)))
         p++;
      if ((*p != 0) && (*p != ','))
         return std::string("Field \"eventCodes\" must be a string with comma-separated event codes (invalid value \"") + json_string_value(eventCodes) + "\")";
      if (*p == ',')
         p++;

      if (FindEventTemplateByCode(static_cast<uint32_t>(code)) == nullptr)
      {
         char buffer[64];
         snprintf(buffer, sizeof(buffer), "%lu", code);
         return std::string("Event with code ") + buffer + " does not exist";
      }
   }
   return std::string();
}

/**
 * Check that file monitor element reads file from a node (or from dashboard context object, which is expected to be a node).
 * Returns empty string on success or an error message.
 */
static std::string ValidateFileMonitorNode(json_t *config)
{
   uint32_t objectId = json_object_get_uint32(config, "objectId");
   if (objectId == BUILTIN_OID_CONTEXT_OBJECT)
      return std::string();
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object != nullptr) && (object->getObjectClass() != OBJECT_NODE))
      return std::string("Object \"") + ToUtf8(object->getName()) + "\" is not a node (file monitor reads file from NetXMS agent on a node)";
   return std::string();   // Missing object is reported by reference validation
}

/**
 * Check if given configuration changes are limited to optional common title fields. Such changes can be applied to element of
 * any type (descriptor is nullptr if element type has none) without knowing or validating the rest of its configuration.
 */
static bool IsTitleOnlyChange(const ElementTypeDescriptor *d, json_t *changes)
{
   const char *key;
   json_t *value;
   json_object_foreach(changes, key, value)
   {
      bool titleField = !strcmp(key, "title");
      for(const ElementFieldSchema& f : s_commonTitleStyleFields)
      {
         if (!strcmp(key, f.key))
            titleField = true;
      }
      if (!titleField)
         return false;

      if (d != nullptr)
      {
         for(const ElementFieldSchema& f : d->fields)
         {
            if (f.required && !strcmp(key, f.key))
               return false;
         }
      }
   }
   return true;
}

/**
 * Validate an object reference: object must exist and be readable by the user. Reference to dashboard context object is always valid.
 */
static std::string ValidateObjectReference(uint32_t objectId, uint32_t userId, const char *role)
{
   if ((objectId == 0) || (objectId == BUILTIN_OID_CONTEXT_OBJECT))
      return std::string();
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
   {
      char buffer[64];
      snprintf(buffer, sizeof(buffer), "%u", objectId);
      return std::string("Referenced object [") + buffer + "] (" + role + ") does not exist";
   }
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
   {
      return std::string("Access denied to referenced object \"") + ToUtf8(object->getName()) + "\" (" + role + ")";
   }
   return std::string();
}

/**
 * Recursively validate object and DCI references inside an element configuration.
 * Returns empty string on success or a descriptive error message.
 */
static std::string ValidateReferences(json_t *node, uint32_t userId)
{
   if (json_is_array(node))
   {
      size_t i;
      json_t *value;
      json_array_foreach(node, i, value)
      {
         if (json_is_object(value) || json_is_array(value))
         {
            std::string error = ValidateReferences(value, userId);
            if (!error.empty())
               return error;
         }
      }
      return std::string();
   }

   if (!json_is_object(node))
      return std::string();

   // Validate DCI reference (requires owning object from a sibling key)
   uint32_t dciId = json_object_get_uint32(node, "dciId");
   if (dciId != 0)
   {
      uint32_t ownerId = json_object_get_uint32(node, "nodeId");
      if (ownerId == 0)
         ownerId = json_object_get_uint32(node, "objectId");
      if (ownerId == 0)
         ownerId = json_object_get_uint32(node, "baseObjectId");

      char dciBuffer[64];
      snprintf(dciBuffer, sizeof(dciBuffer), "%u", dciId);

      if (ownerId == 0)
         return std::string("DCI [") + dciBuffer + "] reference has no owning object (nodeId/objectId)";
      if (ownerId == BUILTIN_OID_CONTEXT_OBJECT)
         return std::string("DCI [") + dciBuffer + "] cannot be referenced by ID on dashboard context object (remove dciId and select DCI by name)";

      shared_ptr<NetObj> owner = FindObjectById(ownerId);
      if (owner == nullptr)
      {
         char ownerBuffer[64];
         snprintf(ownerBuffer, sizeof(ownerBuffer), "%u", ownerId);
         return std::string("Object [") + ownerBuffer + "] owning DCI [" + dciBuffer + "] does not exist";
      }
      if (!owner->checkAccessRights(userId, OBJECT_ACCESS_READ))
         return std::string("Access denied to object \"") + ToUtf8(owner->getName()) + "\" owning DCI [" + dciBuffer + "]";
      if (!owner->isDataCollectionTarget())
         return std::string("Object \"") + ToUtf8(owner->getName()) + "\" is not a data collection target";
      if (static_cast<DataCollectionTarget&>(*owner).getDCObjectById(dciId, userId) == nullptr)
         return std::string("DCI [") + dciBuffer + "] does not exist on object \"" + ToUtf8(owner->getName()) + "\"";
   }

   // Validate object references
   static const char *objectRefKeys[] = { "objectId", "nodeId", "baseObjectId", "rootObjectId", "rootObject", "contextObjectId", "scriptContextObjectId", "drillDownObjectId", nullptr };
   for(int i = 0; objectRefKeys[i] != nullptr; i++)
   {
      json_t *value = json_object_get(node, objectRefKeys[i]);
      if (json_is_integer(value))
      {
         std::string error = ValidateObjectReference(static_cast<uint32_t>(json_integer_value(value)), userId, objectRefKeys[i]);
         if (!error.empty())
            return error;
      }
   }

   // Validate embedded dashboard references
   json_t *dashboardObjects = json_object_get(node, "dashboardObjects");
   if (json_is_array(dashboardObjects))
   {
      size_t i;
      json_t *value;
      json_array_foreach(dashboardObjects, i, value)
      {
         if (json_is_integer(value))
         {
            uint32_t id = static_cast<uint32_t>(json_integer_value(value));
            shared_ptr<NetObj> object = FindObjectById(id, OBJECT_DASHBOARD);
            if (object == nullptr)
            {
               char buffer[64];
               snprintf(buffer, sizeof(buffer), "%u", id);
               return std::string("Embedded dashboard [") + buffer + "] does not exist";
            }
            if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
               return std::string("Access denied to embedded dashboard \"") + ToUtf8(object->getName()) + "\"";
         }
      }
   }

   // Recurse into nested values
   const char *key;
   json_t *value;
   json_object_foreach(node, key, value)
   {
      if (json_is_object(value) || json_is_array(value))
      {
         std::string error = ValidateReferences(value, userId);
         if (!error.empty())
            return error;
      }
   }
   return std::string();
}

/**
 * Check if optional tool argument is provided (some models send null or empty string for omitted arguments)
 */
static bool IsArgumentProvided(json_t *arguments, const char *name)
{
   json_t *value = json_object_get(arguments, name);
   if (json_is_string(value))
      return json_string_value(value)[0] != 0;
   return (value != nullptr) && !json_is_null(value);
}

/**
 * Build JSON document with layout properties provided in tool arguments (empty if there are none). Width can be given as an
 * intent (full, half, third, quarter) or as a number of dashboard columns. Horizontal span is clamped to dashboard column count,
 * and any clamping is appended to the notes buffer. Returns nullptr and sets error text if layout arguments are invalid.
 */
static json_t *ParseLayoutArguments(json_t *arguments, int numColumns, StringBuffer *notes, std::string *errorOut)
{
   json_t *layout = json_object();

   if (IsArgumentProvided(arguments, "width"))
   {
      json_t *width = json_object_get(arguments, "width");
      const char *text = json_is_string(width) ? json_string_value(width) : "";
      int span;
      if (!stricmp(text, "full"))
      {
         span = numColumns;
      }
      else if (!stricmp(text, "half"))
      {
         span = std::max(numColumns / 2, 1);
      }
      else if (!stricmp(text, "third"))
      {
         span = std::max(numColumns / 3, 1);
      }
      else if (!stricmp(text, "quarter"))
      {
         span = std::max(numColumns / 4, 1);
      }
      else
      {
         json_int_t columns = 0;
         if (json_is_integer(width))
         {
            columns = json_integer_value(width);
         }
         else
         {
            char *eptr;
            columns = strtol(text, &eptr, 10);
            if (*eptr != 0)
               columns = 0;
         }
         if (columns < 1)
         {
            json_decref(layout);
            *errorOut = "Invalid width (should be full, half, third, quarter, or number of dashboard columns)";
            return nullptr;
         }
         if (columns > numColumns)
         {
            notes->append(L"width reduced to dashboard column count; ");
            columns = numColumns;
         }
         span = static_cast<int>(columns);
      }
      json_object_set_new(layout, "horizontalSpan", json_integer(span));
   }

   if (IsArgumentProvided(arguments, "height"))
   {
      int height = json_object_get_int32(arguments, "height", -1);
      json_object_set_new(layout, "heightHint", json_integer((height > 0) ? height : -1));
   }

   if (IsArgumentProvided(arguments, "grabVerticalSpace"))
      json_object_set_new(layout, "grabVerticalSpace", json_boolean(json_object_get_boolean(arguments, "grabVerticalSpace", true)));

   return layout;
}

/**
 * Add type name to dashboard element document and indicate if its type-specific configuration can be updated. Elements of deprecated
 * types are marked as such, with the name of the type they are displayed as (its configuration fields apply).
 */
static void AddElementTypeInformation(json_t *element)
{
   int typeCode = json_object_get_int32(element, "type");
   const char *typeName = GetElementTypeName(typeCode);
   if (typeName != nullptr)
      json_object_set_new(element, "typeName", json_string(typeName));
   int displayedType = GetDisplayedElementType(typeCode);
   if (displayedType != typeCode)
   {
      json_object_set_new(element, "deprecated", json_true());
      json_object_set_new(element, "displayedAs", json_string(GetElementTypeName(displayedType)));
   }
   json_object_set_new(element, "configUpdateSupported", json_boolean(FindElementTypeDescriptorByCode(displayedType) != nullptr));
}

/**
 * Get dashboard element with given GUID as JSON document. Returns new reference or nullptr if there is no such element.
 */
static json_t *GetDashboardElement(Dashboard& dashboard, const uuid& guid)
{
   json_t *result = nullptr;
   json_t *elements = dashboard.getElementsAsJson();
   size_t i;
   json_t *element;
   json_array_foreach(elements, i, element)
   {
      if (json_object_get_uuid(element, "guid").equals(guid))
      {
         result = json_incref(element);
         AddElementTypeInformation(result);
         break;
      }
   }
   json_decref(elements);
   return result;
}

/**
 * Validate element configuration: required fields, type-specific rules, and object and DCI references.
 * Returns empty string on success or an error message.
 */
static std::string ValidateElementConfig(const ElementTypeDescriptor& d, json_t *config, uint32_t userId)
{
   std::string error = ValidateRequiredFields(d, config);
   if (error.empty())
   {
      switch(d.typeCode)
      {
         case DCE_EVENT_MONITOR:
            error = ValidateEventCodes(config);
            break;
         case DCE_FILE_MONITOR:
            error = ValidateFileMonitorNode(config);
            break;
         case DCE_OBJECT_QUERY:
            error = ValidateObjectQuery(config);
            break;
         case DCE_OBJECT_TOOLS:
            error = ValidateObjectToolButtons(config, userId);
            break;
         case DCE_SCRIPTED_BAR_CHART:
         case DCE_SCRIPTED_GAUGE:
         case DCE_SCRIPTED_PIE_CHART:
         case DCE_SCRIPTED_STATUS_INDICATOR:
         case DCE_STATUS_INDICATOR:
            error = ValidateScriptSyntax(config, "script", "Script");
            break;
         case DCE_PORT_VIEW:
            error = ValidatePortScale(config);
            break;
         case DCE_TABLE_BAR_CHART:
         case DCE_TABLE_PIE_CHART:
            error = ValidateTableDci(config, userId, { "instanceColumn", "dataColumn" });
            break;
         case DCE_TABLE_VALUE:
            error = ValidateTableValueDciSelection(config);
            if (error.empty() && (json_object_get_uint32(config, "objectId") != BUILTIN_OID_CONTEXT_OBJECT))
               error = ValidateTableDci(config, userId, {});
            break;
      }
   }
   if (error.empty())
      error = ValidateReferences(config, userId);
   return error;
}

/**
 * Resolve dashboard from arguments, enforcing object class and access rights.
 * On failure, sets errorOut and returns nullptr.
 */
static shared_ptr<Dashboard> ResolveDashboard(json_t *arguments, uint32_t userId, uint64_t requiredAccess, std::string *errorOut)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "dashboard", OBJECT_DASHBOARD);
   if (object == nullptr)
   {
      *errorOut = "Dashboard not found";
      return shared_ptr<Dashboard>();
   }
   if (object->getObjectClass() != OBJECT_DASHBOARD)
   {
      *errorOut = "Object is not a dashboard";
      return shared_ptr<Dashboard>();
   }
   if (!object->checkAccessRights(userId, requiredAccess))
   {
      *errorOut = "Access denied";
      return shared_ptr<Dashboard>();
   }
   return static_pointer_cast<Dashboard>(object);
}

/**
 * List supported dashboard element types
 */
AIToolResult F_ListDashboardElementTypes(json_t *arguments, uint32_t userId)
{
   json_t *output = json_array();
   for(const ElementTypeDescriptor& d : GetElementTypeDescriptors())
      json_array_append_new(output, ElementTypeToJson(d, false));
   return JsonToString(output);
}

/**
 * Describe a single dashboard element type (full schema + example)
 */
AIToolResult F_DescribeDashboardElementType(json_t *arguments, uint32_t userId)
{
   const char *name = json_object_get_string_utf8(arguments, "type", nullptr);
   const ElementTypeDescriptor *d = FindElementTypeDescriptor(name);
   if (d == nullptr)
      return AIToolResult::error("Unknown element type. Use list-dashboard-element-types to enumerate supported types.");
   return JsonToString(ElementTypeToJson(*d, true));
}

/**
 * Create a new (empty) dashboard
 */
AIToolResult F_CreateDashboard(json_t *arguments, uint32_t userId)
{
   wchar_t name[MAX_OBJECT_NAME];
   utf8_to_wchar(json_object_get_string_utf8(arguments, "name", ""), -1, name, MAX_OBJECT_NAME);
   name[MAX_OBJECT_NAME - 1] = 0;
   if ((name[0] == 0) || !IsValidObjectName(name, TRUE))
      return AIToolResult::error("A valid dashboard name must be provided");

   int columns = json_object_get_int32(arguments, "columns", 2);
   if (columns < 1)
      columns = 1;
   else if (columns > 12)
      columns = 12;

   // Resolve parent (dashboard group or dashboard root)
   shared_ptr<NetObj> parent;
   if (json_object_get(arguments, "group") != nullptr)
   {
      parent = FindObjectByNameOrId(arguments, "group");
      if (parent == nullptr)
         return AIToolResult::error("Dashboard group not found");
      if ((parent->getObjectClass() != OBJECT_DASHBOARDGROUP) && (parent->getObjectClass() != OBJECT_DASHBOARDROOT))
         return AIToolResult::error("Specified group is not a dashboard group");
   }
   else
   {
      parent = g_dashboardRoot;
   }

   if (!parent->checkAccessRights(userId, OBJECT_ACCESS_CREATE))
      return AIToolResult::error("Access denied: no create permission on parent");

   // Optional object to associate the dashboard with
   shared_ptr<NetObj> associatedObject;
   if (json_object_get(arguments, "associateWith") != nullptr)
   {
      associatedObject = FindObjectByNameOrId(arguments, "associateWith");
      if (associatedObject == nullptr)
         return AIToolResult::error("Object specified in associateWith not found");
      if (!associatedObject->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
         return AIToolResult::error("Access denied to object specified in associateWith");
   }

   auto dashboard = make_shared<Dashboard>(name);
   NetObjInsert(dashboard, true, false);
   dashboard->setColumnCount(columns);
   bool scrollable = json_object_get_boolean(arguments, "scrollable", false);
   if (scrollable)
      dashboard->setFlag(DBF_SCROLLABLE);
   NetObj::linkObjects(parent, dashboard);
   parent->calculateCompoundStatus();
   dashboard->publish();

   if (associatedObject != nullptr)
      associatedObject->addDashboard(dashboard->getId());

   WriteAuditLog(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(),
      L"AI assistant created dashboard \"%s\" [%u]", dashboard->getName(), dashboard->getId());

   json_t *output = json_object();
   json_object_set_new(output, "id", json_integer(dashboard->getId()));
   json_object_set_new(output, "guid", dashboard->getGuid().toJson());
   json_object_set_new(output, "name", json_string_t(dashboard->getName()));
   json_object_set_new(output, "numColumns", json_integer(columns));
   json_object_set_new(output, "scrollable", json_boolean(scrollable));
   return JsonToString(output);
}

/**
 * Read dashboard structure including ordered elements with their GUIDs
 */
AIToolResult F_GetDashboard(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_READ, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   json_t *elements = dashboard->getElementsAsJson();

   size_t i;
   json_t *element;
   json_array_foreach(elements, i, element)
      AddElementTypeInformation(element);

   json_t *output = json_object();
   json_object_set_new(output, "id", json_integer(dashboard->getId()));
   json_object_set_new(output, "name", json_string_t(dashboard->getName()));
   json_object_set_new(output, "numColumns", json_integer(dashboard->getColumnCount()));
   json_object_set_new(output, "scrollable", json_boolean((dashboard->getFlags() & DBF_SCROLLABLE) != 0));
   json_object_set_new(output, "elements", elements);
   return JsonToString(output);
}

/**
 * Update dashboard-level properties (name, column count, scrollable flag)
 */
AIToolResult F_UpdateDashboard(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_MODIFY, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   if (json_object_get(arguments, "name") != nullptr)
   {
      wchar_t name[MAX_OBJECT_NAME];
      utf8_to_wchar(json_object_get_string_utf8(arguments, "name", ""), -1, name, MAX_OBJECT_NAME);
      name[MAX_OBJECT_NAME - 1] = 0;
      if ((name[0] == 0) || !IsValidObjectName(name, TRUE))
         return AIToolResult::error("A valid dashboard name must be provided");
      dashboard->setName(name);
   }

   if (json_object_get(arguments, "columns") != nullptr)
   {
      int columns = json_object_get_int32(arguments, "columns", 2);
      if (columns < 1)
         columns = 1;
      else if (columns > 12)
         columns = 12;
      dashboard->setColumnCount(columns);
   }

   if (json_object_get(arguments, "scrollable") != nullptr)
   {
      if (json_object_get_boolean(arguments, "scrollable", false))
         dashboard->setFlag(DBF_SCROLLABLE);
      else
         dashboard->clearFlag(DBF_SCROLLABLE);
   }

   WriteAuditLog(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(),
      L"AI assistant updated dashboard \"%s\" [%u]", dashboard->getName(), dashboard->getId());

   json_t *output = json_object();
   json_object_set_new(output, "id", json_integer(dashboard->getId()));
   json_object_set_new(output, "name", json_string_t(dashboard->getName()));
   json_object_set_new(output, "numColumns", json_integer(dashboard->getColumnCount()));
   json_object_set_new(output, "scrollable", json_boolean((dashboard->getFlags() & DBF_SCROLLABLE) != 0));
   return JsonToString(output);
}

/**
 * List object tools available to the user (for object tools dashboard element)
 */
AIToolResult F_ListObjectTools(json_t *arguments, uint32_t userId)
{
   json_t *tools = GetObjectToolsIntoJSON(userId, (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_MANAGE_TOOLS) != 0, nullptr);
   if (tools == nullptr)
      return AIToolResult::error("Cannot read object tool list");

   const char *filter = json_object_get_string_utf8(arguments, "filter", "");
   json_t *output = json_array();
   size_t i;
   json_t *tool;
   json_array_foreach(tools, i, tool)
   {
      const char *name = json_object_get_string_utf8(tool, "name", "");
      if ((*filter != 0) && (strcasestr(name, filter) == nullptr))
         continue;
      json_t *entry = json_object();
      json_object_set(entry, "id", json_object_get(tool, "id"));
      json_object_set(entry, "name", json_object_get(tool, "name"));
      json_object_set(entry, "type", json_object_get(tool, "type"));
      if (json_object_get_boolean(json_object_get(tool, "flags"), "disabled", false))
         json_object_set_new(entry, "disabled", json_true());
      json_array_append_new(output, entry);
   }
   json_decref(tools);
   return JsonToString(output);
}

/**
 * Add an element to a dashboard
 */
AIToolResult F_AddDashboardElement(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_MODIFY, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   const ElementTypeDescriptor *d = FindElementTypeDescriptor(json_object_get_string_utf8(arguments, "type", nullptr));
   if (d == nullptr)
      return AIToolResult::error("Unknown element type. Use list-dashboard-element-types to enumerate supported types.");

   int numColumns = dashboard->getColumnCount();
   StringBuffer notes;
   json_t *layoutArguments = ParseLayoutArguments(arguments, numColumns, &notes, &error);
   if (layoutArguments == nullptr)
      return AIToolResult::error(error);

   json_t *config = ExtractConfigObject(arguments, "config");
   if (config == nullptr)
      config = json_object();   // static elements may have empty configuration

   error = ValidateElementConfig(*d, config, userId);
   if (!error.empty())
   {
      json_decref(config);
      json_decref(layoutArguments);
      return AIToolResult::error(error);
   }

   json_t *layout = json_object();
   json_object_set_new(layout, "horizontalSpan", json_integer(numColumns));
   json_object_set_new(layout, "verticalSpan", json_integer(1));
   json_object_set_new(layout, "grabVerticalSpace", json_true());
   json_object_set_new(layout, "heightHint", json_integer(-1));
   json_object_merge_patch(layout, layoutArguments);
   json_decref(layoutArguments);

   uuid guid = dashboard->addElement(d->typeCode, config, layout, json_object_get_int32(arguments, "position", -1));

   json_t *element = GetDashboardElement(*dashboard, guid);
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(), nullptr, element,
      L"AI assistant added element of type \"%hs\" to dashboard \"%s\" [%u]", d->name, dashboard->getName(), dashboard->getId());
   json_decref(element);

   json_t *output = json_object();
   json_object_set_new(output, "result", json_string("element added"));
   json_object_set_new(output, "guid", guid.toJson());
   if (!notes.isEmpty())
      json_object_set_new(output, "notes", json_string_t(notes));
   return JsonToString(output);
}

/**
 * Update configuration and layout of an existing element identified by GUID. Only provided properties are changed.
 */
AIToolResult F_UpdateDashboardElement(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_MODIFY, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   uuid guid = json_object_get_uuid(arguments, "guid");
   if (guid.isNull())
      return AIToolResult::error("A valid element GUID must be provided");

   json_t *oldElement = GetDashboardElement(*dashboard, guid);
   if (oldElement == nullptr)
      return AIToolResult::error("Element with specified GUID not found on dashboard");

   json_t *configChanges = nullptr;
   if (IsArgumentProvided(arguments, "config"))
   {
      configChanges = ExtractConfigObject(arguments, "config");
      if (configChanges == nullptr)
      {
         json_decref(oldElement);
         return AIToolResult::error("Element configuration must be a JSON object");
      }
   }

   StringBuffer notes;
   json_t *layoutChanges = ParseLayoutArguments(arguments, dashboard->getColumnCount(), &notes, &error);
   if ((layoutChanges != nullptr) && (json_object_size(layoutChanges) == 0) && (json_object_size(configChanges) == 0))
      error = "Nothing to update: provide changed configuration fields or layout properties";

   int typeCode = json_object_get_int32(oldElement, "type");
   const ElementTypeDescriptor *d = FindElementTypeDescriptorByCode(GetDisplayedElementType(typeCode));
   if (error.empty() && !IsTitleOnlyChange(d, configChanges))
   {
      if (d != nullptr)
      {
         json_t *config = json_object();
         json_object_merge_patch(config, json_object_get(oldElement, "config"));
         json_object_merge_patch(config, configChanges);
         error = ValidateElementConfig(*d, config, userId);
         json_decref(config);
      }
      else
      {
         const char *typeName = GetElementTypeName(typeCode);
         error = std::string("Only layout and title fields can be updated for elements of type \"") + ((typeName != nullptr) ? typeName : "unknown") +
            "\" (the rest of element configuration can only be changed in the management console)";
      }
   }

   json_t *newElement = nullptr;
   if (error.empty())
   {
      if (dashboard->updateElement(guid, configChanges, layoutChanges))
         newElement = GetDashboardElement(*dashboard, guid);
      if (newElement == nullptr)
         error = "Element with specified GUID not found on dashboard";
   }
   json_decref(configChanges);
   json_decref(layoutChanges);

   if (!error.empty())
   {
      json_decref(oldElement);
      return AIToolResult::error(error);
   }

   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(), oldElement, newElement,
      L"AI assistant updated element %s on dashboard \"%s\" [%u]", guid.toString().cstr(), dashboard->getName(), dashboard->getId());
   json_decref(oldElement);

   json_t *output = json_object();
   json_object_set_new(output, "result", json_string("element updated"));
   json_object_set_new(output, "element", newElement);
   if (!notes.isEmpty())
      json_object_set_new(output, "notes", json_string_t(notes));
   return JsonToString(output);
}

/**
 * Remove an element identified by GUID
 */
AIToolResult F_RemoveDashboardElement(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_MODIFY, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   uuid guid = json_object_get_uuid(arguments, "guid");
   if (guid.isNull())
      return AIToolResult::error("A valid element GUID must be provided");

   json_t *element = GetDashboardElement(*dashboard, guid);
   if (!dashboard->removeElement(guid))
   {
      json_decref(element);
      return AIToolResult::error("Element with specified GUID not found on dashboard");
   }

   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(), element, nullptr,
      L"AI assistant removed element %s from dashboard \"%s\" [%u]", guid.toString().cstr(), dashboard->getName(), dashboard->getId());
   json_decref(element);
   return std::string("Element removed");
}

/**
 * Move an element identified by GUID to a new position
 */
AIToolResult F_MoveDashboardElement(json_t *arguments, uint32_t userId)
{
   std::string error;
   shared_ptr<Dashboard> dashboard = ResolveDashboard(arguments, userId, OBJECT_ACCESS_MODIFY, &error);
   if (dashboard == nullptr)
      return AIToolResult::error(error);

   uuid guid = json_object_get_uuid(arguments, "guid");
   if (guid.isNull())
      return AIToolResult::error("A valid element GUID must be provided");

   if (json_object_get(arguments, "position") == nullptr)
      return AIToolResult::error("Target position must be provided");
   int position = json_object_get_int32(arguments, "position", 0);

   if (!dashboard->moveElement(guid, position))
      return AIToolResult::error("Element with specified GUID not found on dashboard");

   WriteAuditLog(AUDIT_OBJECTS, true, userId, nullptr, 0, dashboard->getId(),
      L"AI assistant moved element %s on dashboard \"%s\" [%u] to position %d", guid.toString().cstr(), dashboard->getName(), dashboard->getId(), position);
   return std::string("Element moved");
}
