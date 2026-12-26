#!/usr/bin/env python3
"""Raw UART. A: CP2104 -> CH1 -> CDC. B: CDC -> GEN -> CP2104."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import random
import tempfile
import threading
from time import monotonic, sleep
from datetime import datetime, timezone, timedelta

import serial


FRAMES = tuple(f"{width}{parity}{stop}" for width in "87" for parity in "NEO" for stop in "12")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bridge', required=True, help='Bridge CDC after START, never SCPI')
    parser.add_argument('--tmc', help='R2-F debug only: require matching active PC rate before any data')
    parser.add_argument('--cp', required=True, help='CP2104 UART')
    parser.add_argument('--bridge-active', action='store_true', required=True,
                        help='Confirm Bridge START and checked electrical levels')
    parser.add_argument('--direction', choices=['rx', 'tx', 'both'], default='both')
    parser.add_argument('--baud', type=int, default=115200, help='both ports, 300..115200')
    parser.add_argument('--frame', choices=FRAMES, default='8N1')
    parser.add_argument('--size', type=int, default=1048576, help='bytes per enabled direction')
    parser.add_argument('--pattern', choices=['random', 'ramp', 'probe'], default='random')
    parser.add_argument('--out', type=Path, default=Path('runs'))
    parser.add_argument('--idle', type=float, default=5)
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--case', default='unlabelled', help='manual display setting, e.g. C0')
    args = parser.parse_args()
    if not 300 <= args.baud <= 115200:
        parser.error('baud 300..115200')
    if not 1 <= args.size <= 16 * 1024 * 1024 or not (0 < args.idle <= args.timeout < math.inf):
        parser.error('size 1..16777216, 0 < idle <= timeout')
    if args.bridge.casefold() == args.cp.casefold() or (
            os.name == 'posix' and os.path.samefile(args.bridge, args.cp)):
        parser.error('two distinct ports required')
    args.out.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='bridge-', dir=args.out))
    print(root, flush=True)
    report = dict(options=vars(args), started_msk=datetime.now(timezone(timedelta(hours=3))).isoformat(),
                  pyserial=serial.__version__, errors=[], transport_ok=False)
    expected, actual, sent, progress, events = {}, {}, {}, {}, {}
    for key, seed, enabled in [('A', 703, args.direction != 'tx'), ('B', 2104, args.direction != 'rx')]:
        n = args.size if enabled else 0
        if args.pattern == 'random':
            payload = random.Random(seed).randbytes(n)
        else:
            pattern = bytes(range(256)) if args.pattern == 'ramp' else b'\x00\xff\x55\xaa\x7f\x80'
            if key == 'B':
                pattern = pattern[::-1]
            payload = (pattern * ((n + len(pattern) - 1) // len(pattern)))[:n]
        if args.frame[0] == '7':
            payload = bytes(b & 127 for b in payload)
        expected[key], actual[key], sent[key], events[key] = payload, bytearray(), 0, []
        (root / (key + '.expected.bin')).write_bytes(payload)

    stop = threading.Event()
    start = threading.Event()
    threads, ports = [], []
    t0 = monotonic()

    # Bound writes at low rates so one chunk fits comfortably inside the idle deadline.
    chunk = min(4096, max(1, int(args.baud * min(args.idle, 5) / 20)))

    def worker(key, port, write):
        start.wait()
        try:
            while not stop.is_set():
                if write:
                    if sent[key] == len(expected[key]):
                        break
                    count = port.write(expected[key][sent[key]:sent[key] + chunk])
                    sent[key] += count
                else:
                    data = port.read(min(4096, port.in_waiting or 1))
                    count = len(data)
                    if not count:
                        continue
                    actual[key].extend(data)
                stamp = monotonic()
                if count:
                    events[key].append((stamp - t0, 'write' if write else 'read', count))
                if not write:
                    progress[key] = stamp
                    if len(actual[key]) > len(expected[key]):
                        raise ValueError('extra bytes')
        except Exception as exc:
            if not stop.is_set():
                report['errors'].append(f'{key} {port.port}: {exc}')
                stop.set()

    try:
        for path in (args.cp, args.bridge):
            port = serial.Serial(None, args.baud, timeout=.02, write_timeout=args.idle,
                                 bytesize=int(args.frame[0]), parity=args.frame[1], stopbits=int(args.frame[2]),
                                 xonxoff=False, rtscts=False, dsrdtr=False,
                                 exclusive=True if os.name == 'posix' else None)
            port.dtr = port.rts = False
            port.port = path
            port.open()
            ports.append(port)
        sleep(.25)
        if args.tmc:
            from control import check_rate, exchange
            import re
            if not re.fullmatch(r"/dev/usbtmc[0-9]+", args.tmc):
                raise ValueError("expected /dev/usbtmcN")
            fd = os.open(args.tmc, os.O_RDWR | os.O_NOFOLLOW)
            try:
                report['preflight'] = exchange(fd, "STAT")
                check_rate(report['preflight'], args.baud, args.frame)
            finally:
                os.close(fd)
        for key, src, dst in [('A', *ports), ('B', *ports[::-1])]:
            for port, write in [(dst, False), (src, True)]:
                thread = threading.Thread(target=worker, args=(key, port, write))
                thread.start()
                threads.append(thread)
        t0 = monotonic()
        progress.update(A=t0, B=t0)
        start.set()
        while not stop.wait(.01):
            now = monotonic()
            if now - t0 > args.timeout:
                raise TimeoutError('total deadline')
            waiting = [k for k in expected if len(actual[k]) < len(expected[k]) or sent[k] < len(expected[k])]
            if not waiting:
                stop.wait(1)  # keep both readers active for late bytes
                break
            for k in waiting:
                if now - progress[k] > args.idle:
                    raise TimeoutError(f'{k} stalled')
    except (Exception, KeyboardInterrupt) as exc:
        report['errors'].append(repr(exc))
    finally:
        stop.set()
        start.set()
        for thread in threads:
            thread.join()
        for port in ports:
            port.close()

    intervals = []
    for key, ref in expected.items():
        data = actual[key]
        (root / (key + '.received.bin')).write_bytes(data)
        trace = sorted(events[key])
        (root / (key + '.csv')).write_text('seconds,operation,bytes\n' +
            ''.join(f'{t:.9f},{op},{n}\n' for t, op, n in trace))
        ts = [t for t, op, _ in trace if op == 'read']
        mismatch = None
        if data != ref:
            mismatch = next((i for i, (a, b) in enumerate(zip(data, ref)) if a != b), min(len(ref), len(data)))
        result = dict(expected=len(ref), written=sent[key], received=len(data),
                      expected_sha256=hashlib.sha256(ref).hexdigest(),
                      received_sha256=hashlib.sha256(data).hexdigest(), first_difference=mismatch)
        if mismatch is not None:
            window = slice(max(0, mismatch - 32), mismatch + 33)
            result.update(expected_hex=ref[window].hex(), received_hex=data[window].hex())
        if ts:
            intervals.append((ts[0], ts[-1]))
            result.update(first_s=ts[0], last_s=ts[-1], bytes_per_s=len(data) / ts[-1],
                          max_read_gap_s=max((b-a for a, b in zip(ts, ts[1:])), default=0))
        report[key] = result
    report['overlap_s'] = max(0, min(x[1] for x in intervals) - max(x[0] for x in intervals)) if len(intervals)==2 else 0
    if args.direction == 'both' and args.size >= 65536 and not report['overlap_s']:
        report['errors'].append('no observed read overlap')
    report['transport_ok'] = not report['errors'] and all(
        actual[k] == ref and sent[k] == len(ref) for k, ref in expected.items())
    summary = json.dumps(report, indent=2, default=str)
    (root / 'result.json').write_text(summary + '\n')
    print(summary)
    return 0 if report['transport_ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
