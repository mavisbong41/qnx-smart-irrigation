"""Verify CP1 stale-onset safety and blocked-window stress from QNX CSVs."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path


EXPECTED = {'baseline': 10, 'pi_only': 5, 'ipc_only': 5, 'resolution': 10}


def load(path):
    with path.open(newline='') as stream:
        return list(csv.DictReader(stream))


def details(event):
    return dict(item.split('=', 1) for item in event['detail'].split() if '=' in item)


def check(root):
    rows = []
    for trial in sorted((root / 'evidence').glob('*-CP1-*')):
        mode = next(m for m in EXPECTED if '-CP1-' + m + '-' in trial.name)
        edge = load(trial / 'events-edge.csv')
        telemetry = load(trial / 'events-telemetry.csv')
        detected = next((e for e in edge if e['event'] == 'STALE_DETECTED'), None)
        start = next((e for e in telemetry if e['event'] == 'STRESS_START'), None)
        end = next((e for e in telemetry if e['event'] == 'STRESS_END'), None)
        result = next((e for e in telemetry if e['event'] == 'CP1_RESULT'), None)
        stats = next((e for e in edge if e['event'] == 'CONTROL_STATS'), None)
        reasons = []
        latency_us = None
        if not all((detected, start, end, result, stats)):
            reasons.append('missing required event')
        else:
            onset = int(details(detected)['stale_onset'])
            pumps = [(int(e['mono_ns']), e['event'], details(e)) for e in edge
                     if e['event'] in ('PUMP_ON', 'PUMP_OFF')]
            before = [p for p in pumps if p[0] < onset]
            if not before or before[-1][1] != 'PUMP_ON':
                reasons.append('pump not ON at onset')
            off = next((p for p in pumps if p[0] >= onset and p[1] == 'PUMP_OFF'
                        and p[2].get('reason') == 'STALE'), None)
            if off is None:
                reasons.append('no stale OFF')
            else:
                latency_us = (off[0] - onset) // 1000
                if any(p[1] == 'PUMP_ON' and onset <= p[0] < off[0] for p in pumps):
                    reasons.append('ON between onset and OFF')
                if (latency_us > 100_000 if mode != 'baseline' else latency_us <= 100_000):
                    reasons.append('unexpected safety deadline result')
            # Baseline medium stress overlaps the blocked watchdog. With PI,
            # the donated-priority owner finishes and the watchdog switches
            # OFF before medium stress can run. Fixed modes can run stress
            # while local safety proceeds independently.
            if off is None:
                reasons.append('stress relation unavailable')
            elif mode == 'pi_only':
                if off[0] >= int(start['mono_ns']):
                    reasons.append('PI owner did not finish before stress')
            elif not (int(start['mono_ns']) <= off[0] and
                      int(end['mono_ns']) >= int(detected['mono_ns'])):
                reasons.append('stress did not overlap safety window')
            if result['detail'] != 'rc=0 valid=1':
                reasons.append('harness invalid')
            wd_miss = int(details(stats).get('wd_miss', '-1'))
            # The 20 ms watchdog job deadline is distinct from the 100 ms
            # pump-OFF deadline. Preserve all job misses in the report; a
            # fixed-mode job miss does not by itself fail pump safety.
            if wd_miss < 0:
                reasons.append('missing watchdog miss count')
            elif mode == 'baseline' and wd_miss == 0:
                reasons.append('baseline did not reproduce watchdog misses')
        rows.append({'run_id': trial.name, 'mode': mode, 'latency_us': latency_us,
                     'watchdog_misses': int(details(stats).get('wd_miss', '-1')) if stats else None,
                     'verdict': 'PASS' if not reasons else 'FAIL', 'why': reasons})
    counts = Counter(row['mode'] for row in rows)
    summary = {}
    for mode in EXPECTED:
        group = [row for row in rows if row['mode'] == mode]
        valid = sorted(row['latency_us'] for row in group if row['latency_us'] is not None)
        summary[mode] = {'trials': len(group), 'passes': sum(r['verdict'] == 'PASS' for r in group),
                         'latency_min_us': min(valid) if valid else None,
                         'latency_max_us': max(valid) if valid else None,
                         'watchdog_misses': sum(r['watchdog_misses'] or 0 for r in group),
                         'trials_with_watchdog_misses': sum((r['watchdog_misses'] or 0) > 0 for r in group)}
    verdict = 'PASS' if counts == EXPECTED and all(row['verdict'] == 'PASS' for row in rows) else 'FAIL'
    return {'scope': 'CP1 actual P1 dropout, P2 watchdog, P3 broker and telemetry; '
                     'baseline must reproduce deadline miss',
            'summary': summary, 'trials': rows, 'verdict': verdict}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    output = check(args.evidence)
    (args.evidence / 'cp1-safety.json').write_text(json.dumps(output, indent=2) + '\n')
    for mode, stats in output['summary'].items():
        print(mode, stats)
    print('CP1 safety:', output['verdict'])
    raise SystemExit(output['verdict'] != 'PASS')
