/*
** NetXMS ENTSO-E Transparency Platform subagent
** Copyright (C) 2026 Raden Solutions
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
** File: zone.cpp
** Configured bidding zone with cached state and poll orchestration.
**
**/

#include "entsoe.h"
#include <math.h>

#define FORECAST_HORIZON_SEC   (48 * 3600)

/**
 * Convert an ASCII string to TCHAR (used for codes/names known to be ASCII).
 */
static inline void AsciiToTchar(const char *src, TCHAR *dst, size_t size)
{
#ifdef UNICODE
   size_t i = 0;
   for(; (src[i] != 0) && (i < size - 1); i++)
      dst[i] = static_cast<TCHAR>(static_cast<unsigned char>(src[i]));
   dst[i] = 0;
#else
   strlcpy(dst, src, size);
#endif
}

/**
 * Format a time as ENTSO-E period boundary (yyyyMMddHHmm, UTC).
 */
static void FormatPeriod(time_t t, char *buffer)
{
   struct tm tmbuf;
#ifdef _WIN32
   gmtime_s(&tmbuf, &t);
#else
   gmtime_r(&t, &tmbuf);
#endif
   snprintf(buffer, 16, "%04d%02d%02d%02d%02d",
      tmbuf.tm_year + 1900, tmbuf.tm_mon + 1, tmbuf.tm_mday, tmbuf.tm_hour, tmbuf.tm_min);
}

/**
 * Constructor
 */
EntsoeZone::EntsoeZone(const TCHAR *name, const char *eic) : m_borders(8, 8)
{
   _tcslcpy(m_name, name, MAX_ZONE_NAME);
   strlcpy(m_eic, eic, MAX_EIC_LEN);
   m_generation = nullptr;
   m_forecast = nullptr;
   m_flows = nullptr;
}

/**
 * Destructor
 */
EntsoeZone::~EntsoeZone()
{
   delete m_generation;
   delete m_forecast;
   delete m_flows;
}

/**
 * Add a cross-border neighbour.
 */
void EntsoeZone::addBorder(const char *name, const char *eic)
{
   Border b;
   strlcpy(b.name, name, MAX_ZONE_NAME);
   strlcpy(b.eic, eic, MAX_EIC_LEN);
   m_borders.add(&b);
}

/**
 * Add flows over one border to the snapshot. Returns false if flow in any direction
 * could not be read: sum of flows would not be net import of the zone, so the
 * snapshot cannot be used. Absence of data is valid for one direction and counts
 * as no flow; a border without data in both directions is not added.
 */
bool FlowSnapshot::addBorder(const char *neighbour, const FlowReading& importFlow, const FlowReading& exportFlow)
{
   if ((importFlow.status == DocumentStatus::FAILURE) || (exportFlow.status == DocumentStatus::FAILURE))
      return false;
   if ((importFlow.status == DocumentStatus::EMPTY) && (exportFlow.status == DocumentStatus::EMPTY))
      return true;

   FlowValue fv;
   strlcpy(fv.neighbour, neighbour, MAX_ZONE_NAME);
   fv.importMW = (importFlow.status == DocumentStatus::HAS_DATA) ? importFlow.mw : 0;
   fv.exportMW = (exportFlow.status == DocumentStatus::HAS_DATA) ? exportFlow.mw : 0;
   fv.netMW = fv.importMW - fv.exportMW;
   flows.add(&fv);
   netImportMW += fv.netMW;

   if ((importFlow.status == DocumentStatus::HAS_DATA) && ((intervalTime == 0) || (importFlow.intervalTime < intervalTime)))
      intervalTime = importFlow.intervalTime;
   if ((exportFlow.status == DocumentStatus::HAS_DATA) && ((intervalTime == 0) || (exportFlow.intervalTime < intervalTime)))
      intervalTime = exportFlow.intervalTime;
   return true;
}

/**
 * Read cross-border physical flow (A11) in one direction.
 */
