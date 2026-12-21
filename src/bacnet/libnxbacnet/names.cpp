/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: names.cpp
**
**/

#include "libnxbacnet.h"

/**
 * Object type names and abbreviations
 */
struct ObjectTypeName
{
   uint16_t type;
   const TCHAR *name;
   const TCHAR *abbreviation;
};
static ObjectTypeName s_objectTypes[] =
{
   { 0, _T("analog-input"), _T("AI") },
   { 1, _T("analog-output"), _T("AO") },
   { 2, _T("analog-value"), _T("AV") },
   { 3, _T("binary-input"), _T("BI") },
   { 4, _T("binary-output"), _T("BO") },
   { 5, _T("binary-value"), _T("BV") },
   { 6, _T("calendar"), _T("CAL") },
   { 7, _T("command"), _T("CMD") },
   { 8, _T("device"), _T("DEV") },
   { 9, _T("event-enrollment"), _T("EE") },
   { 10, _T("file"), _T("FILE") },
   { 11, _T("group"), _T("GRP") },
   { 12, _T("loop"), _T("LOOP") },
   { 13, _T("multi-state-input"), _T("MSI") },
   { 14, _T("multi-state-output"), _T("MSO") },
   { 15, _T("notification-class"), _T("NC") },
   { 16, _T("program"), _T("PRG") },
   { 17, _T("schedule"), _T("SCHED") },
   { 18, _T("averaging"), _T("AVG") },
   { 19, _T("multi-state-value"), _T("MSV") },
   { 20, _T("trend-log"), _T("TL") },
   { 21, _T("life-safety-point"), _T("LSP") },
   { 22, _T("life-safety-zone"), _T("LSZ") },
   { 23, _T("accumulator"), _T("ACC") },
   { 24, _T("pulse-converter"), _T("PC") },
   { 25, _T("event-log"), _T("ELOG") },
   { 26, _T("global-group"), _T("GG") },
   { 27, _T("trend-log-multiple"), _T("TLM") },
   { 28, _T("load-control"), _T("LC") },
   { 29, _T("structured-view"), _T("SV") },
   { 30, _T("access-door"), _T("AD") },
   { 31, _T("timer"), _T("TMR") },
   { 32, _T("access-credential"), _T("ACR") },
   { 33, _T("access-point"), _T("AP") },
   { 34, _T("access-rights"), _T("AR") },
   { 35, _T("access-user"), _T("AU") },
   { 36, _T("access-zone"), _T("AZ") },
   { 37, _T("credential-data-input"), _T("CDI") },
   { 39, _T("bitstring-value"), _T("BSV") },
   { 40, _T("characterstring-value"), _T("CSV") },
   { 41, _T("date-pattern-value"), _T("DPV") },
   { 42, _T("date-value"), _T("DV") },
   { 43, _T("datetime-pattern-value"), _T("DTPV") },
   { 44, _T("datetime-value"), _T("DTV") },
   { 45, _T("integer-value"), _T("IV") },
   { 46, _T("large-analog-value"), _T("LAV") },
   { 47, _T("octetstring-value"), _T("OSV") },
   { 48, _T("positive-integer-value"), _T("PIV") },
   { 49, _T("time-pattern-value"), _T("TPV") },
   { 50, _T("time-value"), _T("TV") },
   { 51, _T("notification-forwarder"), _T("NF") },
   { 52, _T("alert-enrollment"), _T("AE") },
   { 53, _T("channel"), _T("CH") },
   { 54, _T("lighting-output"), _T("LO") },
   { 55, _T("binary-lighting-output"), _T("BLO") },
   { 56, _T("network-port"), _T("NP") },
   { 57, _T("elevator-group"), _T("EG") },
   { 58, _T("escalator"), _T("ESC") },
   { 59, _T("lift"), _T("LIFT") },
   { 60, _T("staging"), _T("STG") },
   { 0, nullptr, nullptr }
};

/**
 * Property identifier names
 */
