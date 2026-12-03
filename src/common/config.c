/* Strict key=value configuration parser (contract v1, section 4).
 * Unknown keys, duplicate keys, missing keys and out-of-range values fail. */
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "irrigation/config.h"

enum kind { K_U32, K_U64, K_STR };

struct key_def {
    const char *name;
    enum kind kind;
    size_t offset;
    size_t size; /* for strings */
    uint64_t min, max;
};

#define U32(n, lo, hi) { #n, K_U32, offsetof(run_config_t, n), 0, lo, hi }
#define U64(n, lo, hi) { #n, K_U64, offsetof(run_config_t, n), 0, lo, hi }
#define STR(n)         { #n, K_STR, offsetof(run_config_t, n), sizeof(((run_config_t *)0)->n), 0, 0 }

static const struct key_def KEYS[] = {
    U32(schema_version, 1, 1),
    U32(sensor_period_ms, 1, 10000),
    U32(actuator_period_ms, 1, 10000),
    U32(watchdog_period_ms, 1, 10000),
    U32(stale_ms, 1, 60000),
    U32(shutdown_deadline_ms, 1, 60000),
    U32(ipc_timeout_ms, 1, 60000),
    U32(moisture_on_bp, 0, 10000),
    U32(moisture_off_bp, 0, 10000),
    U32(recovery_samples, 1, 1000),
    U32(ring_capacity, 1, 4096),
    U32(telemetry_period_ms, 1, 60000),
    U64(seed, 0, UINT64_MAX),
    U32(fault_after_ms, 0, 3600000),
    U32(lock_cpu_us, 0, 10000000),
    U32(stress_cpu_us, 0, 10000000),
    U32(run_duration_ms, 1, 3600000),
    STR(host_addr),
    U32(host_port, 1, 65535),
    STR(role_key_dir),
};
#define NKEYS (sizeof KEYS / sizeof KEYS[0])

static int fail(char *err, size_t errlen, int code, const char *fmt, ...)
{
    if (err != NULL && errlen > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, errlen, fmt, ap);
        va_end(ap);
    }
    return code;
}

static char *trim(char *s)
{
    char *e;
    while (*s && isspace((unsigned char)*s))
        s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = '\0';
    return s;
}

static int parse_u64(const char *s, uint64_t *out)
{
    char *end;
    unsigned long long v;
    if (*s == '\0' || *s == '-' || *s == '+')
        return EINVAL;
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || *end != '\0')
        return EINVAL;
    *out = (uint64_t)v;
    return 0;
}

int config_parse_buffer(run_config_t *cfg, const char *text, char *err, size_t errlen)
{
    unsigned char seen[NKEYS];
    char line[512];
    const char *p = text;
    unsigned lineno = 0;
    size_t i;

    memset(seen, 0, sizeof seen);
    while (*p) {
        size_t n = strcspn(p, "\n");
        char *k, *v, *eq;
        const struct key_def *d = NULL;
        lineno++;
        if (n >= sizeof line)
            return fail(err, errlen, EINVAL, "line %u too long", lineno);
        memcpy(line, p, n);
        line[n] = '\0';
        p += n;
        if (*p == '\n')
            p++;
        k = trim(line);
        if (*k == '\0' || *k == '#')
            continue;
        eq = strchr(k, '=');
        if (eq == NULL)
            return fail(err, errlen, EINVAL, "line %u: missing '='", lineno);
        *eq = '\0';
        v = trim(eq + 1);
        k = trim(k);
        for (i = 0; i < NKEYS; i++) {
            if (strcmp(KEYS[i].name, k) == 0) {
                d = &KEYS[i];
                break;
            }
        }
        if (d == NULL)
            return fail(err, errlen, EINVAL, "line %u: unknown key '%s'", lineno, k);
        if (seen[i])
            return fail(err, errlen, EINVAL, "line %u: duplicate key '%s'", lineno, k);
        seen[i] = 1;
        if (d->kind == K_STR) {
            size_t vl = strlen(v);
            if (vl == 0 || vl >= d->size)
                return fail(err, errlen, EINVAL, "line %u: bad length for '%s'", lineno, k);
            memcpy((char *)cfg + d->offset, v, vl + 1);
        } else {
            uint64_t x;
            if (parse_u64(v, &x) != 0 || x < d->min || x > d->max)
                return fail(err, errlen, EINVAL, "line %u: bad value for '%s'", lineno, k);
            if (d->kind == K_U32)
                *(uint32_t *)(void *)((char *)cfg + d->offset) = (uint32_t)x;
            else
                *(uint64_t *)(void *)((char *)cfg + d->offset) = x;
        }
    }
    for (i = 0; i < NKEYS; i++)
        if (!seen[i])
            return fail(err, errlen, EINVAL, "missing key '%s'", KEYS[i].name);
    if (cfg->moisture_on_bp >= cfg->moisture_off_bp)
        return fail(err, errlen, EINVAL, "moisture_on_bp must be < moisture_off_bp");
    return 0;
}

int config_load(run_config_t *cfg, const char *path, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    char buf[8192];
    size_t n;
    int rc;
    if (f == NULL)
        return fail(err, errlen, errno ? errno : ENOENT, "cannot open %s", path);
    n = fread(buf, 1, sizeof buf - 1, f);
    if (!feof(f)) {
        fclose(f);
        return fail(err, errlen, EFBIG, "%s too large", path);
    }
    fclose(f);
    buf[n] = '\0';
    if (memchr(buf, '\0', n) != NULL)
        return fail(err, errlen, EINVAL, "%s contains NUL", path);
    /* tolerate CRLF files: CR is whitespace and is trimmed per line */
    rc = config_parse_buffer(cfg, buf, err, errlen);
    if (rc == 0) {
        if (strlen(path) >= sizeof cfg->config_path)
            return fail(err, errlen, ENAMETOOLONG, "config path too long");
        strcpy(cfg->config_path, path);
    }
    return rc;
}

