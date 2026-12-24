/*
** NetXMS ENTSO-E subagent unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <testtools.h>
#include <netxms-version.h>
#include <math.h>
#include "entsoe.h"

NETXMS_EXECUTABLE_HEADER(test-unit-entsoe)

/**
 * Start time of all test documents (2020-01-01T00:00Z). Current time is given to
 * parsers as offset from it.
 */
#define T0  static_cast<time_t>(1577836800)

/**
 * A75 actual-generation document: solar (B16) 300 MW, gas (B04) 700 MW.
 */
static const char *s_docBasic =
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
   "<GL_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-6:generationloaddocument:3:0\">\n"
   "  <TimeSeries>\n"
   "    <inBiddingZone_Domain.mRID codingScheme=\"A01\">10YLV-1001A00074</inBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B16</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT60M</resolution>\n"
   "      <Point><position>1</position><quantity>300</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "  <TimeSeries>\n"
   "    <inBiddingZone_Domain.mRID codingScheme=\"A01\">10YLV-1001A00074</inBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B04</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT60M</resolution>\n"
   "      <Point><position>1</position><quantity>700</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "</GL_MarketDocument>\n";

/**
 * Document with pumped-storage generation (B10, included in list but excluded
 * from CI/total) and a separate pumped-storage consumption series (out only,
 * must be skipped entirely). Plus a sparse series exercising forward-fill.
 */
static const char *s_docStorage =
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
   "<GL_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-6:generationloaddocument:3:0\">\n"
   "  <TimeSeries>\n"
   "    <inBiddingZone_Domain.mRID>10YLV-1001A00074</inBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B16</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT15M</resolution>\n"
   "      <Point><position>1</position><quantity>300</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "  <TimeSeries>\n"
   "    <inBiddingZone_Domain.mRID>10YLV-1001A00074</inBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B04</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT15M</resolution>\n"
   "      <Point><position>1</position><quantity>500</quantity></Point>\n"
   "      <Point><position>3</position><quantity>700</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "  <TimeSeries>\n"
   "    <inBiddingZone_Domain.mRID>10YLV-1001A00074</inBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B10</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT15M</resolution>\n"
   "      <Point><position>1</position><quantity>100</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "  <TimeSeries>\n"
   "    <outBiddingZone_Domain.mRID>10YLV-1001A00074</outBiddingZone_Domain.mRID>\n"
   "    <MktPSRType><psrType>B10</psrType></MktPSRType>\n"
   "    <Period>\n"
   "      <timeInterval><start>2020-01-01T00:00Z</start><end>2020-01-01T01:00Z</end></timeInterval>\n"
   "      <resolution>PT15M</resolution>\n"
   "      <Point><position>1</position><quantity>50</quantity></Point>\n"
   "    </Period>\n"
   "  </TimeSeries>\n"
   "</GL_MarketDocument>\n";

/**
 * ENTSO-E acknowledgement document returned with HTTP code 200 when there is no data.
 */
static const char *s_docAck =
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
   "<Acknowledgement_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-1:acknowledgementdocument:7:0\">\n"
   "  <Reason><code>999</code><text>No matching data found for Data item NET_CROSS_BORDER_PHYSICAL_FLOWS_R3 [12.1.G] (10YLV-1001A00074, 10Y1001A1001A82H) and interval 2020-01-01T00:00:00.000Z/2020-01-01T03:00:00.000Z.</text></Reason>\n"
   "</Acknowledgement_MarketDocument>\n";

/**
 * ENTSO-E acknowledgement document for a request that was not accepted.
 */
static const char *s_docAckError =
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
   "<Acknowledgement_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-1:acknowledgementdocument:7:0\">\n"
   "  <Reason><code>999</code><text>Unable to parse the request</text></Reason>\n"
   "</Acknowledgement_MarketDocument>\n";

/**
 * Building blocks for test documents
 */
#define GL_DOCUMENT(content) \
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" \
   "<GL_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-6:generationloaddocument:3:0\">\n" content "</GL_MarketDocument>\n"
#define FLOW_DOCUMENT(content) \
   "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" \
   "<Publication_MarketDocument xmlns=\"urn:iec62325.351:tc57wg16:451-3:publicationdocument:7:3\">\n" content "</Publication_MarketDocument>\n"
#define GENERATION(psr, periods) \
   "<TimeSeries><inBiddingZone_Domain.mRID>10YLV-1001A00074</inBiddingZone_Domain.mRID><MktPSRType><psrType>" psr "</psrType></MktPSRType>\n" periods "</TimeSeries>\n"
