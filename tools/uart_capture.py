#!/usr/bin/env python3
"""Capture the 115200 8N1 boot log, optionally starting a board command after opening UART."""
import argparse
import os
from pathlib import Path
import select
import subprocess
import sys
import termios
import time
import tty


def capture(device, seconds, command, expect):
    fd = os.open(device, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    saved = termios.tcgetattr(fd)
    proc = None
    try:
        tty.setraw(fd)
        attr = termios.tcgetattr(fd)
        attr[2] = termios.CS8 | termios.CLOCAL | termios.CREAD
        attr[4] = attr[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attr)
        termios.tcflush(fd, termios.TCIFLUSH)
        if command:
            proc = subprocess.Popen(command, stdout=sys.stderr)
        deadline = time.monotonic() + seconds
        observed = b""
        matched = False
        while time.monotonic() < deadline:
            if select.select([fd], [], [], 0.15)[0]:
                try:
                    chunk = os.read(fd, 4096)
                except BlockingIOError:
                    continue
                if not chunk:
                    raise OSError("UART disconnected")
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()
                observed = (observed + chunk)[-8192:]
                if expect and expect.encode() in observed:
                    matched = True
            if proc and proc.poll() not in (None, 0):
                return proc.returncode
            if matched and (proc is None or proc.poll() == 0):
                return 0
        if proc and proc.poll() is None:
            raise TimeoutError("board command exceeded capture time")
        if expect and not matched:
            raise TimeoutError(f"UART did not report {expect!r}")
        return 0
    finally:
        if proc and proc.poll() is None:
            proc.terminate()
            proc.wait()
        try:
            termios.tcsetattr(fd, termios.TCSANOW, saved)
        finally:
            os.close(fd)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", required=True, type=Path)
    parser.add_argument("--seconds", type=float, default=30)
    parser.add_argument("--expect")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    sys.exit(capture(args.device, args.seconds, command, args.expect))
