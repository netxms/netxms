/*
** NetXMS Prometheus remote write receiver unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include "prometheus.h"
#include <netxms-version.h>
#include <testtools.h>
#include <snappy.h>

NETXMS_EXECUTABLE_HEADER(test-unit-prometheus)

const ObjectArray<MetricMapping>& GetMetricMappings()
{
   static const ObjectArray<MetricMapping> mappings;
   return mappings;
}

static void TestWriteRequest()
{
   StartTest(_T("Prometheus remote write request"));
   prometheus::WriteRequest request;
   auto series = request.add_timeseries();
   auto label = series->add_labels();
   label->set_name("__name__");
   label->set_value("test_metric");
   auto sample = series->add_samples();
   sample->set_value(42);
   sample->set_timestamp(1000);

   std::string serialized;
   AssertTrue(request.SerializeToString(&serialized));
   std::string compressed;
   snappy::Compress(serialized.data(), serialized.size(), &compressed);
   AssertTrue(HandleWriteRequest(compressed.data(), compressed.size()));
   EndTest();

   StartTest(_T("Prometheus truncated Snappy body"));
   compressed.pop_back();  // Leave the original decoded length intact
   AssertFalse(HandleWriteRequest(compressed.data(), compressed.size()));
   EndTest();
}

int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
#ifdef _WIN32
   WSADATA wsaData;
   AssertEquals(WSAStartup(MAKEWORD(2, 2), &wsaData), 0);
#endif
   TestWriteRequest();
#ifdef _WIN32
   WSACleanup();
#endif
   return 0;
}
