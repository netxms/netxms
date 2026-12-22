/*
** NetXMS - Network Management System
** Copyright (C) 2024-2026 Raden Solutions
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
** File: instance_key.h
**
**/

#ifndef _instance_key_h_
#define _instance_key_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nxcldefs.h>
#include <map>
#include <string>
#include <vector>

/**
 * Parsed OTLP instance discovery configuration
 */
struct OTLPDiscoveryConfig
{
   wchar_t metricPattern[512];               // Metric name glob pattern
   std::vector<std::string> keyAttributes;   // Attribute names forming instance key (UTF-8)
   wchar_t nameFormat[512];                  // Instance name format string (empty = use key)
};

/**
 * Parse OTLP discovery config from instance discovery data string.
 * Format: metric_pattern[;key_attr1,key_attr2[;name_format]]
 */
bool ParseOTLPDiscoveryConfig(const wchar_t *data, OTLPDiscoveryConfig *config);

/**
 * Build instance key from metric name and data point attributes. Distinct sets of key attributes
 * always produce distinct keys, and key always fits into instance discovery data field of a DCI.
 */
String BuildInstanceKey(const char *metricName, const OTLPDiscoveryConfig& config, const std::map<std::string, std::string>& dpAttributes);

/**
 * Format instance display name from format string and data point attributes.
 */
String FormatInstanceName(const wchar_t *format, const std::map<std::string, std::string>& dpAttributes, const wchar_t *instanceKey);

/**
 * Format floating point number using shortest of 15 or 17 significant digits that is converted
 * back to the same value. Buffer should be at least 32 bytes long.
 */
void FormatDoubleExact(double value, char *buffer, size_t size);

#endif
