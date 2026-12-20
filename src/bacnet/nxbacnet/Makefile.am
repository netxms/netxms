bin_PROGRAMS = nxbacnet
nxbacnet_SOURCES = nxbacnet.cpp
nxbacnet_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/build
nxbacnet_LDFLAGS = @EXEC_LDFLAGS@
nxbacnet_LDADD = ../libnxbacnet/libnxbacnet.la ../../libnetxms/libnetxms.la @EXEC_LIBS@

if USE_INTERNAL_JANSSON
nxbacnet_LDADD += @top_srcdir@/src/jansson/libnxjansson.la
else
nxbacnet_LDADD += -ljansson
endif