static CodeLookupElement s_propertyNames[] =
{
   { 0, _T("acked-transitions") },
   { 1, _T("ack-required") },
   { 4, _T("active-text") },
   { 11, _T("apdu-timeout") },
   { 12, _T("application-software-version") },
   { 17, _T("notification-class") },
   { 22, _T("cov-increment") },
   { 25, _T("deadband") },
   { 28, _T("description") },
   { 30, _T("device-address-binding") },
   { 31, _T("device-type") },
   { 35, _T("event-enable") },
   { 36, _T("event-state") },
   { 44, _T("firmware-revision") },
   { 45, _T("high-limit") },
   { 46, _T("inactive-text") },
   { 52, _T("limit-enable") },
   { 56, _T("local-date") },
   { 57, _T("local-time") },
   { 58, _T("location") },
   { 59, _T("low-limit") },
   { 62, _T("max-apdu-length-accepted") },
   { 65, _T("max-pres-value") },
   { 69, _T("min-pres-value") },
   { 70, _T("model-name") },
   { 73, _T("number-of-apdu-retries") },
   { 74, _T("number-of-states") },
   { 75, _T("object-identifier") },
   { 76, _T("object-list") },
   { 77, _T("object-name") },
   { 79, _T("object-type") },
   { 81, _T("out-of-service") },
   { 84, _T("polarity") },
   { 85, _T("present-value") },
   { 87, _T("priority-array") },
   { 98, _T("protocol-version") },
   { 103, _T("reliability") },
   { 104, _T("relinquish-default") },
   { 106, _T("resolution") },
   { 107, _T("segmentation-supported") },
   { 110, _T("state-text") },
   { 111, _T("status-flags") },
   { 112, _T("system-status") },
   { 113, _T("time-delay") },
   { 117, _T("units") },
   { 119, _T("utc-offset") },
   { 120, _T("vendor-identifier") },
   { 121, _T("vendor-name") },
   { 131, _T("log-buffer") },
   { 139, _T("protocol-revision") },
   { 141, _T("record-count") },
   { 155, _T("database-revision") },
   { 167, _T("max-segments-accepted") },
   { 196, _T("last-restart-reason") },
   { 203, _T("time-of-device-restart") },
   { 371, _T("property-list") },
   { 372, _T("serial-number") },
   { 0, nullptr }
};

/**
 * Error class names
 */
static CodeLookupElement s_errorClassNames[] =
{
   { 0, _T("device") },
   { 1, _T("object") },
   { 2, _T("property") },
   { 3, _T("resources") },
   { 4, _T("security") },
   { 5, _T("services") },
   { 6, _T("vt") },
   { 7, _T("communication") },
   { 0, nullptr }
};

/**
 * Error code names
 */
static CodeLookupElement s_errorCodeNames[] =
{
   { 0, _T("other") },
   { 2, _T("configuration-in-progress") },
   { 3, _T("device-busy") },
   { 9, _T("invalid-data-type") },
   { 16, _T("missing-required-parameter") },
   { 25, _T("operational-problem") },
   { 27, _T("read-access-denied") },
   { 29, _T("service-request-denied") },
   { 30, _T("timeout") },
   { 31, _T("unknown-object") },
   { 32, _T("unknown-property") },
   { 36, _T("unsupported-object-type") },
   { 37, _T("value-out-of-range") },
   { 41, _T("character-set-not-supported") },
   { 42, _T("invalid-array-index") },
   { 45, _T("optional-functionality-not-supported") },
   { 47, _T("datatype-not-supported") },
   { 50, _T("property-is-not-an-array") },
   { 0, nullptr }
};

/**
 * Reject reason names
 */
static CodeLookupElement s_rejectReasonNames[] =
{
   { 0, _T("other") },
   { 1, _T("buffer-overflow") },
   { 2, _T("inconsistent-parameters") },
   { 3, _T("invalid-parameter-data-type") },
   { 4, _T("invalid-tag") },
   { 5, _T("missing-required-parameter") },
   { 6, _T("parameter-out-of-range") },
   { 7, _T("too-many-arguments") },
   { 8, _T("undefined-enumeration") },
   { 9, _T("unrecognized-service") },
   { 0, nullptr }
};

/**
 * Abort reason names
 */
static CodeLookupElement s_abortReasonNames[] =
{
   { 0, _T("other") },
   { 1, _T("buffer-overflow") },
   { 2, _T("invalid-apdu-in-this-state") },
   { 3, _T("preempted-by-higher-priority-task") },
   { 4, _T("segmentation-not-supported") },
   { 5, _T("security-error") },
   { 6, _T("insufficient-security") },
   { 7, _T("window-size-out-of-range") },
   { 8, _T("application-exceeded-reply-time") },
   { 9, _T("out-of-resources") },
   { 10, _T("tsm-timeout") },
   { 11, _T("apdu-too-long") },
   { 0, nullptr }
};

/**
 * Device system status names
 */
static CodeLookupElement s_systemStatusNames[] =
{
   { 0, _T("operational") },
   { 1, _T("operational-read-only") },
   { 2, _T("download-required") },
   { 3, _T("download-in-progress") },
   { 4, _T("non-operational") },
   { 5, _T("backup-in-progress") },
   { 0, nullptr }
};

/**
 * Segmentation support names
 */
static CodeLookupElement s_segmentationNames[] =
{
   { 0, _T("segmented-both") },
   { 1, _T("segmented-transmit") },
   { 2, _T("segmented-receive") },
   { 3, _T("no-segmentation") },
   { 0, nullptr }
};

/**
 * Engineering units names
 */
