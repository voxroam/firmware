/* Minimal dependency-free test helper. A test main returns TEST_RESULT(). */
#ifndef OMI_TEST_CHECK_H
#define OMI_TEST_CHECK_H

#include <stdio.h>

static int omi_test_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "  FAIL: %s  (%s:%d)\n", #cond, __FILE__, __LINE__); \
            omi_test_failures++;                                               \
        }                                                                      \
    } while (0)

#define TEST_RESULT() (omi_test_failures == 0 ? 0 : 1)

#endif /* OMI_TEST_CHECK_H */
