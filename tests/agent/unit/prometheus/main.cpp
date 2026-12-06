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

/**
 * Port of currently running receiver
 */
static uint16_t s_port = 0;

/**
 * Start receiver on first free port in test range
 */
static void StartTestReceiver(size_t maxRequestSize)
{
   static const uint16_t firstPort = 19090;
   static const uint16_t lastPort = 19189;
   for(uint16_t port = firstPort; port <= lastPort; port++)
   {
      if (StartReceiver(_T("127.0.0.1"), port, _T("/api/v1/write"), maxRequestSize, 8))
      {
         s_port = port;
         return;
      }
   }
   AssertEx(false, "cannot start receiver on any port in range 19090-19189");
}

/**
 * Minimal HTTP client
 */
class HttpClient
{
private:
   SOCKET m_socket;
   std::string m_received;

public:
   HttpClient()
   {
      m_socket = ConnectToHost(InetAddress::LOOPBACK, s_port, 2000);
      AssertTrue(m_socket != INVALID_SOCKET);
   }

   ~HttpClient()
   {
      if (m_socket != INVALID_SOCKET)
         closesocket(m_socket);
   }

   void send(const std::string& data)
   {
      AssertEquals(SendEx(m_socket, data.data(), data.size(), 0, nullptr, 2000), static_cast<ssize_t>(data.size()));
   }

   /**
    * Send request headers. Content-Length is sent when contentLength is not negative, otherwise chunked encoding is used.
    */
   void sendHeaders(const char *method, const char *path, int64_t contentLength, bool expectContinue, const char *protocol = "HTTP/1.1")
   {
      char headers[512];
      snprintf(headers, sizeof(headers), "%s %s %s\r\nHost: 127.0.0.1\r\nContent-Type: application/x-protobuf\r\nContent-Encoding: snappy\r\nConnection: close\r\n", method, path, protocol);
      std::string request(headers);
      if (contentLength >= 0)
      {
         snprintf(headers, sizeof(headers), "Content-Length: " INT64_FMTA "\r\n", contentLength);
         request.append(headers);
      }
      else
      {
         request.append("Transfer-Encoding: chunked\r\n");
      }
      if (expectContinue)
         request.append("Expect: 100-continue\r\n");
      request.append("\r\n");
      send(request);
   }

   void sendChunk(const std::string& data)
   {
      char header[32];
      snprintf(header, sizeof(header), "%x\r\n", static_cast<unsigned int>(data.size()));
      send(std::string(header) + data + "\r\n");
   }

   /**
    * Read status line and headers of next response. Returns status code, or -1 if no response arrived within timeout.
    * Response body is not consumed, so this works only for the last response on a connection or for interim responses.
    */
   int readStatus(uint32_t timeout)
   {
      while(true)
      {
         size_t end = m_received.find("\r\n\r\n");
         if (end != std::string::npos)
         {
            int status = (m_received.compare(0, 5, "HTTP/") == 0) && (m_received.size() > 12) ? atoi(m_received.c_str() + 9) : 0;
            m_received.erase(0, end + 4);
            return status;
         }
         char buffer[1024];
         ssize_t bytes = RecvEx(m_socket, buffer, sizeof(buffer), 0, timeout);
         if (bytes <= 0)
            return -1;
         m_received.append(buffer, bytes);
      }
   }
};

/**
 * Send request with Content-Length and full body, return response status
 */
static int PostRequest(const std::string& body)
{
   HttpClient client;
   client.sendHeaders("POST", "/api/v1/write", body.size(), false);
   client.send(body);
   return client.readStatus(2000);
}

/**
 * Remote write request whose snappy encoding is a single literal, so its decoded size is below its compressed size
 */
static std::string CreateIncompressibleRequest(size_t *decodedSize)
{
   prometheus::WriteRequest request;
   auto series = request.add_timeseries();
   auto label = series->add_labels();
   label->set_name("__name__");
   label->set_value("incompressible_metric");
   label = series->add_labels();
   label->set_name("v");
   std::string value;
   for(int i = 0; i < 64; i++)
      value.push_back(static_cast<char>('!' + i));
   label->set_value(value);
   series->add_samples()->set_value(1);

   std::string serialized;
   AssertTrue(request.SerializeToString(&serialized));
   *decodedSize = serialized.size();
   std::string compressed;
   snappy::Compress(serialized.data(), serialized.size(), &compressed);
   return compressed;
}

/**
 * Remote write request that compresses well
 */
