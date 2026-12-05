#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "irrigation/metrics.h"
#include "irrigation/rt.h"
#include "irrigation/sensor.h"
#include "sensor_core.h"

struct sensor_ctx {
    run_config_t cfg;
    evlog_t *log;
    int anomaly_coid;
    bool test_mode;
    uint64_t period_ns, stale_ns, epoch, last_seq;

    pthread_mutex_t lock;
    pthread_cond_t raw_ready, changed;
    sensor_ring_t ring;
    sensor_snapshot_t snapshot, fault_note;
    bool have_fault, stopping;
    unsigned ready;
    uint64_t generation;
    int worker_error;

    /* Main serializes lifecycle calls. Only it owns the native handles. */
    int chid, coid;
    timer_t timer;
    bool timer_live, acquisition_live, filter_live, ack_live;
    pthread_t acquisition, filter, ack;
};

static void fail_worker(sensor_ctx_t *s, const char *task, int rc)
{
    char detail[EVLOG_DETAIL_MAX];
    snprintf(detail, sizeof detail, "rc=%d", rc);
    evlog_critical(s->log, task, "SENSOR_ERROR", 0, EVLOG_NO_SEQ, detail);

    pthread_mutex_lock(&s->lock);
    if (s->worker_error == 0)
        s->worker_error = rc;
    s->stopping = true;
    pthread_cond_broadcast(&s->raw_ready);
    pthread_cond_broadcast(&s->changed);
    pthread_mutex_unlock(&s->lock);
}

static bool worker_ready(sensor_ctx_t *s, const char *task, int priority)
{
    char detail[EVLOG_DETAIL_MAX];
    int observed = -1;
    int rc = rt_verify_self(priority, &observed);
    if (rc != 0) {
        fail_worker(s, task, rc);
        return false;
    }
    snprintf(detail, sizeof detail, "fifo_priority=%d", observed);
    evlog_event(s->log, task, "SENSOR_THREAD", 0, EVLOG_NO_SEQ, detail);
    pthread_mutex_lock(&s->lock);
    s->ready++;
    pthread_cond_broadcast(&s->changed);
    pthread_mutex_unlock(&s->lock);
    return true;
}

static bool is_stopping(sensor_ctx_t *s)
{
    pthread_mutex_lock(&s->lock);
    bool stopping = s->stopping;
    pthread_mutex_unlock(&s->lock);
    return stopping;
}

static void log_job(sensor_ctx_t *s, job_record_t *job, uint64_t cpu_start)
{
    uint64_t cpu_finish = thread_cpu_ns();
    job->finish_ns = mono_now_ns();
    job->cpu_ns = cpu_start && cpu_finish >= cpu_start ? cpu_finish - cpu_start : 0;
    job->outcome = job->finish_ns <= job->deadline_ns ? "OK" : "MISS";
    if (job->finish_ns > job->deadline_ns)
        evlog_event_at(s->log, job->finish_ns, 0, job->task, "DEADLINE_MISS",
                       job->job_id, (int64_t)job->job_id, "");
    evlog_job(s->log, job);
}