static CodeLookupElement s_unitsNames[] =
{
   { 0, _T("square-meters") },
   { 1, _T("square-feet") },
   { 2, _T("milliamperes") },
   { 3, _T("amperes") },
   { 4, _T("ohms") },
   { 5, _T("volts") },
   { 6, _T("kilovolts") },
   { 7, _T("megavolts") },
   { 8, _T("volt-amperes") },
   { 9, _T("kilovolt-amperes") },
   { 10, _T("megavolt-amperes") },
   { 11, _T("volt-amperes-reactive") },
   { 12, _T("kilovolt-amperes-reactive") },
   { 13, _T("megavolt-amperes-reactive") },
   { 14, _T("degrees-phase") },
   { 15, _T("power-factor") },
   { 16, _T("joules") },
   { 17, _T("kilojoules") },
   { 18, _T("watt-hours") },
   { 19, _T("kilowatt-hours") },
   { 20, _T("btus") },
   { 21, _T("therms") },
   { 22, _T("ton-hours") },
   { 23, _T("joules-per-kilogram-dry-air") },
   { 24, _T("btus-per-pound-dry-air") },
   { 25, _T("cycles-per-hour") },
   { 26, _T("cycles-per-minute") },
   { 27, _T("hertz") },
   { 28, _T("grams-of-water-per-kilogram-dry-air") },
   { 29, _T("percent-relative-humidity") },
   { 30, _T("millimeters") },
   { 31, _T("meters") },
   { 32, _T("inches") },
   { 33, _T("feet") },
   { 34, _T("watts-per-square-foot") },
   { 35, _T("watts-per-square-meter") },
   { 36, _T("lumens") },
   { 37, _T("luxes") },
   { 38, _T("foot-candles") },
   { 39, _T("kilograms") },
   { 40, _T("pounds-mass") },
   { 41, _T("tons") },
   { 42, _T("kilograms-per-second") },
   { 43, _T("kilograms-per-minute") },
   { 44, _T("kilograms-per-hour") },
   { 45, _T("pounds-mass-per-minute") },
   { 46, _T("pounds-mass-per-hour") },
   { 47, _T("watts") },
   { 48, _T("kilowatts") },
   { 49, _T("megawatts") },
   { 50, _T("btus-per-hour") },
   { 51, _T("horsepower") },
   { 52, _T("tons-refrigeration") },
   { 53, _T("pascals") },
   { 54, _T("kilopascals") },
   { 55, _T("bars") },
   { 56, _T("pounds-force-per-square-inch") },
   { 57, _T("centimeters-of-water") },
   { 58, _T("inches-of-water") },
   { 59, _T("millimeters-of-mercury") },
   { 60, _T("centimeters-of-mercury") },
   { 61, _T("inches-of-mercury") },
   { 62, _T("degrees-celsius") },
   { 63, _T("kelvin") },
   { 64, _T("degrees-fahrenheit") },
   { 65, _T("degree-days-celsius") },
   { 66, _T("degree-days-fahrenheit") },
   { 67, _T("years") },
   { 68, _T("months") },
   { 69, _T("weeks") },
   { 70, _T("days") },
   { 71, _T("hours") },
   { 72, _T("minutes") },
   { 73, _T("seconds") },
   { 74, _T("meters-per-second") },
   { 75, _T("kilometers-per-hour") },
   { 76, _T("feet-per-second") },
   { 77, _T("feet-per-minute") },
   { 78, _T("miles-per-hour") },
   { 79, _T("cubic-feet") },
   { 80, _T("cubic-meters") },
   { 81, _T("imperial-gallons") },
   { 82, _T("liters") },
   { 83, _T("us-gallons") },
   { 84, _T("cubic-feet-per-minute") },
   { 85, _T("cubic-meters-per-second") },
   { 86, _T("imperial-gallons-per-minute") },
   { 87, _T("liters-per-second") },
   { 88, _T("liters-per-minute") },
   { 89, _T("us-gallons-per-minute") },
   { 90, _T("degrees-angular") },
   { 91, _T("degrees-celsius-per-hour") },
   { 92, _T("degrees-celsius-per-minute") },
   { 93, _T("degrees-fahrenheit-per-hour") },
   { 94, _T("degrees-fahrenheit-per-minute") },
   { 95, _T("no-units") },
   { 96, _T("parts-per-million") },
   { 97, _T("parts-per-billion") },
   { 98, _T("percent") },
   { 99, _T("percent-per-second") },
   { 100, _T("per-minute") },
   { 101, _T("per-second") },
   { 102, _T("psi-per-degree-fahrenheit") },
   { 103, _T("radians") },
   { 104, _T("revolutions-per-minute") },
   { 105, _T("currency1") },
   { 106, _T("currency2") },
   { 107, _T("currency3") },
   { 108, _T("currency4") },
   { 109, _T("currency5") },
   { 110, _T("currency6") },
   { 111, _T("currency7") },
   { 112, _T("currency8") },
   { 113, _T("currency9") },
   { 114, _T("currency10") },
   { 115, _T("square-inches") },
   { 116, _T("square-centimeters") },
   { 117, _T("btus-per-pound") },
   { 118, _T("centimeters") },
   { 119, _T("pounds-mass-per-second") },
   { 120, _T("delta-degrees-fahrenheit") },
   { 121, _T("delta-kelvin") },
   { 122, _T("kiloohms") },
   { 123, _T("megaohms") },
   { 124, _T("millivolts") },
   { 125, _T("kilojoules-per-kilogram") },
   { 126, _T("megajoules") },
   { 127, _T("joules-per-kelvin") },
   { 128, _T("joules-per-kilogram-kelvin") },
   { 129, _T("kilohertz") },
   { 130, _T("megahertz") },
   { 131, _T("per-hour") },
   { 132, _T("milliwatts") },
   { 133, _T("hectopascals") },
   { 134, _T("millibars") },
   { 135, _T("cubic-meters-per-hour") },
   { 136, _T("liters-per-hour") },
   { 137, _T("kilowatt-hours-per-square-meter") },
   { 138, _T("kilowatt-hours-per-square-foot") },
   { 139, _T("megajoules-per-square-meter") },
   { 140, _T("megajoules-per-square-foot") },
   { 141, _T("watts-per-square-meter-per-kelvin") },
   { 142, _T("cubic-feet-per-second") },
   { 143, _T("percent-obscuration-per-foot") },
   { 144, _T("percent-obscuration-per-meter") },
   { 145, _T("milliohms") },
   { 146, _T("megawatt-hours") },
   { 147, _T("kilo-btus") },
   { 148, _T("mega-btus") },
   { 149, _T("kilojoules-per-kilogram-dry-air") },
   { 150, _T("megajoules-per-kilogram-dry-air") },
   { 151, _T("kilojoules-per-kelvin") },
   { 152, _T("megajoules-per-kelvin") },
   { 153, _T("newton") },
   { 154, _T("grams-per-second") },
   { 155, _T("grams-per-minute") },
   { 156, _T("tons-per-hour") },
   { 157, _T("kilo-btus-per-hour") },
   { 158, _T("hundredths-seconds") },
   { 159, _T("milliseconds") },
   { 160, _T("newton-meters") },
   { 161, _T("millimeters-per-second") },
   { 162, _T("millimeters-per-minute") },
   { 163, _T("meters-per-minute") },
   { 164, _T("meters-per-hour") },
   { 165, _T("cubic-meters-per-minute") },
   { 166, _T("meters-per-second-per-second") },
   { 167, _T("amperes-per-meter") },
   { 168, _T("amperes-per-square-meter") },
   { 169, _T("ampere-square-meters") },
   { 170, _T("farads") },
   { 171, _T("henrys") },
   { 172, _T("ohm-meters") },
   { 173, _T("siemens") },
   { 174, _T("siemens-per-meter") },
   { 175, _T("teslas") },
   { 176, _T("volts-per-kelvin") },
   { 177, _T("volts-per-meter") },
   { 178, _T("webers") },
   { 179, _T("candelas") },
   { 180, _T("candelas-per-square-meter") },
   { 181, _T("kelvin-per-hour") },
   { 182, _T("kelvin-per-minute") },
   { 183, _T("joule-seconds") },
   { 184, _T("radians-per-second") },
   { 185, _T("square-meters-per-newton") },
   { 186, _T("kilograms-per-cubic-meter") },
   { 187, _T("newton-seconds") },
   { 188, _T("newtons-per-meter") },
   { 189, _T("watts-per-meter-per-kelvin") },
   { 190, _T("microsiemens") },
   { 191, _T("cubic-feet-per-hour") },
   { 192, _T("us-gallons-per-hour") },
   { 193, _T("kilometers") },
   { 194, _T("micrometers") },
   { 195, _T("grams") },
   { 196, _T("milligrams") },
   { 197, _T("milliliters") },
   { 198, _T("milliliters-per-second") },
   { 199, _T("decibels") },
   { 200, _T("decibels-millivolt") },
   { 201, _T("decibels-volt") },
   { 202, _T("millisiemens") },
   { 203, _T("watt-hours-reactive") },
   { 204, _T("kilowatt-hours-reactive") },
   { 205, _T("megawatt-hours-reactive") },
   { 206, _T("millimeters-of-water") },
   { 207, _T("per-mille") },
   { 208, _T("grams-per-gram") },
   { 209, _T("kilograms-per-kilogram") },
   { 210, _T("grams-per-kilogram") },
   { 211, _T("milligrams-per-gram") },
   { 212, _T("milligrams-per-kilogram") },
   { 213, _T("grams-per-milliliter") },
   { 214, _T("grams-per-liter") },
   { 215, _T("milligrams-per-liter") },
   { 216, _T("micrograms-per-liter") },
   { 217, _T("grams-per-cubic-meter") },
   { 218, _T("milligrams-per-cubic-meter") },
   { 219, _T("micrograms-per-cubic-meter") },
   { 220, _T("nanograms-per-cubic-meter") },
   { 221, _T("grams-per-cubic-centimeter") },
   { 222, _T("becquerels") },
   { 223, _T("kilobecquerels") },
   { 224, _T("megabecquerels") },
   { 225, _T("gray") },
   { 226, _T("milligray") },
   { 227, _T("microgray") },
   { 228, _T("sieverts") },
   { 229, _T("millisieverts") },
   { 230, _T("microsieverts") },
   { 231, _T("microsieverts-per-hour") },
   { 232, _T("decibels-a") },
   { 233, _T("nephelometric-turbidity-unit") },
   { 234, _T("ph") },
   { 235, _T("grams-per-square-meter") },
   { 236, _T("minutes-per-kelvin") },
   { 237, _T("ohm-meter-squared-per-meter") },
   { 238, _T("ampere-seconds") },
   { 239, _T("volt-ampere-hours") },
   { 240, _T("kilovolt-ampere-hours") },
   { 241, _T("megavolt-ampere-hours") },
   { 242, _T("volt-ampere-hours-reactive") },
   { 243, _T("kilovolt-ampere-hours-reactive") },
   { 244, _T("megavolt-ampere-hours-reactive") },
   { 245, _T("volt-square-hours") },
   { 246, _T("ampere-square-hours") },
   { 247, _T("joules-per-hour") },
   { 248, _T("cubic-feet-per-day") },
   { 249, _T("cubic-meters-per-day") },
   { 250, _T("watt-hours-per-cubic-meter") },
   { 251, _T("joules-per-cubic-meter") },
   { 252, _T("mole-percent") },
   { 253, _T("pascal-seconds") },
   { 254, _T("million-standard-cubic-feet-per-minute") },
   { 47808, _T("standard-cubic-feet-per-day") },
   { 47809, _T("million-standard-cubic-feet-per-day") },
   { 47810, _T("thousand-cubic-feet-per-day") },
   { 47811, _T("thousand-standard-cubic-feet-per-day") },
   { 47812, _T("pounds-mass-per-day") },
   { 47814, _T("millirems") },
   { 47815, _T("millirems-per-hour") },
   { 47816, _T("degrees-lovibond") },
   { 47817, _T("alcohol-by-volume") },
   { 47818, _T("international-bittering-units") },
   { 47819, _T("european-bitterness-units") },
   { 47820, _T("degrees-plato") },
   { 47821, _T("specific-gravity") },
   { 47822, _T("european-brewing-convention") },
   { 47823, _T("per-day") },
   { 47824, _T("per-millisecond") },
   { 47825, _T("yards") },
   { 47826, _T("miles") },
   { 47827, _T("nautical-miles") },
   { 47830, _T("metric-tonnes") },
   { 47831, _T("short-tons") },
   { 47832, _T("long-tons") },
   { 47833, _T("grams-per-hour") },
   { 47834, _T("grams-per-day") },
   { 47835, _T("kilograms-per-day") },
   { 47836, _T("short-tons-per-second") },
   { 47837, _T("short-tons-per-minute") },
   { 47838, _T("short-tons-per-hour") },
   { 47839, _T("short-tons-per-day") },
   { 47840, _T("metric-tonnes-per-second") },
   { 47841, _T("metric-tonnes-per-minute") },
   { 47842, _T("metric-tonnes-per-hour") },
   { 47843, _T("metric-tonnes-per-day") },
   { 47844, _T("long-tons-per-second") },
   { 47845, _T("long-tons-per-minute") },
   { 47846, _T("long-tons-per-hour") },
   { 47847, _T("long-tons-per-day") },
   { 47848, _T("btus-per-second") },
   { 47849, _T("btus-per-minute") },
   { 47850, _T("btus-per-day") },
   { 47851, _T("kilo-btus-per-second") },
   { 47852, _T("kilo-btus-per-minute") },
   { 47853, _T("kilo-btus-per-day") },
   { 47854, _T("mega-btus-per-second") },
   { 47855, _T("mega-btus-per-minute") },
   { 47856, _T("mega-btus-per-hour") },
   { 47857, _T("mega-btus-per-day") },
   { 47858, _T("joules-per-second") },
   { 47859, _T("joules-per-minute") },
   { 47860, _T("joules-per-day") },
   { 47861, _T("kilojoules-per-second") },
   { 47862, _T("kilojoules-per-minute") },
   { 47863, _T("kilojoules-per-hour") },
   { 47864, _T("kilojoules-per-day") },
   { 47865, _T("megajoules-per-second") },
   { 47866, _T("megajoules-per-minute") },
   { 47867, _T("megajoules-per-hour") },
   { 47868, _T("megajoules-per-day") },
   { 47869, _T("degrees-celsius-per-day") },
   { 47871, _T("degrees-fahrenheit-per-day") },
   { 47872, _T("delta-degrees-celsius") },
   { 47873, _T("million-cubic-feet-per-minute") },
   { 47874, _T("million-cubic-feet-per-day") },
   { 47875, _T("imperial-gallons-per-second") },
   { 47878, _T("liters-per-day") },
   { 47879, _T("us-gallons-per-second") },
   { 47880, _T("us-gallons-per-day") },
   { 47881, _T("percent-per-minute") },
   { 47882, _T("percent-per-hour") },
   { 47883, _T("percent-per-day") },
   { 47884, _T("per-million") },
   { 47885, _T("per-billion") },
   { 47888, _T("micrograms-per-kilogram") },
   { 47889, _T("nanograms-per-kilogram") },
   { 47890, _T("milligrams-per-milliliter") },
   { 47891, _T("micrograms-per-milliliter") },
   { 47892, _T("nanograms-per-milliliter") },
   { 47893, _T("kilograms-per-liter") },
   { 47894, _T("nanograms-per-liter") },
   { 47895, _T("milligrams-per-cubic-centimeter") },
   { 47896, _T("micrograms-per-cubic-centimeter") },
   { 47897, _T("nanograms-per-cubic-centimeter") },
   { 47898, _T("btu-per-hour-per-watt") },
   { 47899, _T("btu-per-watt-hour-seasonal") },
   { 47900, _T("coefficient-of-performance") },
   { 47901, _T("coefficient-of-performance-seasonal") },
   { 47902, _T("kilowatt-per-ton-refrigeration") },
   { 47903, _T("lumens-per-watt") },
   { 47904, _T("pound-force-feet") },
   { 47905, _T("pound-force-inches") },
   { 47906, _T("ounce-force-inches") },
   { 47907, _T("pounds-force-per-square-inch-absolute") },
   { 47908, _T("pounds-force-per-square-inch-gauge") },
   { 47909, _T("microsiemens-per-centimeter") },
   { 47910, _T("millisiemens-per-centimeter") },
   { 47911, _T("millisiemens-per-meter") },
   { 47912, _T("millions-of-us-gallons") },
   { 47913, _T("millions-of-imperial-gallons") },
   { 47914, _T("milliliters-per-minute") },
   { 47915, _T("mils-per-year") },
   { 47916, _T("millimeters-per-year") },
   { 47917, _T("pulses-per-minute") },
   { 47918, _T("active-energy-pulse-value") },
   { 47919, _T("reactive-energy-pulse-value") },
   { 47920, _T("apparent-energy-pulse-value") },
   { 47921, _T("volt-squared-hour-pulse-value") },
   { 47922, _T("ampere-squared-hour-pulse-value") },
   { 47923, _T("cubic-meter-pulse-value") },
   { 47924, _T("gigawatts") },
   { 47929, _T("bits-per-second") },
   { 47930, _T("kilobits-per-second") },
   { 47931, _T("megabits-per-second") },
   { 47932, _T("gigabits-per-second") },
   { 47933, _T("bytes-per-second") },
   { 47934, _T("kilobytes-per-second") },
   { 47935, _T("megabytes-per-second") },
   { 47936, _T("gigabytes-per-second") },
   { 47937, _T("volume1") },
   { 47938, _T("volume2") },
   { 47939, _T("volume3") },
   { 47940, _T("volume4") },
   { 47941, _T("volume5") },
   { 47942, _T("volume6") },
   { 47943, _T("volume7") },
   { 47944, _T("volume8") },
   { 47945, _T("volume9") },
   { 47946, _T("volume10") },
   { 47947, _T("volumetric-flow1") },
   { 47948, _T("volumetric-flow2") },
   { 47949, _T("volumetric-flow3") },
   { 47950, _T("volumetric-flow4") },
   { 47951, _T("volumetric-flow5") },
   { 47952, _T("volumetric-flow6") },
   { 47953, _T("volumetric-flow7") },
   { 47954, _T("volumetric-flow8") },
   { 47955, _T("volumetric-flow9") },
   { 47956, _T("volumetric-flow10") },
   { 47958, _T("site-unit1") },
   { 47959, _T("site-unit2") },
   { 47960, _T("site-unit3") },
   { 47961, _T("site-unit4") },
   { 47962, _T("site-unit5") },
   { 47963, _T("site-unit6") },
   { 47964, _T("site-unit7") },
   { 47965, _T("site-unit8") },
   { 47966, _T("site-unit9") },
   { 47967, _T("site-unit10") },
   { 47968, _T("particles-per-cubic-foot") },
   { 47969, _T("particles-per-cubic-meter") },
   { 47970, _T("picocuries-per-liter") },
   { 47971, _T("becquerels-per-cubic-meter") },
   { 47972, _T("grains-of-water-per-pound-dry-air") },
   { 47973, _T("degree-hours-celsius") },
   { 47974, _T("degree-hours-fahrenheit") },
   { 47975, _T("degree-minutes-celsius") },
   { 47976, _T("degree-minutes-fahrenheit") },
   { 47977, _T("degree-seconds-celsius") },
   { 47978, _T("degree-seconds-fahrenheit") },
   { 47979, _T("microseconds") },
   { 47980, _T("nanoseconds") },
   { 47981, _T("picoseconds") },
   { 0, nullptr }
};

