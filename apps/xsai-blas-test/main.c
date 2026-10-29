#include <stddef.h>
#include <xsai_blas_test.h>

/* An AM image has no command line, so the case selection is fixed when the
 * image is built (see Makefile). */
#ifndef XSAI_BLAS_TEST_MODE
#define XSAI_BLAS_TEST_MODE "test"
#endif
#ifndef XSAI_BLAS_TEST_KERNEL
#define XSAI_BLAS_TEST_KERNEL NULL
#endif
#ifndef XSAI_BLAS_TEST_CASE
#define XSAI_BLAS_TEST_CASE NULL
#endif

int main(void) {
  return xsai_blas_test_run(XSAI_BLAS_TEST_MODE, XSAI_BLAS_TEST_KERNEL,
                            XSAI_BLAS_TEST_CASE);
}