static void *acquisition_main(void *arg)
{
    sensor_ctx_t *s = arg;
    uint64_t next = s->epoch + s->period_ns;
    int timer_code = IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER);

    if (!worker_ready(s, "sensor", IRR_PRIO_SENSOR))
        return NULL;

    while (!is_stopping(s)) {
        struct _pulse pulse;
        if (MsgReceivePulse(s->chid, &pulse, sizeof pulse, NULL) == -1) {
            int rc = errno;
            if (rc == EINTR)
                continue;
            if (!is_stopping(s))
                fail_worker(s, "sensor", rc);
            break;
        }
        if (pulse.code != timer_code || is_stopping(s))
            continue;

        uint64_t received = mono_now_ns();
        if (received < next)
            continue;  /* Delayed, duplicate pulse for an already accounted release. */
        uint64_t cpu_start = thread_cpu_ns();
        uint64_t skipped = (received - next) / s->period_ns;
        uint64_t intended = next + skipped * s->period_ns;
        uint64_t seq = (s->last_seq += skipped + 1);
        next = intended + s->period_ns;

        char detail[EVLOG_DETAIL_MAX];
        snprintf(detail, sizeof detail, "planned_ns=%llu jitter_ns=%llu skipped=%llu",
                 (unsigned long long)intended, (unsigned long long)(received - intended),
                 (unsigned long long)skipped);
        evlog_event_at(s->log, received, 0, "sensor", "SENSOR_RELEASE", seq, seq, detail);
        if (skipped != 0)
            evlog_event_at(s->log, received, 1, "sensor", "SENSOR_OVERRUN", seq, seq, detail);
        evlog_event_at(s->log, received, 0, "sensor", "SENSOR_START", seq, seq, "");

        sensor_sample_t sample = sensor_simulate(&s->cfg, intended - s->epoch,
                                                received, seq);
        pthread_mutex_lock(&s->lock);
        bool stopping = s->stopping;
        bool dropped = !stopping && sensor_ring_push(&s->ring, &sample);
        uint64_t dropped_total = s->ring.dropped;
        pthread_cond_signal(&s->raw_ready);
        pthread_mutex_unlock(&s->lock);
        if (stopping)
            break;

        if (dropped) {
            snprintf(detail, sizeof detail, "dropped_total=%llu",
                     (unsigned long long)dropped_total);
            evlog_event(s->log, "sensor", "RING_DROP_OLDEST", seq, seq, detail);
        }
        job_record_t job = { .task = "sensor", .job_id = seq, .release_ns = intended,
                             .start_ns = received, .deadline_ns = next };
        log_job(s, &job, cpu_start);
        evlog_event_at(s->log, job.finish_ns, 0, "sensor", "SENSOR_END", seq, seq, "");
    }
    return NULL;
}

static void notify_anomaly(sensor_ctx_t *s, const sensor_snapshot_t *sample)
{
    int rc = ENOTCONN;
    if (s->anomaly_coid >= 0) {
        rc = MsgSendPulse(s->anomaly_coid, IRR_PRIO_ANOMALY_RX,
                          IRR_PULSE_CODE(IRR_PULSE_OFS_ANOMALY),
                          sample->quality_flags) == -1 ? errno : 0;
    }
    char detail[EVLOG_DETAIL_MAX];
    snprintf(detail, sizeof detail, "flags=%u rc=%d", sample->quality_flags, rc);
    evlog_critical(s->log, "filter", "ANOMALY_PULSE", sample->seq, sample->seq, detail);
}

static void *filter_main(void *arg)
{
    sensor_ctx_t *s = arg;
    sensor_filter_t filter = {0};
    bool in_dropout = false;

    if (!worker_ready(s, "filter", IRR_PRIO_FILTER))
        return NULL;

    for (;;) {
        sensor_sample_t raw;
        int rc = 0;
        pthread_mutex_lock(&s->lock);
        while (s->ring.count == 0 && !s->stopping && rc == 0)
            rc = pthread_cond_wait(&s->raw_ready, &s->lock);
        bool have_sample = !s->stopping && rc == 0 && sensor_ring_pop(&s->ring, &raw);
        pthread_mutex_unlock(&s->lock);
        if (rc != 0)
            fail_worker(s, "filter", rc);
        if (!have_sample)
            break;

        uint64_t started = mono_now_ns();
        uint64_t cpu_start = thread_cpu_ns();
        pthread_mutex_lock(&s->lock);
        if (s->stopping) {
            pthread_mutex_unlock(&s->lock);
            break;
        }
        enum sensor_result result = sensor_filter_sample(&filter, &raw, mono_now_ns(), s->stale_ns);
        if (result == SENSOR_IGNORED) {
            pthread_mutex_unlock(&s->lock);
            evlog_event(s->log, "filter", "SAMPLE_INVALID", raw.seq, raw.seq, "replay_or_future");
            continue;
        }

        bool fault_began = result == SENSOR_DROPOUT && !in_dropout;
        bool restored = result == SENSOR_ACCEPTED && in_dropout;
        if (result == SENSOR_DROPOUT)
            in_dropout = true;
        else if (restored)
            in_dropout = false;

        s->snapshot = filter.latest;
        if (fault_began && !s->have_fault) {
            s->fault_note = s->snapshot;
            s->have_fault = true;
        }
        pthread_cond_broadcast(&s->changed);
        pthread_mutex_unlock(&s->lock);

        const sensor_snapshot_t *sample = &filter.latest;
        char detail[EVLOG_DETAIL_MAX];
        if (fault_began) {
            uint64_t planned = s->epoch + s->cfg.fault_after_ms * IRR_NS_PER_MS;
            snprintf(detail, sizeof detail, "planned_ns=%llu last_valid=%llu",
                     (unsigned long long)planned, (unsigned long long)sample->last_valid_moisture_ns);
            evlog_event_at(s->log, raw.sampled_ns, 1, "filter", "SENSOR_FAULT",
                           raw.seq, raw.seq, detail);
        }
        if (restored)
            evlog_event_at(s->log, raw.sampled_ns, 1, "filter", "SENSOR_RESTORED",
                           raw.seq, raw.seq, "");
        if (fault_began || result == SENSOR_OUT_OF_RANGE || result == SENSOR_EXPIRED)
            notify_anomaly(s, sample);

        snprintf(detail, sizeof detail, "moisture_bp=%u temp_centi=%d humidity_bp=%u flags=%u "
                 "high_evaporation=%d last_valid=%llu", sample->moisture_bp, sample->temp_centi,
                 sample->humidity_bp, sample->quality_flags, filter.high_evaporation,
                 (unsigned long long)sample->last_valid_moisture_ns);
        evlog_event_at(s->log, sample->published_ns, 0, "filter",
                       result == SENSOR_ACCEPTED ? "SAMPLE_VALID" : "SAMPLE_INVALID",
                       raw.seq, raw.seq, detail);
        evlog_event_at(s->log, sample->published_ns, 0, "filter", "FILTER_PUBLISH",
                       raw.seq, raw.seq, detail);
        job_record_t job = { .task = "filter", .job_id = raw.seq,
                             .release_ns = raw.sampled_ns, .start_ns = started,
                             .deadline_ns = raw.sampled_ns + s->period_ns };
        log_job(s, &job, cpu_start);
    }
    return NULL;
}