#define FORECAST(psr, periods) \
   "<TimeSeries><MktPSRType><psrType>" psr "</psrType></MktPSRType>\n" periods "</TimeSeries>\n"
#define SERIES(periods) \
   "<TimeSeries>\n" periods "</TimeSeries>\n"
#define PERIOD(start, end, resolution, points) \
   "<Period><timeInterval><start>2020-01-01T" start "Z</start><end>2020-01-01T" end "Z</end></timeInterval><resolution>" resolution "</resolution>" points "</Period>\n"
#define PERIOD_WITHOUT_END(start, resolution, points) \
   "<Period><timeInterval><start>2020-01-01T" start "Z</start></timeInterval><resolution>" resolution "</resolution>" points "</Period>\n"
#define POINT(position, quantity) \
   "<Point><position>" #position "</position><quantity>" #quantity "</quantity></Point>"

/**
 * Time given as hours and minutes after T0
 */
#define AT(hours, minutes)  (T0 + (hours) * 3600 + (minutes) * 60)

#define FLOAT_EQ(a, b)  (fabs((a) - (b)) < 0.01)

static double FindType(GenerationSnapshot *s, const char *code)
{
   for(int i = 0; i < s->byType.size(); i++)
      if (!strcmp(s->byType.get(i)->psrType, code))
         return s->byType.get(i)->mw;
   return -1;
}

/**
 * Test ISO 8601 helpers.
 */
static void TestTimeHelpers()
{
   StartTest(_T("ISO 8601 duration parsing"));
   AssertTrue(ParseIso8601Duration("PT60M") == 3600);
   AssertTrue(ParseIso8601Duration("PT15M") == 900);
   AssertTrue(ParseIso8601Duration("PT30M") == 1800);
   AssertTrue(ParseIso8601Duration("PT1H") == 3600);
   AssertTrue(ParseIso8601Duration("P1D") == 86400);
   AssertTrue(ParseIso8601Duration("garbage") == 0);
   EndTest();

   StartTest(_T("ISO 8601 timestamp parsing"));
   AssertTrue(ParseIso8601Utc("2020-01-01T00:00Z") == T0);
   AssertTrue(ParseIso8601Utc("2020-01-01T00:00:00Z") == T0);
   AssertTrue(ParseIso8601Utc("bad") == 0);
   EndTest();
}

/**
 * Test carbon-intensity and share computation.
 */
static void TestCarbonMetrics()
{
   EmissionFactorSet factors;

   StartTest(_T("Generation parsing and carbon intensity"));
   GenerationSnapshot *s = ParseGenerationDocument(s_docBasic, strlen(s_docBasic), factors, AT(2, 0));
   AssertNotNull(s);
   AssertTrue(s->byType.size() == 2);
   AssertTrue(FLOAT_EQ(FindType(s, "B16"), 300.0));
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 700.0));
   AssertTrue(FLOAT_EQ(s->totalMW, 1000.0));
   // CI = (300*45 + 700*490) / 1000 = 356.5
   AssertTrue(FLOAT_EQ(s->carbonIntensity, 356.5));
   // renewable share = 300 / 1000 = 30%
   AssertTrue(FLOAT_EQ(s->renewableShare, 30.0));
   AssertTrue(FLOAT_EQ(s->lowCarbonShare, 30.0));
   delete s;
   EndTest();

   StartTest(_T("Zero total generation"));
   static const char *docZero = GL_DOCUMENT(
      GENERATION("B04", PERIOD("00:00", "02:00", "PT60M", POINT(1, 0) POINT(2, 0)))
      GENERATION("B10", PERIOD("00:00", "02:00", "PT60M", POINT(1, 100) POINT(2, 100))));
   s = ParseGenerationDocument(docZero, strlen(docZero), factors, AT(2, 0));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(s->totalMW, 0.0));
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 0.0));
   // Carbon intensity and shares are not defined without generation
   AssertTrue(isnan(s->carbonIntensity));
   AssertTrue(isnan(s->renewableShare));
   AssertTrue(isnan(s->lowCarbonShare));
   delete s;
   EndTest();

   StartTest(_T("Energy storage (B25) exclusion"));
   static const char *docStorage = GL_DOCUMENT(
      GENERATION("B16", PERIOD("00:00", "01:00", "PT60M", POINT(1, 500)))
      GENERATION("B25", PERIOD("00:00", "01:00", "PT60M", POINT(1, 500))));
   s = ParseGenerationDocument(docStorage, strlen(docStorage), factors, AT(2, 0));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B25"), 500.0));
   AssertTrue(FLOAT_EQ(s->totalMW, 500.0));
   AssertTrue(FLOAT_EQ(s->carbonIntensity, 45.0));
   AssertTrue(FLOAT_EQ(s->renewableShare, 100.0));
   delete s;
   EndTest();
}

