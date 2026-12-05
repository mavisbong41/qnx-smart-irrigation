#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>

#include "../../src/edge/sensor/sensor_core.h"
#include "irrigation/rt.h"
#include "irrigation/sensor.h"
#include "qnx_tests.h"

static int test_config(run_config_t *cfg, const char *name, run_mode_t mode)
{
    *cfg = (run_config_t) {
        .schema_version = IRR_CONTRACT_VERSION,
        .mode = mode,
        .sensor_period_ms = 100,
        .stale_ms = 350,
        .shutdown_deadline_ms = 100,
        .ipc_timeout_ms = 30,
        .moisture_on_bp = 2000,
        .moisture_off_bp = 8000,
        .recovery_samples = 3,
        .ring_capacity = SENSOR_RING_CAPACITY,
        .seed = 3143,
        .fault_after_ms = 400,
        .run_duration_ms = 6000,
        .run_nonce = 1,
    };
    snprintf(cfg->run_id, sizeof cfg->run_id, "1-p1-%s-t07", name);
    snprintf(cfg->evidence_dir, sizeof cfg->evidence_dir, "p1-%s-XXXXXX", name);
    return mkdtemp(cfg->evidence_dir) != NULL ? 0 : errno;
}

static qt_verdict_t periodic(char *out, size_t cap)
{
    const uint64_t period = 100 * IRR_NS_PER_MS;
    uint64_t seq = 0, previous = 0, max_delta = 0;
    unsigned count = 0;
    run_config_t cfg;
    sensor_ctx_t *sensor = NULL;
    sensor_snapshot_t sample;
    int rc = test_config(&cfg, "periodic", RUN_MODE_NORMAL);
    if (rc == 0)
        rc = sensor_create(&sensor, &cfg, -1);
    if (rc == 0 && sensor_latest(sensor, &sample) != ENODATA)
        rc = EPROTO;
    if (rc == 0)
        rc = sensor_start(sensor);
    while (rc == 0 && count < 8) {
        rc = sensor_wait_next(sensor, seq, mono_now_ns() + 500 * IRR_NS_PER_MS, &sample);
        if (rc != 0)
            break;
        if (!(sample.quality_flags & SENSOR_Q_VALID) || sample.sampled_ns <= previous) {
            rc = EPROTO;
            break;
        }
        if (seq != 0) {
            uint64_t observed = sample.sampled_ns - previous;
            uint64_t expected = (sample.seq - seq) * period;
            uint64_t delta = observed > expected ? observed - expected : expected - observed;
            if (delta > max_delta)
                max_delta = delta;
        }
        seq = sample.seq;
        previous = sample.sampled_ns;
        count++;
    }
    sensor_destroy(sensor);
    snprintf(out, cap, "samples=%u nominal_ms=100 max_interval_error_ns=%llu rc=%d logs=%s",
             count, (unsigned long long)max_delta, rc, cfg.evidence_dir);
    return rc == 0 && count == 8 && max_delta < period / 2 ? QT_PASS : QT_FAIL;
}

static qt_verdict_t filter_fixture(char *out, size_t cap)
{
    sensor_filter_t filter = {0};
    sensor_sample_t sample = { .has_moisture = true, .temp_centi = 3000, .humidity_bp = 5000 };
    const uint64_t stale = 350 * IRR_NS_PER_MS;
    const int values[] = { 1500, 1900, 1300 };
    for (unsigned i = 0; i < 3; i++) {
        sample.seq++;
        sample.sampled_ns += 100 * IRR_NS_PER_MS;
        sample.moisture_bp = values[i];
        if (sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale) != SENSOR_ACCEPTED) {
            snprintf(out, cap, "valid fixture rejected at sample %u", i);
            return QT_FAIL;
        }
    }
    uint64_t last = filter.latest.last_valid_moisture_ns;
    sample.seq++;
    sample.sampled_ns += 100 * IRR_NS_PER_MS;
    sample.moisture_bp = 10001;
    enum sensor_result rejected = sensor_filter_sample(&filter, &sample, sample.sampled_ns, stale);
    snprintf(out, cap, "median_bp=%u high_evaporation=%d invalid_rejected=%d freshness_unchanged=%d",
             filter.latest.moisture_bp, filter.high_evaporation, rejected == SENSOR_OUT_OF_RANGE,
             filter.latest.last_valid_moisture_ns == last);
    return filter.latest.moisture_bp == 1500 && filter.high_evaporation &&
           rejected == SENSOR_OUT_OF_RANGE && filter.latest.last_valid_moisture_ns == last &&
           filter.latest.quality_flags == SENSOR_Q_OUTLIER ? QT_PASS : QT_FAIL;
}

struct reader {
    sensor_ctx_t *sensor;
    int rc;
    unsigned count;
};

