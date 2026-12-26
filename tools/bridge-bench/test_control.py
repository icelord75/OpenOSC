import unittest
from unittest.mock import patch
import control


class Control(unittest.TestCase):
    def test_rate_guard(self):
        status = "B=12345 PC=12345 RX=0 TX=0 ERR=0 SRC=PC REJ=0"
        control.check_rate(status, 12345)
        for token in ("SRC=PC","REJ=0","ERR=0","B=12345","PC=12345"):
            with self.assertRaises(OSError):
                control.check_rate(status.replace(token,token+"1"),12345)

    def test_stop_last(self):
        self.assertTrue(control.valid_sequence(["STAT","STOP"],1))
        self.assertFalse(control.valid_sequence(["STOP","STAT"],1))
        self.assertFalse(control.valid_sequence(["STOP"],2))

    @patch("control.os.write")
    def test_refuse_unlisted(self, write):
        for command in ("START", "STOP?", "TXT?\nBR:UP", "*IDN?", "HOLD;GEN"):
            with self.assertRaises(ValueError):
                control.exchange(1, command)
        write.assert_not_called()

    @patch("control.os.read")
    @patch("control.os.write")
    def test_requests(self, write, read):
        for cmd in control.COMMANDS:
            expected = f"BR:{cmd}?\n".encode()
            write.return_value = len(expected)
            read.return_value = b"B=300 RX=0\n" if cmd == "STAT" else b"OK\n"
            self.assertEqual(control.exchange(3, cmd), read.return_value.decode().strip())
            write.assert_called_with(3, expected)

    @patch("control.os.read")
    @patch("control.os.write", return_value=7)
    def test_incomplete_and_busy(self, write, read):
        for reply in (b"", b"OK", b"BUSY\n", b"ERR\n", b"OK\nOK\n"):
            read.return_value = reply
            with self.assertRaises(OSError):
                control.exchange(3, "UP")
        write.return_value = 1
        with self.assertRaises(OSError):
            control.exchange(3, "UP")
        self.assertEqual(read.call_count, 5)


if __name__ == "__main__":
    unittest.main()