/**
 * Test storage exclusion, consumption-series skip and forward-fill.
 */
static void TestStorageAndForwardFill()
{
   EmissionFactorSet factors;

   StartTest(_T("Storage exclusion and forward-fill"));
   GenerationSnapshot *s = ParseGenerationDocument(s_docStorage, strlen(s_docStorage), factors, AT(2, 0));
   AssertNotNull(s);
   // B16, B04, B10 discharge present; consumption B10 series skipped -> 3 rows
   AssertTrue(s->byType.size() == 3);
   AssertTrue(FLOAT_EQ(FindType(s, "B16"), 300.0));
   // B04 has points at position 1 and 3 (gap at 2); the last interval of the period
   // is at position 4, so forward-fill yields the position-3 value (700).
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 700.0));
   // B10 discharge present in list but not counted (consumption 50 must not add)
   AssertTrue(FLOAT_EQ(FindType(s, "B10"), 100.0));
   // total excludes storage: 300 + 700 = 1000
   AssertTrue(FLOAT_EQ(s->totalMW, 1000.0));
   // CI over non-storage: (300*45 + 700*490) / 1000 = 356.5
   AssertTrue(FLOAT_EQ(s->carbonIntensity, 356.5));
   delete s;
   EndTest();
}

/**
 * Test selection of the served generation interval.
 */