static const char *const MODE_NAMES[] = { "normal", "baseline", "pi_only", "ipc_only", "resolution" };
#define NMODES (sizeof MODE_NAMES / sizeof MODE_NAMES[0])

int run_mode_parse(const char *s, run_mode_t *out)
{
    size_t i;
    for (i = 0; i < NMODES; i++) {
        if (strcmp(s, MODE_NAMES[i]) == 0) {
            *out = (run_mode_t)i;
            return 0;
        }
    }
    return EINVAL;
}

const char *run_mode_name(run_mode_t m)
{
    if ((unsigned)m < NMODES)
        return MODE_NAMES[m];
    return "invalid";
}

void run_mode_policy(run_mode_t m, mode_policy_t *p)
{
    memset(p, 0, sizeof *p);
    switch (m) {
    case RUN_MODE_NORMAL:
        p->broker_mutex_inherit = 1;
        p->local_off_first = 1;
        break;
    case RUN_MODE_BASELINE:
        p->safety_ipc_unbounded = 1;
        p->test_channels_enabled = 1;
        break;
    case RUN_MODE_PI_ONLY:
        p->broker_mutex_inherit = 1;
        p->safety_ipc_unbounded = 1;
        p->test_channels_enabled = 1;
        break;
    case RUN_MODE_IPC_ONLY:
        p->local_off_first = 1;
        p->test_channels_enabled = 1;
        break;
    case RUN_MODE_RESOLUTION:
        p->broker_mutex_inherit = 1;
        p->local_off_first = 1;
        p->test_channels_enabled = 1;
        break;
    }
}

static int parse_run_id(run_config_t *cfg, const char *id, char *err, size_t errlen)
{
    const char *dash = strchr(id, '-');
    char num[24];
    size_t n, i;
    if (strlen(id) >= sizeof cfg->run_id)
        return fail(err, errlen, EINVAL, "run-id too long");
    for (i = 0; id[i]; i++) {
        char c = id[i];
        if (!(isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.'))
            return fail(err, errlen, EINVAL, "run-id has invalid character");
    }
    n = dash ? (size_t)(dash - id) : strlen(id);
    if (n == 0 || n >= sizeof num)
        return fail(err, errlen, EINVAL, "run-id must start with a u64 nonce");
    memcpy(num, id, n);
    num[n] = '\0';
    if (parse_u64(num, &cfg->run_nonce) != 0 || cfg->run_nonce == 0)
        return fail(err, errlen, EINVAL, "run-id nonce must be a non-zero u64");
    strcpy(cfg->run_id, id);
    return 0;
}

int config_from_args(run_config_t *cfg, int argc, char **argv, char *err, size_t errlen)
{
    const char *path = NULL, *id = NULL, *mode = NULL, *evdir = NULL;
    run_config_t cli;
    int i, rc;

    memset(&cli, 0, sizeof cli);
    for (i = 1; i < argc; i++) {
        const char **slot = NULL;
        if (strcmp(argv[i], "--config") == 0) slot = &path;
        else if (strcmp(argv[i], "--run-id") == 0) slot = &id;
        else if (strcmp(argv[i], "--mode") == 0) slot = &mode;
        else if (strcmp(argv[i], "--evidence-dir") == 0) slot = &evdir;
        else
            return fail(err, errlen, EINVAL, "unknown argument '%s'", argv[i]);
        if (i + 1 >= argc || *slot != NULL)
            return fail(err, errlen, EINVAL, "missing or repeated value for %s", argv[i]);
        *slot = argv[++i];
    }
    if (path == NULL || id == NULL || mode == NULL)
        return fail(err, errlen, EINVAL,
                    "usage: --config PATH --run-id NONCE-NAME "
                    "--mode normal|baseline|pi_only|ipc_only|resolution [--evidence-dir DIR]");
    if (run_mode_parse(mode, &cli.mode) != 0)
        return fail(err, errlen, EINVAL, "unknown mode '%s'", mode);
    rc = parse_run_id(&cli, id, err, errlen);
    if (rc != 0)
        return rc;
    if (evdir == NULL) {
        if (snprintf(cli.evidence_dir, sizeof cli.evidence_dir, "evidence/%s", cli.run_id)
            >= (int)sizeof cli.evidence_dir)
            return fail(err, errlen, ENAMETOOLONG, "evidence dir too long");
    } else {
        if (strlen(evdir) >= sizeof cli.evidence_dir)
            return fail(err, errlen, ENAMETOOLONG, "evidence dir too long");
        strcpy(cli.evidence_dir, evdir);
    }
    memset(cfg, 0, sizeof *cfg);
    rc = config_load(cfg, path, err, errlen);
    if (rc != 0)
        return rc;
    cfg->mode = cli.mode;
    cfg->run_nonce = cli.run_nonce;
    memcpy(cfg->run_id, cli.run_id, sizeof cfg->run_id);
    memcpy(cfg->evidence_dir, cli.evidence_dir, sizeof cfg->evidence_dir);
    return 0;
}