/**
 * Client status names
 */
static CodeLookupElement s_statusNames[] =
{
   { static_cast<int32_t>(BACnetStatus::SUCCESS), _T("success") },
   { static_cast<int32_t>(BACnetStatus::TIMEOUT), _T("timeout") },
   { static_cast<int32_t>(BACnetStatus::DEVICE_ERROR), _T("error") },
   { static_cast<int32_t>(BACnetStatus::REJECT), _T("reject") },
   { static_cast<int32_t>(BACnetStatus::ABORT), _T("abort") },
   { static_cast<int32_t>(BACnetStatus::COMM_FAILURE), _T("communication failure") },
   { static_cast<int32_t>(BACnetStatus::MALFORMED_RESPONSE), _T("malformed response") },
   { static_cast<int32_t>(BACnetStatus::INVALID_ARGUMENT), _T("invalid argument") },
   { 0, nullptr }
};

/**
 * Get object type name (nullptr if not a known standard type)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeName(uint32_t type)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (s_objectTypes[i].type == type)
         return s_objectTypes[i].name;
   return nullptr;
}

/**
 * Get object type abbreviation (nullptr if not a known standard type)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetObjectTypeAbbreviation(uint32_t type)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (s_objectTypes[i].type == type)
         return s_objectTypes[i].abbreviation;
   return nullptr;
}

/**
 * Parse decimal number that must span whole text. Returns -1 on error.
 */