static void TestGenerationInterval()
{
   EmissionFactorSet factors;

   StartTest(_T("Generation: period that ended in the past"));
   // The last interval of the period is served with its own time, whatever the current time is
   GenerationSnapshot *s = ParseGenerationDocument(s_docStorage, strlen(s_docStorage), factors, AT(1, 0));
   AssertNotNull(s);
   AssertTrue(s->intervalTime == AT(0, 45));
   delete s;
   s = ParseGenerationDocument(s_docStorage, strlen(s_docStorage), factors, AT(6, 10));
   AssertNotNull(s);
   AssertTrue(s->intervalTime == AT(0, 45));
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 700.0));
   delete s;
   EndTest();

   StartTest(_T("Generation: period in progress"));
   static const char *docProgress = GL_DOCUMENT(
      GENERATION("B04", PERIOD("00:00", "01:00", "PT15M", POINT(1, 100) POINT(2, 200) POINT(3, 300) POINT(4, 400))));
   // Second interval is the latest fully elapsed one at 00:40
   s = ParseGenerationDocument(docProgress, strlen(docProgress), factors, AT(0, 40));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 200.0));
   AssertTrue(s->intervalTime == AT(0, 15));
   delete s;
   // No elapsed interval yet
   AssertNull(ParseGenerationDocument(docProgress, strlen(docProgress), factors, AT(0, 10)));
   EndTest();

   StartTest(_T("Generation: period without end time"));
   static const char *docNoEnd = GL_DOCUMENT(
      GENERATION("B04", PERIOD_WITHOUT_END("00:00", "PT15M", POINT(1, 100) POINT(2, 200))));
   // Period is limited by its last point
   s = ParseGenerationDocument(docNoEnd, strlen(docNoEnd), factors, AT(5, 0));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 200.0));
   AssertTrue(s->intervalTime == AT(0, 15));
   delete s;
   EndTest();

   StartTest(_T("Generation: several periods in one time series"));
   static const char *docPeriods = GL_DOCUMENT(
      GENERATION("B04",
         PERIOD("00:00", "01:00", "PT60M", POINT(1, 111))
         PERIOD("02:00", "04:00", "PT60M", POINT(1, 221) POINT(2, 222))));
   s = ParseGenerationDocument(docPeriods, strlen(docPeriods), factors, AT(5, 0));
   AssertNotNull(s);
   AssertTrue(s->byType.size() == 1);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 222.0));
   AssertTrue(s->intervalTime == AT(3, 0));
   delete s;
   // Second period is in progress
   s = ParseGenerationDocument(docPeriods, strlen(docPeriods), factors, AT(3, 30));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 221.0));
   AssertTrue(s->intervalTime == AT(2, 0));
   delete s;
   // Second period did not start yet
   s = ParseGenerationDocument(docPeriods, strlen(docPeriods), factors, AT(1, 30));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 111.0));
   AssertTrue(s->intervalTime == T0);
   delete s;
   EndTest();

   StartTest(_T("Generation: production type split into several time series"));
   static const char *docSplit = GL_DOCUMENT(
      GENERATION("B04", PERIOD("00:00", "01:00", "PT15M", POINT(1, 100)))
      GENERATION("B16", PERIOD("00:00", "02:00", "PT15M", POINT(1, 300)))
      GENERATION("B04", PERIOD("01:15", "02:00", "PT15M", POINT(1, 200))));
   // Value of the earlier time series must not be added to the current one
   s = ParseGenerationDocument(docSplit, strlen(docSplit), factors, AT(5, 0));
   AssertNotNull(s);
   AssertTrue(s->byType.size() == 2);
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 200.0));
   AssertTrue(FLOAT_EQ(s->totalMW, 500.0));
   AssertTrue(s->intervalTime == AT(1, 45));
   delete s;
   EndTest();

   StartTest(_T("Generation: production types with different data end"));
   static const char *docEnds = GL_DOCUMENT(
      GENERATION("B16", PERIOD("00:00", "02:00", "PT15M", POINT(1, 300) POINT(5, 350)))
      GENERATION("B04", PERIOD("00:00", "01:00", "PT15M", POINT(1, 700)))
      GENERATION("B19", PERIOD("01:30", "02:00", "PT15M", POINT(1, 50))));
   // All values are taken from the latest interval that every type has data for (00:45);
   // B19 has no data for it
   s = ParseGenerationDocument(docEnds, strlen(docEnds), factors, AT(5, 0));
   AssertNotNull(s);
   AssertTrue(s->byType.size() == 2);
   AssertTrue(FLOAT_EQ(FindType(s, "B16"), 300.0));
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 700.0));
   AssertTrue(FLOAT_EQ(s->totalMW, 1000.0));
   AssertTrue(s->intervalTime == AT(0, 45));
   delete s;
   EndTest();

   StartTest(_T("Generation: production types with different resolution"));
   static const char *docResolution = GL_DOCUMENT(
      GENERATION("B16", PERIOD("00:00", "02:00", "PT15M", POINT(1, 300) POINT(8, 380)))
      GENERATION("B04", PERIOD("00:00", "02:00", "PT60M", POINT(1, 700) POINT(2, 800))));
   s = ParseGenerationDocument(docResolution, strlen(docResolution), factors, AT(5, 0));
   AssertNotNull(s);
   AssertTrue(FLOAT_EQ(FindType(s, "B16"), 380.0));
   AssertTrue(FLOAT_EQ(FindType(s, "B04"), 800.0));
   // Time of the snapshot is the start of the oldest interval used
   AssertTrue(s->intervalTime == AT(1, 0));
   delete s;
   EndTest();
}

/**
 * Test acknowledgement handling.
 */
static void TestAcknowledgement()
{
   EmissionFactorSet factors;

   StartTest(_T("Acknowledgement document handling"));
   AssertNull(ParseGenerationDocument(s_docAck, strlen(s_docAck), factors, AT(2, 0)));
   AssertNull(ParseGenerationDocument(s_docAckError, strlen(s_docAckError), factors, AT(2, 0)));

   StructArray<ForecastInterval> intervals;
   AssertTrue(ParseForecastDocument(s_docAck, strlen(s_docAck), FORECAST_LOAD, &intervals) == DocumentStatus::EMPTY);
   AssertTrue(ParseForecastDocument(s_docAckError, strlen(s_docAckError), FORECAST_LOAD, &intervals) == DocumentStatus::FAILURE);
   AssertTrue(ParseForecastDocument("not xml", 7, FORECAST_LOAD, &intervals) == DocumentStatus::FAILURE);
   AssertTrue(intervals.isEmpty());

   AssertTrue(ParseLatestFlow(s_docAck, strlen(s_docAck), AT(2, 0)).status == DocumentStatus::EMPTY);
   AssertTrue(ParseLatestFlow(s_docAckError, strlen(s_docAckError), AT(2, 0)).status == DocumentStatus::FAILURE);
   AssertTrue(ParseLatestFlow("not xml", 7, AT(2, 0)).status == DocumentStatus::FAILURE);
   EndTest();
}

/**
 * Test forecast parsing and forecast curve.
 */