static std::string CreateCompressibleRequest(size_t *decodedSize)
{
   prometheus::WriteRequest request;
   auto series = request.add_timeseries();
   auto label = series->add_labels();
   label->set_name("__name__");
   label->set_value(std::string(1000, 'a'));
   series->add_samples()->set_value(1);

   std::string serialized;
   AssertTrue(request.SerializeToString(&serialized));
   *decodedSize = serialized.size();
   std::string compressed;
   snappy::Compress(serialized.data(), serialized.size(), &compressed);
   return compressed;
}

static void TestReceiver()
{
   static const size_t limit = 256;

   // Snappy stream declaring 1 decoded byte followed by junk: handler alone answers 400, so 413 can only come from receiver checks
   std::string oversized = std::string("\x01") + std::string(limit, 'x');
   AssertEquals(HandleWriteRequest(oversized.data(), oversized.size(), limit), MHD_HTTP_BAD_REQUEST);

   StartTestReceiver(limit);

   StartTest(_T("Receiver: oversized Content-Length with Expect"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", limit + 1, true);
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: oversized Content-Length without Expect"));
   AssertEquals(PostRequest(oversized), MHD_HTTP_CONTENT_TOO_LARGE);
   EndTest();

   StartTest(_T("Receiver: oversized body is drained before response"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", oversized.size(), false);
      client.send(oversized.substr(0, oversized.size() - 1));
      AssertEquals(client.readStatus(300), -1);
      client.send(oversized.substr(oversized.size() - 1));
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: oversized HTTP/1.0 body with Expect is drained before response"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", oversized.size(), true, "HTTP/1.0");
      client.send(oversized.substr(0, oversized.size() - 1));
      AssertEquals(client.readStatus(300), -1);
      client.send(oversized.substr(oversized.size() - 1));
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: chunked body one byte above limit"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", -1, false);
      client.sendChunk(oversized.substr(0, 100));
      client.sendChunk(oversized.substr(100, 100));
      client.sendChunk(oversized.substr(200));
      client.send("0\r\n\r\n");
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: chunked body continues after limit"));
   {
      std::string body = std::string("\x01") + std::string(4 * 100 - 1, 'x');
      AssertEquals(HandleWriteRequest(body.data(), body.size(), limit), MHD_HTTP_BAD_REQUEST);
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", -1, false);
      for(int i = 0; i < 4; i++)
         client.sendChunk(body.substr(i * 100, 100));
      client.send("0\r\n\r\n");
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: decoded size above limit"));
   {
      size_t decodedSize;
      std::string request = CreateCompressibleRequest(&decodedSize);
      AssertTrue(request.size() < limit);
      AssertTrue(decodedSize > limit);
      AssertEquals(PostRequest(request), MHD_HTTP_CONTENT_TOO_LARGE);
   }
   EndTest();

   StartTest(_T("Receiver: wrong method"));
   {
      HttpClient client;
      client.sendHeaders("GET", "/api/v1/write", 10, true);
      AssertEquals(client.readStatus(2000), MHD_HTTP_METHOD_NOT_ALLOWED);
   }
   EndTest();

   StartTest(_T("Receiver: wrong path"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/other", 10, true);
      AssertEquals(client.readStatus(2000), MHD_HTTP_NOT_FOUND);
   }
   EndTest();

   StartTest(_T("Receiver: empty request"));
   AssertEquals(PostRequest(std::string()), MHD_HTTP_BAD_REQUEST);
   EndTest();

   StartTest(_T("Receiver: disconnect during upload"));
   {
      HttpClient client;
      client.sendHeaders("POST", "/api/v1/write", 100, true);
      AssertEquals(client.readStatus(2000), MHD_HTTP_CONTINUE);
      client.send(std::string(10, 'x'));
   }
   {
      size_t decodedSize;
      std::string request = CreateIncompressibleRequest(&decodedSize);
      AssertTrue(request.size() <= limit);
      AssertEquals(PostRequest(request), MHD_HTTP_OK);
   }
   EndTest();

   StopReceiver();

   StartTest(_T("Receiver: request exactly at limit"));
   {
      size_t decodedSize;
      std::string request = CreateIncompressibleRequest(&decodedSize);
      AssertTrue(decodedSize <= request.size());
      StartTestReceiver(request.size());
      AssertEquals(PostRequest(request), MHD_HTTP_OK);
      StopReceiver();
   }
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
   TestReceiver();
#ifdef _WIN32
   WSACleanup();
#endif
   return 0;
}
