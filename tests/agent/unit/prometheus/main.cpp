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

/**
 * Build snappy-compressed remote write request with one sample
 */
static std::string CreateWriteRequest(size_t *decodedSize)
{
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
   *decodedSize = serialized.size();
   std::string compressed;
   snappy::Compress(serialized.data(), serialized.size(), &compressed);
   return compressed;
}

static void TestWriteRequest()
{
   size_t decodedSize;
   std::string compressed = CreateWriteRequest(&decodedSize);

   StartTest(_T("Prometheus remote write request"));
   AssertEquals(HandleWriteRequest(compressed.data(), compressed.size(), 1024 * 1024), MHD_HTTP_OK);
   EndTest();

   StartTest(_T("Prometheus decoded size at limit"));
   AssertEquals(HandleWriteRequest(compressed.data(), compressed.size(), decodedSize), MHD_HTTP_OK);
   EndTest();

   StartTest(_T("Prometheus decoded size above limit"));
   AssertEquals(HandleWriteRequest(compressed.data(), compressed.size(), decodedSize - 1), MHD_HTTP_CONTENT_TOO_LARGE);
   EndTest();

   StartTest(_T("Prometheus declared 4 GiB decoded size"));
   static const char hugeDeclared[] = "\xff\xff\xff\xff\x0f\x00\x01\x02";  // varint 0xFFFFFFFF, then garbage
   AssertEquals(HandleWriteRequest(hugeDeclared, sizeof(hugeDeclared) - 1, 1024 * 1024), MHD_HTTP_CONTENT_TOO_LARGE);
   EndTest();

   StartTest(_T("Prometheus unreadable decoded length"));
   static const char badLength[] = "\xff\xff\xff\xff\xff\xff";
   AssertEquals(HandleWriteRequest(badLength, sizeof(badLength) - 1, 1024 * 1024), MHD_HTTP_BAD_REQUEST);
   EndTest();

   StartTest(_T("Prometheus truncated Snappy body"));
   std::string truncated = compressed;
   truncated.pop_back();  // Leave the original decoded length intact
   AssertEquals(HandleWriteRequest(truncated.data(), truncated.size(), 1024 * 1024), MHD_HTTP_BAD_REQUEST);
   EndTest();

   StartTest(_T("Prometheus invalid protobuf"));
   static const char invalidProtobuf[] = "\x0a\x05" "abc";  // field 1 declares 5 bytes, only 3 follow
   std::string invalidCompressed;
   snappy::Compress(invalidProtobuf, sizeof(invalidProtobuf) - 1, &invalidCompressed);
   AssertEquals(HandleWriteRequest(invalidCompressed.data(), invalidCompressed.size(), 1024 * 1024), MHD_HTTP_BAD_REQUEST);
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
