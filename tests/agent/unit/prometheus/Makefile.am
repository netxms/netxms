prometheus_srcdir = $(top_srcdir)/src/agent/subagents/prometheus
protobuf_sources = generated/remote.pb.cc generated/remote.pb.h generated/types.pb.cc generated/types.pb.h
# A distribution-only configure packages the test sources without configuring protoc.
if HAVE_PROTOC
BUILT_SOURCES = $(protobuf_sources)
endif

generated/%.pb.cc generated/%.pb.h: $(prometheus_srcdir)/%.proto
	@mkdir -p generated
	$(PROTOC) --cpp_out=generated --proto_path=$(prometheus_srcdir) $<

bin_PROGRAMS = test-unit-prometheus
test_unit_prometheus_SOURCES = main.cpp
nodist_test_unit_prometheus_SOURCES = \
	@top_srcdir@/src/agent/subagents/prometheus/handler.cpp \
	@top_srcdir@/src/agent/subagents/prometheus/receiver.cpp \
	@top_srcdir@/src/agent/subagents/prometheus/printer.cpp \
	generated/remote.pb.cc generated/types.pb.cc
test_unit_prometheus_CPPFLAGS = -I. -I$(prometheus_srcdir) -I$(top_srcdir)/include \
	-I$(top_srcdir)/tests/include -I$(top_srcdir)/build \
	@PROTOBUF_CPPFLAGS@ @MICROHTTPD_CPPFLAGS@ @SNAPPY_CPPFLAGS@ @ABSEIL_CPPFLAGS@
test_unit_prometheus_LDFLAGS = @EXEC_LDFLAGS@ @PROTOBUF_LDFLAGS@ @MICROHTTPD_LDFLAGS@ @SNAPPY_LDFLAGS@ @ABSEIL_LDFLAGS@
test_unit_prometheus_LDADD = $(top_builddir)/src/agent/libnxagent/libnxagent.la $(top_builddir)/src/libnetxms/libnetxms.la \
	@PROTOBUF_TEST_LIBS@ @MICROHTTPD_LIBS@ @SNAPPY_LIBS@ @EXEC_LIBS@

CLEANFILES = $(protobuf_sources)
EXTRA_DIST = Makefile.am Makefile.w32
