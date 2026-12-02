#!/usr/bin/env python3
"""Read-only lab network acceptance for an already running HTTP application.

Never configures the FPGA, resets the processor, or writes flash.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import socket
import time
import zlib


def exchange(host, port, data, chunk=0, delay=0, half_close=False):
    with socket.create_connection((host, port), timeout=8) as sock:
        sock.settimeout(20)
        for i in range(0, len(data), chunk or len(data)):
            sock.sendall(data[i:i + (chunk or len(data))])
            if delay:
                time.sleep(delay)
        if half_close:
            sock.shutdown(socket.SHUT_WR)
        response = bytearray()
        while True:
            part = sock.recv(16384)
            if not part:
                break
            response.extend(part)
            if len(response) > 65536:
                raise AssertionError("Response exceeds acceptance limit")
    headers, body = bytes(response).split(b"\r\n\r\n", 1)
    lines = headers.decode("ascii").split("\r\n")
    status = int(lines[0].split()[1])
    fields = dict(line.lower().split(": ", 1) for line in lines[1:])
    assert int(fields["content-length"]) == len(body)
    assert fields["connection"] == "close"
    return status, fields, body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="192.168.1.50")
    parser.add_argument("--port", type=int, default=80)
    parser.add_argument("--repeat", type=int, default=100)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--mnist", action="store_true", help="expect the matched AI64 FPGA firmware")
    args = parser.parse_args()
    report = {"host": args.host, "port": args.port, "checks": []}

    def check(name):
        report["checks"].append(name)
        print("PASS " + name, flush=True)

    def get(path, **kwargs):
        data = f"GET {path} HTTP/1.1\r\nHost: {args.host}\r\n\r\n".encode()
        return exchange(args.host, args.port, data, **kwargs)

    def post(model, payload, content_type="application/octet-stream", **kwargs):
        headers = f"POST /api/infer/{model} HTTP/1.1\r\nHost: {args.host}\r\nContent-Type: {content_type}\r\nContent-Length: {len(payload)}\r\n\r\n".encode()
        return exchange(args.host, args.port, headers + payload, **kwargs)

    status, _, body = get("/api/health", chunk=1, delay=.001, half_close=True)
    health = json.loads(body); assert status == 200 and health["network_ready"] is True
    report["health"] = health; check("health JSON, bytewise headers, TCP half-close and clean EOF")
    status, _, body = get("/api/models"); models = json.loads(body)["models"]
    assert status == 200 and {m["id"] for m in models} >= {"mnist", "tensor-diagnostic"}
    assert next(m for m in models if m["id"] == "mnist")["available"] is args.mnist
    check("model registry advertises the expected MNIST hardware availability")
    status, _, body = get("/api/models/mnist"); assert status == 200 and json.loads(body)["input"]["byte_size"] == 784
    for route in ("/", "/style.css", "/preprocess.js", "/app.js") + (("/examples.json",) if args.mnist else ()):
        status, _, body = get(route); assert status == 200 and body
    check("embedded browser assets and model metadata")
    status, fields, _ = get("/api/infer/mnist"); assert status == 405 and fields["allow"] == "post"
    req = b"POST /api/health HTTP/1.1\r\nHost: board\r\nContent-Length: 0\r\n\r\n"
    status, fields, _ = exchange(args.host, args.port, req); assert status == 405 and fields["allow"] == "get"
    check("method errors advertise the resource's allowed method")
    payload = bytes(i & 255 for i in range(784))
    status, _, body = post("tensor-diagnostic", payload, chunk=13, delay=.001, half_close=True)
    result = json.loads(body)
    assert status == 200 and result["status"] == "diagnostic_only" and "predicted_class" not in result
    assert result["values"] == [zlib.crc32(payload), sum(payload)]
    report["binary_result"] = result; check("exact 784 binary bytes (independent CRC32/sum), split body and half-close")
    for model, data, mime, expected in ((("mnist?backend=cpu" if args.mnist else "mnist"), payload, "application/octet-stream", 503),
            ("missing", payload, "application/octet-stream", 404),
            ("tensor-diagnostic?backend=fpga", payload, "application/octet-stream", 503),
            ("mnist", payload[:-1], "application/octet-stream", 422),
            ("mnist", payload, "text/plain", 415)):
        status, _, body = post(model, data, mime); assert status == expected and "error" in json.loads(body)
    check("unsupported model/backend, tensor size and content type failures")
    for length, expected in (("-1", 400), ("1x", 400), ("4097", 413), ("1\r\nContent-Length: 1", 400)):
        req = f"POST /api/infer/mnist HTTP/1.1\r\nHost: board\r\nContent-Length: {length}\r\n\r\n".encode()
        status, _, _ = exchange(args.host, args.port, req); assert status == expected
    check("invalid/duplicate Content-Length and oversized body rejected")
    for i in range(args.repeat):
        status, _, body = post("tensor-diagnostic", payload)
        assert status == 200 and json.loads(body)["values"] == [zlib.crc32(payload), sum(payload)]
    check(f"{args.repeat} repeated binary requests with clean closure")
    # Leave slow uploads open while another peer obtains health. Then disconnect
    # mid-request and verify those connection slots can be reused.
    slow = []
    try:
        for _ in range(2):
            sock = socket.create_connection((args.host, args.port), timeout=5)
            sock.sendall(b"POST /api/infer/tensor-diagnostic HTTP/1.1\r\nHost: b\r\nContent-Length: 784\r\n\r\n\x00")
            slow.append(sock)
        status, _, _ = get("/api/health"); assert status == 200
    finally:
        for sock in slow:
            sock.close()
    check("health responsive during partial uploads; mid-body disconnect")
    def worker(index):
        for _ in range(20):
            if index:
                status, _, body = get("/api/health"); assert status == 200 and json.loads(body)["network_ready"]
            else:
                status, _, body = post("tensor-diagnostic", payload); assert status == 200 and json.loads(body)["values"][0] == zlib.crc32(payload)
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(worker, range(2)))
    check("concurrent diagnostic jobs and health requests")
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