static int64_t ParseNumber(const TCHAR *text, uint64_t maxValue)
{
   if ((*text < _T('0')) || (*text > _T('9')))
      return -1;
   TCHAR *eptr;
   uint64_t v = _tcstoull(text, &eptr, 10);
   if ((*eptr != 0) || (v > maxValue))
      return -1;
   return static_cast<int64_t>(v);
}

/**
 * Get object type from name, abbreviation or number. Returns -1 if text is not valid.
 */
int32_t LIBNXBACNET_EXPORTABLE BACnetObjectTypeFromText(const TCHAR *text)
{
   for(int i = 0; s_objectTypes[i].name != nullptr; i++)
      if (!_tcsicmp(s_objectTypes[i].abbreviation, text) || !_tcsicmp(s_objectTypes[i].name, text))
         return s_objectTypes[i].type;
   return static_cast<int32_t>(ParseNumber(text, BACNET_OBJECT_MAX));
}

/**
 * Get property name (nullptr if not known)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetPropertyName(uint32_t property)
{
   return CodeToText(static_cast<int32_t>(property), s_propertyNames, nullptr);
}

/**
 * Get property identifier from name or number. Returns -1 if text is not valid.
 */
int64_t LIBNXBACNET_EXPORTABLE BACnetPropertyFromText(const TCHAR *text)
{
   int code = CodeFromText(text, s_propertyNames, -1);
   if (code != -1)
      return code;
   return ParseNumber(text, 4194303);   // property identifier is 22 bit value
}

