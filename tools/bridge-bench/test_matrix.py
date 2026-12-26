import unittest
from unittest.mock import patch
import matrix


class MatrixTests(unittest.TestCase):
    def test_formats(self):
        self.assertEqual(len(set(matrix.FRAMES)), 12)
        for f in matrix.FRAMES:
            status = f"B=115200 PC=115200 SRC=PC ERR=0 REJ=0 FMT={f}"
            matrix.control.check_rate(status, 115200, f)
            with self.assertRaises(OSError):
                matrix.control.check_rate(status, 115200, "7E2" if f=="8N1" else "8N1")

    def test_sizes(self):
        self.assertEqual(len(matrix.KIB), 16)
        self.assertEqual(matrix.KIB[300], 1)
        self.assertEqual(matrix.KIB[115200], 10240)

    @patch("matrix.time.sleep")
    @patch("matrix.control.exchange")
    def test_idle(self, query, sleep):
        query.return_value = "B=300 PC=300 SRC=PC ERR=0 REJ=0 FMT=8N1 RX=97 TX=97"
        matrix.verify(2, 300, 97)
        for rate, count in [(600, 97), (300, 98)]:
            with self.assertRaises(OSError):
                matrix.verify(2, rate, count)
        self.assertTrue(all(c.args[1] == "STAT" for c in query.call_args_list))

    @patch("matrix.request")
    def test_off(self, query):
        identity = "OpenOSC,XDM1041,abc,0.24.5-bridge-r2f-dbg"
        for result in [[identity.replace("r2f","r2e2m")], [identity, "0", "true"], [identity, "1"], [identity+"x"]]:
            query.side_effect = result
            with self.assertRaises(OSError):
                matrix.off(2, "abc")
        query.side_effect = [identity, "0", "false"]
        matrix.off(2, "abc")

    def test_smoke_session(self):
        self.run_session("--smoke", [(rate, "8N1") for rate in matrix.KIB])

    def test_frame_session(self):
        self.run_session("--frames", [(115200, f) for f in matrix.FRAMES])

    def run_session(self, mode, cases):
        from pathlib import Path
        import tempfile
        from unittest.mock import call
        with tempfile.TemporaryDirectory() as directory, patch("matrix.time.sleep"), \
                patch("matrix.connect") as connect, patch("matrix.usb") as usb, \
                patch("matrix.control.exchange") as exchange, patch("matrix.request") as request, \
                patch("matrix.subprocess.run") as run:
            root = Path(directory)
            cp = root / "ttyUSB7"
            cp.touch()
            node = root / "tmc"
            node.touch()
            port = root / "cdc"
            usb.side_effect = lambda p: ("10c4", "ea60") if p == cp else "active"
            connect.side_effect = [(key, node, port) for key in ("off", "active", "done")]
            off = ["OpenOSC,XDM1041,abc,0.24.5-bridge-r2f-dbg", "0", "false"]
            request.side_effect = off + [None] + off
            replies = []
            for i, (rate, frame) in enumerate(cases, 1):
                replies.extend(["SRC=PC ERR=0", f"B={rate} PC={rate} SRC=PC ERR=0 REJ=0 FMT={frame} RX={97*i} TX={97*i}"])
            exchange.side_effect = replies + ["OK"]
            with patch("sys.argv", ["matrix", mode, "--bridge-off", "--serial", "abc",
                                    "--cp", str(cp), "--out", str(root / "results")]):
                matrix.main()
            self.assertEqual(run.call_count, len(cases))
            for cmd, (rate, frame) in zip(run.call_args_list, cases):
                args = cmd.args[0]
                self.assertEqual(frame, args[args.index("--frame")+1])
                self.assertEqual(str(rate), args[args.index("--baud")+1])
                self.assertEqual("97", args[args.index("--size")+1])
            self.assertEqual(connect.call_args_list, [call("abc"), call("abc", "off"), call("abc", "active")])
            self.assertEqual(exchange.call_args_list[-1].args[1], "STOP")
