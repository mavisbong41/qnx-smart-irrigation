#!/usr/bin/env python3
"""Summarise a QNX kernel trace of one P2 B-* broker-stall case.

    traceprinter -f CASE.kev > CASE.txt          (SDP host tool)
    python3 scripts/p2_kev_analyze.py CASE.txt

Reads only the traceprinter text, which comes from the kernel's instrumented
event stream (tracelogger -w). It reports, per thread of interest:
  * ctl_watchdog / ctl_notify: every SEND- or REPLY-blocked interval >= 1 ms
    (SEND: the server has not received the message; REPLY: it has). For each
    one it gives the TimerTimeout armed just before the MsgSend (KER_CALL
    TIMER_TIMEOUT by the same thread), the broker receive thread's state
    during the interval, and how the MsgSend returned (KER_EXIT ret_val).
  * broker tid 1: STOPPED intervals, and the priorities it ran at
    (client-priority inheritance on message receipt).
  * m4_stress: RUNNING time at its priority.
The trace has one CPU, so the running thread is the last THRUNNING; kernel
calls are attributed to it. Times are cycle counts unwrapped from the 32-bit
lsb and converted with TRACE_CYCLES_PER_SEC from the header. Nothing is
inferred that the trace does not contain: a missing field is printed as "?".
"""
import re
import sys
from collections import defaultdict

EV = re.compile(r"^t:0x([0-9a-f]+) CPU:(\d+) (\S+)\s+:(\S+)\s*(.*)$")
KV = re.compile(r"(\w+(?:\(\w+\))?):(\S+)")
STATE = re.compile(r"^TH([A-Z]+)$")


