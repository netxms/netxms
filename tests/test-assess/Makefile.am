# Copyright (C) 2004 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-assess
test_assess_SOURCES = test-assess.cpp \
	../../src/server/assess/advisory.cpp \
	../../src/server/assess/config_dialects.cpp \
	../../src/server/assess/enrichment.cpp \
	../../src/server/assess/evaluator.cpp \
	../../src/server/assess/matching.cpp \
	../../src/server/assess/policy.cpp \
	../../src/server/assess/rules.cpp \
	../../src/server/tools/nxbundle/csaf.cpp \
	../../src/server/tools/nxbundle/cve5.cpp \
	../../src/server/tools/nxbundle/enrich.cpp \
	../../src/server/tools/nxbundle/ingest.cpp \
	../../src/server/tools/nxbundle/nvd.cpp \
	../../src/server/tools/nxbundle/productmap.cpp \
	../../src/server/tools/nxbundle/versions.cpp
test_assess_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/src/server/include -I../include -I@top_srcdir@/build \
	-I@top_srcdir@/src/server/assess -I@top_srcdir@/src/server/tools/nxbundle
test_assess_LDFLAGS = @EXEC_LDFLAGS@
test_assess_LDADD = \
	@top_srcdir@/src/server/libnxsrv/libnxsrv.la \
	@top_srcdir@/src/snmp/libnxsnmp/libnxsnmp.la \
	@top_srcdir@/src/libnetxms/libnetxms.la \
	@EXEC_LIBS@

if USE_INTERNAL_JANSSON
test_assess_LDADD += @top_srcdir@/src/jansson/libnxjansson.la
else
test_assess_LDADD += -ljansson
endif