/* The example run-ID suffix is -tNN. A run without an indexed suffix uses trial 0. */
static int trial_index(const char *run_id)
{
    const char *suffix = strrchr(run_id, '-');
    if (suffix == NULL || suffix[1] != 't' || suffix[2] < '0' || suffix[2] > '9')
        return 0;
    char *end;
    long value = strtol(suffix + 2, &end, 10);
    return *end == '\0' && value <= INT_MAX ? (int)value : 0;
}

static void *fault_ack_main(void *arg)
{
    sensor_ctx_t *s = arg;
    if (!worker_ready(s, "sensor_ack", IRR_PRIO_TELEMETRY))
        return NULL;

    int rc = 0;
    pthread_mutex_lock(&s->lock);
    while (!s->have_fault && !s->stopping && rc == 0)
        rc = pthread_cond_wait(&s->changed, &s->lock);
    bool send = s->have_fault && !s->stopping && rc == 0;
    sensor_snapshot_t fault = s->fault_note;
    pthread_mutex_unlock(&s->lock);
    if (rc != 0)
        fail_worker(s, "sensor_ack", rc);
    if (!send)
        return NULL;

    int trial = trial_index(s->cfg.run_id);
    uint64_t timeout = s->cfg.ipc_timeout_ms * IRR_NS_PER_MS;
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY,
                     NULL, &timeout, NULL) == -1) {
        rc = errno;
    } else {
        int coid = name_open(IRR_TEST_CHANNEL_NAME, _NAME_FLAG_COF_CLOEXEC);
        if (coid == -1) {
            rc = errno;
        } else {
            if (MsgSendPulse(coid, IRR_PRIO_HARNESS_GATE,
                             IRR_PULSE_CODE(IRR_PULSE_OFS_FAULT_ACK), trial) == -1)
                rc = errno;
            (void)name_close(coid);
        }
    }
    char detail[EVLOG_DETAIL_MAX];
    snprintf(detail, sizeof detail, "trial=%d rc=%d fault_ns=%llu last_valid=%llu", trial, rc,
             (unsigned long long)fault.sampled_ns, (unsigned long long)fault.last_valid_moisture_ns);
    evlog_critical(s->log, "sensor_ack", "FAULT_ACK", fault.seq, fault.seq, detail);
    return NULL;
}

