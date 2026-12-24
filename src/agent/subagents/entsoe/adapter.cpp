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
** File: adapter.cpp
** ENTSO-E API client and document parsing (the only ENTSO-E-aware code).
**
**/

#include "entsoe.h"
#include <netxms-version.h>
#include <nxlibcurl.h>
#include <pugixml.h>
#include <math.h>
#include <limits.h>
#include <algorithm>

/**
 * Time for which requests are suspended after HTTP 429 reply without Retry-After header
 * (ENTSO-E blocks a token that exceeds the request limit for 10 minutes).
 */
#define DEFAULT_SUSPEND_TIME     600
#define MAX_SUSPEND_TIME         3600

/**
 * Maximum number of intervals taken from one period of a forecast document
 * (one month at 15 minute resolution).
 */
#define MAX_FORECAST_PERIOD_LENGTH  2976

/**
 * Parse ISO 8601 UTC timestamp as used by ENTSO-E (e.g. "2026-07-09T10:00Z"
 * or "2026-07-09T10:00:00Z"). Returns 0 on failure.
 */
time_t ParseIso8601Utc(const char *str)
{
   if ((str == nullptr) || (*str == 0))
      return 0;
   int y, mo, d, h, mi, s = 0;
   int n = sscanf(str, "%d-%d-%dT%d:%d:%dZ", &y, &mo, &d, &h, &mi, &s);
   if (n < 5)
      return 0;
   struct tm t;
   memset(&t, 0, sizeof(t));
   t.tm_year = y - 1900;
   t.tm_mon = mo - 1;
   t.tm_mday = d;
   t.tm_hour = h;
   t.tm_min = mi;
   t.tm_sec = s;
   return timegm(&t);
}

/**
 * Parse ISO 8601 duration used for ENTSO-E resolution (PT15M, PT60M, PT30M,
 * PT1H, P1D). Returns duration in seconds, or 0 on failure.
 */
int ParseIso8601Duration(const char *str)
{
   if ((str == nullptr) || (str[0] != 'P'))
      return 0;
   int total = 0;
   bool inTime = false;
   for(const char *p = str + 1; *p != 0; )
   {
      if (*p == 'T')
      {
         inTime = true;
         p++;
         continue;
      }
      int num = 0;
      bool haveDigit = false;
      while(isdigit(static_cast<unsigned char>(*p)))
      {
         num = num * 10 + (*p - '0');
         p++;
         haveDigit = true;
      }
      if (!haveDigit || (*p == 0))
         break;
      switch(*p)
      {
         case 'D': total += num * 86400; break;
         case 'H': total += num * 3600; break;
         case 'M': total += inTime ? num * 60 : num * 2592000; break;
         case 'S': total += num; break;
         default: break;
      }
      p++;
   }
   return total;
}

/**
 * cURL write callback: accumulate response into a ByteStream.
 */
static size_t CurlWriteFunction(char *ptr, size_t size, size_t nmemb, ByteStream *data)
{
   size_t bytes = size * nmemb;
   data->write(ptr, bytes);
   return bytes;
}

/**
 * cURL progress callback: abort transfer when client is cancelled.
 */
static int CurlProgressFunction(void *context, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
   return static_cast<EntsoeClient*>(context)->isCancelled() ? 1 : 0;
}

/**
 * Execute an API GET request.
 */
bool EntsoeClient::get(const char *query, ByteStream *response)
{
   if (m_cancelled)
      return false;

   if (time(nullptr) < m_suspendedUntil)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Requests are suspended, query [%hs] not sent"), query);
      return false;
   }

   CURL *curl = curl_easy_init();
   if (curl == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("curl_easy_init() failed"));
      return false;
   }

   char errorText[CURL_ERROR_SIZE];
   errorText[0] = 0;
   curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorText);
#if HAVE_DECL_CURLOPT_NOSIGNAL
   curl_easy_setopt(curl, CURLOPT_NOSIGNAL, static_cast<long>(1));
#endif
#if HAVE_DECL_CURLOPT_PROTOCOLS_STR
   curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
#else
   curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
