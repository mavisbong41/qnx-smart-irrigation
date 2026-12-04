/* TEST DOUBLE - NOT the P1 sensor module. See sensor_double.h. QNX only. */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "irrigation/config.h"
#include "irrigation/contract.h"
#include "irrigation/rt.h"
#include "sensor_double.h"

struct sensor_ctx {
    pthread_mutex_t lock; /* PTHREAD_PRIO_INHERIT, like the real edge locks */
    pthread_cond_t cond;     /* new snapshot / published count */
    pthread_cond_t stopcond; /* publisher period wait, signalled on stop */
    sensor_snapshot_t cur;
    int have;
    int stopping;
    sd_mode_t mode;
    uint16_t moisture_bp;
    uint64_t published;
    uint64_t period_ns;
    pthread_t th;
    int started;
};

static void *publisher_main(void *arg)
{
    sensor_ctx_t *s = arg;
    uint64_t next = mono_now_ns() + s->period_ns;
    for (;;) {
        uint64_t now;
        pthread_mutex_lock(&s->lock);
        /* absolute periodic release; sensor_stop() wakes this wait at once */
        while (!s->stopping && mono_now_ns() < next)
            (void)rt_cond_wait_until(&s->stopcond, &s->lock, next);
        next += s->period_ns;
        now = mono_now_ns();
        if (s->stopping) {
            pthread_mutex_unlock(&s->lock);
            break;
        }
        if (s->mode != SD_SILENT) {
            s->cur.seq++;
            s->cur.sampled_ns = now;
            s->cur.published_ns = now;
            s->cur.humidity_bp = 5500;
            s->cur.temp_centi = 2650;
            switch (s->mode) {
            case SD_FRESH:
                s->cur.moisture_bp = s->moisture_bp;
                s->cur.last_valid_moisture_ns = now;
                s->cur.quality_flags = SENSOR_Q_VALID;
                break;
            case SD_DUPLICATE:
                s->cur.quality_flags = SENSOR_Q_VALID;
                break;
            case SD_DROPOUT:
            default:
                s->cur.quality_flags = SENSOR_Q_FAULT;
                break;
            }
            s->have = 1;
            s->published++;
            pthread_cond_broadcast(&s->cond);
        }
        pthread_mutex_unlock(&s->lock);
        if (now > next) /* overrun: skip missed releases, keep the phase */
            while (next <= now)
                next += s->period_ns;
    }
    return NULL;
}

int sensor_create(sensor_ctx_t **out, const run_config_t *cfg, int anomaly_coid)
{
    sensor_ctx_t *s;
    int rc;
    (void)anomaly_coid;
    if (out == NULL || cfg == NULL || cfg->sensor_period_ms == 0)
        return EINVAL;
    *out = NULL;
    s = calloc(1, sizeof *s);
    if (s == NULL)
        return ENOMEM;
    s->period_ns = (uint64_t)cfg->sensor_period_ms * IRR_NS_PER_MS;
    s->mode = SD_SILENT;
    rc = rt_mutex_init(&s->lock, RT_MUTEX_INHERIT);
    if (rc == 0) {
        rc = rt_cond_init(&s->cond);
        if (rc == 0) {
            rc = rt_cond_init(&s->stopcond);
            if (rc != 0)
                pthread_cond_destroy(&s->cond);
        }
        if (rc != 0)
            pthread_mutex_destroy(&s->lock);
    }
    if (rc != 0) {
        free(s);
        return rc;
    }
    *out = s;
    return 0;
}

int sensor_start(sensor_ctx_t *s)
{
    int rc = rt_thread_create(&s->th, "sd_publisher", IRR_PRIO_SENSOR, publisher_main, s);
    if (rc == 0)
        s->started = 1;
    return rc;
}

int sensor_latest(sensor_ctx_t *s, sensor_snapshot_t *out)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    if (s->stopping)
        rc = ECANCELED;
    else if (!s->have)
        rc = ENODATA;
    else
        *out = s->cur;
    pthread_mutex_unlock(&s->lock);
    return rc;
}

int sensor_wait_next(sensor_ctx_t *s, uint64_t after_seq, uint64_t abs_mono_ns,
                     sensor_snapshot_t *out)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    while (!s->stopping && (!s->have || s->cur.seq <= after_seq)) {
        if (rt_cond_wait_until(&s->cond, &s->lock, abs_mono_ns) == ETIMEDOUT) {
            if (s->stopping || (s->have && s->cur.seq > after_seq))
                break;
            rc = s->have ? ETIMEDOUT : ENODATA;
            break;
        }
    }
    if (s->stopping)
        rc = ECANCELED;
    else if (rc == 0)
        *out = s->cur;
    pthread_mutex_unlock(&s->lock);
    return rc;
}

void sensor_stop(sensor_ctx_t *s)
{
    if (s == NULL)
        return;
    pthread_mutex_lock(&s->lock);
    s->stopping = 1;
    pthread_cond_broadcast(&s->cond);
    pthread_cond_broadcast(&s->stopcond);
    pthread_mutex_unlock(&s->lock);
    if (s->started) {
        pthread_join(s->th, NULL);
        s->started = 0;
    }
}

void sensor_destroy(sensor_ctx_t *s)
{
    if (s == NULL)
        return;
    pthread_cond_destroy(&s->stopcond);
    pthread_cond_destroy(&s->cond);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

uint64_t sd_set_feed(sensor_ctx_t *s, sd_mode_t mode, uint16_t moisture_bp)
{
    uint64_t lv;
    pthread_mutex_lock(&s->lock);
    s->mode = mode;
    if (mode == SD_FRESH)
        s->moisture_bp = moisture_bp;
    lv = s->cur.last_valid_moisture_ns;
    pthread_mutex_unlock(&s->lock);
    return lv;
}

uint64_t sd_last_valid(sensor_ctx_t *s)
{
    uint64_t lv;
    pthread_mutex_lock(&s->lock);
    lv = s->cur.last_valid_moisture_ns;
    pthread_mutex_unlock(&s->lock);
    return lv;
}

uint64_t sd_published(sensor_ctx_t *s)
{
    uint64_t n;
    pthread_mutex_lock(&s->lock);
    n = s->published;
    pthread_mutex_unlock(&s->lock);
    return n;
}

int sd_wait_published(sensor_ctx_t *s, uint64_t count, uint64_t abs_mono_ns)
{
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    while (s->published < count && !s->stopping) {
        if (rt_cond_wait_until(&s->cond, &s->lock, abs_mono_ns) == ETIMEDOUT) {
            rc = s->published >= count ? 0 : ETIMEDOUT;
            break;
        }
    }
    pthread_mutex_unlock(&s->lock);
    return rc;
}
