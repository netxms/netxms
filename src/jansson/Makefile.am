LIBS = @JANSSON_LIBS@

lib_LTLIBRARIES = libnxjansson.la
libnxjansson_la_SOURCES = \
	dtoa.c \
	dump.c \
	error.c \
	hashtable.c \
	hashtable_seed.c \
	load.c \
	memory.c \
	pack_unpack.c \
	strbuffer.c \
	strconv.c \
	utf.c \
	value.c \
	version.c
libnxjansson_la_CPPFLAGS=-I@top_srcdir@/include -I@top_srcdir@/include/jansson -DJANSSON_EXPORTS -I@top_srcdir@/build
libnxjansson_la_LDFLAGS = -no-undefined -export-symbols-regex '^(json|jansson)_' -version-info 11:0:7
libnxjansson_la_LIBADD = -lm

EXTRA_DIST = \
	hashtable.h \
	jansson.def \
	jansson_private.h \
	jansson_private_config.h \
	lookup3.h \
	strbuffer.h \
	utf.h