#endif
   curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(m_timeout));
   curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, static_cast<long>(1));
   curl_easy_setopt(curl, CURLOPT_MAXREDIRS, static_cast<long>(4));
   curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
   curl_easy_setopt(curl, CURLOPT_USERAGENT, "NetXMS Agent/" NETXMS_VERSION_STRING_A);
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, static_cast<long>(1));
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, static_cast<long>(2));
   EnableLibCURLUnexpectedEOFWorkaround(curl);

   curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteFunction);
   curl_easy_setopt(curl, CURLOPT_WRITEDATA, response);

   curl_easy_setopt(curl, CURLOPT_NOPROGRESS, static_cast<long>(0));
   curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CurlProgressFunction);
   curl_easy_setopt(curl, CURLOPT_XFERINFODATA, this);

   char url[4096];
   snprintf(url, sizeof(url), "%s?securityToken=%s&%s", ENTSOE_API_URL, m_token, query);

   bool success = false;
   if (curl_easy_setopt(curl, CURLOPT_URL, url) == CURLE_OK)
   {
      CURLcode rc = curl_easy_perform(curl);
      if (rc == CURLE_OK)
      {
         long httpCode = 0;
         curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
         if ((httpCode >= 200) && (httpCode <= 299))
         {
            response->write('\0');
            success = true;
            if (m_tokenRejected)
            {
               m_tokenRejected = false;
               nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("ENTSO-E API accepts security token again"));
            }
         }
         else if (httpCode == 401)
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("HTTP response code 401 for query [%hs]"), query);
            if (!m_tokenRejected)
            {
               m_tokenRejected = true;
               nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
                  _T("ENTSO-E API rejected security token (HTTP response code 401), no data can be collected until valid token is set in agent configuration"));
            }
         }
         else if (httpCode == 429)
         {
            curl_off_t suspendTime = 0;
#if LIBCURL_VERSION_NUM >= 0x074200
            curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &suspendTime);
#endif
            if (suspendTime <= 0)
               suspendTime = DEFAULT_SUSPEND_TIME;
            else if (suspendTime > MAX_SUSPEND_TIME)
               suspendTime = MAX_SUSPEND_TIME;
            m_suspendedUntil = time(nullptr) + static_cast<time_t>(suspendTime);
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG,
               _T("ENTSO-E API request limit exceeded (HTTP response code 429), requests suspended for %d seconds"), static_cast<int>(suspendTime));
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 5, _T("HTTP response code %03ld for query [%hs]"), httpCode, query);
         }
      }
      else if (m_cancelled)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Request cancelled"));
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("curl_easy_perform() failed (%hs)"), errorText);
      }
   }
   curl_easy_cleanup(curl);
   return success;
}

/**
 * Raw data point within a period.
 */
struct RawPoint
{
   int position;
   double value;
};

/**
 * Period of a time series. Interval at position p covers
 * [start + (p - 1) * resolution, start + p * resolution).
 */
struct Period
{
   time_t start;
   int resolution;   // seconds
   int length;       // number of positions in the period
   StructArray<RawPoint> points;

   Period() : points(96, 96)
   {
      start = 0;
      resolution = 0;
      length = 0;
   }

   /**
    * Position of the latest interval of this period that ends at or before given time.
    * Returns 0 if there is no such interval.
    */
   int latestPosition(time_t t) const
   {
      if (t <= start)
         return 0;
      int64_t position = static_cast<int64_t>(t - start) / resolution;
      return (position < length) ? static_cast<int>(position) : length;
   }

   /**
    * Start time of the interval at given position.
    */
   time_t intervalStart(int position) const
   {
      return start + static_cast<time_t>(position - 1) * resolution;
   }

   /**
    * Value at position with forward-fill (ENTSO-E omits unchanged points, so a gap
    * means "same as the last present value"). Returns NaN if no point at or before.
    */
   double valueAt(int position) const
   {
      double v = NAN;
      for(int i = 0; i < points.size(); i++)
      {
         const RawPoint *p = points.get(i);
         if (p->position > position)
            break;
         v = p->value;
      }
      return v;
   }
};

/**
 * Parse a <Period> node. Period length is taken from the end of its time interval,
 * or from position of the last point if the document does not provide valid end time.
 */
