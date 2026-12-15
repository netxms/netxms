SUBAGENT = freebsd

pkglib_LTLIBRARIES = freebsd.la
freebsd_la_SOURCES = cpu.cpp disk.cpp freebsd.cpp hardware.cpp hypervisor.cpp iostat.cpp \
                     net.cpp packages.cpp proc.cpp services.cpp system.cpp
freebsd_la_CPPFLAGS=-I@top_srcdir@/include -I@top_srcdir@/build
freebsd_la_LDFLAGS = -module -avoid-version -export-symbols ../platform-subagent.sym
freebsd_la_LIBADD = ../../libnxagent/libnxagent.la ../../../libnetxms/libnetxms.la -lkvm -ldevstat

EXTRA_DIST = disk.h net.h freebsd_subagent.h

if !STATIC_BUILD
install-exec-hook:
	if test "x`uname -s`" = "xAIX" ; then OBJECT_MODE=@OBJECT_MODE@ $(AR) x $(DESTDIR)$(pkglibdir)/$(SUBAGENT).a $(DESTDIR)$(pkglibdir)/$(SUBAGENT)@SHLIB_SUFFIX@ ; rm -f $(DESTDIR)$(pkglibdir)/$(SUBAGENT).a ; fi
	mv -f $(DESTDIR)$(pkglibdir)/$(SUBAGENT)@SHLIB_SUFFIX@ $(DESTDIR)$(pkglibdir)/$(SUBAGENT).nsm
	rm -f $(DESTDIR)$(pkglibdir)/$(SUBAGENT).la
	rm -f $(DESTDIR)$(libdir)/libnsm_$(SUBAGENT)@SHLIB_SUFFIX@
	ln -s netxms/$(SUBAGENT).nsm $(DESTDIR)$(libdir)/libnsm_$(SUBAGENT)@SHLIB_SUFFIX@
endif