static FlowReading ReadFlow(EntsoeClient& client, const char *inDomain, const char *outDomain, const char *periodStart, const char *periodEnd, time_t now)
{
   char query[512];
   snprintf(query, sizeof(query), "documentType=A11&in_Domain=%s&out_Domain=%s&periodStart=%s&periodEnd=%s", inDomain, outDomain, periodStart, periodEnd);
   ByteStream response(8192);
   response.setAllocationStep(8192);
   if (client.get(query, &response))
      return ParseLatestFlow(reinterpret_cast<const char*>(response.buffer()), response.size() - 1, now);

   FlowReading reading;
   reading.status = DocumentStatus::FAILURE;
   reading.mw = 0;
   reading.intervalTime = 0;
   return reading;
}

/**
 * Poll all ENTSO-E data for this zone and update cached state. Generation, forecast
 * and cross-border flows are updated independently, and each of them is replaced only
 * by a complete new data set: if it cannot be read, the previous one is left in place
 * and its age grows.
 */
void EntsoeZone::poll(EntsoeClient& client, const EmissionFactorSet& factors, uint32_t lookback)
{
   time_t now = time(nullptr);
   char periodStart[16], periodEnd[16];
   FormatPeriod(now - lookback, periodStart);
   FormatPeriod(now, periodEnd);

   char query[512];

   // Actual generation per production type (A75 / A16 Realised)
   {
      snprintf(query, sizeof(query),
         "documentType=A75&processType=A16&in_Domain=%s&periodStart=%s&periodEnd=%s",
         m_eic, periodStart, periodEnd);
      ByteStream response(32768);
      response.setAllocationStep(32768);
      if (client.get(query, &response))
      {
         GenerationSnapshot *g = ParseGenerationDocument(
            reinterpret_cast<const char*>(response.buffer()), response.size() - 1, factors, now);
         if (g != nullptr)
         {
            m_lock.lock();
            delete m_generation;
            m_generation = g;
            m_lock.unlock();
            nxlog_debug_tag(DEBUG_TAG, 6, _T("Zone %s: generation updated, CI=%.1f gCO2/kWh, renewable=%.1f%%, data age %d seconds"),
               m_name, g->carbonIntensity, g->renewableShare, static_cast<int>(now - g->intervalTime));
         }
      }
   }

   // Wind/solar forecast (A69) + load forecast (A65) merged into one curve. A zone can
   // have no data for one of them, but both requests have to be completed.
   {
      char fStart[16], fEnd[16];
      FormatPeriod(now, fStart);
      FormatPeriod(now + FORECAST_HORIZON_SEC, fEnd);
      StructArray<ForecastInterval> intervals(512, 512);
      DocumentStatus windSolarStatus = DocumentStatus::FAILURE, loadStatus = DocumentStatus::FAILURE;

      snprintf(query, sizeof(query),
         "documentType=A69&processType=A01&in_Domain=%s&periodStart=%s&periodEnd=%s",
         m_eic, fStart, fEnd);
      ByteStream wsResponse(16384);
      wsResponse.setAllocationStep(16384);
      if (client.get(query, &wsResponse))
         windSolarStatus = ParseForecastDocument(reinterpret_cast<const char*>(wsResponse.buffer()), wsResponse.size() - 1, FORECAST_WINDSOLAR, &intervals);

      snprintf(query, sizeof(query),
         "documentType=A65&processType=A01&outBiddingZone_Domain=%s&periodStart=%s&periodEnd=%s",
         m_eic, fStart, fEnd);
      ByteStream loadResponse(16384);
      loadResponse.setAllocationStep(16384);
      if (client.get(query, &loadResponse))
         loadStatus = ParseForecastDocument(reinterpret_cast<const char*>(loadResponse.buffer()), loadResponse.size() - 1, FORECAST_LOAD, &intervals);

      if ((windSolarStatus != DocumentStatus::FAILURE) && (loadStatus != DocumentStatus::FAILURE) && !intervals.isEmpty())
      {
         ForecastCurve *curve = new ForecastCurve();
         curve->retrievalTime = now;
         BuildForecastCurve(intervals, curve);
         m_lock.lock();
         delete m_forecast;
         m_forecast = curve;
         m_lock.unlock();
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Zone %s: forecast updated, %d points"), m_name, curve->points.size());
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Zone %s: forecast not updated"), m_name);
      }
   }

   // Cross-border physical flows (A11), both directions per border
   if (m_borders.size() > 0)
   {
      FlowSnapshot *flows = new FlowSnapshot();
      bool complete = true;
      for(int i = 0; i < m_borders.size(); i++)
      {
         Border *b = m_borders.get(i);
         FlowReading importFlow = ReadFlow(client, m_eic, b->eic, periodStart, periodEnd, now);    // in_Domain=this, out_Domain=neighbour
         FlowReading exportFlow = ReadFlow(client, b->eic, m_eic, periodStart, periodEnd, now);    // in_Domain=neighbour, out_Domain=this
         if (!flows->addBorder(b->name, importFlow, exportFlow))
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("Zone %s: cross-border flows not updated (cannot read flow for border with %hs)"), m_name, b->name);
            complete = false;
            break;
         }
      }
      if (complete && !flows->flows.isEmpty())
      {
         m_lock.lock();
         delete m_flows;
         m_flows = flows;
         m_lock.unlock();
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Zone %s: cross-border flows updated, net import %.1f MW, data age %d seconds"),
            m_name, flows->netImportMW, static_cast<int>(now - flows->intervalTime));
      }
      else
      {
         delete flows;
      }
   }
}