static bool ParsePeriod(const pugi::xml_node& node, Period *period)
{
   pugi::xml_node ti = node.child("timeInterval");
   period->start = ParseIso8601Utc(ti.child("start").child_value());
   if (period->start == 0)
      return false;
   period->resolution = ParseIso8601Duration(node.child("resolution").child_value());
   if (period->resolution <= 0)
      return false;

   int lastPosition = 0;
   period->points.clear();
   for(pugi::xml_node pt = node.child("Point"); pt; pt = pt.next_sibling("Point"))
   {
      RawPoint rp;
      rp.position = atoi(pt.child("position").child_value());
      rp.value = atof(pt.child("quantity").child_value());
      if (rp.position >= 1)
      {
         period->points.add(&rp);
         if (rp.position > lastPosition)
            lastPosition = rp.position;
      }
   }
   if (period->points.isEmpty())
      return false;

   time_t end = ParseIso8601Utc(ti.child("end").child_value());
   if (end > period->start)
   {
      int64_t length = static_cast<int64_t>(end - period->start) / period->resolution;
      period->length = (length < INT_MAX) ? static_cast<int>(length) : INT_MAX;
   }
   else
   {
      period->length = lastPosition;
   }
   return period->length > 0;
}

/**
 * Detect and log an ENTSO-E acknowledgement document, which is returned instead of
 * the requested document when there is no data for the request or the request was
 * not accepted. Returns true if the document is an acknowledgement and sets status
 * to EMPTY or FAILURE accordingly.
 */
static bool IsAcknowledgement(const pugi::xml_node& root, DocumentStatus *status)
{
   if (strcmp(root.name(), "Acknowledgement_MarketDocument") != 0)
      return false;
   const char *reason = root.child("Reason").child("text").child_value();
   nxlog_debug_tag(DEBUG_TAG, 5, _T("ENTSO-E acknowledgement document: %hs"), (*reason != 0) ? reason : "(no reason text)");
   *status = !strnicmp(reason, "No matching data", 16) ? DocumentStatus::EMPTY : DocumentStatus::FAILURE;
   return true;
}

/**
 * Period of a generation document with its production type.
 */
struct GenerationPeriod : public Period
{
   char psr[MAX_PSR_TYPE];
};

/**
 * Accumulator for one production type.
 */
struct GenAcc
{
   char psr[MAX_PSR_TYPE];
   time_t dataEnd;   // end of the latest elapsed interval with data
   double mw;
   time_t t;         // start of the interval the value was taken from, 0 if there is no value
};

/**
 * Find accumulator for given production type.
 */
static GenAcc *FindGenAcc(StructArray<GenAcc> *accum, const char *psr)
{
   for(int i = 0; i < accum->size(); i++)
   {
      if (!strcmp(accum->get(i)->psr, psr))
         return accum->get(i);
   }
   return nullptr;
}

/**
 * Parse an actual-generation-per-type (A75) document.
 *
 * Data for different production types can end at different times. All values are
 * taken at the same moment: the end of the latest interval for which every
 * production type of the document has data. This is the served interval, and its
 * start time is the time of the snapshot.
 */
