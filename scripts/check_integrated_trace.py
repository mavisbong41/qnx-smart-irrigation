"""Match representative QNX thread states to the integrated application logs."""
import argparse
import csv
import json
from pathlib import Path
import re


def read_pids(path):
    return {key: int(value) for key, value in
            (part.split('=', 1) for part in path.read_text().split()) if value.isdigit()}


def count(text, state, pid, tid, priority=None):
    suffix = '' if priority is None else r' priority:' + str(priority) + r'\b'
    return len(re.findall(r'THREAD\s*:' + state + r'\s+pid:' + str(pid) +
                          r' tid:' + str(tid) + suffix, text))


def check(summary_dir, raw_dir):
    original = json.loads((summary_dir / 'summary.json').read_text())
    checks = []
    for row in original['runs']:
        mode = row['mode']
        trial = summary_dir / 'evidence' / row['run_id']
        pids = read_pids(trial / 'pids.txt')
        text = (raw_dir / (mode + '.txt')).read_text(errors='replace')
        dropped = sum(map(int, re.findall(r'dropped_events\s*=\s*(\d+)', text)))
        watchdog = {'running_cpu1': len(re.findall(r'CPU:01 THREAD\s*:THRUNNING\s+pid:' +
                                      str(pids['edge']) + r' tid:8\b', text)),
                    'running_cpu0': len(re.findall(r'CPU:00 THREAD\s*:THRUNNING\s+pid:' +
                                      str(pids['edge']) + r' tid:8\b', text)),
                    'reply_blocked': count(text, 'THREPLY', pids['edge'], 8, 40)}
        details = {'mode': mode, 'run_id': row['run_id'], 'dropped_kernel_events': dropped,
                   'watchdog': watchdog}
        if mode in ('baseline', 'resolution'):
            details['broker_stopped'] = count(text, 'THSTOPPED', pids['broker'], 1) > 0
            details['app_trial'] = (trial / 'case.txt').read_text().strip()
            valid = (dropped == 0 and watchdog['running_cpu1'] > 0 and
                     watchdog['running_cpu0'] == 0 and details['broker_stopped'] and
                     (watchdog['reply_blocked'] > 0 if mode == 'baseline' else
                      watchdog['reply_blocked'] == 0))
        else:
            with (trial / 'p3-broker-meta.csv').open(newline='') as stream:
                meta = next(csv.DictReader(stream))
            with (trial / 'p3-audit.csv').open(newline='') as stream:
                audit = next(csv.DictReader(stream))
            details['server_mutex_wait_priority40'] = count(
                text, 'THMUTEX', pids['broker'], int(meta['receiver_tid']), 40)
            details['audit_running_priority40'] = count(
                text, 'THRUNNING', pids['broker'], int(meta['audit_tid']), 40)
            details['stress_running_priority20'] = count(
                text, 'THRUNNING', pids['telemetry'], 4, 20)
            details['audit'] = audit
            valid = (dropped == 0 and watchdog['running_cpu1'] > 0 and
                     watchdog['running_cpu0'] == 0 and watchdog['reply_blocked'] > 0 and
                     all(details[key] > 0 for key in
                         ('server_mutex_wait_priority40', 'audit_running_priority40',
                          'stress_running_priority20')) and
                     audit['protocol'] == '1' and audit['max_priority'] == '40' and
                     audit['rc'] == '0')
        details['verdict'] = 'PASS' if valid else 'FAIL'
        checks.append(details)
    return {'scope': 'Kernel thread-state presence and application PID/TID correlation; '
                     'untraced matrix remains the timing comparison',
            'checks': checks, 'verdict': 'PASS' if all(c['verdict'] == 'PASS' for c in checks)
            else 'FAIL'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('summary', type=Path)
    parser.add_argument('raw', type=Path)
    args = parser.parse_args()
    result = check(args.summary, args.raw)
    (args.summary / 'trace-review.json').write_text(json.dumps(result, indent=2) + '\n')
    for row in result['checks']:
        print(row['mode'], row['verdict'], 'watchdog:', row['watchdog'])
    print('Trace review:', result['verdict'])
    raise SystemExit(result['verdict'] != 'PASS')