/**
 * Get error class name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorClassName(uint32_t errorClass)
{
   return CodeToText(static_cast<int32_t>(errorClass), s_errorClassNames, _T("unknown"));
}

/**
 * Get error code name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetErrorCodeName(uint32_t errorCode)
{
   return CodeToText(static_cast<int32_t>(errorCode), s_errorCodeNames, _T("unknown"));
}

/**
 * Get reject reason name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetRejectReasonName(uint8_t reason)
{
   return CodeToText(reason, s_rejectReasonNames, _T("unknown"));
}

/**
 * Get abort reason name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetAbortReasonName(uint8_t reason)
{
   return CodeToText(reason, s_abortReasonNames, _T("unknown"));
}

/**
 * Get system status name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSystemStatusName(int32_t status)
{
   return CodeToText(status, s_systemStatusNames, _T("unknown"));
}

/**
 * Get segmentation support name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetSegmentationName(int32_t segmentation)
{
   return CodeToText(segmentation, s_segmentationNames, _T("unknown"));
}

/**
 * Get client status name
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetStatusName(BACnetStatus status)
{
   return CodeToText(static_cast<int32_t>(status), s_statusNames, _T("unknown"));
}

/**
 * Get engineering units name (nullptr if not known)
 */
const TCHAR LIBNXBACNET_EXPORTABLE *BACnetEngineeringUnitsName(int32_t units)
{
   return CodeToText(units, s_unitsNames, nullptr);
}