GenerationSnapshot *ParseGenerationDocument(const char *xml, size_t len, const EmissionFactorSet& factors, time_t now)
{
   pugi::xml_document doc;
   pugi::xml_parse_result result = doc.load_buffer(xml, len);
   if (!result)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Cannot parse generation document (%hs)"), result.description());
      return nullptr;
   }

   pugi::xml_node root = doc.first_child();
   DocumentStatus status;
   if (IsAcknowledgement(root, &status))
      return nullptr;

   ObjectArray<GenerationPeriod> periods(64, 64, Ownership::True);
   StructArray<GenAcc> accum(24, 24);

   for(pugi::xml_node ts = root.child("TimeSeries"); ts; ts = ts.next_sibling("TimeSeries"))
   {
      // Skip consumption/withdrawal series (e.g. pumped-storage consumption),
      // which carry outBiddingZone_Domain but not inBiddingZone_Domain.
      bool hasIn = ts.child("inBiddingZone_Domain.mRID").child_value()[0] != 0;
      bool hasOut = ts.child("outBiddingZone_Domain.mRID").child_value()[0] != 0;
      if (!hasIn && hasOut)
         continue;

      const char *psr = ts.child("MktPSRType").child("psrType").child_value();
      if (*psr == 0)
         continue;

      for(pugi::xml_node node = ts.child("Period"); node; node = node.next_sibling("Period"))
      {
         GenerationPeriod *period = new GenerationPeriod();
         int pos;
         if (!ParsePeriod(node, period) || ((pos = period->latestPosition(now)) < 1))
         {
            delete period;
            continue;
         }
         strlcpy(period->psr, psr, MAX_PSR_TYPE);
         periods.add(period);

         time_t dataEnd = period->intervalStart(pos) + period->resolution;
         GenAcc *acc = FindGenAcc(&accum, period->psr);
         if (acc == nullptr)
         {
            GenAcc a;
            strlcpy(a.psr, period->psr, MAX_PSR_TYPE);
            a.dataEnd = dataEnd;
            a.mw = 0;
            a.t = 0;
            accum.add(&a);
         }
         else if (dataEnd > acc->dataEnd)
         {
            acc->dataEnd = dataEnd;
         }
      }
   }

   // Latest moment for which all production types have data
   time_t snapEnd = 0;
   for(int i = 0; i < accum.size(); i++)
   {
      if ((snapEnd == 0) || (accum.get(i)->dataEnd < snapEnd))
         snapEnd = accum.get(i)->dataEnd;
   }

   for(int i = 0; i < periods.size(); i++)
   {
      GenerationPeriod *period = periods.get(i);
      int pos = period->latestPosition(snapEnd);
      if (pos < 1)
         continue;
      double v = period->valueAt(pos);
      if (isnan(v))
         continue;
      time_t t = period->intervalStart(pos);

      // Keep the value from the latest interval; values of the same interval are summed.
      GenAcc *acc = FindGenAcc(&accum, period->psr);
      if ((acc->t == 0) || (t > acc->t))
      {
         acc->mw = v;
         acc->t = t;
      }
      else if (t == acc->t)
      {
         acc->mw += v;
      }
   }

   GenerationSnapshot *snapshot = new GenerationSnapshot();
   for(int i = 0; i < accum.size(); i++)
   {
      GenAcc *acc = accum.get(i);
      if (acc->t == 0)
         continue;

      GenerationValue gv;
      strlcpy(gv.psrType, acc->psr, MAX_PSR_TYPE);
      gv.mw = acc->mw;
      gv.category = GenCategory::OTHER;
      gv.factor = 0;
      snapshot->byType.add(&gv);
      if ((snapshot->intervalTime == 0) || (acc->t < snapshot->intervalTime))
         snapshot->intervalTime = acc->t;
   }

   if (snapshot->byType.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Generation document contains no usable data"));
      delete snapshot;
      return nullptr;
   }

   ComputeCarbonMetrics(snapshot, factors);
   return snapshot;
}

/**
 * Parse a forecast document (A69 wind/solar or A65 load) and add values of all
 * intervals of the document to the list (day-ahead horizon). Points omitted in
 * the document are filled with the last present value.
 */
DocumentStatus ParseForecastDocument(const char *xml, size_t len, int type, StructArray<ForecastInterval> *intervals)
{
   pugi::xml_document doc;
   pugi::xml_parse_result result = doc.load_buffer(xml, len);
   if (!result)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Cannot parse forecast document (%hs)"), result.description());
      return DocumentStatus::FAILURE;
   }

   pugi::xml_node root = doc.first_child();
   DocumentStatus status;
   if (IsAcknowledgement(root, &status))
      return status;

   status = DocumentStatus::EMPTY;
   for(pugi::xml_node ts = root.child("TimeSeries"); ts; ts = ts.next_sibling("TimeSeries"))
   {
      ForecastInterval interval;
      if (type == FORECAST_LOAD)
      {
         interval.field = ForecastField::LOAD;
      }
      else
      {
         const char *psr = ts.child("MktPSRType").child("psrType").child_value();
         if (!strcmp(psr, "B16"))
            interval.field = ForecastField::SOLAR;
         else if (!strcmp(psr, "B18") || !strcmp(psr, "B19"))
            interval.field = ForecastField::WIND;
         else
            continue;
      }

      for(pugi::xml_node node = ts.child("Period"); node; node = node.next_sibling("Period"))
      {
         Period period;
         if (!ParsePeriod(node, &period))
            continue;

         int length = std::min(period.length, MAX_FORECAST_PERIOD_LENGTH);
         int index = 0;
         interval.value = NAN;
         for(int pos = 1; pos <= length; pos++)
         {
            while((index < period.points.size()) && (period.points.get(index)->position <= pos))
               interval.value = period.points.get(index++)->value;
            if (isnan(interval.value))
               continue;
            interval.start = period.intervalStart(pos);
            interval.end = interval.start + period.resolution;
            intervals->add(&interval);
            status = DocumentStatus::HAS_DATA;
         }
      }
   }
   return status;
}