static void TestForecast()
{
   StartTest(_T("Forecast: omitted points"));
   static const char *docSparse = GL_DOCUMENT(
      SERIES(PERIOD("00:00", "06:00", "PT60M", POINT(1, 42) POINT(4, 50))));
   StructArray<ForecastInterval> intervals;
   AssertTrue(ParseForecastDocument(docSparse, strlen(docSparse), FORECAST_LOAD, &intervals) == DocumentStatus::HAS_DATA);
   ForecastCurve curve;
   BuildForecastCurve(intervals, &curve);
   AssertEquals(curve.points.size(), 6);
   for(int i = 0; i < 6; i++)
   {
      ForecastPoint *p = curve.points.get(i);
      AssertTrue(p->targetTime == AT(i, 0));
      AssertTrue(FLOAT_EQ(p->loadMW, (i < 3) ? 42.0 : 50.0));
      AssertTrue(isnan(p->windMW));
      AssertTrue(isnan(p->solarMW));
   }
   EndTest();

   StartTest(_T("Forecast: several periods in one time series"));
   static const char *docPeriods = GL_DOCUMENT(
      SERIES(
         PERIOD("02:00", "04:00", "PT60M", POINT(1, 3) POINT(2, 4))
         PERIOD("00:00", "02:00", "PT60M", POINT(1, 1) POINT(2, 2))));
   intervals.clear();
   AssertTrue(ParseForecastDocument(docPeriods, strlen(docPeriods), FORECAST_LOAD, &intervals) == DocumentStatus::HAS_DATA);
   BuildForecastCurve(intervals, &curve);
   AssertEquals(curve.points.size(), 4);
   for(int i = 0; i < 4; i++)
   {
      AssertTrue(curve.points.get(i)->targetTime == AT(i, 0));
      AssertTrue(FLOAT_EQ(curve.points.get(i)->loadMW, i + 1.0));
   }
   EndTest();

   StartTest(_T("Forecast: series with different resolution"));
   static const char *docLoad = GL_DOCUMENT(
      SERIES(PERIOD("00:00", "02:00", "PT60M", POINT(1, 10) POINT(2, 20))));
   static const char *docWindSolar = GL_DOCUMENT(
      FORECAST("B16", PERIOD("00:00", "02:00", "PT15M", POINT(1, 5)))
      FORECAST("B18", PERIOD("00:00", "02:00", "PT15M", POINT(1, 100) POINT(8, 110)))
      FORECAST("B19", PERIOD("00:00", "02:00", "PT60M", POINT(1, 200) POINT(2, 300)))
      FORECAST("B20", PERIOD("00:00", "02:00", "PT15M", POINT(1, 1000))));
   intervals.clear();
   AssertTrue(ParseForecastDocument(docWindSolar, strlen(docWindSolar), FORECAST_WINDSOLAR, &intervals) == DocumentStatus::HAS_DATA);
   AssertTrue(ParseForecastDocument(docLoad, strlen(docLoad), FORECAST_LOAD, &intervals) == DocumentStatus::HAS_DATA);
   BuildForecastCurve(intervals, &curve);
   // One point for each 15 minute interval, all with values of hourly series
   AssertEquals(curve.points.size(), 8);
   for(int i = 0; i < 8; i++)
   {
      ForecastPoint *p = curve.points.get(i);
      AssertTrue(p->targetTime == AT(0, i * 15));
      AssertTrue(FLOAT_EQ(p->solarMW, 5.0));
      AssertTrue(FLOAT_EQ(p->loadMW, (i < 4) ? 10.0 : 20.0));
      // Sum of offshore (15 minutes) and onshore (hourly) wind
      AssertTrue(FLOAT_EQ(p->windMW, ((i < 7) ? 100.0 : 110.0) + ((i < 4) ? 200.0 : 300.0)));
   }
   EndTest();

   StartTest(_T("Forecast: document without usable series"));
   static const char *docOther = GL_DOCUMENT(
      FORECAST("B20", PERIOD("00:00", "02:00", "PT15M", POINT(1, 1000))));
   intervals.clear();
   AssertTrue(ParseForecastDocument(docOther, strlen(docOther), FORECAST_WINDSOLAR, &intervals) == DocumentStatus::EMPTY);
   AssertTrue(intervals.isEmpty());
   EndTest();
}

/**
 * Test cross-border flow parsing.
 */
