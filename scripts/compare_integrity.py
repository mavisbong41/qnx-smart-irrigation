"""Compare actual baseline/resolution monitoring integrity in a paired QNX run.

This validates received UDP data against target send logs and the v1 payload
rules. Security attack acceptance is covered separately by native P3 tests;
these normal experimental trials do not inject malicious messages.
"""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path


GROUPS = {
    'cp2_baseline': 'I-baseline-stall',
    'cp2_resolution': 'I-resolution-stall',
    'cp1_baseline': 'CP1-baseline',
    'cp1_resolution': 'CP1-resolution',
}


def detail(text):
    return dict(part.split('=', 1) for part in text.split() if '=' in part)


def check(root):
    capture = root / 'host/capture.jsonl'
    received = defaultdict(list)
    for line in capture.read_text().splitlines():
        envelope = json.loads(line)
        received[envelope['packet']['run_id']].append(envelope['packet'])
    groups = {}
    issues = []
    for label, name in GROUPS.items():
        trials = sorted(p for p in (root / 'evidence').iterdir()
                        if p.is_dir() and name in p.name)
        counts = Counter()
        samples = []
        for trial in trials:
            with (trial / 'events-telemetry.csv').open(newline='') as stream:
                target_events = list(csv.DictReader(stream))
            sent = [int(detail(e['detail'])['packet_seq']) for e in target_events
                    if e['event'] == 'UDP_SEND']
            send_fail = sum(e['event'] == 'UDP_SEND_FAIL' for e in target_events)
            packets = received.get(trial.name, [])
            seqs = [p['packet_seq'] for p in packets]
            repeated = len(seqs) - len(set(seqs))
            reordered = sum(b <= a for a, b in zip(seqs, seqs[1:]))
            missing = sorted(set(sent) - set(seqs))
            unexpected = sorted(set(seqs) - set(sent))
            invalid = 0
            for p in packets:
                ev = p['event']
                sensor, pump = p['sensor'], p['pump']
                rc = ev['snapshot_rc']
                if p['schema_version'] != 1 or p['run_id'] != trial.name or ev['source'] != 'APPLICATION':
                    invalid += 1
                    continue
                if ev['broker_connected'] != (rc == 0) or ev['stale_ms'] != 350:
                    invalid += 1
                    continue
                if rc != 0:
                    if sensor is not None or pump is not None or not ev['sensor_stale']:
                        invalid += 1
                    continue
                if sensor is not None:
                    age = p['qnx_mono_ns'] - sensor['last_valid_moisture_ns']
                    flags = sensor['quality_flags']
                    stale = (not sensor['last_valid_moisture_ns'] or age < 0 or age >= 350_000_000
                             or not flags & 1 or bool(flags & (8 | 16)))
                    if (not 0 <= sensor['moisture_bp'] <= 10000 or
                        not 0 <= sensor['humidity_bp'] <= 10000 or
                        not -4000 <= sensor['temp_centi'] <= 8500 or
                        ev['sensor_stale'] != stale):
                        invalid += 1
                elif not ev['sensor_stale']:
                    invalid += 1
                if pump is not None and (pump['state'] not in (0, 1, 2) or
                                         pump['changed_ns'] > p['qnx_mono_ns']):
                    invalid += 1
            counts.update(trials=1, packets=len(packets), sent=len(sent),
                          send_fail=send_fail, missing_received=len(missing),
                          unexpected_received=len(unexpected), duplicate=repeated,
                          out_of_order=reordered, inconsistent=invalid,
                          unavailable_snapshots=sum(p['event']['snapshot_rc'] != 0 for p in packets),
                          stale_snapshots=sum(p['event']['sensor_stale'] for p in packets))
            row = {'run_id': trial.name, 'sent': len(sent), 'received': len(packets),
                   'missing_received': missing, 'unexpected_received': unexpected,
                   'duplicate': repeated, 'out_of_order': reordered, 'inconsistent': invalid,
                   'send_fail': send_fail}
            samples.append(row)
            if not packets or repeated or reordered or unexpected or invalid or send_fail:
                issues.append(row)
        groups[label] = {'counts': dict(counts), 'trials': samples}
        if len(trials) != 10:
            issues.append({'group': label, 'expected_trials': 10, 'observed_trials': len(trials)})
    return {'scope': 'Received UDP data and QNX send logs for paired CP1/CP2 main trials',
            'note': 'Missing received packets may reflect the deliberately paused host receiver. '
                    'No malicious messages are injected in these trials; invalid-accepted claims '
                    'come only from the native P3 security tests.',
            'groups': groups, 'issues': issues,
            'verdict': 'PASS' if not issues else 'FAIL'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    result = check(args.evidence)
    target = args.evidence / 'integrity-comparison.json'
    target.write_text(json.dumps(result, indent=2) + '\n')
    for label, group in result['groups'].items():
        print(label, group['counts'])
    print('Integrity comparison:', result['verdict'], 'issues:', len(result['issues']))
    raise SystemExit(result['verdict'] != 'PASS')