/**
 * Comparator for sorting forecast points by target time.
 */
static int ForecastPointComparator(const void *a, const void *b)
{
   time_t ta = static_cast<const ForecastPoint*>(a)->targetTime;
   time_t tb = static_cast<const ForecastPoint*>(b)->targetTime;
   return (ta < tb) ? -1 : ((ta > tb) ? 1 : 0);
}

/**
 * Add value to forecast field (NaN means that field has no value yet).
 */
static inline void AddForecastValue(double *field, double value)
{
   *field = isnan(*field) ? value : *field + value;
}

/**
 * Build forecast curve from interval values. The curve has one point for each
 * distinct interval start. Value of a field at a point is the sum of all values of
 * this field (wind forecast is published separately for onshore and offshore)
 * given for intervals that include the point, so a series with lower resolution
 * provides its value to all points within its interval.
 */
void BuildForecastCurve(const StructArray<ForecastInterval>& intervals, ForecastCurve *curve)
{
   curve->points.clear();
   if (intervals.isEmpty())
      return;

   // Distinct start times in ascending order
   Buffer<time_t, 4096> times(intervals.size());
   for(int i = 0; i < intervals.size(); i++)
      times[i] = intervals.get(i)->start;
   std::sort(times.buffer(), times.buffer() + intervals.size());

   for(int i = 0; i < intervals.size(); i++)
   {
      if ((i > 0) && (times[i] == times[i - 1]))
         continue;
      ForecastPoint p;
      p.targetTime = times[i];
      p.windMW = NAN;
      p.solarMW = NAN;
      p.loadMW = NAN;
      curve->points.add(&p);
   }

   for(int i = 0; i < intervals.size(); i++)
   {
      const ForecastInterval *interval = intervals.get(i);
      ForecastPoint key;
      key.targetTime = interval->start;
      ForecastPoint *p = static_cast<ForecastPoint*>(bsearch(&key, curve->points.getBuffer(), curve->points.size(), sizeof(ForecastPoint), ForecastPointComparator));
      if (p == nullptr)
         continue;
      for(ForecastPoint *last = curve->points.getBuffer() + curve->points.size(); (p < last) && (p->targetTime < interval->end); p++)
      {
         switch(interval->field)
         {
            case ForecastField::WIND:
               AddForecastValue(&p->windMW, interval->value);
               break;
            case ForecastField::SOLAR:
               AddForecastValue(&p->solarMW, interval->value);
               break;
            case ForecastField::LOAD:
               AddForecastValue(&p->loadMW, interval->value);
               break;
         }
      }
   }
}

/**
 * Parse a cross-border physical flow (A11) document and return the value of the
 * latest fully-elapsed interval with data.
 */
FlowReading ParseLatestFlow(const char *xml, size_t len, time_t now)
{
   FlowReading reading;
   reading.status = DocumentStatus::FAILURE;
   reading.mw = 0;
   reading.intervalTime = 0;

   pugi::xml_document doc;
   pugi::xml_parse_result result = doc.load_buffer(xml, len);
   if (!result)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Cannot parse cross-border flow document (%hs)"), result.description());
      return reading;
   }

   pugi::xml_node root = doc.first_child();
   if (IsAcknowledgement(root, &reading.status))
      return reading;

   reading.status = DocumentStatus::EMPTY;
   for(pugi::xml_node ts = root.child("TimeSeries"); ts; ts = ts.next_sibling("TimeSeries"))
   {
      for(pugi::xml_node node = ts.child("Period"); node; node = node.next_sibling("Period"))
      {
         Period period;
         if (!ParsePeriod(node, &period))
            continue;
         int pos = period.latestPosition(now);
         if (pos < 1)
            continue;
         double v = period.valueAt(pos);
         if (isnan(v))
            continue;
         time_t t = period.intervalStart(pos);
         if ((reading.status != DocumentStatus::HAS_DATA) || (t >= reading.intervalTime))
         {
            reading.status = DocumentStatus::HAS_DATA;
            reading.mw = v;
            reading.intervalTime = t;
         }
      }
   }
   return reading;
}