/**
 * Convert max APDU length code to length in octets
 */
uint32_t LIBNXBACNET_EXPORTABLE BACnetDecodeMaxApdu(uint8_t code)
{
   static const uint32_t lengths[] = { 50, 128, 206, 480, 1024, 1476 };
   return (code < 6) ? lengths[code] : 1476;
}

/**
 * Text form of operation result
 */
String BACnetResult::toString() const
{
   StringBuffer sb(BACnetStatusName(status));
   switch(status)
   {
      case BACnetStatus::DEVICE_ERROR:
         sb.append(_T(" ("));
         sb.append(BACnetErrorClassName(errorClass));
         sb.append(_T(": "));
         sb.append(BACnetErrorCodeName(errorCode));
         sb.append(_T(" ["));
         sb.append(errorClass);
         sb.append(_T(':'));
         sb.append(errorCode);
         sb.append(_T("])"));
         break;
      case BACnetStatus::REJECT:
         sb.append(_T(" ("));
         sb.append(BACnetRejectReasonName(reason));
         sb.append(_T(')'));
         break;
      case BACnetStatus::ABORT:
         sb.append(_T(" ("));
         sb.append(BACnetAbortReasonName(reason));
         sb.append(_T(')'));
         break;
      default:
         break;
   }
   return sb;
}

