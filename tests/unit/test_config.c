/* Host tests for the strict config parser and run-mode policy. */
#include <errno.h>
#include <string.h>
#include "irrigation/config.h"
#include "test_util.h"

static const char *GOOD =
    "# comment\n"
    "schema_version=1\nsensor_period_ms=100\nactuator_period_ms=50\n"
    "watchdog_period_ms=20\nstale_ms=350\nshutdown_deadline_ms=100\n"
    "ipc_timeout_ms=30\nmoisture_on_bp=2000\nmoisture_off_bp=8000\n"
    "recovery_samples=3\nring_capacity=64\ntelemetry_period_ms=500\n"
    "seed=3143\nfault_after_ms=2000\nlock_cpu_us=15000\nstress_cpu_us=180000\n"
    "run_duration_ms=6000\nhost_addr=10.0.2.2\nhost_port=43143\n"
    "role_key_dir=/data/irrigation/keys\n";

static int parse_with(const char *extra_or_replace, const char *drop_key)
{
    char buf[4096];
    run_config_t c;
    char err[128];
    const char *p = GOOD;
    size_t o = 0;
    while (*p) {
        size_t n = strcspn(p, "\n");
        if (!(drop_key && strncmp(p, drop_key, strlen(drop_key)) == 0)) {
            memcpy(buf + o, p, n);
            o += n;
            buf[o++] = '\n';
        }
        p += n + (p[n] == '\n');
    }
    buf[o] = '\0';
    if (extra_or_replace)
        strcat(buf, extra_or_replace);
    memset(&c, 0, sizeof c);
    return config_parse_buffer(&c, buf, err, sizeof err);
}

int main(void)
{
    run_config_t c;
    char err[128];
    mode_policy_t p;
    run_mode_t m;

    memset(&c, 0, sizeof c);
    CHECK_EQ(config_parse_buffer(&c, GOOD, err, sizeof err), 0);
    CHECK_EQ(c.stale_ms, 350);
    CHECK_EQ(c.moisture_on_bp, 2000);
    CHECK_EQ(c.seed, 3143);
    CHECK(strcmp(c.role_key_dir, "/data/irrigation/keys") == 0);

    CHECK_EQ(parse_with("bogus_key=1\n", NULL), EINVAL);          /* unknown */
    CHECK_EQ(parse_with("stale_ms=351\n", NULL), EINVAL);         /* duplicate */
    CHECK_EQ(parse_with(NULL, "stale_ms="), EINVAL);              /* missing */
    CHECK_EQ(parse_with("stale_ms=-1\n", "stale_ms="), EINVAL);   /* negative */
    CHECK_EQ(parse_with("stale_ms=12x\n", "stale_ms="), EINVAL);  /* junk */
    CHECK_EQ(parse_with("moisture_on_bp=9000\n", "moisture_on_bp="), EINVAL); /* on >= off */
    CHECK_EQ(parse_with("schema_version=2\n", "schema_version="), EINVAL);
    CHECK_EQ(parse_with("stale_ms\n", "stale_ms="), EINVAL);      /* no '=' */
    CHECK_EQ(parse_with("stale_ms = 400 \r\n", "stale_ms="), 0);  /* whitespace/CRLF */

    CHECK_EQ(run_mode_parse("resolution", &m), 0);
    CHECK_EQ(m, RUN_MODE_RESOLUTION);
    CHECK_EQ(run_mode_parse("fast", &m), EINVAL);

    run_mode_policy(RUN_MODE_BASELINE, &p);
    CHECK_EQ(p.broker_mutex_inherit, 0);
    CHECK_EQ(p.local_off_first, 0);
    CHECK_EQ(p.safety_ipc_unbounded, 1);
    run_mode_policy(RUN_MODE_PI_ONLY, &p);
    CHECK_EQ(p.broker_mutex_inherit, 1);
    CHECK_EQ(p.local_off_first, 0);
    run_mode_policy(RUN_MODE_IPC_ONLY, &p);
    CHECK_EQ(p.broker_mutex_inherit, 0);
    CHECK_EQ(p.local_off_first, 1);
    run_mode_policy(RUN_MODE_RESOLUTION, &p);
    CHECK_EQ(p.broker_mutex_inherit, 1);
    CHECK_EQ(p.local_off_first, 1);
    CHECK_EQ(p.safety_ipc_unbounded, 0);
    run_mode_policy(RUN_MODE_NORMAL, &p);
    CHECK_EQ(p.test_channels_enabled, 0);

    {
        char *argv_ok[] = { "x", "--config", "config/experiment.conf", "--run-id",
                            "1733000001-baseline-t01", "--mode", "baseline" };
        char *argv_bad[] = { "x", "--config", "config/experiment.conf", "--run-id",
                             "baseline-t01", "--mode", "baseline" };
        CHECK_EQ(config_from_args(&c, 7, argv_ok, err, sizeof err), 0);
        CHECK_EQ(c.run_nonce, 1733000001ull);
        CHECK_EQ(c.mode, RUN_MODE_BASELINE);
        CHECK(strcmp(c.evidence_dir, "evidence/1733000001-baseline-t01") == 0);
        CHECK_EQ(c.watchdog_period_ms, 20);
        CHECK_EQ(config_from_args(&c, 7, argv_bad, err, sizeof err), EINVAL);
    }
    TEST_MAIN_END("test_config");
}
