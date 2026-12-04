# SYNOPSIS
#
#   CYTHON_CHECK([CYTHON_MIN_VERSION], [PYTHON_VERSION], [action-if-found], [action-if-not-found])
#
# DESCRIPTION
#
#   Look for variations on the cython binary name, including ones
#   that contain the PYTHON_VESRION parameter. For instance,
#   if PYTHON_VERSION is 3.6, look for cython-3.6, cython3.6, cython3, and cython
#   in that order. Each found binary is feature checked to determine
#   if its Cython version is greater than or equal to the supplied
#   CYTHON_MIN_VESRION parameter. The serach stops on the first binary
#   that meets this critia.
#
#   If this macro is successful, It will AC_SUBST the variable CYTHON
#   with the full path to the discovered binary. Also, "action-if-found"
#   is executed if supplied. If the macro fails to find cython,
#   "action-if-not-found" is executed if supplied.

AC_DEFUN([CYTHON_CHECK],[
 cython_min_version=$1
 python_version=$2
 found=untested
 python_major_version=$( echo ${python_version} | sed 's/\..*//' )
 AC_CACHE_CHECK([for a version of Cython >= ${cython_min_version}],
               [ac_cv_path_CYTHON],
               [AC_PATH_PROGS_FEATURE_CHECK([CYTHON],
                       [cython-${python_version} cython${python_version} cython${python_major_version} cython],
                       [cython_version=$(${ac_path_CYTHON} --version 2>&1 | sed -e 's/.*\s//')
                        AX_COMPARE_VERSION([${cython_version}],[ge],[$cython_min_version],
                       [ac_cv_path_CYTHON=$ac_path_CYTHON ac_path_CYTHON_found=:
		        found=true])],
                       [found=false])])
 # When CYTHON is specified (e.g. './configure CYTHON=/opt/cython/bin/cython3'),
 # 'ac_cv_path_CYTHON' variable is set to that value and the
 # AC_PATH_PROGS_FEATURE_CHECK skips the 'feature-test' part, which contains
 # version-checking logic. Hence, we handle that case here.
 AS_IF([ test "$found" = "untested" && test -n "$ac_cv_path_CYTHON" ], [
	 cython_version=$(${ac_cv_path_CYTHON} --version 2>&1 | sed -e 's/.*\s//')
	 AX_COMPARE_VERSION([${cython_version}],[ge],[$cython_min_version],
		 [found=true])
 ])
 AS_IF([test "$found" = "true"],
	[AC_SUBST([CYTHON], [$ac_cv_path_CYTHON])
	 m4_ifnblank([$3],[$3],[[:]])],
	[m4_ifnblank([$4],[$4],[[:]])])
])

# SYNOPSIS
#
#   CYTHON_COMPAT_CHECK([action-if-compatible], [action-if-not-compatible])
#
# DESCRIPTION
#
#   Verify that the Cython compiler in $CYTHON produces an extension
#   module that works with the python interpreter in $PYTHON. A small
#   test module is translated with $CYTHON, compiled and linked as a
#   shared object with $CC using $PYTHON_CPPFLAGS, and then imported
#   with $PYTHON. This catches Cython releases that generate C code that
#   is incompatible with the headers or runtime of the selected python,
#   which a simple version comparison cannot detect.
#
#   Must be called after AM_PATH_PYTHON, AX_PYTHON_DEVEL, and
#   CYTHON_CHECK have succeeded.

AC_DEFUN([CYTHON_COMPAT_CHECK],[
 AC_REQUIRE([AC_PROG_CC])
 AC_MSG_CHECKING([whether $CYTHON works with $PYTHON])
 cython_compat=no
 cython_compat_dir=conftest_cython.dir
 rm -rf $cython_compat_dir
 mkdir $cython_compat_dir
 cat > $cython_compat_dir/conftest_cython.pyx <<_CYEOF
from libc.stdlib cimport malloc, free

cdef class Box:
    cdef int *val
    def __cinit__(self, int v):
        self.val = <int *>malloc(sizeof(int))
        if self.val == NULL:
            raise MemoryError()
        self.val[[0]] = v
    def __dealloc__(self):
        free(self.val)
    @property
    def value(self):
        return self.val[[0]]

cpdef str check(int v):
    b = Box(v)
    try:
        raise ValueError(b.value)
    except ValueError as e:
        return "%d-%s" % (b.value, e.args[[0]])
_CYEOF
 AS_IF([(cd $cython_compat_dir &&
	 $CYTHON -3 --directive language_level=3 --fast-fail \
		conftest_cython.pyx -o conftest_cython.c) >&AS_MESSAGE_LOG_FD 2>&1],
	[AS_IF([(cd $cython_compat_dir &&
		 $CC $CFLAGS $CPPFLAGS $PYTHON_CPPFLAGS -fPIC -shared \
			conftest_cython.c -o conftest_cython.so $LDFLAGS) \
			>&AS_MESSAGE_LOG_FD 2>&1],
		[AS_IF([(cd $cython_compat_dir &&
			 test "`$PYTHON -c 'import conftest_cython; print(conftest_cython.check(7))'`" = "7-7") \
				>&AS_MESSAGE_LOG_FD 2>&1],
			[cython_compat=yes],
			[echo "failed to import Cython test module with $PYTHON" >&AS_MESSAGE_LOG_FD])],
		[echo "failed to compile Cython generated C code" >&AS_MESSAGE_LOG_FD])],
	[echo "failed to translate Cython test module" >&AS_MESSAGE_LOG_FD])
 rm -rf $cython_compat_dir
 AC_MSG_RESULT([$cython_compat])
 AS_IF([test "$cython_compat" = yes],
	[m4_ifnblank([$1],[$1],[[:]])],
	[m4_ifnblank([$2],[$2],[[:]])])
])
