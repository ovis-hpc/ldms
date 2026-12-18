dnl Process this file with autoconf to produce a configure script.

AC_PREREQ(2.64)
AC_INIT([ovis-ldms],
        m4_esyscmd([config/git-version-gen --prefix 'v' .tarball-version]),
        [ovis-help@sandia.gov])
AC_CONFIG_MACRO_DIR([m4])
AC_CONFIG_SRCDIR([m4/Ovis-top.m4])
AC_CONFIG_AUX_DIR(config)
AM_CONFIG_HEADER(config.h)
AC_REQUIRE_AUX_FILE([tap-driver.sh])
AC_PROG_CC
gl_EARLY
AM_INIT_AUTOMAKE([foreign tar-pax])
m4_ifdef([AM_SILENT_RULES], [AM_SILENT_RULES([yes])])
AX_PREFIX_CONFIG_H_G(ovis-ldms-config.h,,,[
#ifndef OVIS_FLEX
/* If OVIS_LDMS_FLEXIBLE_ARRAY_MEMBER is undefined or 1, we use 0
   for flexible array size on non ISO C compilers,
   else we use empty [] per c99.
   If a compiler is found not supporting both flex arrays and
   0 size array declarations, it will need an OVIS_FLEX value of 1
   and all sizeof calls on the affected structures will need
   offsetof instead, as outlined in ac_c_flexible_array_member source.
*/
#if (OVIS_LDMS_FLEXIBLE_ARRAY_MEMBER + 0)
#define OVIS_FLEX 0
#else
#define OVIS_FLEX
#endif
/* A union of flexible array types is not allowed by gcc 4.
   If this changes in a future compiler, this define may need changing.
   The ldms metric value union needs this.
*/
#define OVIS_FLEX_UNION 0
#endif
])
AM_PROG_LIBTOOL
gl_INIT
AC_LIB_RPATH

dnl if LEX is not available, the configure still won't fail
AC_PROG_LEX
AC_PROG_LN_S

AC_PATH_PROG(FLEX, flex)
if test -z "$FLEX"; then
   AC_MSG_ERROR([You need the 'flex' lexer generator to compile LDMS])
fi
AC_ARG_VAR([BISON], [bison command])
AC_CHECK_PROG([BISON], [bison -y], [bison -y], [no])
AS_IF([test "x$BISON" = "xno"], [AC_MSG_ERROR([bison not found])])

dnl Checks for programs
AC_PROG_CXX
dnl Checks for typedefs, structures, and compiler characteristics.
AC_CHECK_SIZEOF(long)
AC_CHECK_SIZEOF(long double)
dnl Needed for per-product flags
AC_PROG_CC_C_O
AM_PROG_CC_C_O
AC_C_CONST
AC_C_FLEXIBLE_ARRAY_MEMBER

AC_ARG_VAR([RST2MAN], [rst2man command])
AC_CHECK_PROG([RST2MAN], [rst2man], [rst2man], [no])
AS_IF([test "x$RST2MAN" = "xno"],
      [AC_MSG_ERROR([rst2man not found. Please install python3-docutils package.])])
AM_CONDITIONAL([HAVE_RST2MAN], [test "x$RST2MAN" != "xno"])

OVIS_PKGLIBDIR