static void TestFlows()
{
   StartTest(_T("Flow: latest interval"));
   static const char *docFlow = FLOW_DOCUMENT(
      SERIES(PERIOD("00:00", "02:00", "PT60M", POINT(1, 100) POINT(2, 150))));
   // Period that ended in the past: the last interval with its own time
   FlowReading r = ParseLatestFlow(docFlow, strlen(docFlow), AT(7, 0));
   AssertTrue(r.status == DocumentStatus::HAS_DATA);
   AssertTrue(FLOAT_EQ(r.mw, 150.0));
   AssertTrue(r.intervalTime == AT(1, 0));
   // Period in progress
   r = ParseLatestFlow(docFlow, strlen(docFlow), AT(1, 30));
   AssertTrue(r.status == DocumentStatus::HAS_DATA);
   AssertTrue(FLOAT_EQ(r.mw, 100.0));
   AssertTrue(r.intervalTime == T0);
   // No elapsed interval
   r = ParseLatestFlow(docFlow, strlen(docFlow), AT(0, 10));
   AssertTrue(r.status == DocumentStatus::EMPTY);
   EndTest();

   StartTest(_T("Flow: several periods and time series"));
   static const char *docPeriods = FLOW_DOCUMENT(
      SERIES(
         PERIOD("00:00", "01:00", "PT60M", POINT(1, 111))
         PERIOD("02:00", "03:00", "PT15M", POINT(1, 221) POINT(3, 223)))
      SERIES(PERIOD("01:00", "02:00", "PT60M", POINT(1, 333))));
   r = ParseLatestFlow(docPeriods, strlen(docPeriods), AT(7, 0));
   AssertTrue(r.status == DocumentStatus::HAS_DATA);
   AssertTrue(FLOAT_EQ(r.mw, 223.0));
   AssertTrue(r.intervalTime == AT(2, 45));
   r = ParseLatestFlow(docPeriods, strlen(docPeriods), AT(2, 10));
   AssertTrue(r.status == DocumentStatus::HAS_DATA);
   AssertTrue(FLOAT_EQ(r.mw, 333.0));
   AssertTrue(r.intervalTime == AT(1, 0));
   EndTest();
}

/**
 * Create flow reading
 */
static FlowReading Flow(DocumentStatus status, double mw = 0, time_t intervalTime = 0)
{
   FlowReading r;
   r.status = status;
   r.mw = mw;
   r.intervalTime = intervalTime;
   return r;
}

/**
 * Test calculation of net import.
 */
static void TestNetImport()
{
   StartTest(_T("Net import"));
   FlowSnapshot snapshot;
   AssertTrue(snapshot.addBorder("A", Flow(DocumentStatus::HAS_DATA, 300, AT(2, 0)), Flow(DocumentStatus::HAS_DATA, 100, AT(1, 0))));
   // No data in one direction is no flow in that direction
   AssertTrue(snapshot.addBorder("B", Flow(DocumentStatus::EMPTY), Flow(DocumentStatus::HAS_DATA, 50, AT(3, 0))));
   // Border without data is not included
   AssertTrue(snapshot.addBorder("C", Flow(DocumentStatus::EMPTY), Flow(DocumentStatus::EMPTY)));
   AssertEquals(snapshot.flows.size(), 2);
   AssertTrue(FLOAT_EQ(snapshot.flows.get(0)->netMW, 200.0));
   AssertTrue(FLOAT_EQ(snapshot.flows.get(1)->importMW, 0.0));
   AssertTrue(FLOAT_EQ(snapshot.flows.get(1)->netMW, -50.0));
   AssertTrue(FLOAT_EQ(snapshot.netImportMW, 150.0));
   // Time of the snapshot is the start of the oldest interval used
   AssertTrue(snapshot.intervalTime == AT(1, 0));
   EndTest();

   StartTest(_T("Net import: flow that could not be read"));
   AssertFalse(snapshot.addBorder("D", Flow(DocumentStatus::HAS_DATA, 400, AT(3, 0)), Flow(DocumentStatus::FAILURE)));
   AssertFalse(snapshot.addBorder("D", Flow(DocumentStatus::FAILURE), Flow(DocumentStatus::EMPTY)));
   AssertEquals(snapshot.flows.size(), 2);
   AssertTrue(FLOAT_EQ(snapshot.netImportMW, 150.0));
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   if ((argc > 1) && !strcmp(argv[1], "-debug"))
      nxlog_set_debug_level(9);

   TestTimeHelpers();
   TestCarbonMetrics();
   TestStorageAndForwardFill();
   TestGenerationInterval();
   TestAcknowledgement();
   TestForecast();
   TestFlows();
   TestNetImport();

   return 0;
}
