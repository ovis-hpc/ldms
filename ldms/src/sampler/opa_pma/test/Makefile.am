include $(top_srcdir)/ldms/rules.mk

pkglib_LTLIBRARIES =
lib_LTLIBRARIES =
dist_man7_MANS =
dist_man1_MANS =
check_PROGRAMS =
check_LTLIBRARIES =
TESTS =

AM_CPPFLAGS = @OVIS_INCLUDE_ABS@ -I$(srcdir)/..
AM_LDFLAGS = @OVIS_LIB_ABS@

# Defined here as well as in ../Makefile.am: variables are not inherited
# by subdirectories.
COMMON_LIBADD = \
	$(top_builddir)/ldms/src/sampler/libsampler_base.la \
	$(top_builddir)/ldms/src/core/libldms.la \
	$(top_builddir)/lib/src/ovis_log/libovis_log.la \
	$(top_builddir)/lib/src/ovis_util/libovis_util.la \
	$(top_builddir)/lib/src/coll/libcoll.la \
	@LDFLAGS_GETTIME@

if ENABLE_OPA_PMA
# The mock replaces opa_pma_access.c, so the tests need neither libibumad
# nor a switch.  plugin_under_test.c #includes ../opa_pma.c.
check_PROGRAMS += test_opa_pma
test_opa_pma_SOURCES = test_opa_pma.c mocks.c mocks.h plugin_under_test.c
test_opa_pma_LDADD = $(COMMON_LIBADD)

TESTS += $(check_PROGRAMS)
endif
