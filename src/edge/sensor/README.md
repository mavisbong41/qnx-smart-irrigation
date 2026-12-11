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
The input stays dry until the first scheduled release at or after `fault_after_ms`.
The dropout lasts from that release for at least the stale threshold plus the
shutdown deadline plus three sensor periods. Fresh readings resume on the first
scheduled release at or after the end of that interval. After the configured
recovery sample count, the stream injects one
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

## Reproduce P1 validation

1. On the host, load the QNX SDP 8.0 environment and run `make test-qnx`.
   Copy `build/qnx/qnx_tests` to a new writable directory on the x86-64 QNX
   target. If the loader reports missing libraries, copy the matching
   `$QNX_TARGET/x86_64/usr/lib/libcrypto.so.3` and
   `$QNX_TARGET/x86_64/lib/libsocket.so.4` into `lib/` in that directory.
2. On the target, change to that directory and run the suite. Run it apart
   from the integrated harness so T05 can bind the shared test channel.

   ```sh
   uname -a > p1-target-info.txt
   pidin info >> p1-target-info.txt
   export LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
   ./qnx_tests p1 --out p1-results.csv
   ```

3. Check that the process exits with status 0 and writes four `PASS` rows.
   The `logs=` fields identify the per-case directories with
   `events-edge-sensor.csv` and `jobs-edge-sensor.csv`. Copy those directories,
   the result CSV and the target info back together. Record the tested Git
   commit and binary hash with the run. See the [evidence layout](../../../evidence/README.md).

| Test | Read the result |
|---|---|
| T02 | `max_interval_error_ns` is the largest absolute difference between the observed sample interval and its scheduled interval. Divide by 1,000,000 to report milliseconds. |
| T03 | Check the expected median, the high-evaporation marker and that rejecting invalid moisture preserves the last valid timestamp. |
| T04 | Check overflow ordering and that both readers report coherent snapshots. |
| T05 | Check two stop/start cycles, two anomaly pulses per cycle and acknowledgment of trial 7. In the event CSV, correlate `SENSOR_FAULT` and `FAULT_ACK` by sample sequence and check `rc=0`. `FILTER_PUBLISH` can advance its sequence during the gap while `last_valid` stays fixed. |

The T05 fixture schedules the dropout at 400 ms. The integrated
[`experiment.conf`](../../../config/experiment.conf) uses 2,000 ms.
The P1 suite measures sensor behavior. For end-to-end safety, start the timing
measurement at stale onset (last valid sample plus the configured stale
threshold) and use the pump OFF event from the integrated trial. See the
[saved P1 target result](../../../evidence/summary/p1-qnx8-20261205/p1-results.csv)
and [integrated results](../../../evidence/summary/onecpu-20261206/README.md).

Use `make test-host` to exercise the portable sensor core on the host. Run the
target suite above to verify native timer pulses, thread scheduling and QNX IPC.
