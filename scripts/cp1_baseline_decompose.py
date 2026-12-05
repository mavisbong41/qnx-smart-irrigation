#!/usr/bin/env python3
"""Decompose CP1 baseline stale->OFF latency into the chain and stolen burn time.

    python3 scripts/cp1_baseline_decompose.py EVIDENCE_DIR [EVIDENCE_DIR ...] [--csv OUT]

EVIDENCE_DIR holds run_cp1.sh trial directories (*-CP1-baseline-*). For each
baseline trial, from raw QNX logs only:
  latency_ms  first watchdog PUMP_OFF after STALE_DETECTED minus stale_onset
              (the same pairing as scripts/check_cp1_safety.py);
  stolen_ms   M4 burn wall_ns - cpu_ns from telemetry STRESS_END: time the
              priority-20 burn was runnable-or-preempted but not on the CPU;
  chain_ms    latency_ms - stolen_ms;
  owner_hold_ms  audit owner released_ns - acquired_ns (p3-audit.csv);
  stall_signs actuator (prio 38) DEADLINE_MISS and sensor (prio 30)
              SENSOR_OVERRUN events in the trial. These threads outrank the
              whole CP1 chain, so a miss with blocking_ns=0 means the CPU was
              taken above every application priority (system or hypervisor).
In baseline the low (prio 10) owner cannot finish its 15 ms critical section
until the medium burn ends, and the prio-40 watchdog waits for the owner, so
anything that stretches the burn's wall time adds 1:1 to the miss.
"""
import csv
import glob
import os
import statistics
import sys


def kv(s):
    return dict(t.split('=', 1) for t in (s or '').split() if '=' in t)


def load(path):
    with open(path, newline='') as f:
        return list(csv.DictReader(f))


def trial(d):
    edge = load(os.path.join(d, 'events-edge.csv'))
    sens = load(os.path.join(d, 'events-edge-sensor.csv'))
    tele = load(os.path.join(d, 'events-telemetry.csv'))
    audit = load(os.path.join(d, 'p3-audit.csv'))
    det = next(e for e in edge if e['task'] == 'watchdog' and e['event'] == 'STALE_DETECTED')
    onset = int(kv(det['detail'])['stale_onset'])
    off = next(e for e in edge if e['task'] == 'watchdog' and e['event'] == 'PUMP_OFF'
               and int(e['mono_ns']) >= int(det['mono_ns']))
    end = kv(next(e['detail'] for e in tele if e['event'] == 'STRESS_END'))
    lat = (int(off['mono_ns']) - onset) / 1e6
    stolen = (int(end['wall_ns']) - int(end['cpu_ns'])) / 1e6
    a = audit[0]
    return {
        'run_id': os.path.basename(d),
        'latency_ms': round(lat, 3),
        'stolen_ms': round(stolen, 3),
        'chain_ms': round(lat - stolen, 3),
        'burn_cpu_ms': round(int(end['cpu_ns']) / 1e6, 3),
        'owner_hold_ms': round((int(a['released_ns']) - int(a['acquired_ns'])) / 1e6, 3),
        'owner_cpu_ms': round(int(a['cpu_ns']) / 1e6, 3),
        'actuator_misses': sum(e['task'] == 'actuator' and e['event'] == 'DEADLINE_MISS' for e in edge),
        'sensor_overruns': sum(e['event'] == 'SENSOR_OVERRUN' for e in sens),
    }


def main(argv):
    out = None
    if '--csv' in argv:
        i = argv.index('--csv')
        out = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    if not argv:
        print(__doc__)
        return 2
    rows = [trial(d) for root in argv for d in sorted(glob.glob(os.path.join(root, '*-CP1-baseline-*')))]
    if not rows:
        print('no CP1 baseline trials found')
        return 1
    if out:
        with open(out, 'w', newline='') as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0]))
            w.writeheader()
            w.writerows(rows)
    for k in ('latency_ms', 'stolen_ms', 'chain_ms', 'owner_hold_ms'):
        v = [r[k] for r in rows]
        print('%-14s n=%d min %.1f median %.1f max %.1f' % (k, len(v), min(v), statistics.median(v), max(v)))
    print('trials with actuator misses: %d, with sensor overruns: %d'
          % (sum(r['actuator_misses'] > 0 for r in rows), sum(r['sensor_overruns'] > 0 for r in rows)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
