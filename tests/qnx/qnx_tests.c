/* qnx_tests runner (shared). See qnx_tests.h. */
#include <stdio.h>
#include <string.h>
#include "qnx_tests.h"

extern const qt_suite_t g0_suite __attribute__((weak));
extern const qt_suite_t p1_suite __attribute__((weak));
extern const qt_suite_t p2_suite __attribute__((weak));
extern const qt_suite_t p3_suite __attribute__((weak));
extern const qt_suite_t m4_suite __attribute__((weak));

static const char *verdict_name(qt_verdict_t v)
{
    return v == QT_PASS ? "PASS" : v == QT_FAIL ? "FAIL" : "BLOCKED";
}

static void csv_clean(char *s)
{
    for (; *s; s++)
        if (*s == ',' || *s == '\n' || *s == '\r')
            *s = ';';
}

int main(int argc, char **argv)
{
    const qt_suite_t *suites[] = { &g0_suite, &p1_suite, &p2_suite, &p3_suite, &m4_suite };
    const char *only = NULL, *out_path = NULL;
    FILE *out = NULL;
    int i, failed = 0, ran = 0;
    size_t s, c;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            out_path = argv[++i];
        else
            only = argv[i];
    }
    if (out_path != NULL) {
        out = fopen(out_path, "w");
        if (out == NULL) {
            perror(out_path);
            return 2;
        }
        fputs("suite,id,name,verdict,observed\n", out);
    }
    for (s = 0; s < sizeof suites / sizeof suites[0]; s++) {
        const qt_suite_t *su = suites[s];
        if (su == NULL)
            continue;
        if (only != NULL && strcmp(only, su->name) != 0)
            continue;
        for (c = 0; c < su->ncases; c++) {
            char obs[512] = "";
            qt_verdict_t v = su->cases[c].fn(obs, sizeof obs);
            csv_clean(obs);
            printf("RESULT,%s,%s,%s,%s\n", su->name, su->cases[c].id, verdict_name(v), obs);
            fflush(stdout);
            if (out)
                fprintf(out, "%s,%s,%s,%s,%s\n", su->name, su->cases[c].id,
                        su->cases[c].name, verdict_name(v), obs);
            if (v != QT_PASS)
                failed++;
            ran++;
        }
    }
    if (out)
        fclose(out);
    printf("qnx_tests: %d run, %d not PASS\n", ran, failed);
    return (ran == 0) ? 2 : (failed ? 1 : 0);
}
