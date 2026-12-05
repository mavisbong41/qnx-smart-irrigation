"""Verify P1 invalid samples and three-distinct-sample P2 recovery in QNX runs."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path


def events(path):
    with path.open(newline='') as stream:
        return list(csv.DictReader(stream))


def kv(text):
    return dict(part.split('=', 1) for part in text.split() if '=' in part)


def check(root):
    rows = []
    for trial in sorted((root / 'evidence').iterdir()):
        if not trial.is_dir() or not (trial / 'events-edge-sensor.csv').exists():
            continue
        edge = events(trial / 'events-edge.csv')
        sensor = events(trial / 'events-edge-sensor.csv')
        off = next((e for e in edge if e['event'] == 'PUMP_OFF' and
                    kv(e['detail']).get('reason') == 'STALE'), None)
        if off is None:
            continue
        recovery = next((e for e in edge if e['event'] == 'RECOVERY' and
                         int(e['mono_ns']) > int(off['mono_ns'])), None)
        issues = []
        valid, invalid = [], []
        if recovery is None:
            issues.append('no recovery')
        else:
            a, b = int(off['mono_ns']), int(recovery['mono_ns'])
            valid = [e for e in sensor if e['event'] == 'SAMPLE_VALID' and
                     a < int(e['mono_ns']) <= b]
            invalid = [e for e in sensor if e['event'] == 'SAMPLE_INVALID' and
                       a < int(e['mono_ns']) < b]
            if len(valid) != 3 or len({e['sample_seq'] for e in valid}) != 3:
                issues.append('recovery did not use exactly three distinct valid samples')
            if len(valid) == 3 and kv(recovery['detail']).get('last_valid') != kv(valid[2]['detail']).get('last_valid'):
                issues.append('recovery freshness differs from third valid sample')
            if any(e['event'] == 'PUMP_ON' and a <= int(e['mono_ns']) < b for e in edge):
                issues.append('pump ON before recovery')
            if any(e['event'] == 'RECOVERY' and a < int(e['mono_ns']) < b for e in edge):
                issues.append('early recovery')
        rows.append({'run_id': trial.name, 'valid_before_recovery': len(valid),
                     'distinct_valid': len({e['sample_seq'] for e in valid}),
                     'invalid_before_recovery': len(invalid),
                     'verdict': 'PASS' if not issues else 'FAIL', 'why': issues})
    counts = Counter('CP1' if '-CP1-' in row['run_id'] else 'CP2' for row in rows)
    valid = counts == {'CP1': 30, 'CP2': 30} and all(row['verdict'] == 'PASS' for row in rows)
    return {'scope': 'Integrated P1 sensor and P2 controller recovery. Duplicate injection is covered by P2 component tests.',
            'counts': dict(counts), 'invalid_sample_runs': sum(row['invalid_before_recovery'] > 0 for row in rows),
            'trials': rows, 'verdict': 'PASS' if valid else 'FAIL'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    result = check(args.evidence)
    (args.evidence / 'integrated-recovery.json').write_text(json.dumps(result, indent=2) + '\n')
    print('Recovery:', result['verdict'], result['counts'],
          'runs with invalid P1 samples before recovery:', result['invalid_sample_runs'])
    raise SystemExit(result['verdict'] != 'PASS')
