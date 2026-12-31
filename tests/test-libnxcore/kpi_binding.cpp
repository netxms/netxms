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
** File: kpi_binding.cpp
**
** Unit tests for KPI binding resolution. Series classification is checked against the "classification" section of
** kpidirect_vectors.json, generated from the normative reference implementation (tests/test-kpidirect/kpidirect_ref.py).
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Classify series bound to slot with given tag
 */
static BindingReason Classify(const wchar_t *tag, const wchar_t *unit, int deltaCalculation, int origin, SeriesKind *kind, double *unitFactor)
{
   const SlotDefinition *slot = FindSlotDefinition(tag);
   AssertNotNull(slot);
   return ClassifySeries(*slot, unit, deltaCalculation, origin, kind, unitFactor);
}

/**
 * Test series classification. Vectors file is taken from given path, or from kpidirect-test/kpidirect_vectors.json
 * under the NetXMS share directory (where the build installs it) if path is null.
 */
void TestSeriesClassification(const char *vectorsFile)
{
   StartTest(_T("KPI series classification - reference vectors"));

   char path[MAX_PATH];
   if (vectorsFile != nullptr)
   {
      strlcpy(path, vectorsFile, MAX_PATH);
   }
   else
   {
      wchar_t shared[MAX_PATH];
      GetNetXMSDirectory(nxDirShare, shared);
      wcslcat(shared, FS_PATH_SEPARATOR L"kpidirect-test" FS_PATH_SEPARATOR L"kpidirect_vectors.json", MAX_PATH);
      wchar_to_mb(shared, -1, path, MAX_PATH);
   }
   json_error_t error;
   json_t *root = json_load_file(path, 0, &error);
   AssertNotNullEx(root, L"Cannot load kpidirect_vectors.json");

   json_t *entries = json_object_get(root, "classification");
   AssertTrue(json_array_size(entries) > 0);

   size_t i;
   json_t *entry;
   json_array_foreach(entries, i, entry)
   {
      const char *deltaMode = json_object_get_string_utf8(entry, "deltaMode", "");
      int deltaCalculation = -1;
      if (!strcmp(deltaMode, "ORIGINAL"))
         deltaCalculation = DCM_ORIGINAL_VALUE;
      else if (!strcmp(deltaMode, "SIMPLE"))
         deltaCalculation = DCM_SIMPLE;
      else if (!strcmp(deltaMode, "AVERAGE_PER_SECOND"))
         deltaCalculation = DCM_AVERAGE_PER_SECOND;
      else if (!strcmp(deltaMode, "AVERAGE_PER_MINUTE"))
         deltaCalculation = DCM_AVERAGE_PER_MINUTE;
      else
         AssertTrueEx(false, L"Unknown delta mode in classification vector");

      const char *originName = json_object_get_string_utf8(entry, "origin", "");
      AssertTrue(!strcmp(originName, "POLLED") || !strcmp(originName, "COMPUTED"));
      int origin = !strcmp(originName, "COMPUTED") ? DS_COMPUTED : DS_NATIVE_AGENT;

      wchar_t *tag = json_object_get_string_t(entry, "slot", L"");
      wchar_t *unit = json_object_get_string_t(entry, "unit", L"");
      const SlotDefinition *slot = FindSlotDefinition(tag);
      AssertNotNull(slot);

      SeriesKind kind = SeriesKind::RATE;
      double unitFactor = -1;
      BindingReason reason = ClassifySeries(*slot, unit, deltaCalculation, origin, &kind, &unitFactor);
      MemFree(tag);
      MemFree(unit);

      const char *exclusion = json_object_get_string_utf8(entry, "exclusion", nullptr);
      if (exclusion != nullptr)
      {
         AssertEquals(BindingReasonName(reason), exclusion);
      }
      else
      {
         AssertEquals(BindingReasonName(reason), "NONE");
         const char *kindName = (kind == SeriesKind::RATE) ? "RATE" : ((kind == SeriesKind::COUNTER) ? "COUNTER" : "INTERVAL");
         AssertEquals(kindName, json_object_get_string_utf8(entry, "kind", ""));
         AssertTrue(fabs(unitFactor - json_real_value(json_object_get(entry, "unitFactor"))) < 1e-12);
      }
   }
   json_decref(root);

   EndTest();

   StartTest(_T("KPI series classification - units"));

   SeriesKind kind;
   double factor;
   AssertTrue(Classify(L"eed.eit", L"GWh", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::COUNTER);
   AssertTrue(factor == 1000000);
   AssertTrue(Classify(L"eed.eit", L"Wh", DCM_SIMPLE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::INTERVAL);
   AssertTrue(factor == 0.001);
   AssertTrue(Classify(L"eed.eit", L"\tMW\n", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::RATE);
   AssertTrue(factor == 1000);
   AssertTrue(Classify(L"eed.win", L"m\x00B3", DCM_ORIGINAL_VALUE, DS_MODBUS, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::COUNTER);
   AssertTrue(factor == 1);
   AssertTrue(Classify(L"eed.win", L"m\x00B3/h", DCM_ORIGINAL_VALUE, DS_MODBUS, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::RATE);
   AssertTrue(Classify(L"eed.win", L"l/s", DCM_ORIGINAL_VALUE, DS_MODBUS, &kind, &factor) == BindingReason::NONE);
   AssertTrue(factor == 3.6);
   AssertTrue(Classify(L"eed.win", L"l/h", DCM_ORIGINAL_VALUE, DS_MODBUS, &kind, &factor) == BindingReason::NONE);
   AssertTrue(factor == 0.001);

   AssertTrue(Classify(L"eed.eit", nullptr, DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NO_UNIT);
   AssertTrue(Classify(L"eed.eit", L"   ", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NO_UNIT);
   AssertTrue(Classify(L"eed.eit", L"KWH", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNKNOWN_UNIT);
   AssertTrue(Classify(L"eed.eit", L"k Wh", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNKNOWN_UNIT);
   AssertTrue(Classify(L"eed.eit", L"kWh/h", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNKNOWN_UNIT);
   AssertTrue(Classify(L"eed.eit", L"MVA", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::APPARENT_POWER);
   AssertTrue(Classify(L"eed.eit", L"var", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::REACTIVE_POWER);
   AssertTrue(Classify(L"eed.win", L"%", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NOT_A_FLOW_QUANTITY);

   EndTest();

   StartTest(_T("KPI series classification - slot quantity and order of checks"));

   // Power slot takes power only
   AssertTrue(Classify(L"power.feed", L"W", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::RATE);
   AssertTrue(factor == 0.001);
   AssertTrue(Classify(L"power.feed", L"kWh", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"power.feed", L"kW", DCM_AVERAGE_PER_SECOND, DS_SNMP_AGENT, &kind, &factor) == BindingReason::RATE_WITH_DELTA);
   AssertTrue(Classify(L"cooling.energy", L"kW", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(Classify(L"eed.eit", L"L/min", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"eed.win", L"kW", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"eed.eit", L"MWh", DCM_AVERAGE_PER_MINUTE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::AVERAGE_DELTA_ON_QUANTITY);

   // Temperature and humidity are taken in canonical unit only
   AssertTrue(Classify(L"env.temp.outdoor", L" \x00B0" L"C", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::RATE);
   AssertTrue(factor == 1);
   AssertTrue(Classify(L"env.temp.outdoor", L"\x00B0" L"F", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"env.temp.outdoor", L"%", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"env.temp.outdoor", L"kW", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"env.temp.outdoor", L"\x00B0" L"C", DCM_SIMPLE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::RATE_WITH_DELTA);
   AssertTrue(Classify(L"env.temp.outdoor", L"", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NO_UNIT);
   AssertTrue(Classify(L"env.humidity.outdoor", L"%", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(kind == SeriesKind::RATE);
   AssertTrue(Classify(L"env.humidity.outdoor", L"\x00B0" L"C", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);
   AssertTrue(Classify(L"eed.eit", L"\x00B0" L"C", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNKNOWN_UNIT);
   AssertTrue(Classify(L"power.out", L"%", DCM_ORIGINAL_VALUE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::NOT_A_FLOW_QUANTITY);

   // First matching reason is reported
   AssertTrue(Classify(L"eed.eit", L"", DCM_SIMPLE, DS_COMPUTED, &kind, &factor) == BindingReason::COMPUTED_ORIGIN);
   AssertTrue(Classify(L"eed.win", L"kVA", DCM_SIMPLE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::APPARENT_POWER);
   AssertTrue(Classify(L"eed.win", L"kW", DCM_SIMPLE, DS_SNMP_AGENT, &kind, &factor) == BindingReason::UNIT_SLOT_MISMATCH);

   // Push and OTLP origins are classified as any other
   AssertTrue(Classify(L"eed.eit", L"kWh", DCM_ORIGINAL_VALUE, DS_PUSH_AGENT, &kind, &factor) == BindingReason::NONE);
   AssertTrue(Classify(L"eed.eit", L"kWh", DCM_ORIGINAL_VALUE, DS_OTLP, &kind, &factor) == BindingReason::NONE);

   EndTest();
}