int sensor_create(sensor_ctx_t **out, const run_config_t *cfg, int anomaly_coid)
{
    if (out == NULL)
        return EINVAL;
    *out = NULL;
    if (cfg == NULL || cfg->ring_capacity != SENSOR_RING_CAPACITY || cfg->sensor_period_ms == 0 ||
        cfg->stale_ms == 0 || cfg->ipc_timeout_ms == 0 || cfg->run_duration_ms == 0 ||
        cfg->moisture_on_bp >= cfg->moisture_off_bp || cfg->moisture_off_bp > 10000 ||
        (unsigned)cfg->mode > RUN_MODE_RESOLUTION)
        return EINVAL;

    sensor_ctx_t *s = calloc(1, sizeof *s);
    if (s == NULL)
        return ENOMEM;
    s->cfg = *cfg;
    s->anomaly_coid = anomaly_coid;
    s->chid = s->coid = -1;
    s->period_ns = cfg->sensor_period_ms * IRR_NS_PER_MS;
    s->stale_ns = cfg->stale_ms * IRR_NS_PER_MS;
    mode_policy_t policy;
    run_mode_policy(cfg->mode, &policy);
    s->test_mode = policy.test_channels_enabled != 0;

    int rc = rt_mutex_init(&s->lock, RT_MUTEX_INHERIT);
    if (rc != 0)
        goto free_context;
    rc = rt_cond_init(&s->raw_ready);
    if (rc != 0)
        goto destroy_lock;
    rc = rt_cond_init(&s->changed);
    if (rc != 0)
        goto destroy_raw_ready;
    rc = evlog_open(&s->log, cfg, "edge-sensor", 512, 64);
    if (rc == 0)
        rc = evlog_start_writer(s->log, IRR_PRIO_LOG_WRITER);
    if (rc != 0) {
        evlog_close(s->log);
        pthread_cond_destroy(&s->changed);
        goto destroy_raw_ready;
    }

    *out = s;
    return 0;

destroy_raw_ready:
    pthread_cond_destroy(&s->raw_ready);
destroy_lock:
    pthread_mutex_destroy(&s->lock);
free_context:
    free(s);
    return rc;
}

static int create_pulse_timer(sensor_ctx_t *s)
{
    s->chid = ChannelCreate(0);
    if (s->chid == -1)
        return errno;
    s->coid = ConnectAttach(0, 0, s->chid, _NTO_SIDE_CHANNEL, 0);
    if (s->coid == -1)
        return errno;
    struct sigevent event;
    SIGEV_PULSE_INIT(&event, s->coid, IRR_PRIO_SENSOR, IRR_PULSE_CODE(IRR_PULSE_OFS_TIMER), 0);
    if (timer_create(CLOCK_MONOTONIC, &event, &s->timer) == -1)
        return errno;
    s->timer_live = true;
    return 0;
}

int sensor_start(sensor_ctx_t *s)
{
    if (s == NULL)
        return EINVAL;
    if (s->timer_live)
        return EALREADY;

    pthread_mutex_lock(&s->lock);
    s->stopping = false;
    s->worker_error = 0;
    s->ready = 0;
    s->have_fault = false;
    s->ring = (sensor_ring_t){0};
    s->snapshot = (sensor_snapshot_t){0};
    pthread_mutex_unlock(&s->lock);

    int rc = create_pulse_timer(s);
    if (rc != 0)
        goto failed;
    rc = rt_thread_create(&s->filter, "sensor_filter", IRR_PRIO_FILTER, filter_main, s);
    if (rc != 0)
        goto failed;
    s->filter_live = true;
    if (s->test_mode) {
        rc = rt_thread_create(&s->ack, "sensor_ack", IRR_PRIO_TELEMETRY, fault_ack_main, s);
        if (rc != 0)
            goto failed;
        s->ack_live = true;
    }
    s->epoch = mono_now_ns();
    rc = rt_thread_create(&s->acquisition, "sensor_acquire", IRR_PRIO_SENSOR,
                          acquisition_main, s);
    if (rc != 0)
        goto failed;
    s->acquisition_live = true;

    unsigned expected = s->test_mode ? 3 : 2;
    uint64_t ready_by = mono_now_ns() + 1000 * IRR_NS_PER_MS;
    pthread_mutex_lock(&s->lock);
    while (s->ready < expected && s->worker_error == 0 && rc == 0)
        rc = rt_cond_wait_until(&s->changed, &s->lock, ready_by);
    if (s->worker_error != 0)
        rc = s->worker_error;
    pthread_mutex_unlock(&s->lock);
    if (rc != 0)
        goto failed;

    struct itimerspec period;
    ns_to_timespec(s->epoch + s->period_ns, &period.it_value);
    ns_to_timespec(s->period_ns, &period.it_interval);
    if (timer_settime(s->timer, TIMER_ABSTIME, &period, NULL) == -1) {
        rc = errno;
        goto failed;
    }
    evlog_event_at(s->log, s->epoch, 1, "sensor", "SENSOR_RUN_START", 0, EVLOG_NO_SEQ, "");
    return 0;

failed:
    fail_worker(s, "sensor_start", rc);
    sensor_stop(s);
    return rc;
}

