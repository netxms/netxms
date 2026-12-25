# Copyright (C) 2026 NetXMS Team <bugs@netxms.org>
#
# This file is free software; as a special exception the author gives
# unlimited permission to copy and/or distribute it, with or without
# modifications, as long as this notice is preserved.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY, to the extent permitted by law; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

# Device profiles for data driven network device driver (src/server/drivers/profile).
# Every *.json file in this directory is a profile file and every *.json file in "include"
# is a shared fragment. Files are not listed here: they are picked up by name pattern on
# install and dist, so adding a profile does not require any change in this file.

profilesdir = $(pkgdatadir)/device-profiles

install-data-local:
	$(MKDIR_P) $(DESTDIR)$(profilesdir)/include
	for f in $(srcdir)/*.json; do if test -f $$f; then $(INSTALL_DATA) $$f $(DESTDIR)$(profilesdir)/ || exit 1; fi; done
	for f in $(srcdir)/include/*.json; do if test -f $$f; then $(INSTALL_DATA) $$f $(DESTDIR)$(profilesdir)/include/ || exit 1; fi; done

uninstall-local:
	for f in $(srcdir)/*.json; do rm -f $(DESTDIR)$(profilesdir)/`basename $$f`; done
	for f in $(srcdir)/include/*.json; do rm -f $(DESTDIR)$(profilesdir)/include/`basename $$f`; done

dist-hook:
	$(MKDIR_P) $(distdir)/include
	cp -p $(srcdir)/*.json $(distdir)/
	cp -p $(srcdir)/include/*.json $(distdir)/include/