AC_LIB_HAVE_LINKFLAGS([jansson], [], [#include <jansson.h>])
AS_IF([test "x$HAVE_LIBJANSSON" = xno],
	[AC_MSG_ERROR([libjansson or jansson.h not found])])
AM_CONDITIONAL([HAVE_LIBJANSSON], [test "x$HAVE_LIBJANSSON" = xyes])

dnl change sharedstatedir default
test "$sharedstatedir" = '${prefix}/com' && sharedstatedir='${prefix}/var/lib'

#
# link and include flags for build to ensure self-consistency
#

# ideally, this should yield from lib/src ldms/src
# "-I$(top_builddir)/lib/src -I$(top_builddir)/ldms/src -I$(top_srcdir)/lib/src -I$(top_srcdir)/ldms/src"
# when all the includes are fixed.
dnl contrib should never be in this list
OPTION_INCLUDE_FLAGS([OVIS],[ \
	. \
	lib/src \
	lib/src/coll \
	lib/src/third \
	lib/src/ovis_util \
	lib/src/ovis_auth \
	lib/src/ovis_ctrl \
	lib/src/ovis_ev \
	lib/src/ovis_event \
	lib/src/ovis_json \
	lib/src/ovis_log \
	lib/src/ovis_thrstats \
	lib/src/ovis_histogram \
	lib/src/zap \
	lib/src/mmalloc \
	ldms/src \
	ldms/src/core \
	ldms/src/auth \
	ldms/src/ldmsd \
	ldms/src/sampler \
	ldms/src/store \
])

dnl contrib subdirs should never be in this list
OPTION_LIB_FLAGS([OVIS],[ \
	lib/src/coll \
	lib/src/third \
	lib/src/ovis_util \
	lib/src/ovis_auth \
	lib/src/ovis_ctrl \
	lib/src/ovis_ev \
	lib/src/ovis_event \
	lib/src/ovis_json \
	lib/src/ovis_log \
	lib/src/ovis_thrstats \
	lib/src/ovis_histogram \
	lib/src/zap \
	lib/src/mmalloc \
	ldms/src/core \
	ldms/src/auth \
	ldms/src/ldmsd \
	ldms/src/decomp/parsers \
	ldms/src/sampler \
	ldms/src/sampler/lustre \
	ldms/src/store \
])

## stuff from lib

AC_SEARCH_LIBS([clock_gettime],[rt posix4],[LDFLAGS_GETTIME=$LIBS])
AC_SUBST([LDFLAGS_GETTIME])
LIBS=""

OPTION_DEFAULT_ENABLE([ovis_event], [ENABLE_OVIS_EVENT])
OPTION_DEFAULT_ENABLE([mmalloc], [ENABLE_MMALLOC])
OPTION_DEFAULT_ENABLE([ovis_ctrl], [ENABLE_OVIS_CTRL])
OPTION_DEFAULT_ENABLE([ovis_auth], [ENABLE_OVIS_AUTH])
OPTION_DEFAULT_ENABLE([zap], [ENABLE_ZAP])
OPTION_DEFAULT_DISABLE([rdma], [ENABLE_RDMA])
OPTION_DEFAULT_DISABLE([nola], [ENABLE_NOLA])
OPTION_DEFAULT_DISABLE([ugni], [ENABLE_UGNI])

# PKG_PROG_PKG_CONFIG before all PKG_CHECK_MODULES may or not be called, per pkg.m4.
m4_ifndef([PKG_CHECK_MODULES],
      [m4_fatal([pkg.m4 not found. Please install pkg-config (Ubuntu) or pkgconfig (RHEL) package])])
PKG_PROG_PKG_CONFIG

# <rdc/rdc.h> fails to include <assert.h> in at least rocm 6.2.1, hence the
# include of assert.h here. No longer needed as of >=6.4.0
# rdc/rdc.h in at least ROCm 6.4.0/6.4.1 forgets to include <stdbool.h>,
# so we include it here for them before including <rdc/rdc.h> */
AC_LIB_HAVE_LINKFLAGS([rdc_bootstrap], [], [
#include <assert.h>
#include <stdbool.h>
#include <rdc/rdc.h>
])
AM_CONDITIONAL([HAVE_LIBRDC_BOOTSTRAP], [test "x$HAVE_LIBRDC_BOOTSTRAP" = xyes])

AC_LIB_HAVE_LINKFLAGS([rdc_ras], [], [])

AC_ARG_ENABLE([rdc],
	[AS_HELP_STRING([--enable-rdc], [Include components that depend upon AMD rdc tooling. @<:@default=no@:>@ for GPUs.])],
	[],
	[enable_rdc="check"])
AS_IF([test "x$enable_rdc" = xyes],[
	AS_IF([test "x$HAVE_LIBRDC_BOOTSTRAP" = xno],[
		AC_MSG_ERROR([librdc_bootstrap or rdc/rdc.h not found])
	])
])
AM_CONDITIONAL([ENABLE_RDC], [test "x$enable_rdc" != xno -a "x$HAVE_LIBRDC_BOOTSTRAP" = xyes])

dnl Check for AMD SMI library
dnl AMD SMI library detection using AC_LIB_HAVE_LINKFLAGS
dnl Automatically handles CPPFLAGS, LDFLAGS, and RPATH
AC_LIB_HAVE_LINKFLAGS([amd_smi], [], [#include <amd_smi/amdsmi.h>])

dnl Set up legacy variable names for compatibility with Makefile.am
if test "x$HAVE_LIBAMD_SMI" = xyes; then
	have_amd_smi=yes
	AMDSMI_INCS="$INCAMD_SMI"
	LTLIBAMDSMI="$LTLIBAMD_SMI"
	AC_SUBST([AMDSMI_INCS])
	AC_SUBST([LTLIBAMDSMI])
else
	have_amd_smi=no
fi

AC_ARG_ENABLE([amdsmi],
	[AS_HELP_STRING([--enable-amdsmi], [Include AMD SMI sampler for GPU monitoring @<:@default=check@:>@])],
	[],
	[enable_amdsmi="check"])
AS_IF([test "x$enable_amdsmi" = xyes],[
	AS_IF([test "x$have_amd_smi" = xno],[
		AC_MSG_ERROR([AMD SMI library not found. Use --with-libamd-smi-prefix=PATH])
	])
])
AM_CONDITIONAL([ENABLE_AMDSMI], [test "x$enable_amdsmi" != xno -a "x$have_amd_smi" = xyes])

dnl HSMP (CPU socket) metrics table in AMD SMI, used by amdgpu_sampler for
dnl per-rail socket energy on MI300A. amdsmi.h only declares it when
dnl ENABLE_ESMI_LIB is defined.
AMDSMI_HSMP_CFLAGS=""
AS_IF([test "x$enable_amdsmi" != xno -a "x$have_amd_smi" = xyes],[
	AC_MSG_CHECKING([for amdsmi_get_hsmp_metrics_table])
	amdsmi_save_CPPFLAGS="$CPPFLAGS"
	amdsmi_save_LIBS="$LIBS"
	CPPFLAGS="$CPPFLAGS $INCAMD_SMI"
	LIBS="$LIBAMD_SMI $LIBS"
	AC_LINK_IFELSE([AC_LANG_PROGRAM([[
#define ENABLE_ESMI_LIB
#include <amd_smi/amdsmi.h>
]], [[
amdsmi_hsmp_metrics_table_t t;
return (int)amdsmi_get_hsmp_metrics_table(0, &t);
]])],
		[AC_MSG_RESULT([yes])
		 AMDSMI_HSMP_CFLAGS="-DAMDGPU_HAVE_HSMP"],
		[AC_MSG_RESULT([no])])
	CPPFLAGS="$amdsmi_save_CPPFLAGS"
	LIBS="$amdsmi_save_LIBS"
])
AC_SUBST([AMDSMI_HSMP_CFLAGS])

have_zap=0

if test "$disable_zap" != "yes"; then
  have_zap=1
dnl we need libibverbs-devel and librdmacm-devel to support rdma
  if test "$enable_rdma" = "yes"; then
    AC_CHECK_HEADER([infiniband/verbs.h],
    [ AC_DEFINE([HAVE_VERBS_H] , [1], [Define to 1 if you have infiniband/verbs.h.])
	IBVERBS_ENUM_CHECK([ibvwct_enums])
        if test "$ibvwct_enums" = "1"; then
		AC_DEFINE([HAVE_VERBS_IBVWCT_ENUMS], [1],
		[Defined to 1 if you have IBV_WC_T* enum values in verbs.h.])
	fi
	],
    [AC_MSG_ERROR([Missing header. libibverbs-devel not installed?])])

    AC_CHECK_HEADER([rdma/rdma_cma.h],
    [AC_DEFINE([HAVE_RDMA_CMA_H], [1],
               [Define to 1 if you have rdma/rdma_cma.h.])],
    [AC_MSG_ERROR([Missing header. librdmacm-devel not installed?])])
  fi
  if test "$enable_ugni" = "yes"; then
    PKG_CHECK_MODULES([UGNI], [cray-ugni],
		      [AC_DEFINE([HAVE_CRAY_UGNI],[1],[if cray-ugni module present.])],
		      AC_MSG_ERROR([pkg-config cray-ugni failed])
		      )
    PKG_CHECK_MODULES([RCA], [cray-rca],
		      [AC_DEFINE([HAVE_CRAY_RCA],[1],[if cray-rca module present.])],
		      AC_MSG_ERROR([pkg-config cray-rca failed])
		      )
  fi
  OPTION_WITH_CHECK([libfabric], [LIBFABRIC], [rdma/fabric.h],
		    [fabric], [fi_getinfo] )
fi
OPTION_WITH([libibverbs], [LIBIBVERBS])
OPTION_WITH([librdmacm], [LIBRDMACM])
dnl next bits need to be outside 'if' or cray fails.
AM_CONDITIONAL([ENABLE_libibverbs], [test "$HAVE_libibverbs" = "yes"])
AM_CONDITIONAL([ENABLE_librdmacm], [test "$HAVE_librdmacm" = "yes"])

AC_DEFINE_UNQUOTED([HAVE_ZAP],["$have_zap"],[configured with zap transport (1) or not (0)])
AX_CHECK_OPENSSL([],[AC_MSG_ERROR([openssl not found, and required by ldms])])

have_auth=0
if test "$enable_ovis_auth" = "yes"; then
	have_auth=1
	AUTH_LIB="-lovis_auth"
else
	AUTH_LIB=""
fi
AC_SUBST([AUTH_LIB])
AC_SUBST([HAVE_AUTH],[$have_auth])
AC_DEFINE_UNQUOTED([HAVE_AUTH],[$have_auth],[configured with authentication (1) or not (0)])

OPTION_DEFAULT_ENABLE([sock], [ENABLE_SOCK])
OPTION_DEFAULT_DISABLE([ugni], [ENABLE_UGNI])
OPTION_DEFAULT_DISABLE([zaptest], [ENABLE_ZAPTEST])
OPTION_DEFAULT_DISABLE([ovis_event_test], [ENABLE_OVIS_EVENT_TEST])
OPTION_DEFAULT_DISABLE([ovis_ev_test], [ENABLE_OVIS_EV_TEST])
OPTION_DEFAULT_DISABLE([etc], [ENABLE_ETC])

## stuff from ldms
OPTION_DEFAULT_ENABLE([scripts], [ENABLE_SCRIPTS])
OPTION_DEFAULT_DISABLE([slurmtest], [ENABLE_SLURMTEST])
OPTION_DEFAULT_DISABLE([developer], [ENABLE_DEVELOPER])
OPTION_DOC
OPTION_DEFAULT_DISABLE([ldms-test], [ENABLE_LDMS_TEST])

OPTION_DEFAULT_ENABLE([mmap], [ENABLE_MMAP])
OPTION_DEFAULT_ENABLE([perf], [ENABLE_PERF])
OPTION_DEFAULT_ENABLE([yaml], [ENABLE_YAML])

dnl Options for store
OPTION_DEFAULT_ENABLE([store], [ENABLE_STORE])
OPTION_DEFAULT_ENABLE([flatfile], [ENABLE_FLATFILE])
OPTION_DEFAULT_ENABLE([csv], [ENABLE_CSV])
OPTION_DEFAULT_DISABLE([rabbitkw], [ENABLE_RABBITKW])
OPTION_DEFAULT_DISABLE([rabbitv3], [ENABLE_RABBITV3])

dnl AMQP
OPTION_DEFAULT_DISABLE([amqp], [ENABLE_AMQP])

dnl Options for contributed stores
OPTION_DEFAULT_DISABLE([tutorial-store],[ENABLE_TUTORIAL_STORE])

AC_ARG_ENABLE([timescale-store],
        [AS_HELP_STRING([--enable-timescale-store], [enable timescaledb store plugin])],
        [],
        [enable_timescale_store="check"])
AS_IF([test "x$enable_timescale_store" != xno ],[
        AC_LIB_HAVE_LINKFLAGS([pq], [], [#include <libpq-fe.h>])
        AS_IF([test "x$enable_timescale_store" != xcheck],[
                AS_IF([test "x$HAVE_LIBPQ" = xno],
                        [AC_MSG_ERROR([libpq or headers not found])])
        ])
])
AM_CONDITIONAL([ENABLE_TIMESCALE_STORE], [test "x$HAVE_LIBPQ" = xyes])

OPTION_DEFAULT_DISABLE([gpcdlocal], [ENABLE_GPCDLOCAL],[Required access to gpcd-support repository])
OPTION_WITH_OR_BUILD([gpcdlocal],[../gpcd-support],[gpcd],[gpcdlocal.sh], ,[gpcd])
OPTION_DEFAULT_DISABLE([sos], [ENABLE_SOS])
OPTION_WITH_OR_BUILD([sos],[../sos],[sos/src sos/include ods/src ods/include])

# This test is only for the older "kafka" store
OPTION_WITH_CHECK([kafka], [KAFKA], [librdkafka/rdkafka.h],
		  [rdkafka], [rd_kafka_new] )

AC_LIB_HAVE_LINKFLAGS([rdkafka], [], [#include <librdkafka/rdkafka.h>])
AC_LIB_HAVE_LINKFLAGS([avro], [], [#include <avro.h>])
AC_LIB_HAVE_LINKFLAGS([serdes], [], [#include <unistd.h>
#include <libserdes/serdes.h>
#include <libserdes/serdes-avro.h>])

AC_ARG_ENABLE([store-avro-kafka],
    [AC_HELP_STRING([--enable-store-avro-kafka], [require the store-avro-kafka @<:@default=check@:>@])],
    [],
    [enable_store_avro_kafka="check"])
AS_IF([test "x$enable_store_avro_kafka" != xno],[
    AS_IF([test "x$HAVE_LIBRDKAFKA" = xno],[
        AS_IF([test "x$enable_store_avro_kafka" = xyes],
            [AC_MSG_ERROR([store_avro_kafka requires librdkakfa])],
            [enable_store_avro_kafka="no"])
    ])
    AS_IF([test "x$HAVE_LIBAVRO" = xno],[
        AS_IF([test "x$enable_store_avro_kafka" = xyes],
            [AC_MSG_ERROR([store_avro_kafka requires libavro])],
            [enable_store_avro_kafka="no"])
    ])
    AS_IF([test "x$HAVE_LIBSERDES" = xno],[
        AS_IF([test "x$enable_store_avro_kafka" = xyes],
            [AC_MSG_ERROR([store_avro_kafka requires libserdes])],
            [enable_store_avro_kafka="no"])
    ])
])
AM_CONDITIONAL([ENABLE_STORE_AVRO_KAFKA], [test "x$enable_store_avro_kafka" != xno])
AM_CONDITIONAL([HAVE_LIBAVRO], [test "x$HAVE_LIBAVRO" != xno])
AM_CONDITIONAL([HAVE_LIBSERDES], [test "x$HAVE_LIBSERDES" != xno])

dnl Options for sampler
OPTION_DEFAULT_ENABLE([sampler], [ENABLE_SAMPLER])
OPTION_DEFAULT_DISABLE([kgnilnd], [ENABLE_KGNILND])
OPTION_DEFAULT_ENABLE([lustre], [ENABLE_LUSTRE])
OPTION_DEFAULT_DISABLE([jobid], [ENABLE_JOBID])
OPTION_DEFAULT_ENABLE([clock], [ENABLE_CLOCK])
OPTION_DEFAULT_ENABLE([synthetic], [ENABLE_SYNTHETIC])
OPTION_DEFAULT_ENABLE([varset], [ENABLE_VARSET])
OPTION_DEFAULT_ENABLE([lnet_stats], [ENABLE_LNET_STATS])
OPTION_DEFAULT_ENABLE([meminfo], [ENABLE_MEMINFO])
OPTION_DEFAULT_ENABLE([file_importer], [ENABLE_FILE_IMPORTER])
OPTION_DEFAULT_ENABLE([cxi_sampler], [ENABLE_CXI_SAMPLER])
OPTION_DEFAULT_ENABLE([curated_metrics], [ENABLE_CURATED_METRICS])
OPTION_DEFAULT_ENABLE([coretemp], [ENABLE_CORETEMP])
OPTION_DEFAULT_ENABLE([filesingle], [ENABLE_FILESINGLE])
OPTION_DEFAULT_DISABLE([msr_interlagos], [ENABLE_MSR_INTERLAGOS])
OPTION_DEFAULT_ENABLE([array_example], [ENABLE_ARRAY_EXAMPLE])
OPTION_DEFAULT_ENABLE([hello_stream], [ENABLE_HELLO_STREAM])
OPTION_DEFAULT_ENABLE([hello_ldms_msg], [ENABLE_HELLO_LDMS_MSG])
OPTION_DEFAULT_ENABLE([blob_stream], [ENABLE_BLOB_STREAM])
OPTION_DEFAULT_ENABLE([blob_msg], [ENABLE_BLOB_MSG])
OPTION_DEFAULT_ENABLE([perfevent], [ENABLE_PERFEVENT])
OPTION_DEFAULT_DISABLE([mpi_sampler], [ENABLE_MPI_SAMPLER])
OPTION_DEFAULT_DISABLE([mpi_noprofile], [ENABLE_MPI_NOPROFILE])
if test -z "$ENABLE_MPI_SAMPLER_TRUE" ; then
	AX_MPI([:],[ AC_MSG_ERROR([MPICC required by mpi_sampler ])])
fi
OPTION_DEFAULT_ENABLE([procinterrupts], [ENABLE_PROCINTERRUPTS])
OPTION_DEFAULT_ENABLE([procnet], [ENABLE_PROCNET])
OPTION_DEFAULT_ENABLE([procnetdev], [ENABLE_PROCNETDEV])
OPTION_DEFAULT_ENABLE([procnfs], [ENABLE_PROCNFS])
OPTION_DEFAULT_ENABLE([dstat], [ENABLE_DSTAT])
OPTION_DEFAULT_ENABLE([procstat], [ENABLE_PROCSTAT])
OPTION_DEFAULT_ENABLE([llnl-edac], [ENABLE_LLNL_EDAC])
AM_CONDITIONAL([ENABLE_LLNL], [test "x$ENABLE_LLNL_EDAC_FALSE" = "x#"])
OPTION_DEFAULT_DISABLE([fptrans], [ENABLE_FPTRANS])

OPTION_DEFAULT_ENABLE([tsampler], [ENABLE_TSAMPLER])
OPTION_DEFAULT_ENABLE([cray_power_sampler], [ENABLE_CRAY_POWER_SAMPLER])
dnl cray_power_sampler won't build with --disable-tsampler

OPTION_DEFAULT_ENABLE([loadavg], [ENABLE_LOADAVG])
OPTION_DEFAULT_ENABLE([vmstat], [ENABLE_VMSTAT])
OPTION_DEFAULT_ENABLE([procdiskstats], [ENABLE_PROCDISKSTATS])
OPTION_DEFAULT_DISABLE([cray_system_sampler], [ENABLE_CRAY_SYSTEM_SAMPLER])
dnl spaceless names in the cray_system_sampler. Default is with spaces for reverse compatibility
OPTION_DEFAULT_ENABLE([spaceless_names], [ENABLE_SPACELESS_NAMES])
dnl aries_mmr is not part of the cray_system_sampler
OPTION_DEFAULT_DISABLE([aries-mmr], [ENABLE_ARIES_MMR], [Requires --enable-gpcd or --with-aries-libgpcd=libdir,incdir])
dnl linkstatus is not part of the cray_system_sampler
OPTION_DEFAULT_DISABLE([aries_linkstatus], [ENABLE_ARIES_LINKSTATUS], [Requires gpcdr to be set up with status metrics])
OPTION_DEFAULT_DISABLE([atasmart], [ENABLE_ATASMART])
OPTION_DEFAULT_ENABLE([generic_sampler], [ENABLE_GENERIC_SAMPLER])
dnl store_slurm and store_papi have always been built along with store_sos,
dnl so --enable-sos (or --with-sos=<path>) also enables them, unless they are
dnl explicitly disabled. Presetting enable_<feature> makes AC_ARG_ENABLE
dnl treat the option as given, so this must come before the
dnl OPTION_DEFAULT_DISABLE calls for those options.
if test -z "$ENABLE_SOS_TRUE"; then
	: ${enable_store_slurm=yes}
	: ${enable_store_papi=yes}
fi
OPTION_DEFAULT_DISABLE([darshan], [ENABLE_DARSHAN])
OPTION_DEFAULT_DISABLE([kokkos], [ENABLE_KOKKOS])
OPTION_DEFAULT_DISABLE([proc-streams], [ENABLE_PROC_STREAMS])
OPTION_DEFAULT_ENABLE([jobinfo-sampler], [ENABLE_JOBINFO])
OPTION_DEFAULT_DISABLE([ibm_occ], [ENABLE_IBM_OCC_SAMPLER])
OPTION_DEFAULT_DISABLE([appinfo], [ENABLE_APPINFO])
OPTION_DEFAULT_ENABLE([app-sampler], [ENABLE_APP_SAMPLER])
OPTION_DEFAULT_DISABLE([store-app], [ENABLE_STORE_APP])
OPTION_DEFAULT_DISABLE([store-slurm], [ENABLE_STORE_SLURM])
OPTION_DEFAULT_DISABLE([store-papi], [ENABLE_STORE_PAPI])
OPTION_DEFAULT_DISABLE([test_sampler], [ENABLE_TEST_SAMPLER])
OPTION_DEFAULT_DISABLE([list_sampler], [ENABLE_LIST_SAMPLER])
OPTION_DEFAULT_DISABLE([record_sampler], [ENABLE_RECORD_SAMPLER])
dnl test_sampler, list_sampler and record_sampler will also build with --enable-ldms-test
AM_CONDITIONAL([ENABLE_TEST_SAMPLER_LDMS_TEST], [test "x$ENABLE_LDMS_TEST_FALSE" = "x#" -o "x$ENABLE_TEST_SAMPLER_FALSE" = "x#"])
AM_CONDITIONAL([ENABLE_LIST_SAMPLER_LDMS_TEST], [test "x$ENABLE_LDMS_TEST_FALSE" = "x#" -o "x$ENABLE_LIST_SAMPLER_FALSE" = "x#"])
AM_CONDITIONAL([ENABLE_RECORD_SAMPLER_LDMS_TEST], [test "x$ENABLE_LDMS_TEST_FALSE" = "x#" -o "x$ENABLE_RECORD_SAMPLER_FALSE" = "x#"])
OPTION_DEFAULT_DISABLE([grptest], [ENABLE_GRPTEST])
dnl grptest will also build with --enable-ldms-test
AM_CONDITIONAL([ENABLE_GRPTEST_LDMS_TEST], [test "x$ENABLE_LDMS_TEST_FALSE" = "x#" -o "x$ENABLE_GRPTEST_FALSE" = "x#"])

dnl options for contributed samplers
OPTION_DEFAULT_DISABLE([ipmireader], [ENABLE_IPMIREADER])
OPTION_DEFAULT_DISABLE([tutorial-sampler],[ENABLE_TUTORIAL_SAMPLER])

dnl Variorum dependency support
AC_ARG_ENABLE([variorum],
    [AS_HELP_STRING([--enable-variorum], [require components that depend upon libvariorum (and libjansson) @<:@default=check@:>@])],
    [],
    [enable_variorum="check"])
AS_IF([test "x$enable_variorum" != xno],[
    PKG_CHECK_MODULES([variorum], [variorum >= 0.8], [variorum_version_check=yes], [variorum_version_check=no])
    AS_IF([test "x$enable_variorum" != xcheck],[
        AS_IF([test "x$variorum_version_check" = xno],
            [AC_MSG_ERROR([variorum pkgconfig file not found, or variorum version is not >= 0.8])])
    ])
    AC_LIB_HAVE_LINKFLAGS([variorum], [], [#include <variorum.h>
                           #include <variorum_topology.h>])
    AS_IF([test "x$enable_variorum" != xcheck],[
        AS_IF([test "x$HAVE_LIBVARIORUM" = xno],
            [AC_MSG_ERROR([libvariorum or headers not found])])
    ])
    AS_IF([test "x$enable_variorum" != xcheck],[
        AS_IF([test "x$HAVE_LIBJANSSON" = xno],
            [AC_MSG_ERROR([libjansson or headers not found])])
    ])
])
AM_CONDITIONAL([ENABLE_VARIORUM_SAMPLER], [test "x$enable_variorum" != no -a "x$HAVE_LIBVARIORUM" = xyes -a "x$variorum_version_check" = xyes -a "x$HAVE_LIBJANSSON" = xyes])

dnl check for libcurl if influx is configured
OPTION_DEFAULT_DISABLE([influx], [ENABLE_INFLUX])
if test -z "$ENABLE_INFLUX_TRUE"; then
	TMPLIBS="$LIBS"
	LIBS=""
	AC_CHECK_LIB(curl, curl_version, [],
		AC_MSG_ERROR([libcurl not found (required by influx).]))
	AC_CHECK_HEADER(curl/curl.h, [],
		AC_MSG_ERROR([`curl.h` not found (required by influx).]))
	LIBS="$TMPLIBS"
fi

AC_ARG_ENABLE([papi],
	[AS_HELP_STRING([--enable-papi], [require components that depend upon libpapi (and libpfm) @<:@default=check@:>@])],
	[],
	[enable_papi="check"])
AS_IF([test "x$enable_papi" != xno],[
	AC_LIB_HAVE_LINKFLAGS([papi], [], [#include <papi.h>])
	AS_IF([test "x$enable_papi" != xcheck],[
		AS_IF([test "x$HAVE_LIBPAPI" = xno],
			[AC_MSG_ERROR([libpapi or headers not found])])
	])
	AC_LIB_HAVE_LINKFLAGS([pfm], [], [#include <perfmon/pfmlib_perf_event.h>])
	AS_IF([test "x$enable_papi" != xcheck],[
		AS_IF([test "x$HAVE_LIBPFM" = xno],
			[AC_MSG_ERROR([libpfm or headers not found])])
	])
])
AM_CONDITIONAL([HAVE_LIBPAPI], [test "x$HAVE_LIBPAPI" = xyes])
AM_CONDITIONAL([HAVE_LIBPFM], [test "x$HAVE_LIBPFM" = xyes])
AM_CONDITIONAL([ENABLE_PAPI], [test "x$enable_papi" != xno -a "x$HAVE_LIBPAPI" = xyes -a "x$HAVE_LIBPFM" = xyes])

AC_LIB_HAVE_LINKFLAGS([ibmad], [], [#include <infiniband/mad.h>])
AM_CONDITIONAL([HAVE_LIBIBMAD], [test "x$HAVE_LIBIBMAD" = xyes])

AC_LIB_HAVE_LINKFLAGS([ibumad], [], [#include <infiniband/umad.h>])
AM_CONDITIONAL([HAVE_LIBIBUMAD], [test "x$HAVE_LIBIBUMAD" = xyes])

AC_LIB_HAVE_LINKFLAGS([osmcomp], [], [])
AM_CONDITIONAL([HAVE_LIBOSMCOMP], [test "x$HAVE_LIBOSMCOMP" = xyes])

CPPFLAGS_BACKUP=$CPPFLAGS
CPPFLAGS="$CPPFLAGS -I/usr/include/infiniband"
AC_CHECK_HEADERS([iba/ib_types.h], [], [])
AC_CHECK_HEADERS([complib/cl_nodenamemap.h], [], [])
CPPFLAGS=$CPPFLAGS_BACKUP
AM_CONDITIONAL([HAVE_IBA_IB_TYPES_H], [test "x$ac_cv_header_iba_ib_types_h" = xyes])
AM_CONDITIONAL([HAVE_COMPLIB_CL_NODENAMEMAP_H], [test "x$ac_cv_header_complib_cl_nodenamemap_h" = xyes])

AC_ARG_ENABLE([infiniband],
	[AS_HELP_STRING([--enable-infiniband], [require components that depend upon libibmad and libibumad @<:@default=check@:>@])],
	[],
	[enable_infiniband="check"])
AM_CONDITIONAL([ENABLE_INFINIBAND], [test "x$enable_infiniband" != xno])
AS_IF([test "x$enable_infiniband" = xyes],[
	AS_IF([test "x$HAVE_LIBIBMAD" = xno],
		[AC_MSG_ERROR([infiniband required libibmad or <infiniband/mad.h> not found])])
	AS_IF([test "x$HAVE_LIBIBUMAD" = xno],
		[AC_MSG_ERROR([infiniband required libibumad or <infiniband/umad.h> not found])])
	AS_IF([test "x$ac_cv_header_iba_ib_types_h" = xno],
		[AC_MSG_ERROR([infiniband required <infiniband/iba/ib_types.h> not found ])])
])

AC_ARG_ENABLE([ibnet],
	[AS_HELP_STRING([--enable-ibnet], [require the ibnet plugin @<:@default=check@:>@])],
	[],
	[enable_ibnet="check"])
AM_CONDITIONAL([ENABLE_IBNET], [test "x$enable_ibnet" != xno])
AS_IF([test "x$enable_ibnet" = xyes],[
	AS_IF([test "x$HAVE_LIBIBMAD" = xno],
		[AC_MSG_ERROR([ibnet required libibmad or <infiniband/mad.h> not found])])
	AS_IF([test "x$HAVE_LIBIBUMAD" = xno],
		[AC_MSG_ERROR([ibnet required libibumad or <infiniband/umad.h> not found])])
	AS_IF([test "x$HAVE_LIBOSMCOMP" = xno],
		[AC_MSG_ERROR([ibnet required libosmcomp not found])])
	AS_IF([test "x$ac_cv_header_complib_cl_nodenamemap_h" = xno],
		[AC_MSG_ERROR([ibnet required <infiniband/complib/cl_nodenamemap.h> not found ])])
])

AC_ARG_ENABLE([opa2],
	[AS_HELP_STRING([--enable-opa2], [require the opa2 plugin @<:@default=check@:>@])],
	[],
	[enable_opa2="check"])
AM_CONDITIONAL([ENABLE_OPA2], [test "x$enable_opa2" != xno])
AS_IF([test "x$enable_opa2" = xyes],[
	AS_IF([test "x$HAVE_LIBIBMAD" = xno],
		[AC_MSG_ERROR([opa2 required libibmad or <infiniband/mad.h> not found])])
	AS_IF([test "x$HAVE_LIBIBUMAD" = xno],
		[AC_MSG_ERROR([opa2 required libibumad or <infiniband/umad.h> not found])])
])

# enable tx2mon by default only when sensible.
AC_ARG_ENABLE([tx2mon],
	[AS_HELP_STRING([--enable-tx2mon], [require components that depend upon tx2mon header) @<:@default=check@:>@])],
	[],
	[enable_tx2mon="check"])
AS_IF([test "x$enable_tx2mon" != xno],[
	AC_CHECK_HEADER([tx2mon/mc_oper_region.h], [HAVE_TX2MON=yes; enable_tx2mon=yes], [HAVE_TX2MON=no], [#include <stdint.h>])
	AS_IF([test "x$enable_tx2mon" != xcheck],[
		AS_IF([test "x$HAVE_TX2MON" = xno], [AC_MSG_ERROR([tx2mon headers not found. Install tx2mon package and (at runtime) kernel module on ThunderX2 platforms.])])
	])
])
AM_CONDITIONAL([HAVE_TX2MON], [test "x$HAVE_TX2MON" = xyes])
AM_CONDITIONAL([ENABLE_TX2MON], [test "$enable_tx2mon" = "yes"])

dnl These all need sos. ENABLE_SOS (store_sos) is also turned on by
dnl --with-sos=<path>, so this makes a bad sos path an error too.
AS_IF([test -z "$ENABLE_SOS_TRUE" ||
       test -z "$ENABLE_KOKKOS_TRUE" ||
       test -z "$ENABLE_DARSHAN_TRUE" ||
       test -z "$ENABLE_PROC_STREAMS_TRUE" ||
       test -z "$ENABLE_STORE_APP_TRUE" ||
       test -z "$ENABLE_STORE_SLURM_TRUE" ||
       test -z "$ENABLE_STORE_PAPI_TRUE"],
      [REQUIRE_SOS=1])

dnl Other libraries
OPTION_DEFAULT_DISABLE([gemini-gpcdr], [ENABLE_GEMINI_GPCDR]) dnl use gpcdr for gemini (not mutually exclusive)
OPTION_DEFAULT_DISABLE([aries-gpcdr], [ENABLE_ARIES_GPCDR]) dnl use gpcdr for aries (not mutually exclusive)

OPTION_DEFAULT_DISABLE([cray-nvidia], [ENABLE_CRAY_NVIDIA])
OPTION_DEFAULT_DISABLE([cray-nvidia-inc], [ENABLE_CRAY_NVIDIA_INC])
OPTION_WITH([cray-nvidia-inc], [CRAY_NVIDIA_INC]) dnl for the path to nvidia include

dnl Will need to have the NVIDIA library in the LD_LIBRARY_PATH
OPTION_DEFAULT_DISABLE([cray-hss-devel], [ENABLE_CRAY_HSS_DEVEL])
OPTION_WITH([cray-hss-devel], [CRAY_HSS_DEVEL],[/usr])

# for aries_mmr
OPTION_ARIES_MMR

dnl munge
OPTION_WITH_CHECK([munge], [MUNGE], [munge.h], [munge], [munge_encode])

LDMSD_PLUGIN_LIBPATH=${pkglibdir}
AC_SUBST(LDMSD_PLUGIN_LIBPATH)

dnl Check for pthread support
AC_CHECK_LIB(pthread, pthread_mutex_init, [],
    AC_MSG_ERROR([pthread library not found.  ldms requires libpthread.]))
dnl save LIBS variable.
TMPLIBS="$LIBS"
LIBS=""

dnl no clock_gettime on osx. see
dnl https://developer.apple.com/library/mac/qa/qa1398/_index.html
AC_SEARCH_LIBS([clock_gettime],[rt posix4],[LDFLAGS_GETTIME=$LIBS])
LIBS=""
AC_SUBST([LDFLAGS_GETTIME])

OVIS_AUTH_LIBS="${AUTH_LIB} ${LDFLAGS_GETTIME} ${OPENSSL_LIBS}"
AC_SUBST(OVIS_AUTH_LIBS)

dnl Check for libreadline
AX_LIB_READLINE
LDFLAGS_READLINE=$LIBS
AC_SUBST([LDFLAGS_READLINE])
LIBS=$TMPLIBS

dnl GEOPM telemetry support
AC_ARG_WITH([geopm],
        [AS_HELP_STRING([--with-geopm@<:@=DIR@:>@],
                [build GEOPM telemetry sampler @<:@default=check@:>@])],
                [AS_IF([test "x$withval" != xyes -a "x$withval" != xno],
                        [GEOPM_CFLAGS="-I$withval/include"
                         GEOPM_LDFLAGS="-L$withval/lib64 -L$withval/lib"]
                )],
        [with_geopm=check])
have_geopm=no
AC_SUBST([GEOPM_CFLAGS])
AC_SUBST([GEOPM_LDFLAGS])
AS_IF([test "x$with_geopm" != xno], [
        save_LDFLAGS=$LDFLAGS
        LDFLAGS="$LDFLAGS $GEOPM_LDFLAGS"
        save_CFLAGS=$CFLAGS
        CFLAGS="$CFLAGS $GEOPM_CFLAGS"
        save_CPPFLAGS=$CPPFLAGS
        CPPFLAGS="$CPPFLAGS $GEOPM_CFLAGS"
        have_geopm=yes
        AC_CHECK_HEADER([geopm_pio.h], [], [have_geopm=no])
        AC_CHECK_HEADER([geopm_topo.h], [], [have_geopm=no])
        AC_CHECK_LIB([geopmd], [geopm_pio_push_signal], [:], [have_geopm=no])
        AC_CHECK_LIB([geopmd], [geopm_pio_reset], [:], [have_geopm=no])
        CPPFLAGS=$save_CPPFLAGS
        CFLAGS=$save_CFLAGS
        LDFLAGS=$save_LDFLAGS
        AS_IF([test "x$have_geopm" = xno -a "x$with_geopm" != xcheck],
                [AC_MSG_ERROR([--with-geopm was given, but GEOPM headers or libgeopmd were not found])])
])
AM_CONDITIONAL([ENABLE_GEOPM_SAMPLER], [test x$have_geopm = xyes])
AM_COND_IF([ENABLE_GEOPM_SAMPLER],[
        AC_DEFINE([ENABLE_GEOPM_SAMPLER], [], [Build GEOPM telemetry sampler])
])
AC_MSG_CHECKING([whether to build GEOPM telemetry sampler])
AC_MSG_RESULT([$have_geopm])

dnl DAOS telemetry support
AC_ARG_WITH([daos],
	[AS_HELP_STRING([--with-daos],
		[build DAOS telemetry sampler @<:@default=check@:>@])],
		[AS_IF([test "x$withval" != xyes -a "x$withval" != xno],
			[DAOS_CFLAGS="-I$withval/include"
			 DAOS_LDFLAGS="-L$withval/lib64"]
		)],
	[with_daos=check])
have_daos=no
AC_SUBST([DAOS_CFLAGS])
AC_SUBST([DAOS_LDFLAGS])
AS_IF([test "x$with_daos" != xno], [
	save_LDFLAGS=$LDFLAGS
	LDFLAGS="$LDFLAGS $DAOS_LDFLAGS"
	save_CFLAGS=$CFLAGS
	CFLAGS="$CFLAGS $DAOS_CFLAGS"
	save_CPPFLAGS=$CPPFLAGS
	CPPFLAGS="$CPPFLAGS $DAOS_CFLAGS"
	AC_CHECK_HEADER(gurt/common.h, [have_daos=yes], [have_daos=no])
	AC_CHECK_HEADER(gurt/telemetry_common.h, [have_daos=yes], [have_daos=no])
	AC_CHECK_HEADER(gurt/telemetry_consumer.h, [have_daos=yes], [have_daos=no])
	AC_CHECK_LIB([gurt], [d_tm_init], [have_daos=yes], [have_daos=no])
	CPPFLAGS=$save_CPPFLAGS
	CFLAGS=$save_CFLAGS
	LDFLAGS=$save_LDFLAGS
])
AM_CONDITIONAL([ENABLE_DAOS_SAMPLER], [test x$have_daos = xyes])
AM_COND_IF([ENABLE_DAOS_SAMPLER],[
	AC_DEFINE([ENABLE_DAOS_SAMPLER], [], [Build DAOS telemetry sampler])
])
AC_MSG_CHECKING([for DAOS telemetry support])
AC_MSG_RESULT([$have_daos])

AC_ARG_WITH([slurm],
	[AS_HELP_STRING([--with-slurm],
			[support SLURM jobid information and more @<:@default=check@:>@])],
			[AS_IF([test "x$withval" != xyes -a "x$withval" != xno],
				[SLURM_CFLAGS="-I $withval/include"])],
	[with_slurm=check])
have_slurm=no
AC_SUBST([SLURM_CFLAGS])
AS_IF([test "x$with_slurm" != xno],[
	save_CFLAGS=$CFLAGS
	CFLAGS="$CFLAGS $SLURM_CFLAGS"
	AC_CHECK_HEADER([slurm/spank.h], [have_slurm=yes], [have_slurm=no])
	CFLAGS=$save_CFLAGS

	AS_IF([test "x$have_slurm=" = xno],[
		AS_IF([test "x$with_slurm" != xcheck],
			[AC_MSG_ERROR([<slurm/spank.h> not found. slurm installed?])],
			[AC_MSG_WARN([Disabling SLURM support.])])])
])
AM_CONDITIONAL([HAVE_SLURM], [test "x$have_slurm" = xyes])

OPTION_DEFAULT_ENABLE([spank_subscriber], [ENABLE_SPANK_SUBSCRIBER], [Builds sampler that subscribes to spank plugin])

AC_CHECK_HEADER([linux/netlink.h], [have_netlink=yes], [have_netlink=no])
AM_CONDITIONAL([HAVE_NETLINK], [test "x$have_netlink" = xyes])

dnl Always look for sos, so that its availability is known, but only treat
dnl a missing sos as an error when an enabled feature requires it
dnl (REQUIRE_SOS is set). Use --without-sos to skip the check entirely.
SOS_REQUIRED_BY="--enable-sos, --enable-kokkos, --enable-darshan, --enable-proc-streams, --enable-store-app, --enable-store-slurm, or --enable-store-papi"
have_sos=no
if test "x$WITH_SOS" = "xno"; then
	if test -n "$REQUIRE_SOS"; then
		AC_MSG_ERROR([--without-sos conflicts with an enabled option that requires sos ($SOS_REQUIRED_BY)])
	fi
elif test "x$WITH_SOS" = "xbuild" -a "x$enable_sos" = "xyes"; then
	dnl WITH_SOS defaults to "build" when --with-sos is not given, but
	dnl OPTION_WITH_OR_BUILD only sets up an in-tree staged sos when
	dnl --enable-sos is also given. In every other case (e.g. only
	dnl --enable-kokkos), sos must be found via --with-sos or the default
	dnl system paths, so it is checked in the else branch.
	AC_MSG_NOTICE([Using staged ovis-sos $SOS_LIB64DIR_FLAG $SOS_LIBDIR_FLAG])
	have_sos=yes
else
	OCFLAGS=$CFLAGS
	OCPPFLAGS=$CPPFLAGS
	OLIBS=$LIBS
	CFLAGS=$SOS_INCDIR_FLAG
	CPPFLAGS="$CPPFLAGS $SOS_INCDIR_FLAG"
	AC_CHECK_HEADER([sos/sos.h],
		[AC_CHECK_LIB([sos], [sos_container_open],
			[have_sos=yes],
			[sos_missing="libsos"],
			[$SOS_LIB64DIR_FLAG $SOS_LIBDIR_FLAG])],
		[sos_missing="sos/sos.h"])
	CFLAGS=$OCFLAGS
	CPPFLAGS=$OCPPFLAGS
	LIBS=$OLIBS
	if test "x$have_sos" != "xyes" -a -n "$REQUIRE_SOS"; then
		AC_MSG_FAILURE([$sos_missing not found: required by $SOS_REQUIRED_BY. Use --with-sos=<prefix> if sos is not installed in a default location.])
	fi
fi
AC_MSG_CHECKING([whether sos is available])
AC_MSG_RESULT([$have_sos])
AM_CONDITIONAL([HAVE_SOS], [test "x$have_sos" = "xyes"])
if test -n "$SOS_LIB64DIR"; then
	soslibdir="$SOS_LIB64DIR"
	plugins_rpath="$plugins_rpath:$SOS_LIB64DIR"
fi
if test -n "$SOS_LIBDIR"; then
	soslibdir="$SOS_LIBDIR"
	plugins_rpath="$plugins_rpath:$SOS_LIBDIR"
fi
AC_SUBST(soslibdir)

if test -z "$ENABLE_ATASMART_TRUE" ; then
	AC_CHECK_LIB(atasmart, sk_disk_smart_read_data, [],
		AC_MSG_ERROR([libatasmart not found. sampler_atasmart requires libatasmart and libatasmart-devel.]))
fi


if test -z "$ENABLE_RABBITV3_TRUE" -o -z "$ENABLE_RABBITKW_TRUE"; then
	AC_CHECK_LIB(rabbitmq, amqp_version, [],
		AC_MSG_ERROR([librabbitmq not found. store_rabbitv3 requires librabbitmq and amqp headers.]))
	AC_LANG_PUSH([C])
	AC_COMPILE_IFELSE([AC_LANG_PROGRAM(
[[#include <amqp.h>
#if ((AMQP_VERSION_MINOR < 7) && (AMQP_VERSION_MAJOR < 1))
#error "librabbitmq version < 0.7 not supported"
#endif
]])],
	[AC_DEFINE([HAVE_RABBITMQ],[],[Is librabbitmq >= 0.7.0 available?])],
	[ AC_MSG_ERROR([librabbitmq version > 0.7 not found])])
	AC_LANG_POP([C])
fi

dnl Decomposition config parsers.  Each parser is built if its library is
dnl found; at least one is required.  The default parser at run time is the
dnl first available of libfyaml, libyaml, jansson (see LDMSD_DECOMP_PARSER).
OPTION_WITH_CHECK([libfyaml], [LIBFYAML], [libfyaml.h], [fyaml],
		  [fy_document_build_from_file])
OPTION_WITH_CHECK([libyaml], [LIBYAML], [yaml.h], [yaml], [yaml_parser_load])
dnl OPTION_WITH_CHECK does not fail when a PATH is given but the check fails
AS_CASE(["x$with_libfyaml"], [x|xcheck|xno], [],
	[AS_IF([test -n "$HAVE_LIBFYAML_TRUE"],
	       [AC_MSG_ERROR([--with-libfyaml=$with_libfyaml given, but libfyaml was not found])])])
AS_CASE(["x$with_libyaml"], [x|xcheck|xno], [],
	[AS_IF([test -n "$HAVE_LIBYAML_TRUE"],
	       [AC_MSG_ERROR([--with-libyaml=$with_libyaml given, but libyaml was not found])])])
decomp_parsers=""
AS_IF([test -z "$HAVE_LIBFYAML_TRUE"], [decomp_parsers="$decomp_parsers libfyaml"])
AS_IF([test -z "$HAVE_LIBYAML_TRUE"], [decomp_parsers="$decomp_parsers libyaml"])
AS_IF([test "x$HAVE_LIBJANSSON" = "xyes"], [decomp_parsers="$decomp_parsers jansson"])
AS_IF([test -z "$decomp_parsers"],
      [AC_MSG_ERROR([No decomposition config parser available. Install libfyaml, libyaml (libyaml-devel), or jansson.])])
AC_MSG_NOTICE([decomposition config parsers:$decomp_parsers])
dnl Reset LIBS variable.
LIBS=""

AC_ARG_ENABLE([python],
	[AS_HELP_STRING([--disable-python], [disable the LDMS python API])],
	[want_python=$enableval],
	[want_python="check"])
dnl --disable-ldms-python is deprecated, and we should remove it in 5.X
AC_ARG_ENABLE([ldms-python],
	[AS_HELP_STRING([--disable-ldms-python], [disable the LDMS python API (deprecated)])],
	[want_python=$enableval])

AC_ARG_VAR([CYTHON], [Cython compiler command])

dnl ldms's python APIs and programs
dnl We make the assumption that if AM_PATH_PYTHON succeeds, that AX_PYTHON_DEVEL
dnl is very likely to succeed as well.
python_found=false
cython_found=false
cython_incompatible=false
required_cython_version=0.29

AS_IF([test "x$want_python" != xno], [
	AM_PATH_PYTHON([3.6],
		[AX_PYTHON_DEVEL([>='3.6'])
			pkgpythondir="${pythondir}/ovis_ldms"
			pkgpyexecdir="${pkgpythondir}"
			python_found=true
			CYTHON_CHECK([$required_cython_version], [$PYTHON_VERSION],
				[CYTHON_COMPAT_CHECK([cython_found=true],
					[cython_found=false
					 cython_incompatible=true])],
				[cython_found=false])],
		[python_found=false
		 cython_found=false])

	AS_IF([test "$python_found" = false],
		[AS_IF([test "x$want_python" = xyes],
			[AC_MSG_ERROR([python not found])],
			[AC_MSG_WARN([python not found])])])
	AS_IF([test "$cython_incompatible" = true],
		[AS_IF([test "x$want_python" = xyes],
			[AC_MSG_ERROR([$CYTHON does not work with $PYTHON (see config.log)])],
			[AC_MSG_WARN([$CYTHON does not work with $PYTHON (see config.log)])])],
	      [test "$cython_found" = false],
		[AS_IF([test "x$want_python" = xyes],
			[AC_MSG_ERROR([cython >= $required_cython_version not found])],
			[AC_MSG_WARN([cython >= $required_cython_version not found])])])
])
AM_CONDITIONAL([ENABLE_PYTHON], [test "$python_found" = true -a "$cython_found" = true])

dnl automake <= 1.16.1 installs a py-compile helper that always imports
dnl the "imp" module, which was removed in Python 3.12. automake 1.16.2
dnl uses importlib with Python 3 (and imp only with Python 2), and 1.17
dnl drops imp entirely. If the py-compile in our aux dir always imports
dnl imp, byte-compile with util/py-compile instead.
dnl This checks the file itself rather than the automake version, because
dnl a release tarball contains whatever py-compile the person running
dnl autogen.sh had.
AC_MSG_CHECKING([whether $ac_aux_dir/py-compile works with Python >= 3.12])
AS_IF([grep -E '^import( |.*[[ ,]])imp( |,|$)' "$ac_aux_dir/py-compile" >/dev/null 2>&1],
	[AC_MSG_RESULT([no, using util/py-compile])
	 LDMS_PY_COMPILE='$(top_srcdir)/util/py-compile'],
	[AC_MSG_RESULT([yes])
	 LDMS_PY_COMPILE='$(top_srcdir)/config/py-compile'])
AC_SUBST([LDMS_PY_COMPILE])

OPTION_WITH_PORT([LDMSD],[411])

dnl if cray_sampler set some other variables
if test "x$enable_cray_system_sampler" = "xyes"
then

	if test -z "$ENABLE_SPACELESS_NAMES_TRUE"; then
	   AC_DEFINE([HAVE_SPACELESS_NAMES],[1],[cray_system_sampler: Using spaceless names.])
	fi

	if !(test -z "$ENABLE_GEMINI_GPCDR_TRUE") && !(test -z "$ENABLE_ARIES_GPCDR_TRUE")
	then
		AC_MSG_ERROR([Must enable at least one of gemini-gpcdr, and aries-gpcdr with --enable-cray-system-sampler.])
	fi

	if test -z "$ENABLE_GEMINI_GPCDR_TRUE"
	then
	gpcdrfile="/sys/devices/virtual/gni/gpcdr0/metricsets/links/metrics"
	if ! test -f $gpcdrfile; then
	   AC_MSG_WARN([
	 ++++++++++++++++++++++++++++++++++++++++++++
	   GEMINI gpcdr interface not available:
	   $gpcdrfile
	   We hope your runtime environment has it.
	 ++++++++++++++++++++++++++++++++++++++++++++
	  ])
	  fi
	  AC_MSG_RESULT([Building gpcdr interface for GEMINI HSN metrics.])
	fi

	if test -z "$ENABLE_ARIES_GPCDR_TRUE"
	then
	gpcdrfile1="/sys/devices/virtual/gni/gpcdr0/metricsets/linktraffic/metrics"
	gpcdrfile2="/sys/devices/virtual/gni/gpcdr0/metricsets/linkstalled/metrics"
	gpcdrfile3="/sys/devices/virtual/gni/gpcdr0/metricsets/linksendstatus/metrics"
	gpcdrfile4="/sys/devices/virtual/gni/gpcdr0/metricsets/linkrecvstatus/metrics"
	if !(test -f $gpcdrfile1) || !(test -f $gpcdrfile2) || !(test -f $gpcdrfile3) || !(test -f $gpcdrfile4)
	then
	   AC_MSG_WARN([
	 ++++++++++++++++++++++++++++++++++++++++++++
	   ARIES gpcdr interface not available:
	   $gpcdrfile1 $gpcdrfile2 $gpcdrfile3 $gpcdrfile4
	   We hope your runtime environment has it.
	 ++++++++++++++++++++++++++++++++++++++++++++
	  ])
	  fi
	  AC_MSG_RESULT([Building gpcdr interface for ARIES HSN metrics.])
	fi

	if test -z "$ENABLE_CRAY_NVIDIA_TRUE"
	then
	  AC_DEFINE([HAVE_CRAY_NVIDIA],[1],[cray_system_sampler: Including option for NVIDIA metrics.])
	  AC_MSG_RESULT([cray_system_sampler: Including option for NVIDIA metrics.])
	else
	  AC_MSG_RESULT([cray_system_sampler: Not including option for NVIDIA metrics.])
	fi

	if test -z "$ENABLE_LUSTRE_TRUE"
	then
		AC_DEFINE([HAVE_LUSTRE],[1],[cray_system_sampler: Include option for LUSTRE metrics.])
		AC_MSG_RESULT([cray_system_sampler: Including option for LUSTRE metrics.])
	else
		AC_MSG_RESULT([cray_system_sampler: Not including option for LUSTRE metrics.])
	fi
fi

dnl Reset LIBS variable.

LIBS=""


## stuff from top
OPTION_DEFAULT_DISABLE([csv_check], [ENABLE_CSV_CHECK],[  requires C++,boost])
OPTION_EXTRA_BUILD_DIRS([third-plugins], [ENABLE_THIRD_PLUGINS], [THIRD_PLUGINS_DIRS])

if test -z "$ENABLE_CSV_CHECK_TRUE"
then
	AC_LANG_PUSH([C++])
	BOOST_REQUIRE( , AC_MSG_ERROR([csv_check enabled but boost not found.]))
	BOOST_STRING_ALGO
	AC_LANG_POP([C++])
	LIBS=""
fi

OPTION_GITINFO
OPTION_HOSTINFO

AC_ARG_WITH([dcgm],
  [AS_HELP_STRING([--with-dcgm],
    [Include code that depends on Nvidia DCGM @<:@default=check@:>@])],
  [],
  [with_dcgm=check])
LIBDCGM=
AS_IF([test "x$with_dcgm" != xno],
      [AC_CHECK_LIB([dcgm], [dcgmInit],
         [have_dcgm=true],
         [have_dcgm=false
          if test "x$with_dcgm" != xcheck; then
            AC_MSG_FAILURE([--with-dcgm was given, but test for dcgm failed])
          fi
         ])],
      [have_dcgm=false])
AM_CONDITIONAL([HAVE_DCGM], [test x$have_dcgm = xtrue])

AM_CONDITIONAL([SYSCONFDIR_NOT_ETC], [test "${sysconfdir}" != "/etc"])

AC_LIB_HAVE_LINKFLAGS([cxi], [], [
#include <stddef.h> /* libcxi.h fails to include this */
#include <string.h> /* cxi_prov_hw.h (included by libcxi.h) neglects to include this */
#include <libcxi/libcxi.h>
#include <cassini_cntr_desc.h> /* needed at least starting with shs-2.1.0 */
])
AM_CONDITIONAL([HAVE_LIBCXI], [test "x$HAVE_LIBCXI" = xyes])

AC_ARG_ENABLE([slingshot],
    [AS_HELP_STRING([--enable-slingshot], [require the slinghost related plugins @<:@default=check@:>@])],
    [],
    [enable_slingshot="check"])
AM_CONDITIONAL([ENABLE_SLINGSHOT], [test "x$enable_slingshot" != xno -a "x$HAVE_LIBCXI" = xyes])
AS_IF([test "x$enable_slingshot" = xyes],[
    AS_IF([test "x$HAVE_LIBCXI" = xno],
        [AC_MSG_ERROR([libcxi or its headers not found])])
])

AC_ARG_ENABLE([slingshot_switch],
    [AS_HELP_STRING([--enable-slingshot_switch], [require the slinghost on-switch plugins @<:@default=check@:>@])],
    [],
    [enable_slingshot_switch="check"])
AM_CONDITIONAL([ENABLE_SLINGSHOT_SWITCH], [test "x$enable_slingshot_switch" != xno])

AC_ARG_ENABLE([zfs],
    [AS_HELP_STRING([--enable-zfs], [require the zfs related plugins @<:@default=check@:>@])],
    [],
    [enable_zfs="check"])
dnl Check for libzfs without adding -lzfs to LIBS; only the zfs plugins
dnl should link against it (via their _LIBADD in the zfs_* Makefile.am).
HAVE_ZFS=no
zfs_save_LIBS="$LIBS"
AC_SEARCH_LIBS([zpool_vdev_name], [zfs], [HAVE_ZFS=yes])
LIBS="$zfs_save_LIBS"
AM_CONDITIONAL([ENABLE_ZFS], [test "x$enable_zfs" != xno -a "x$HAVE_ZFS" = xyes])
AS_IF([test "x$enable_zfs" = xyes],[
    AS_IF([test "x$HAVE_ZFS" = xno],
        [AC_MSG_ERROR([libzfs or its headers not found])])
])

AC_ARG_VAR([SETCAP], [setcap command])

OPTION_DEFAULT_DISABLE([cap-perfmon], [ENABLE_CAP_PERFMON],
		       [install ldmsd with cap_perfmon capability.])

if test -z "${ENABLE_CAP_PERFMON_TRUE}"; then
	AC_CHECK_PROG([SETCAP], [setcap], [setcap], [no])
	if test x"$SETCAP" != xno ; then
		SETCAP_CHECK_CMD="${SETCAP} -v cap_chown= /bin/sh"
		AC_MSG_NOTICE([SETCAP: ${SETCAP}])
		AC_MSG_NOTICE([SETCAP check command: ${SETCAP_CHECK_CMD}])
		AC_MSG_CHECKING([SETCAP])
		if ${SETCAP_CHECK_CMD} > /dev/null ; then
			AC_MSG_RESULT([OK])
		else
			AC_MSG_ERROR([SETCAP check command failed.])
		fi
	else
		AC_MSG_ERROR([

'setcap' not found. Please set SETCAP environment varaible to the 'setcap'
program (e.g. SETCAP=/usr/sbin/setcap). setcap binary can be found in these
packages:

    - libcap-progs (openSUSE)
    - libcap (RHEL)
    - libcap2-bin (Debian/Ubuntu)

		])
	fi
fi

# define substitutions for configvars and other sed-generated files.
# note carefully the escapes.
OVIS_DO_SUBST([LDMS_SUBST_RULE], ["sed \
-e 's,[[@]]VERSION[[@]],\$(VERSION),g' \
-e 's,[[@]]mandir[[@]],\$(mandir),g' \
-e 's,[[@]]localedir[[@]],\$(localedir),g' \
-e 's,[[@]]libdir[[@]],\$(libdir),g' \
-e 's,[[@]]psdir[[@]],\$(psdir),g' \
-e 's,[[@]]pdfdir[[@]],\$(pdfdir),g' \
-e 's,[[@]]dvidir[[@]],\$(dvidir),g' \
-e 's,[[@]]htmldir[[@]],\$(htmldir),g' \
-e 's,[[@]]infodir[[@]],\$(infodir),g' \
-e 's,[[@]]docdir[[@]],\$(docdir),g' \
-e 's,[[@]]includedir[[@]],\$(includedir),g' \
-e 's,[[@]]localstatedir[[@]],\$(localstatedir),g' \
-e 's,[[@]]sharedstatedir[[@]],\$(sharedstatedir),g' \
-e 's,[[@]]sysconfdir[[@]],\$(sysconfdir),g' \
-e 's,[[@]]datadir[[@]],\$(datadir),g' \
-e 's,[[@]]datarootdir[[@]],\$(datarootdir),g' \
-e 's,[[@]]libexecdir[[@]],\$(libexecdir),g' \
-e 's,[[@]]sbindir[[@]],\$(sbindir),g' \
-e 's,[[@]]bindir[[@]],\$(bindir),g' \
-e 's,[[@]]prefix[[@]],\$(prefix),g' \
-e 's,[[@]]exec_prefix[[@]],\$(exec_prefix),g' \
-e 's,[[@]]LDMSD_PLUGIN_LIBPATH[[@]],\$(LDMSD_PLUGIN_LIBPATH),g' \
-e 's,[[@]]ZAP_LIBPATH[[@]],\$(ZAP_LIBPATH),g' \
-e 's,[[@]]pkglibdir[[@]],\$(pkglibdir),g' \
-e 's,[[@]]plugins_rpath[[@]],\$(plugins_rpath),g' \
-e 's,[[@]]pythondir[[@]],\$(pythondir),g' \
-e 's,[[@]]SOS_LIB64DIR[[@]],\$(SOS_LIB64DIR),g' \
-e 's,[[@]]SOS_LIBDIR[[@]],\$(SOS_LIBDIR),g' \
"
])

AC_SUBST(ac_configure_args)
AC_SUBST(configure_input)

AC_DEFINE_UNQUOTED([LDMS_PREFIX],["$prefix"],[prefix])
AC_DEFINE_UNQUOTED([LDMS_DATADIR],["$datadir"],[datadir])
AC_DEFINE_UNQUOTED([LDMS_DATAROOTDIR],["$datarootdir"],[datarootdir])

AC_CONFIG_FILES([Makefile
docs/Makefile
util/Makefile
util/relocation/Makefile
lib/Doxyfile
lib/Makefile
lib/src/Makefile
lib/src/ovis_json/Makefile
lib/src/third/Makefile
lib/src/coll/Makefile
lib/src/mmalloc/Makefile
lib/src/ovis_ev/Makefile
lib/src/ovis_event/Makefile
lib/src/ovis_ctrl/Makefile
lib/src/ovis_util/Makefile
lib/src/ovis_auth/Makefile
lib/src/ovis_ref/Makefile
lib/src/ovis_log/Makefile
lib/src/ovis_thrstats/Makefile
lib/src/ovis_histogram/Makefile
lib/src/zap/Makefile
lib/src/zap/rdma/Makefile
lib/src/zap/fabric/Makefile
lib/src/zap/sock/Makefile
lib/src/zap/ugni/Makefile
lib/src/zap/test/Makefile
lib/etc/Makefile
lib/etc/ovis/Makefile
lib/etc/ld.so.conf.d/Makefile
gnulib/Makefile
ldms/Makefile
ldms/src/Makefile
ldms/src/core/Makefile
ldms/src/auth/Makefile
ldms/src/store/Makefile
ldms/src/sampler/Makefile
ldms/src/decomp/Makefile
ldms/src/decomp/parsers/Makefile
ldms/src/decomp/static/Makefile
ldms/src/decomp/as_is/Makefile
ldms/src/decomp/flex/Makefile
ldms/src/contrib/Makefile
ldms/src/sampler/blob_stream/Makefile
ldms/src/sampler/blob_msg/Makefile
ldms/src/store/stream/Makefile
ldms/src/store/test/Makefile
ldms/src/store/kokkos/Makefile
ldms/src/store/proc_store/Makefile
ldms/src/store/darshan/Makefile
ldms/src/store/kokkos_appmon/Makefile
ldms/src/store/papi/Makefile
ldms/src/store/slurm/Makefile
ldms/src/store/influx/Makefile
ldms/src/store/kafka/Makefile
ldms/src/store/avro_kafka/Makefile
ldms/src/store/store_flatfile/Makefile
ldms/src/store/store_app/Makefile
ldms/src/store/stream_dump/Makefile
ldms/src/contrib/store/Makefile
ldms/src/contrib/store/tutorial/Makefile
ldms/src/contrib/store/timescale/Makefile
ldms/src/sampler/sampler_atasmart/Makefile
ldms/src/sampler/clock/Makefile
ldms/src/sampler/dcgm_sampler/Makefile
ldms/src/sampler/dstat/Makefile
ldms/src/sampler/hello_stream/Makefile
ldms/src/sampler/hello_stream/stream_configs/Makefile
ldms/src/sampler/hello_ldms_msg/Makefile
ldms/src/sampler/filesingle/Makefile
ldms/src/sampler/fptrans/Makefile
ldms/src/sampler/lustre/Makefile
ldms/src/sampler/job_info/Makefile
ldms/src/sampler/job_info_slurm/Makefile
ldms/src/sampler/llnl/Makefile
ldms/src/sampler/lustre_newer/Makefile
ldms/src/sampler/lustre_mdc/Makefile
ldms/src/sampler/lnet_stats/Makefile
ldms/src/sampler/shm/Makefile
ldms/src/sampler/shm/shm_util/Makefile
ldms/src/sampler/shm/mpi_profiler/Makefile
ldms/src/sampler/cray_system_sampler/Makefile
ldms/src/sampler/aries_mmr/Makefile
ldms/src/sampler/aries_mmr/aries_mmr_set_configs/Makefile
ldms/src/sampler/ibmad_sampler/Makefile
ldms/src/sampler/ibmad_records_sampler/Makefile
ldms/src/sampler/ibnet/Makefile
ldms/src/sampler/sysclassib/Makefile
ldms/src/sampler/opa2/Makefile
ldms/src/sampler/perfevent/Makefile
ldms/src/sampler/procnet/Makefile
ldms/src/sampler/procnfs/Makefile
ldms/src/sampler/procnetdev/Makefile
ldms/src/sampler/procdiskstats/Makefile
ldms/src/sampler/amdgpu_sampler/Makefile
ldms/src/sampler/rdc_sampler/Makefile
ldms/src/sampler/slurm/Makefile
ldms/src/sampler/netlink/Makefile
ldms/src/sampler/spank/Makefile
ldms/src/sampler/papi/Makefile
ldms/src/sampler/appinfo_lib/Makefile
ldms/src/sampler/kgnilnd/Makefile
ldms/src/sampler/tx2mon/Makefile
ldms/src/sampler/msr_interlagos/Makefile
ldms/src/sampler/meminfo/Makefile
ldms/src/sampler/file_importer/Makefile
ldms/src/sampler/cxi_sampler/Makefile
ldms/src/sampler/curated_metrics/Makefile
ldms/src/sampler/procinterrupts/Makefile
ldms/src/sampler/procnetdev2/Makefile
ldms/src/sampler/variable/Makefile
ldms/src/sampler/procstat/Makefile
ldms/src/sampler/procstat2/Makefile
ldms/src/sampler/loadavg/Makefile
ldms/src/sampler/vmstat/Makefile
ldms/src/sampler/coretemp/Makefile
ldms/src/sampler/examples/Makefile
ldms/src/sampler/examples/array_example/Makefile
ldms/src/sampler/examples/synthetic/Makefile
ldms/src/sampler/examples/test_sampler/Makefile
ldms/src/sampler/examples/list_sampler/Makefile
ldms/src/sampler/examples/record_sampler/Makefile
ldms/src/sampler/ibm_occ/Makefile
ldms/src/sampler/syspapi/Makefile
ldms/src/sampler/app_sampler/Makefile
ldms/src/sampler/slingshot_metrics/Makefile
ldms/src/sampler/slingshot_info/Makefile
ldms/src/sampler/slingshot_switch/Makefile
ldms/src/sampler/json/Makefile
ldms/src/sampler/hweventpapi/Makefile \
ldms/src/sampler/rapl/Makefile \
ldms/src/sampler/tsampler/Makefile \
ldms/src/sampler/zfs_topvdevs/Makefile
ldms/src/sampler/zfs_leafvdevs/Makefile
ldms/src/sampler/zfs_zpool/Makefile
ldms/src/contrib/sampler/Makefile
ldms/src/contrib/sampler/daos/Makefile
ldms/src/contrib/sampler/daos/test/Makefile
ldms/src/contrib/sampler/ipmireader/Makefile
ldms/src/contrib/sampler/tutorial/Makefile
ldms/src/contrib/sampler/variorum_sampler/Makefile
ldms/src/contrib/sampler/geopm_sampler/Makefile
ldms/src/third-plugins/Makefile
ldms/src/ldmsd/Makefile
ldms/src/ldmsd/test/Makefile
ldms/scripts/Makefile
ldms/src/test/Makefile
ldms/etc/Makefile
ldms/etc/systemd/Makefile
ldms/python/Makefile
ldms/python/ldmsd/Makefile
ldms/python/cmds/Makefile
ldms/Doxyfile
ldms/scripts/ldmsd
ldms/scripts/envldms.sh
ldms/man/Makefile
] )

AC_CONFIG_FILES([
	util/relocation/bld_manifest.sh
	util/relocation/relocate-paths.sh
	ldms/scripts/ldms-wrapper
	ldms/scripts/ldms-static-test.sh
	ldms/scripts/pll-ldms-static-test.sh
	ldms/scripts/ldms_ban.sh
	ldms/scripts/ldms-plugins.sh
	ldms/scripts/ldms-py-subset_test.sh
	ldms/scripts/ldms-py-varset.sh
	ldms/scripts/ldms-py-syslog.sh
	ldms/scripts/ldms-py-rename.sh
	ldms/scripts/ldms-meminfo.sh
	ldms/scripts/ldms_local_opa2test.sh
	ldms/scripts/ldms-l2_test.sh
	ldms/src/test/ldms-run-static-tests.test
	ldms/src/test/ldms-static-test-list.sh
	ldms/src/test/ldms-static-test-bypass
	], [chmod a+x $ac_file]
)

AC_OUTPUT

if test "x$enable_rpath" != "xyes"; then
echo "TURNING libtool rpath into no-ops"
sed -i 's|^hardcode_libdir_flag_spec=.*|hardcode_libdir_flag_spec=""|g' libtool
sed -i 's|^runpath_var=LD_RUN_PATH|runpath_var=DIE_RPATH_DIE|g' libtool
fi
