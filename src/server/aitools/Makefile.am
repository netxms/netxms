MODULE = aitools

pkglib_LTLIBRARIES = aitools.la
aitools_la_SOURCES = alarms.cpp connectivity.cpp dashboards.cpp datacoll.cpp devbackup.cpp evproc.cpp incidents.cpp kpi.cpp logs.cpp main.cpp nc.cpp nodehealth.cpp objects.cpp operational.cpp polling.cpp snmp.cpp traffic.cpp websvc.cpp
aitools_la_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/src/server/include -I@top_srcdir@/build
aitools_la_LDFLAGS = -module -avoid-version
aitools_la_LIBADD = ../../libnetxms/libnetxms.la ../libnxsrv/libnxsrv.la ../core/libnxcore.la

EXTRA_DIST = \
	aitools.h

SUBDIRS = prompts skills

install-exec-hook:
	if test "x`uname -s`" = "xAIX" ; then OBJECT_MODE=@OBJECT_MODE@ $(AR) x $(DESTDIR)$(pkglibdir)/$(MODULE).a $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ ; rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).a ; fi
	mv -f $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ $(DESTDIR)$(pkglibdir)/$(MODULE).nxm
	rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).la
