# Copyright (C) 2026 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

bin_PROGRAMS = test-unit-ssh
test_unit_ssh_SOURCES = main.cpp \
	@top_srcdir@/src/agent/subagents/ssh/channel_proxy.cpp \
	@top_srcdir@/src/agent/subagents/ssh/keys.cpp \
	@top_srcdir@/src/agent/subagents/ssh/session.cpp \
	@top_srcdir@/src/agent/subagents/ssh/sp.cpp
test_unit_ssh_CPPFLAGS = @LIBSSH_CPPFLAGS@ -I@top_srcdir@/include -I@top_srcdir@/tests/include -I@top_srcdir@/build -I@top_srcdir@/src/agent/subagents/ssh
test_unit_ssh_LDFLAGS = @LIBSSH_LDFLAGS@ @EXEC_LDFLAGS@
test_unit_ssh_LDADD = @top_srcdir@/src/agent/libnxagent/libnxagent.la @top_srcdir@/src/libnetxms/libnetxms.la -lssh @EXEC_LIBS@
