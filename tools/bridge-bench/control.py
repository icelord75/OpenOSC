"""Sequence the R2-F debug display on Linux while duplex.py owns CDC."""
import argparse
import json
import os
import re
import stat
import time

COMMANDS = ("STAT", "HEX", "TXT", "HOLD", "LIVE", "UP", "DOWN", "STOP")


def valid_sequence(commands, repeat):
    return "STOP" not in commands or (repeat == 1 and commands.index("STOP") == len(commands)-1)


def check_rate(line, rate, frame=None):
    fields = dict(t.split("=", 1) for t in line.split() if "=" in t)
    for key, value in dict(B=str(rate), PC=str(rate), ERR="0", REJ="0", SRC="PC").items():
        if fields.get(key) != value:
            raise OSError(f"rate or status mismatch at {rate}: {line}")
    if frame and fields.get("FMT") != frame:
        raise OSError(f"frame mismatch at {frame}: {line}")
    return fields


def exchange(fd, command):
    if command not in COMMANDS:
        raise ValueError(command)
    request = f"BR:{command}?\n".encode("ascii")
    if os.write(fd, request) != len(request):
        raise OSError("short USBTMC write")
    result = os.read(fd, 256)
    if not result.endswith(b"\n") or result.count(b"\n") != 1:
        raise OSError("missing or incomplete USBTMC reply")
    line = result.decode("ascii").rstrip()
    if not (line.startswith("B=") if command == "STAT" else line == "OK"):
        raise OSError(f"{command} failed: {line}")
    return line


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", help="explicit /dev/usbtmcN after Start")
    parser.add_argument("--interval", type=float, default=.25, help="seconds after each reply")
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("commands", choices=COMMANDS, nargs="+")
    args = parser.parse_args()
    if not .06 <= args.interval <= 3600 or not 1 <= args.repeat <= 10000:
        parser.error("interval 0.06..3600 s, repeat 1..10000")
    if not valid_sequence(args.commands, args.repeat):
        parser.error("STOP must be last and cannot repeat")
    fd = None
    if not args.dry_run:
        if not re.fullmatch(r"/dev/usbtmc[0-9]+", args.device or ""):
            parser.error("--device /dev/usbtmcN required")
        fd = os.open(args.device, os.O_RDWR | os.O_NOFOLLOW)
    try:
        if fd is not None and not stat.S_ISCHR(os.fstat(fd).st_mode):
            parser.error("expected a USBTMC character device")
        start = time.monotonic()
        for i in range(args.repeat * len(args.commands)):
            command = args.commands[i % len(args.commands)]
            if i and fd is not None:
                time.sleep(args.interval)
            reply = exchange(fd, command) if fd is not None else None
            print(json.dumps(dict(elapsed=round(time.monotonic()-start, 4), command=command,
                                  reply=reply)), flush=True)
    finally:
        if fd is not None:
            os.close(fd)


if __name__ == "__main__":
    try:
        main()
    except (OSError, UnicodeError) as error:
        raise SystemExit(str(error))
