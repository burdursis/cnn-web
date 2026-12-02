#!/usr/bin/env python3
"""Drive the actual FPGA UI in Chromium using CDP and the Python standard library.

No fixture fetches: this sends real browser HTTP/POST requests to the board.
"""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import tempfile
import time
from urllib.parse import urlsplit
from urllib.request import ProxyHandler, build_opener

from test_browser import ROOT, SMOKE


class CDP:
    def __init__(self, url):
        parsed = urlsplit(url)
        self.socket = socket.create_connection((parsed.hostname, parsed.port), timeout=20)
        self.socket.settimeout(20)
        key = base64.b64encode(os.urandom(16)).decode()
        self.socket.sendall((f"GET {parsed.path} HTTP/1.1\r\nHost: {parsed.netloc}\r\nUpgrade: websocket\r\n"
                             f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        self.pending = b""
        while b"\r\n\r\n" not in self.pending:
            self.pending += self.socket.recv(4096)
        header, self.pending = self.pending.split(b"\r\n\r\n", 1)
        expected = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        assert header.split(b"\r\n", 1)[0].split()[1] == b"101" and expected in header, header
        self.sequence = 0

    def read(self, size):
        while len(self.pending) < size:
            data = self.socket.recv(65536)
            if not data:
                raise EOFError("CDP connection closed")
            self.pending += data
        result, self.pending = self.pending[:size], self.pending[size:]
        return result

    def send(self, opcode, payload):
        mask = os.urandom(4)
        n = len(payload)
        length = bytes([0x80 | n]) if n < 126 else (b"\xfe" + struct.pack("!H", n) if n < 65536 else b"\xff" + struct.pack("!Q", n))
        self.socket.sendall(bytes([0x80 | opcode]) + length + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def receive(self):
        message = bytearray()
        while True:
            first, second = self.read(2)
            n = second & 127
            if n == 126:
                n = struct.unpack("!H", self.read(2))[0]
            elif n == 127:
                n = struct.unpack("!Q", self.read(8))[0]
            if n > 16 * 1024 * 1024:
                raise ValueError("Oversized CDP frame")
            mask = self.read(4) if second & 128 else None
            payload = self.read(n)
            if mask:
                payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
            opcode = first & 15
            if opcode == 9:
                self.send(10, payload)
                continue
            if opcode == 8:
                raise EOFError("CDP closed")
            if opcode in (0, 1):
                message.extend(payload)
                if first & 128:
                    return json.loads(message)

    def call(self, method, **params):
        self.sequence += 1
        self.send(1, json.dumps({"id": self.sequence, "method": method, "params": params}).encode())
        while True:
            message = self.receive()
            if message.get("id") == self.sequence:
                if "error" in message:
                    raise RuntimeError(message["error"])
                return message.get("result", {})

    def evaluate(self, expression, await_promise=False):
        result = self.call("Runtime.evaluate", expression=expression, awaitPromise=await_promise, returnByValue=True)
        if "exceptionDetails" in result:
            raise RuntimeError(result["exceptionDetails"])
        return result["result"].get("value")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default="http://192.168.1.50")
    parser.add_argument("--browser", default=shutil.which("google-chrome") or shutil.which("chromium"))
    args = parser.parse_args()
    if not args.browser:
        raise SystemExit("Chrome/Chromium required for this development test")
    out = ROOT / "build/http-live-browser"
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="profile-", dir=out, ignore_cleanup_errors=True) as profile:
        with (out / "chrome.log").open("w") as log:
            process = subprocess.Popen([args.browser, "--headless", "--no-sandbox", "--disable-gpu",
                "--disable-dev-shm-usage", "--no-first-run", "--disable-background-networking",
                "--no-proxy-server", "--remote-debugging-port=0", "--user-data-dir=" + profile, "about:blank"],
                stdout=log, stderr=log, start_new_session=True)
            cdp = None
            try:
                active = Path(profile) / "DevToolsActivePort"
                deadline = time.monotonic() + 15
                while not active.exists() and time.monotonic() < deadline:
                    if process.poll() is not None:
                        raise RuntimeError("Chrome exited; inspect build/http-live-browser/chrome.log")
                    time.sleep(.1)
                port = int(active.read_text().splitlines()[0])
                opener = build_opener(ProxyHandler({}))
                pages = json.loads(opener.open(f"http://127.0.0.1:{port}/json", timeout=10).read())
                page = next(p for p in pages if p["type"] == "page")
                cdp = CDP(page["webSocketDebuggerUrl"])
                cdp.call("Page.enable")
                cdp.call("Emulation.setDeviceMetricsOverride", width=1120, height=1100, deviceScaleFactor=1, mobile=False)
                cdp.call("Page.navigate", url=args.url)
                deadline = time.monotonic() + 20
                ready = False
                while time.monotonic() < deadline:
                    ready = cdp.evaluate("document.readyState === 'complete' && document.getElementById('model')?.options.length === 2")
                    if ready:
                        break
                    time.sleep(.1)
                if not ready:
                    raise RuntimeError("Board page/model registry did not load")
                rectangle = cdp.evaluate("(() => {const r=document.getElementById('draw').getBoundingClientRect();return {x:r.x,y:r.y,w:r.width,h:r.height};})()")
                x, y = rectangle["x"] + 80, rectangle["y"] + 80
                cdp.call("Input.dispatchMouseEvent", type="mousePressed", x=x, y=y, button="left", buttons=1, clickCount=1)
                cdp.call("Input.dispatchMouseEvent", type="mouseMoved", x=x + 40, y=y + 80, button="left", buttons=1)
                cdp.call("Input.dispatchMouseEvent", type="mouseReleased", x=x + 40, y=y + 80, button="left", buttons=0, clickCount=1)
                ink = "document.getElementById('preview').getContext('2d').getImageData(0,0,28,28).data.some((v,i)=>i%4===0 && v>0)"
                assert cdp.evaluate(ink), "Mouse drawing"
                cdp.evaluate("document.getElementById('clear').click()")
                cdp.call("Emulation.setTouchEmulationEnabled", enabled=True, maxTouchPoints=1)
                cdp.call("Input.dispatchTouchEvent", type="touchStart", touchPoints=[{"x": x, "y": y, "id": 1}])
                cdp.call("Input.dispatchTouchEvent", type="touchMove", touchPoints=[{"x": x + 40, "y": y + 80, "id": 1}])
                cdp.call("Input.dispatchTouchEvent", type="touchEnd", touchPoints=[])
                assert cdp.evaluate(ink), "Touch drawing"
                cdp.evaluate("document.getElementById('clear').click()")
                cdp.call("Emulation.setTouchEmulationEnabled", enabled=False)
                script = (ROOT / "tests/web/preprocess_tests.js").read_text() + "\n" + SMOKE
                cdp.evaluate(script, await_promise=True)
                result = cdp.evaluate("({status:document.documentElement.dataset.tests,error:document.documentElement.dataset.failed,report:document.getElementById('test-report')?.textContent,overflow:document.documentElement.scrollWidth>innerWidth})")
                (out / "results.json").write_text(json.dumps(result, indent=2) + "\n")
                assert result["status"] == "passed", result
                assert result["overflow"] is False
                print(result["report"])
                for width in (1120, 390):
                    cdp.call("Emulation.setDeviceMetricsOverride", width=width, height=1100, deviceScaleFactor=1, mobile=False)
                    assert not cdp.evaluate("document.documentElement.scrollWidth>innerWidth"), f"Overflow at {width}"
                    shot = cdp.call("Page.captureScreenshot", format="png", captureBeyondViewport=True)
                    (out / f"board-{width}.png").write_bytes(base64.b64decode(shot["data"]))
                print("Live browser: mouse/touch, real MNIST error, diagnostic POST, image CRC, file upload and responsive layouts passed")
            finally:
                if cdp:
                    cdp.socket.close()
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main()
