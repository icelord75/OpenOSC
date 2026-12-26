"""Linux R2-F Debug, wired CP2104 fixture. Start once, test idle changes, Stop once."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import time

import control
from duplex import FRAMES

KIB = {300: 1, 600: 2, 1200: 4, 2400: 8, 4800: 16, 9600: 32,
       12345: 40, 14400: 48, 19200: 64, 28800: 96, 31250: 100, 38400: 128,
       57600: 256, 74880: 256, 76800: 256, 115200: 10240}


def usb(node):
    kind = "tty" if node.name.startswith("tty") else "usbmisc"
    device = (Path("/sys/class") / kind / node.name / "device").resolve(strict=True)
    for parent in (device, *device.parents):
        if (parent / "idVendor").exists():
            return tuple((parent / key).read_text().strip() for key in
                         ("idVendor", "idProduct", "serial", "busnum", "devnum"))
    raise OSError(f"USB parent missing for {node}")


def connect(serial, old=None):
    end = time.monotonic() + 12
    while time.monotonic() < end:
        for node in Path("/dev").glob("usbtmc[0-9]*"):
            try:
                key = usb(node)
                if key[:3] != ("0483", "572a", serial) or key == old:
                    continue
                for port in Path("/dev").glob("ttyACM*"):
                    if usb(port) == key and os.access(node, os.R_OK | os.W_OK):
                        time.sleep(.35)
                        return key, node, port
            except FileNotFoundError:
                continue
        time.sleep(.15)
    raise OSError("Matching USBTMC and CDC interfaces unavailable. Check permissions and panel.")


def request(fd, command):
    msg = (command + "\n").encode("ascii")
    if os.write(fd, msg) != len(msg):
        raise OSError("short SCPI write")
    if "?" in command:
        return os.read(fd, 256).decode("ascii").strip()


def off(fd, serial):
    if (request(fd, "*IDN?").split(",")[2:] != [serial, "0.24.5-bridge-r2f-dbg"]
            or request(fd, "OUTP?") != "0"
            or request(fd, 'SYST:SET? "generator.reference_output"') != "false"):
        raise OSError("Unexpected instrument, firmware, GEN or compensation")


def verify(fd, rate, total, frame="8N1"):
    time.sleep(.15)
    line = control.exchange(fd, "STAT")
    print(line, flush=True)
    fields = control.check_rate(line, rate, frame)
    if any(fields.get(k) != str(total) for k in ("RX", "TX")):
        raise OSError("Unexpected byte count")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--dry-run", action="store_true")
    group = p.add_mutually_exclusive_group()
    group.add_argument("--frames", action="store_true", help="97 bytes each way, all formats at 115200")
    group.add_argument("--smoke", action="store_true", help="97 bytes per direction per rate")
    p.add_argument("--bridge-off", action="store_true", help="confirm wired bench and OFF screen, PC source")
    p.add_argument("--serial", help="ZT703S serial number")
    p.add_argument("--cp", type=Path, help="CP2104 tty")
    p.add_argument("--out", type=Path)
    a = p.parse_args()
    cases = ([(115200, 97, f) for f in FRAMES] if a.frames else
             [(r, 97 if a.smoke else n*1024, "8N1") for r, n in KIB.items()])
    if a.dry_run:
        print(cases)
        return
    if not (a.bridge_off and a.serial and a.cp and a.out):
        p.error("require --bridge-off --serial SERIAL --cp TTY --out NEW_DIR")
    cp = a.cp.resolve(strict=True)
    fixture = usb(cp)
    if not cp.name.startswith("ttyUSB") or fixture[:2] != ("10c4", "ea60"):
        p.error("expected Silicon Labs CP210x")
    a.out.mkdir(parents=True, exist_ok=False)
    key, node, _ = connect(a.serial)
    with node.open("r+b", buffering=0) as tmc:
        off(tmc.fileno(), a.serial)
        request(tmc.fileno(), "SYST:KEY F1,100")
    key, node, port = connect(a.serial, key)
    total = 0
    for rate, size, frame in cases:
        if usb(cp) != fixture or usb(port) != key or usb(node) != key:
            raise OSError("USB device changed")
        with node.open("r+b", buffering=0) as tmc:
            status = control.exchange(tmc.fileno(), "STAT")
            if "SRC=PC" not in status.split() or "ERR=0" not in status.split():
                raise OSError(status)
        subprocess.run([sys.executable, str(Path(__file__).with_name("duplex.py")),
                        "--bridge-active", "--bridge", port, "--cp", cp, "--tmc", node,
                        "--frame", frame, "--baud", str(rate), "--size", str(size), "--timeout", "1260",
                        "--out", a.out / (frame if a.frames else str(rate))], check=True, timeout=1290)
        total += size
        with node.open("r+b", buffering=0) as tmc:
            verify(tmc.fileno(), rate, total, frame)
        time.sleep(.1)
    with node.open("r+b", buffering=0) as tmc:
        control.exchange(tmc.fileno(), "STOP")
    _, node, _ = connect(a.serial, key)
    with node.open("r+b", buffering=0) as tmc:
        off(tmc.fileno(), a.serial)
    print(f"OFF verified. {total} bytes per direction.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.SubprocessError, KeyboardInterrupt) as exc:
        sys.exit(f"Bench interrupted: {exc}. Inspect panel and stop manually if still active.")