static void *read_snapshots(void *arg)
{
    struct reader *reader = arg;
    uint64_t seq = 0, stamp = 0;
    for (; reader->count < 8; reader->count++) {
        sensor_snapshot_t sample;
        reader->rc = sensor_wait_next(reader->sensor, seq, mono_now_ns() + 500 * IRR_NS_PER_MS, &sample);
        if (reader->rc != 0)
            break;
        if (sample.seq <= seq || sample.sampled_ns <= stamp ||
            sample.published_ns < sample.sampled_ns || sample.last_valid_moisture_ns != sample.sampled_ns ||
            !(sample.quality_flags & SENSOR_Q_VALID) || sample.moisture_bp > 10000 ||
            sample.humidity_bp > 10000) {
            reader->rc = EPROTO;
            break;
        }
        seq = sample.seq;
        stamp = sample.sampled_ns;
    }
    return NULL;
}

static qt_verdict_t overflow_and_readers(char *out, size_t cap)
{
    sensor_ring_t ring = {0};
    sensor_sample_t raw = {0};
    bool ordered = true;
    for (uint64_t seq = 1; seq <= SENSOR_RING_CAPACITY + 3; seq++) {
        raw.seq = seq;
        (void)sensor_ring_push(&ring, &raw);
    }
    for (uint64_t seq = 4; seq <= SENSOR_RING_CAPACITY + 3; seq++)
        ordered &= sensor_ring_pop(&ring, &raw) && raw.seq == seq;

    run_config_t cfg;
    struct reader readers[2] = {0};
    pthread_t threads[2];
    sensor_ctx_t *sensor = NULL;
    unsigned started = 0;
    int rc = test_config(&cfg, "readers", RUN_MODE_NORMAL);
    if (rc == 0)
        rc = sensor_create(&sensor, &cfg, -1);
    if (rc == 0)
        rc = sensor_start(sensor);
    while (started < 2 && rc == 0) {
        readers[started].sensor = sensor;
        rc = pthread_create(&threads[started], NULL, read_snapshots, &readers[started]);
        if (rc == 0)
            started++;
    }
    for (unsigned i = 0; i < started; i++)
        pthread_join(threads[i], NULL);
    sensor_destroy(sensor);
    snprintf(out, cap, "overflow=%llu ordered=%d readers=%u/%u errors=%d/%d start_rc=%d logs=%s",
             (unsigned long long)ring.dropped, ordered, readers[0].count, readers[1].count,
             readers[0].rc, readers[1].rc, rc, cfg.evidence_dir);
    return ordered && ring.dropped == 3 && ring.count == 0 && rc == 0 &&
           readers[0].count == 8 && readers[1].count == 8 &&
           readers[0].rc == 0 && readers[1].rc == 0 ? QT_PASS : QT_FAIL;
}

static int receive_code(int channel, int code, int *value)
{
    uint64_t until = mono_now_ns() + 150 * IRR_NS_PER_MS;
    for (;;) {
        uint64_t now = mono_now_ns();
        if (now >= until)
            return ETIMEDOUT;
        uint64_t remaining = until - now;
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &remaining, NULL) == -1)
            return errno;
        union { struct _pulse pulse; uint16_t type; char connect[512]; } msg;
        int rcvid = MsgReceive(channel, &msg, sizeof msg, NULL);
        if (rcvid == -1)
            return errno;
        if (rcvid > 0) {
            if (msg.type == _IO_CONNECT)
                (void)MsgReply(rcvid, EOK, NULL, 0);
            else
                (void)MsgError(rcvid, ENOSYS);
        } else if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
            (void)ConnectDetach(msg.pulse.scoid);
        } else if (msg.pulse.code == code) {
            *value = msg.pulse.value.sival_int;
            return 0;
        }
    }
}

struct fault_observation {
    uint64_t last_valid, fault, restored, seq;
    unsigned ambient_updates, clean_samples;
    bool stale_seen, outlier_seen;
    int trial;
};

static int observe_fault(sensor_ctx_t *sensor, int harness_chid,
                         struct fault_observation *observed)
{
    uint64_t deadline = mono_now_ns() + 3000 * IRR_NS_PER_MS;
    uint64_t accepted = 0;
    uint16_t humidity = 0;
    int16_t temperature = 0;

