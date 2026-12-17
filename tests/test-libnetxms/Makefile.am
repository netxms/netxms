# Copyright (C) 2004 NetXMS Team <bugs@netxms.org>
#  
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without 
# modifications, as long as this notice is preserved.
# 
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-libnetxms
test_libnetxms_SOURCES = cc.cpp config.cpp crypto.cpp format.cpp gauge64.cpp geolocation.cpp json.cpp markdown.cpp mempool.cpp nxcp.cpp test-libnetxms.cpp proc.cpp queue.cpp regex.cpp schedule.cpp threads.cpp tp.cpp tzrule.cpp websocket.cpp zip.cpp
test_libnetxms_CPPFLAGS = -I@top_srcdir@/include -I../include -I@top_srcdir@/build
test_libnetxms_LDFLAGS = @EXEC_LDFLAGS@
test_libnetxms_LDADD = @top_srcdir@/src/libnetxms/libnetxms.la @EXEC_LIBS@

if USE_INTERNAL_JANSSON
test_libnetxms_LDADD += @top_srcdir@/src/jansson/libnxjansson.la
else
test_libnetxms_LDADD += -ljansson
endif