int sensor_latest(sensor_ctx_t *s, sensor_snapshot_t *out)
{
    if (s == NULL || out == NULL)
        return EINVAL;
    pthread_mutex_lock(&s->lock);
    int rc = s->worker_error;
    if (rc == 0 && s->stopping)
        rc = ECANCELED;
    if (rc == 0 && s->snapshot.last_valid_moisture_ns == 0)
        rc = ENODATA;
    if (rc == 0)
        *out = s->snapshot;
    pthread_mutex_unlock(&s->lock);
    if (rc == 0)
        sensor_snapshot_age(out, mono_now_ns(), s->stale_ns);
    return rc;
}

int sensor_wait_next(sensor_ctx_t *s, uint64_t after_seq,
                     uint64_t abs_mono_ns, sensor_snapshot_t *out)
{
    if (s == NULL || out == NULL)
        return EINVAL;
    int rc = 0;
    pthread_mutex_lock(&s->lock);
    uint64_t generation = s->generation;
    while (!s->stopping && s->generation == generation &&
           (s->snapshot.last_valid_moisture_ns == 0 || s->snapshot.seq <= after_seq) &&
           rc == 0)
        rc = rt_cond_wait_until(&s->changed, &s->lock, abs_mono_ns);
    if (s->generation != generation)
        rc = ECANCELED;
    else if (s->worker_error != 0)
        rc = s->worker_error;
    else if (s->stopping)
        rc = ECANCELED;
    if (rc == 0)
        *out = s->snapshot;
    pthread_mutex_unlock(&s->lock);
    if (rc == 0)
        sensor_snapshot_age(out, mono_now_ns(), s->stale_ns);
    return rc;
}

void sensor_stop(sensor_ctx_t *s)
{
    if (s == NULL)
        return;

    pthread_mutex_lock(&s->lock);
    s->stopping = true;
    s->generation++;
    pthread_cond_broadcast(&s->raw_ready);
    pthread_cond_broadcast(&s->changed);
    pthread_mutex_unlock(&s->lock);

    if (s->timer_live) {
        (void)timer_delete(s->timer);
        s->timer_live = false;
    }
    if (s->acquisition_live) {
        bool channel_destroyed = false;
        if (MsgSendPulse(s->coid, IRR_PRIO_SENSOR,
                         IRR_PULSE_CODE(IRR_PULSE_OFS_TEST), 0) == -1) {
            /* Channel destruction wakes a receiver if the wake pulse could not be queued. */
            (void)ChannelDestroy(s->chid);
            channel_destroyed = true;
        }
        (void)pthread_join(s->acquisition, NULL);
        s->acquisition_live = false;
        if (channel_destroyed)
            s->chid = -1;
    }
    if (s->filter_live) {
        (void)pthread_join(s->filter, NULL);
        s->filter_live = false;
    }
    if (s->ack_live) {
        (void)pthread_join(s->ack, NULL);
        s->ack_live = false;
    }
    if (s->coid >= 0)
        (void)ConnectDetach(s->coid);
    if (s->chid >= 0)
        (void)ChannelDestroy(s->chid);
    s->chid = s->coid = -1;
}

void sensor_destroy(sensor_ctx_t *s)
{
    if (s == NULL)
        return;
    sensor_stop(s);
    evlog_close(s->log);
    pthread_cond_destroy(&s->changed);
    pthread_cond_destroy(&s->raw_ready);
    pthread_mutex_destroy(&s->lock);
    free(s);
}