/**
 * Accessors
 */
bool EntsoeZone::getCarbonIntensity(double *value) const
{
   LockGuard lockGuard(m_lock);
   if ((m_generation == nullptr) || isnan(m_generation->carbonIntensity))
      return false;
   *value = m_generation->carbonIntensity;
   return true;
}

bool EntsoeZone::getShare(bool lowCarbon, double *value) const
{
   LockGuard lockGuard(m_lock);
   if ((m_generation == nullptr) || isnan(m_generation->renewableShare))
      return false;
   *value = lowCarbon ? m_generation->lowCarbonShare : m_generation->renewableShare;
   return true;
}

bool EntsoeZone::getTotalGeneration(double *value) const
{
   LockGuard lockGuard(m_lock);
   if (m_generation == nullptr)
      return false;
   *value = m_generation->totalMW;
   return true;
}

bool EntsoeZone::getGenerationByType(const char *psrType, double *value) const
{
   LockGuard lockGuard(m_lock);
   if (m_generation == nullptr)
      return false;
   for(int i = 0; i < m_generation->byType.size(); i++)
   {
      if (!stricmp(m_generation->byType.get(i)->psrType, psrType))
      {
         *value = m_generation->byType.get(i)->mw;
         return true;
      }
   }
   *value = 0;
   return true;
}

bool EntsoeZone::getNetImport(double *value) const
{
   LockGuard lockGuard(m_lock);
   if (m_flows == nullptr)
      return false;
   *value = m_flows->netImportMW;
   return true;
}

bool EntsoeZone::getGenerationDataAge(int64_t *seconds) const
{
   LockGuard lockGuard(m_lock);
   if (m_generation == nullptr)
      return false;
   *seconds = static_cast<int64_t>(time(nullptr) - m_generation->intervalTime);
   return true;
}

bool EntsoeZone::getFlowDataAge(int64_t *seconds) const
{
   LockGuard lockGuard(m_lock);
   if (m_flows == nullptr)
      return false;
   *seconds = static_cast<int64_t>(time(nullptr) - m_flows->intervalTime);
   return true;
}

bool EntsoeZone::getForecastAge(int64_t *seconds) const
{
   LockGuard lockGuard(m_lock);
   if (m_forecast == nullptr)
      return false;
   *seconds = static_cast<int64_t>(time(nullptr) - m_forecast->retrievalTime);
   return true;
}

