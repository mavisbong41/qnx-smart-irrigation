/* Minimal host test helpers. Host tests check portable logic only; they are
 * not QNX evidence. */
#ifndef IRR_TEST_UTIL_H
#define IRR_TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>

static int t_fail_count;
static int t_pass_count;

#define CHECK(cond) do { \
    if (cond) { t_pass_count++; } \
    else { t_fail_count++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a == _b) { t_pass_count++; } \
    else { t_fail_count++; fprintf(stderr, "FAIL %s:%d: %s == %s (%lld != %lld)\n", \
           __FILE__, __LINE__, #a, #b, _a, _b); } \
} while (0)

#define TEST_MAIN_END(name) do { \
    printf("%s: %d passed, %d failed\n", name, t_pass_count, t_fail_count); \
    return t_fail_count ? 1 : 0; \
} while (0)

#endif