def parse(path):
    hz = None
    events = []
    cur = None
    hi = 0
    last_lo = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if hz is None and "TRACE_CYCLES_PER_SEC::" in line:
                hz = int(line.split("::")[1])
                continue
            m = EV.match(line)
            if m:
                lo = int(m.group(1), 16)
                if last_lo is not None and lo < last_lo and last_lo - lo > (1 << 31):
                    hi += 1 << 32
                last_lo = lo
                cur = {"t": hi + lo, "cls": m.group(3), "ev": m.group(4),
                       "kv": dict(KV.findall(m.group(5)))}
                events.append(cur)
            elif cur is not None and line.startswith(" "):
                s = line.strip()
                if ":" in s:
                    k, v = s.split(":", 1)
                    cur["kv"].setdefault(k.strip(), v.strip())
    if hz is None:
        sys.exit("no TRACE_CYCLES_PER_SEC in header")
    return hz, events


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    hz, events = parse(sys.argv[1])
    ms = lambda c: c * 1000.0 / hz
    t0 = events[0]["t"]

    names = {}
    procs = {}
    for e in events:
        if e["ev"] == "PROCTHREAD_NAME":
            names[(e["kv"].get("pid"), e["kv"].get("tid"))] = e["kv"].get("name")
        elif e["ev"] == "PROCCREATE_NAME":
            procs[e["kv"].get("pid")] = e["kv"].get("name", "")
    find = lambda n: [k for k, v in names.items() if v == n]
    wd = find("ctl_watchdog")
    nt = find("ctl_notify")
    st = find("m4_stress")
    test_pid = wd[0][0] if wd else None
    brk_pid = next((p for p, n in procs.items() if n.endswith("ipc_security_broker")), None)
    if not test_pid or not brk_pid:
        sys.exit(f"thread/process names not found (test={test_pid} broker={brk_pid})")
    brk = (brk_pid, "1")
    watch = {wd[0]: "ctl_watchdog", brk: "broker_tid1"}
    if nt:
        watch[(test_pid, nt[0][1])] = "ctl_notify"
    if st:
        watch[(test_pid, st[0][1])] = "m4_stress"

    state = {}          # thread -> (state, since, prio)
    intervals = defaultdict(list)   # thread -> [(state, start, end, prio)]
    running = None
    last_tt = {}        # thread -> last TIMER_TIMEOUT ntime (ns)
    pending_send = {}   # thread -> (call time, timeout ns)
    sends = defaultdict(list)       # thread -> [(call, exit, timeout_ns, ret)]
    run_prios = defaultdict(set)
    for e in events:
        kv = e["kv"]
        if e["cls"] == "THREAD":
            sm = STATE.match(e["ev"])
            key = (kv.get("pid"), kv.get("tid"))
            if sm and key[0]:
                s = sm.group(1)
                prev = state.get(key)
                if prev and key in watch:
                    intervals[key].append((prev[0], prev[1], e["t"], prev[2]))
                state[key] = (s, e["t"], kv.get("priority"))
                if s == "RUNNING":
                    running = key
                    if key in watch:
                        run_prios[key].add(kv.get("priority"))
        elif e["cls"] == "KER_CALL" and running in watch:
            if e["ev"].startswith("TIMER_TIMEOUT"):
                try:
                    ns = int(kv.get("ntime(sec)", "0")) * 10**9 + int(kv.get("ntime(nsec)", "0"))
                except ValueError:
                    ns = None
                # TimerTimeout(..., 0, NULL, ...) only clears a previous timeout
                last_tt[running] = ns if ns else None
            elif e["ev"].startswith("MSG_SENDV/"):
                pending_send[running] = (e["t"], last_tt.pop(running, None))
        elif e["cls"] == "KER_EXIT" and running in pending_send and e["ev"].startswith("MSG_SENDV/"):
            c, to = pending_send.pop(running)
            if "status" in kv:
                ret = "status=" + kv["status"]
            elif "errno" in kv:
                ret = "-1 errno=" + kv["errno"].rstrip(",")
            else:
                ret = "?"
            sends[running].append((c, e["t"], to, ret))

    def overlap_states(key, a, b):
        out = []
        for s, x, y, p in intervals.get(key, []):
            if y > a and x < b:
                out.append(f"{s}@{p} {ms(max(x, a) - t0):.3f}-{ms(min(y, b) - t0):.3f}")
        return out

    print(f"trace: {sys.argv[1]}  cycles/s={hz}  span={ms(events[-1]['t'] - t0):.1f} ms  events={len(events)}")
    print(f"test pid={test_pid} broker pid={brk_pid}")
    for key, label in watch.items():
        print(f"\n[{label}] pid={key[0]} tid={key[1]} ran at priorities {sorted(run_prios[key], key=lambda p: int(p or 0))}")
        iv = intervals.get(key, [])
        rdy = sorted(ms(y - x) for s_, x, y, p in iv if s_ == "READY")
        if rdy:
            print(f"  READY->RUNNING (dispatch) n={len(rdy)} median={rdy[len(rdy) // 2] * 1000:.1f} us "
                  f"max={rdy[-1] * 1000:.1f} us")
        if label == "ctl_watchdog" and st:
            sk = (test_pid, st[0][1])
            runs = sorted((x, y) for s_, x, y, p in intervals.get(sk, []) if s_ == "RUNNING")
            burns = []      # burn window: RUNNING pieces merged across gaps < 25 ms
            for x, y in runs:
                if burns and x - burns[-1][1] < 25 * hz / 1000:
                    burns[-1] = (burns[-1][0], y)
                else:
                    burns.append((x, y))
            print(f"  m4_stress burn windows: " + ", ".join(f"{ms(x - t0):.1f}+{ms(y - x):.1f} ms" for x, y in burns))
            pre = [ms(y - x) for s_, x, y, p in iv if s_ == "READY"
                   and any(bx <= x <= by for bx, by in burns)]
            # a watchdog release inside a burn window preempts m4_stress (one CPU)
            print(f"  watchdog releases inside burn windows: {len(pre)}; dispatch max "
                  f"{max(pre, default=0) * 1000:.1f} us")
        if label in ("ctl_watchdog", "ctl_notify"):
            reps = [(s, x, y, p) for s, x, y, p in iv if s in ("SEND", "REPLY") and ms(y - x) >= 1.0]
            print(f"  SEND/REPLY-blocked intervals >= 1 ms: {len(reps)}; max {max((ms(y - x) for _, x, y, _ in reps), default=0):.3f} ms")
            for s, x, y, p in reps:
                snd = next((d for d in sends[key] if d[0] <= x <= d[1]), None)
                to = "none armed" if snd and snd[2] is None else ("?" if not snd else f"{snd[2] / 1e6:.3f} ms")
                ret = "?" if not snd else snd[3]
                bs = [o for o in overlap_states(brk, x, y) if o.startswith(("STOPPED", "RECEIVE", "RUNNING", "READY"))]
                print(f"  {s}-blocked t={ms(x - t0):.3f} ms dur={ms(y - x):.3f} ms prio={p} TimerTimeout={to} send_ret={ret}")
                print(f"      broker tid1 during: {'; '.join(bs[:6]) or 'no state change'}")
        elif label == "broker_tid1":
            stops = [(x, y) for s, x, y, p in iv if s == "STOPPED"]
            print(f"  STOPPED intervals: {len(stops)}; " + ", ".join(f"{ms(x - t0):.1f}+{ms(y - x):.1f} ms" for x, y in stops))
        elif label == "m4_stress":
            busy = sum(y - x for s, x, y, p in iv if s == "RUNNING")
            print(f"  RUNNING total {ms(busy):.1f} ms")
    return 0


if __name__ == "__main__":
    sys.exit(main())
