# P1 sensor and fault injection

`sensor_create` takes the shared run configuration and the anomaly connection owned
by the edge process. Start and stop the module from the edge main thread. The
actuator and watchdog may copy snapshots concurrently. Join those callers before
destroying the context.

- The acquisition thread runs at FIFO priority 30. An absolute monotonic timer
  sends pulses at the configured period. If scheduling skips releases, the
  acquisition thread counts them and takes one real sample at the latest due
  release. It never publishes a burst of samples with invented timestamps.
- The filter thread runs at FIFO priority 29. A priority-inheriting mutex protects
  the 64-entry drop-oldest ring and snapshot publication. The filter reports the
  newest reading while its window fills, then uses the median of three genuine
  readings. Dropout and stale gaps clear the window. Raw invalid moisture and
  queued samples that have aged past the threshold preserve the previous
  accepted moisture timestamp. Temperature and humidity can continue during
  moisture loss.
- The high-evaporation context appears as `high_evaporation=1` in the publish log
  at or above 30 °C and at or below 50% relative humidity. Consumers can derive
  the same value from the valid ambient fields. The v1 wire flags remain as
  defined in the shared contract.
- `sensor_latest` returns `ENODATA` before the first accepted moisture sample.
  `sensor_wait_next` waits for that first sample and then for newer snapshots,
  including ambient-only ones. Once valid moisture has been seen, use both the
  quality flags and `last_valid_moisture_ns` to distinguish fresh moisture from
  ambient updates. Stop wakes waiting readers with `ECANCELED`.

## Test modes and evidence

Normal mode generates dry moisture, moves into the middle band at one quarter of
the configured duration and reaches wet moisture at half the duration, measured
from the acquisition epoch. The four experiment
modes use identical inputs at each scheduled tick for a given seed and config.
The input stays dry, then stops supplying moisture at the first scheduled release
at or after `fault_after_ms`. The duration of the dropout is the stale threshold
plus the shutdown deadline plus three sensor periods. The stream then supplies
fresh readings. After the configured recovery sample count, it injects one
out-of-range moisture reading and resumes. The schedule is relative to the
acquisition epoch recorded by `SENSOR_RUN_START`. Use the actual monotonic
`SENSOR_FAULT` and final valid sample timestamps for trial analysis.

The filter sends the local anomaly pulse on dropout onset or invalid input. A
separate FIFO priority 12 worker sends one `FAULT_ACK` to the named test harness
after the first dropout publication. The harness must own
`scse3143.irrigation.test.v1` before the fault. A trailing `-tNN` in the run ID
supplies the pulse's trial index, with zero for unnumbered runs. The `FAULT_ACK`
event records the send result, acquisition time and final valid timestamp.
Treat a failed delivery as a trial setup failure.

The sensor uses the common bounded logger at priority 8. It writes
`events-edge-sensor.csv` and `jobs-edge-sensor.csv` beside the edge process's
logs. Merge `events-*.csv` and `jobs-*.csv` by timestamp. The filter job release
time is the producer's sample time because its work depends on the acquisition.
A skipped acquisition is counted in `SENSOR_OVERRUN`. Log queue drops appear
in `LOG_DROP`.

Build with the QNX SDP environment loaded and `make test-qnx`. Copy
`build/qnx/qnx_tests` to a writable directory on the QNX target and run
`./qnx_tests p1 --out p1-results.csv` there. The suite creates separate directories
for the raw event and job logs. Host tests exercise the same portable sensor core
with `make test-host`.