    for (;;) {
        sensor_snapshot_t sample;
        int rc = sensor_wait_next(sensor, observed->seq, deadline, &sample);
        if (rc != 0)
            return rc;
        observed->seq = sample.seq;
        if (sample.quality_flags & SENSOR_Q_FAULT) {
            if (accepted == 0 || accepted != sample.last_valid_moisture_ns ||
                (sample.quality_flags & SENSOR_Q_VALID))
                return EPROTO;
            if (observed->fault == 0) {
                observed->fault = sample.sampled_ns;
                observed->last_valid = sample.last_valid_moisture_ns;
                rc = receive_code(harness_chid, IRR_PULSE_CODE(IRR_PULSE_OFS_FAULT_ACK), &observed->trial);
                if (rc != 0)
                    return rc;
            }
            if (sample.humidity_bp != humidity || sample.temp_centi != temperature)
                observed->ambient_updates++;
            observed->stale_seen |= (sample.quality_flags & SENSOR_Q_STALE) != 0;
        } else if (sample.quality_flags & SENSOR_Q_OUTLIER) {
            if (observed->clean_samples < 3 || sample.last_valid_moisture_ns != accepted ||
                (sample.quality_flags & SENSOR_Q_VALID))
                return EPROTO;
            observed->outlier_seen = true;
            return 0;
        } else if (sample.quality_flags & SENSOR_Q_VALID) {
            if (sample.last_valid_moisture_ns <= accepted)
                return EPROTO;
            accepted = sample.last_valid_moisture_ns;
            if (observed->fault != 0) {
                if (observed->restored == 0) {
                    if (sample.quality_flags & SENSOR_Q_FILTERED)
                        return EPROTO;
                    observed->restored = accepted;
                }
                observed->clean_samples++;
            }
        }
        humidity = sample.humidity_bp;
        temperature = sample.temp_centi;
    }
}

static qt_verdict_t fault_and_lifecycle(char *out, size_t cap)
{
    run_config_t cfg;
    sensor_ctx_t *sensor = NULL;
    name_attach_t *harness = NULL;
    int anomaly_chid = -1, anomaly_coid = -1;
    unsigned runs = 0, pulses = 0;
    struct fault_observation last = {0};
    int rc = test_config(&cfg, "fault", RUN_MODE_RESOLUTION);
    if (rc == 0 && (anomaly_chid = ChannelCreate(0)) == -1)
        rc = errno;
    if (rc == 0 && (anomaly_coid = ConnectAttach(0, 0, anomaly_chid, _NTO_SIDE_CHANNEL, 0)) == -1)
        rc = errno;
    if (rc == 0 && (harness = name_attach(NULL, IRR_TEST_CHANNEL_NAME, 0)) == NULL)
        rc = errno;
    if (rc == 0)
        rc = sensor_create(&sensor, &cfg, anomaly_coid);

    const int anomaly_code = IRR_PULSE_CODE(IRR_PULSE_OFS_ANOMALY);
    while (rc == 0 && runs < 2) {
        int first = 0, second = 0;
        uint64_t previous_seq = last.seq;
        last = (struct fault_observation){ .seq = previous_seq };
        rc = sensor_start(sensor);
        if (rc == 0)
            rc = observe_fault(sensor, harness->chid, &last);
        if (rc == 0)
            rc = receive_code(anomaly_chid, anomaly_code, &first);
        if (rc == 0)
            rc = receive_code(anomaly_chid, anomaly_code, &second);
        if (rc == 0) {
            if (!(first & SENSOR_Q_FAULT) || !(second & SENSOR_Q_OUTLIER) || !last.stale_seen ||
                last.ambient_updates == 0 || !last.outlier_seen || last.trial != 7)
                rc = EPROTO;
            else
                pulses += 2;
        }
        sensor_stop(sensor);
        sensor_snapshot_t unused;
        if (rc == 0 && sensor_wait_next(sensor, last.seq, mono_now_ns(), &unused) != ECANCELED)
            rc = EPROTO;
        if (rc == 0)
            runs++;
    }

    sensor_destroy(sensor);
    if (harness != NULL)
        name_detach(harness, 0);
    if (anomaly_coid >= 0)
        ConnectDetach(anomaly_coid);
    if (anomaly_chid >= 0)
        ChannelDestroy(anomaly_chid);
    snprintf(out, cap, "runs=%u anomaly_pulses=%u trial=%d last_valid_ns=%llu fault_ns=%llu "
             "restored_ns=%llu ambient_updates=%u stale_seen=%d rc=%d logs=%s",
             runs, pulses, last.trial, (unsigned long long)last.last_valid,
             (unsigned long long)last.fault, (unsigned long long)last.restored,
             last.ambient_updates, last.stale_seen, rc, cfg.evidence_dir);
    return rc == 0 && runs == 2 ? QT_PASS : QT_FAIL;
}

static const qt_case_t CASES[] = {
    { "T02", "periodic timer pulse releases", periodic },
    { "T03", "median and context with invalid sample", filter_fixture },
    { "T04", "drop-oldest ring and concurrent readers", overflow_and_readers },
    { "T05", "dropout and recovery with native pulse delivery", fault_and_lifecycle },
};

const qt_suite_t p1_suite = { "p1", CASES, sizeof CASES / sizeof CASES[0] };
