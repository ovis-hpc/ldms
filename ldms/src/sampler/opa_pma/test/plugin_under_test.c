/*
 * Compiles the plugin source into the test program, so the tests link it
 * against mocks.c instead of the libibumad implementation of
 * opa_pma_access.h.  (Listing ../opa_pma.c as a source would need
 * automake's subdir-objects option, which LDMS doesn't use.)
 */
#include "../opa_pma.c"
