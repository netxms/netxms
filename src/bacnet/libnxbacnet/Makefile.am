SOURCES = client.cpp codec.cpp names.cpp services.cpp

lib_LTLIBRARIES = libnxbacnet.la

libnxbacnet_la_SOURCES = $(SOURCES)
libnxbacnet_la_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/build -DLIBNXBACNET_EXPORTS
libnxbacnet_la_LDFLAGS = -version-info $(NETXMS_LIBRARY_VERSION)
libnxbacnet_la_LIBADD = ../../libnetxms/libnetxms.la

EXTRA_DIST = \
	libnxbacnet.h
