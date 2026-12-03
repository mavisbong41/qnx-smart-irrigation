/* qnx_tests: target test runner. Each owner adds a file in tests/qnx/ that
 * defines one suite symbol (g0_suite, p1_suite, p2_suite, p3_suite,
 * m4_suite). Missing suites are skipped (weak references), so owners never
 * need to edit the runner.
 *
 * Usage on target: qnx_tests [SUITE] [--out results.csv]
 * Each test prints one line: RESULT,<suite>,<id>,<PASS|FAIL|BLOCKED>,<observed>
 */
#ifndef IRR_QNX_TESTS_H
#define IRR_QNX_TESTS_H

#include <stddef.h>

typedef enum { QT_PASS = 0, QT_FAIL = 1, QT_BLOCKED = 2 } qt_verdict_t;

typedef qt_verdict_t (*qt_fn)(char *observed, size_t cap);

typedef struct {
    const char *id;   /* e.g. "G0-03" or "T06" */
    const char *name;
    qt_fn fn;
} qt_case_t;

typedef struct {
    const char *name;
    const qt_case_t *cases;
    size_t ncases;
} qt_suite_t;

#endif
