MODULE = assess

pkglib_LTLIBRARIES = assess.la
assess_la_SOURCES = advisory.cpp advstore.cpp aitools.cpp config_dialects.cpp console.cpp dryrun.cpp enrichment.cpp evaluator.cpp findings.cpp main.cpp matching.cpp policy.cpp registry.cpp rules.cpp session.cpp subject.cpp triggers.cpp truststore.cpp webapi.cpp
assess_la_CPPFLAGS = -I@top_srcdir@/include -I@top_srcdir@/src/server/include -I@top_srcdir@/build
assess_la_LDFLAGS = -module -avoid-version
assess_la_LIBADD = ../../libnetxms/libnetxms.la ../libnxsrv/libnxsrv.la ../core/libnxcore.la

skillsdir = $(pkgdatadir)/skills
skills_DATA = device-assessment.md

EXTRA_DIST = \
	$(skills_DATA) \
	advisory.h \
	assess.h \
	evaluator.h

install-exec-hook:
	if test "x`uname -s`" = "xAIX" ; then OBJECT_MODE=@OBJECT_MODE@ $(AR) x $(DESTDIR)$(pkglibdir)/$(MODULE).a $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ ; rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).a ; fi
	mv -f $(DESTDIR)$(pkglibdir)/$(MODULE)@SHLIB_SUFFIX@ $(DESTDIR)$(pkglibdir)/$(MODULE).nxm
	rm -f $(DESTDIR)$(pkglibdir)/$(MODULE).la
