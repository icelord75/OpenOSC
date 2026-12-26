"""Linux PTYs only. No hardware discovery or access."""
import json
import os
import pathlib
import pty
import select
import subprocess
import sys
import tempfile
import threading
import unittest


class Bench(unittest.TestCase):
    def run_case(self, fault='', direction='both', n=65536, baud=None):
        with tempfile.TemporaryDirectory() as root:
            a, b = pty.openpty(), pty.openpty()
            stop = threading.Event()
            # A failed child can stop reading while a relay still has a full PTY.
            for master in (a[0], b[0]):
                os.set_blocking(master, False)

            def relay(src, dst, problem):
                while not stop.is_set():
                    if not select.select([src], [], [], .02)[0]:
                        continue
                    data = os.read(src, 2048)
                    if problem == 'silence':
                        continue
                    if problem == 'flip':
                        data = bytes([data[0] ^ 1]) + data[1:]
                    if problem == 'extra':
                        data += b'!'
                    problem = ''
                    while data and not stop.is_set():
                        if not select.select([], [dst], [], .02)[1]:
                            continue
                        try:
                            data = data[os.write(dst, data):]
                        except BlockingIOError:
                            continue

            threads = [threading.Thread(target=relay, args=args, daemon=True)
                       for args in [(a[0], b[0], fault), (b[0], a[0], '')]]
            for t in threads:
                t.start()
            try:
                cmd = [sys.executable, str(pathlib.Path(__file__).with_name('duplex.py')),
                       '--cp', os.ttyname(a[1]), '--bridge', os.ttyname(b[1]),
                       '--out', root, '--direction', direction, '--size', str(n),
                       '--idle', '1', '--timeout', '12', '--bridge-active']
                if baud is not None:
                    cmd.extend(['--baud', str(baud)])
                p = subprocess.run(cmd, capture_output=True, text=True, timeout=18)
                self.assertEqual(1 if fault else 0, p.returncode, p.stderr + p.stdout)
                result = json.loads(next(pathlib.Path(root).glob('*/result.json')).read_text())
                self.assertEqual(not fault, result['transport_ok'])
                self.assertEqual(baud or 115200, result['options']['baud'])
                if fault == 'flip':
                    self.assertEqual(0, result['A']['first_difference'])
                if fault == 'silence':
                    self.assertTrue(result['errors'])
            finally:
                stop.set()
                for t in threads:
                    t.join(1)
                    self.assertFalse(t.is_alive())
                for fd in a + b:
                    os.close(fd)

    def test_duplex(self):
        self.run_case(n=1048576)

    def test_slow(self):
        self.run_case(n=96, baud=300)

    def test_one_way(self):
        for direction in ('rx', 'tx'):
            self.run_case(direction=direction, n=256)

    def test_failures(self):
        for problem in ('flip', 'extra', 'silence'):
            self.run_case(problem)


if __name__ == '__main__':
    unittest.main()