/**
 * Text form of object identifier (abbreviation or type number, colon, instance)
 */
String BACnetObjectId::toString() const
{
   StringBuffer sb;
   const TCHAR *abbreviation = BACnetObjectTypeAbbreviation(type);
   if (abbreviation != nullptr)
      sb.append(abbreviation);
   else
      sb.append(static_cast<uint32_t>(type));
   sb.append(_T(':'));
   sb.append(instance);
   return sb;
}

/**
 * Set remote network and MAC address
 */
void BACnetAddress::setRemote(uint16_t _network, const uint8_t *_mac, size_t _macLength)
{
   network = _network;
   macLength = static_cast<uint8_t>(std::min(_macLength, static_cast<size_t>(BACNET_MAX_MAC_LENGTH)));
   memcpy(mac, _mac, macLength);
}

/**
 * Text form of address: ip:port, followed by /network:mac for routed devices
 */
String BACnetAddress::toString() const
{
   StringBuffer sb;
   TCHAR buffer[64];
   sb.append(ip.toString(buffer));
   sb.append(_T(':'));
   sb.append(static_cast<uint32_t>(port));
   if (network != 0)
   {
      sb.append(_T('/'));
      sb.append(static_cast<uint32_t>(network));
      if (macLength > 0)
      {
         sb.append(_T(':'));
         sb.appendAsHexString(mac, macLength);
      }
   }
   return sb;
}

/**
 * Parse property reference in form [device:]object-type:instance[.property][[index]]
 */
bool LIBNXBACNET_EXPORTABLE BACnetParsePropertyReference(const TCHAR *text, uint32_t *device, BACnetObjectId *object, uint32_t *property, uint32_t *index)
{
   TCHAR buffer[256];
   _tcslcpy(buffer, text, 256);
   Trim(buffer);

   // Array index
   *index = BACNET_NO_INDEX;
   TCHAR *p = _tcschr(buffer, _T('['));
   if (p != nullptr)
   {
      TCHAR *end = _tcschr(p, _T(']'));
      if ((end == nullptr) || (end[1] != 0))
         return false;
      *end = 0;
      int64_t n = ParseNumber(p + 1, 0xFFFFFFFE);
      if (n < 0)
         return false;
      *index = static_cast<uint32_t>(n);
      *p = 0;
   }

   // Property
   *property = BACNET_PROP_PRESENT_VALUE;
   p = _tcschr(buffer, _T('.'));
   if (p != nullptr)
   {
      *p = 0;
      int64_t n = BACnetPropertyFromText(p + 1);
      if (n < 0)
         return false;
      *property = static_cast<uint32_t>(n);
   }

   // Device, object type and instance
   TCHAR *parts[3];
   int count = 0;
   parts[count++] = buffer;
   for(p = buffer; *p != 0; p++)
   {
      if (*p == _T(':'))
      {
         if (count == 3)
            return false;
         *p = 0;
         parts[count++] = p + 1;
      }
   }
   if (count < 2)
      return false;

   int typeIndex = 0;
   if (count == 3)
   {
      if (device == nullptr)
         return false;
      int64_t n = ParseNumber(parts[0], BACNET_WILDCARD_INSTANCE);
      if (n < 0)
         return false;
      *device = static_cast<uint32_t>(n);
      typeIndex = 1;
   }

   int32_t type = BACnetObjectTypeFromText(parts[typeIndex]);
   if (type < 0)
      return false;
   int64_t instance = ParseNumber(parts[typeIndex + 1], BACNET_WILDCARD_INSTANCE);
   if (instance < 0)
      return false;
   object->type = static_cast<uint16_t>(type);
   object->instance = static_cast<uint32_t>(instance);
   return true;
}

#ifdef _WIN32

/**
 * DLL entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
   if (dwReason == DLL_PROCESS_ATTACH)
      DisableThreadLibraryCalls(hInstance);
   return TRUE;
}

#endif   /* _WIN32 */
