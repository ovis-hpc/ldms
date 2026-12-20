include $(top_srcdir)/ldms/rules.mk

# The tests in test/ compile the plugin source themselves, with a mock in
# place of opa_pma_access.c.
SUBDIRS = . test

pkglib_LTLIBRARIES =
lib_LTLIBRARIES =
dist_man7_MANS =
dist_man1_MANS =

# Absolute libtool archive paths, as in ../dbus_sets/Makefile.am.
COMMON_LIBADD = \
	$(top_builddir)/ldms/src/sampler/libsampler_base.la \
	$(top_builddir)/ldms/src/core/libldms.la \
	$(top_builddir)/lib/src/ovis_util/libovis_util.la \
	$(top_builddir)/lib/src/coll/libcoll.la \
	@LDFLAGS_GETTIME@

AM_CPPFLAGS = @OVIS_INCLUDE_ABS@
AM_LDFLAGS = @OVIS_LIB_ABS@

# Opt-in: ENABLE_OPA_PMA comes from OPTION_DEFAULT_DISABLE in
# configure.ac, and LTLIBIBUMAD from its existing
# AC_LIB_HAVE_LINKFLAGS([ibumad]) check.  Only libibumad is needed, not
# libibmad.
if ENABLE_OPA_PMA
if ENABLE_OPA_PMA_MOCK
libopa_pma_la_SOURCES = opa_pma.c test/mocks.c opa_pma_access.h
else
libopa_pma_la_SOURCES = opa_pma.c opa_pma_access.c opa_pma_access.h
endif
libopa_pma_la_LIBADD = $(COMMON_LIBADD) $(LTLIBIBUMAD)
# -module: loaded by ldmsd with dlopen.  -avoid-version: no version suffix,
# so the file is libopa_pma.so and "load name=opa_pma" finds it.
# No -export-symbols-regex, so the test mocks can replace opma_* functions.
libopa_pma_la_LDFLAGS = -module -avoid-version
pkglib_LTLIBRARIES += libopa_pma.la
dist_man7_MANS += ldms-sampler_opa_pma.man
EXTRA_DIST = opa_pma_portmap.example opa_pma_decomp.json.example \
	     ldms-sampler_opa_pma.rst
endif

CLEANFILES = $(dist_man7_MANS)