bool EntsoeZone::fillGenerationTable(Table *table) const
{
   table->addColumn(_T("CODE"), DCI_DT_STRING, _T("Code"), true);
   table->addColumn(_T("NAME"), DCI_DT_STRING, _T("Production type"));
   table->addColumn(_T("CATEGORY"), DCI_DT_STRING, _T("Category"));
   table->addColumn(_T("MW"), DCI_DT_FLOAT, _T("Generation (MW)"));
   table->addColumn(_T("SHARE"), DCI_DT_FLOAT, _T("Share (%)"));

   LockGuard lockGuard(m_lock);
   if (m_generation == nullptr)
      return false;

   double total = m_generation->totalMW;
   for(int i = 0; i < m_generation->byType.size(); i++)
   {
      GenerationValue *g = m_generation->byType.get(i);
      TCHAR code[MAX_PSR_TYPE];
      AsciiToTchar(g->psrType, code, MAX_PSR_TYPE);
      table->addRow();
      table->set(0, code);
      table->set(1, PsrTypeFriendlyName(g->psrType));
      table->set(2, CategoryName(g->category));
      table->set(3, g->mw);
      if (total > 0)
         table->set(4, (g->category != GenCategory::STORAGE) ? g->mw / total * 100.0 : 0.0);
   }
   return true;
}

bool EntsoeZone::fillFlowsTable(Table *table) const
{
   table->addColumn(_T("NEIGHBOUR"), DCI_DT_STRING, _T("Neighbour"), true);
   table->addColumn(_T("IMPORT"), DCI_DT_FLOAT, _T("Import (MW)"));
   table->addColumn(_T("EXPORT"), DCI_DT_FLOAT, _T("Export (MW)"));
   table->addColumn(_T("NET"), DCI_DT_FLOAT, _T("Net import (MW)"));

   LockGuard lockGuard(m_lock);
   if (m_flows == nullptr)
      return false;

   for(int i = 0; i < m_flows->flows.size(); i++)
   {
      FlowValue *fv = m_flows->flows.get(i);
      TCHAR neighbour[MAX_ZONE_NAME];
      AsciiToTchar(fv->neighbour, neighbour, MAX_ZONE_NAME);
      table->addRow();
      table->set(0, neighbour);
      table->set(1, fv->importMW);
      table->set(2, fv->exportMW);
      table->set(3, fv->netMW);
   }
   return true;
}

bool EntsoeZone::fillForecastTable(Table *table) const
{
   table->addColumn(_T("TIME"), DCI_DT_INT64, _T("Target time (UTC)"), true);
   table->addColumn(_T("WIND"), DCI_DT_FLOAT, _T("Wind (MW)"));
   table->addColumn(_T("SOLAR"), DCI_DT_FLOAT, _T("Solar (MW)"));
   table->addColumn(_T("LOAD"), DCI_DT_FLOAT, _T("Load (MW)"));

   LockGuard lockGuard(m_lock);
   if (m_forecast == nullptr)
      return false;

   for(int i = 0; i < m_forecast->points.size(); i++)
   {
      ForecastPoint *p = m_forecast->points.get(i);
      table->addRow();
      table->set(0, static_cast<int64_t>(p->targetTime));
      if (!isnan(p->windMW))
         table->set(1, p->windMW);
      if (!isnan(p->solarMW))
         table->set(2, p->solarMW);
      if (!isnan(p->loadMW))
         table->set(3, p->loadMW);
   }
   return true;
}

void EntsoeZone::fillGenerationTypes(StringList *list) const
{
   LockGuard lockGuard(m_lock);
   if (m_generation == nullptr)
      return;
   for(int i = 0; i < m_generation->byType.size(); i++)
   {
      TCHAR code[MAX_PSR_TYPE];
      AsciiToTchar(m_generation->byType.get(i)->psrType, code, MAX_PSR_TYPE);
      list->add(code);
   }
}
