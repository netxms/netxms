# Copyright (C) 2026 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-unit-notifications
test_unit_notifications_SOURCES = main.cpp \
	@top_srcdir@/src/agent/core/nproc.cpp
test_unit_notifications_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/tests/include -I@top_srcdir@/build -I@top_srcdir@/src/agent/core -DSYNC_RETRY_DELAY=200
test_unit_notifications_LDFLAGS = @EXEC_LDFLAGS@
test_unit_notifications_LDADD = @top_srcdir@/src/agent/libnxagent/libnxagent.la @top_srcdir@/src/db/libnxdb/libnxdb.la @top_srcdir@/src/libnetxms/libnetxms.la @EXEC_LIBS@

EXTRA_DIST = Makefile.w32
