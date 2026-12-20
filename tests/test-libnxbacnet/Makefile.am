# Copyright (C) 2004 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-libnxbacnet
test_libnxbacnet_SOURCES = test-libnxbacnet.cpp
test_libnxbacnet_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/tests/include -I@top_srcdir@/build
test_libnxbacnet_LDFLAGS = @EXEC_LDFLAGS@
test_libnxbacnet_LDADD = @top_srcdir@/src/libnetxms/libnetxms.la @top_srcdir@/src/bacnet/libnxbacnet/libnxbacnet.la @EXEC_LIBS@
